#include "RHI/Upload.hpp"

#include <atomic>
#include <cstring>
#include <utility>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "RHI/Barriers.hpp"

namespace rhi {

namespace {

logging::Channel const uploadChannel{"render.upload"};

/** Every copy into the ring starts at a multiple of this: the texel size of any format the engine uploads divides it. */
constexpr std::uint64_t stagingAlignment = 64;

} // namespace

std::expected<std::unique_ptr<Uploader>, std::string> Uploader::create(Device &device, UploadOptions const &options) {
  ENGINE_CHECK(options.stagingBytes >= stagingAlignment, "a staging ring that cannot hold one aligned copy");
  auto ring = Buffer::create(device, BufferInfo{.size = options.stagingBytes, .usage = vk::BufferUsageFlagBits::eTransferSrc, .use = MemoryUse::Upload});
  if (!ring) {
    return std::unexpected("cannot make the staging ring: " + ring.error());
  }
  logging::info(uploadChannel, "staging ring {} MiB, {} MiB a frame", options.stagingBytes >> 20, options.budgetBytes >> 20);
  return std::unique_ptr<Uploader>(new Uploader(device, std::move(*ring), options));
}

Uploader::Uploader(Device &device, Buffer ring, UploadOptions const &options)
    : device_(device), ringBuffer_(std::move(ring)), ring_(options.stagingBytes), budgetBytes_(options.budgetBytes) {}

Uploader::~Uploader() = default;

std::expected<void, UploadError> Uploader::enqueue(Request request, std::span<std::uint8_t const> bytes) {
  ENGINE_CHECK(!bytes.empty(), "an upload of no bytes");
  request.size = bytes.size();
  if (std::optional<RingAllocator::Range> const range = ring_.allocate(bytes.size(), stagingAlignment)) {
    std::memcpy(static_cast<std::uint8_t *>(ringBuffer_.mapped()) + range->offset, bytes.data(), bytes.size());
    ringBuffer_.flush(range->offset, range->size);
    request.staging = ringBuffer_.handle();
    request.stagingOffset = range->offset;
    request.ticket = range->ticket;
  } else if (bytes.size() > ring_.capacity()) {
    // Too large for the ring however empty it is: a staging buffer of its own, freed after the frame that copies from it.
    auto own = Buffer::create(device_, BufferInfo{.size = bytes.size(), .usage = vk::BufferUsageFlagBits::eTransferSrc, .use = MemoryUse::Upload});
    if (!own) {
      logging::warning(uploadChannel, "cannot make a staging buffer of {} bytes: {}", bytes.size(), own.error());
      return std::unexpected(UploadError::OutOfMemory);
    }
    std::memcpy(own->mapped(), bytes.data(), bytes.size());
    own->flush();
    request.staging = own->handle();
    request.stagingOffset = 0;
    request.own = std::move(*own);
    dedicated_.fetch_add(1, std::memory_order_relaxed);
  } else {
    return std::unexpected(UploadError::StagingFull);
  }
  std::lock_guard lock(queueMutex_);
  queue_.push_back(std::move(request));
  return {};
}

std::expected<void, UploadError> Uploader::upload(BufferTarget target, std::span<std::uint8_t const> bytes, Completion done) {
  Request request;
  request.buffer = target;
  request.done = std::move(done);
  return enqueue(std::move(request), bytes);
}

std::expected<void, UploadError> Uploader::upload(ImageTarget target, std::span<std::uint8_t const> bytes, Completion done) {
  Request request;
  request.isImage = true;
  request.image = std::move(target);
  request.done = std::move(done);
  return enqueue(std::move(request), bytes);
}

std::uint64_t Uploader::record(Frame const &frame) {
  std::vector<Request> batch;
  std::vector<Request> dropped;
  std::uint64_t total = 0;
  // Pairs with the fence in `Mesh::retire`: the owner of a destination sets its token, then the retirer reads the frame in progress; this
  // frame has begun, so a thread that sets a token this call does not see is stamped with this frame or a later one, and the range it
  // frees cannot be taken by another copy before this frame has completed (the copy recorded here, if any, is done by then).
  std::atomic_thread_fence(std::memory_order_seq_cst);
  {
    std::lock_guard lock(queueMutex_);
    while (!queue_.empty()) {
      Request &front = queue_.front();
      if (!front.isImage && front.buffer.cancelled && front.buffer.cancelled->load(std::memory_order_acquire)) {
        dropped.push_back(std::move(front));
        queue_.pop_front();
        continue;
      }
      // The first upload always goes: a budget that is spent still makes progress, and an upload larger than the budget arrives.
      if (!batch.empty() && total + front.size > budgetBytes_) {
        frameLimited_.fetch_add(1, std::memory_order_relaxed);
        break;
      }
      total += front.size;
      batch.push_back(std::move(front));
      queue_.pop_front();
    }
  }
  for (Request const &request : dropped) {
    if (request.ticket != 0) {
      // Nothing reads the staging bytes now: the range is free for the next upload.
      bool const released = ring_.release(request.ticket);
      ENGINE_ASSERT(released, "a staging range was released twice");
      (void)released;
    }
  }
  cancelled_.fetch_add(dropped.size(), std::memory_order_relaxed);
  dropped.clear(); // destroys the completions without calling them, and retires a staging buffer of its own
  if (batch.empty()) {
    return 0;
  }

  vk::raii::CommandBuffer &commands = *frame.commands;
  InFlight flight;
  flight.frame = frame.number;
  flight.uploads = batch.size();
  bool anyBuffer = false;
  for (Request &request : batch) {
    if (request.isImage) {
      transitionImage(commands, request.image.image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, request.image.aspect);
      std::vector<vk::BufferImageCopy> regions = request.image.regions;
      for (vk::BufferImageCopy &region : regions) {
        region.bufferOffset += request.stagingOffset;
      }
      commands.copyBufferToImage(request.staging, request.image.image, vk::ImageLayout::eTransferDstOptimal, regions);
      transitionImage(commands, request.image.image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, request.image.aspect);
    } else {
      commands.copyBuffer(request.staging, request.buffer.buffer, vk::BufferCopy{request.stagingOffset, request.buffer.offset, request.size});
      anyBuffer = true;
    }
    if (request.ticket != 0) {
      flight.tickets.push_back(request.ticket);
    }
    if (request.own) {
      flight.own.push_back(std::move(*request.own));
    }
    if (request.done) {
      flight.done.push_back(std::move(request.done));
    }
  }
  if (anyBuffer) {
    // One barrier for all the buffer copies: whatever reads the destinations later (vertex fetch, an address in a shader) sees them.
    vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                     .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                     .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                                     .dstAccessMask = vk::AccessFlagBits2::eMemoryRead};
    commands.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
  }
  inFlightCount_.fetch_add(batch.size(), std::memory_order_relaxed);
  uploads_.fetch_add(batch.size(), std::memory_order_relaxed);
  bytes_.fetch_add(total, std::memory_order_relaxed);
  inFlight_.push_back(std::move(flight));
  return total;
}

std::size_t Uploader::collect(std::uint64_t completed) {
  std::size_t ran = 0;
  while (!inFlight_.empty() && inFlight_.front().frame <= completed) {
    InFlight flight = std::move(inFlight_.front());
    inFlight_.pop_front();
    for (std::uint64_t const ticket : flight.tickets) {
      bool const released = ring_.release(ticket);
      ENGINE_ASSERT(released, "a staging range was released twice");
      (void)released;
    }
    flight.own.clear();
    inFlightCount_.fetch_sub(flight.uploads, std::memory_order_relaxed);
    for (Completion &done : flight.done) {
      done();
      ++ran;
    }
  }
  return ran;
}

UploadStats Uploader::stats() const {
  UploadStats result;
  {
    std::lock_guard lock(queueMutex_);
    result.queued = queue_.size();
  }
  result.inFlight = inFlightCount_.load(std::memory_order_relaxed);
  result.uploads = uploads_.load(std::memory_order_relaxed);
  result.bytes = bytes_.load(std::memory_order_relaxed);
  result.frameLimited = frameLimited_.load(std::memory_order_relaxed);
  result.dedicated = dedicated_.load(std::memory_order_relaxed);
  result.cancelled = cancelled_.load(std::memory_order_relaxed);
  result.stagingUsed = ring_.used();
  return result;
}

} // namespace rhi
