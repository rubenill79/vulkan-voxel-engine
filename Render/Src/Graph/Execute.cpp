#include "Graph/Execute.hpp"

#include <algorithm>
#include <format>
#include <mutex>
#include <unordered_set>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"

namespace rhi::graph {

namespace {

logging::Channel const graphChannel{"render.graph"};

vk::AttachmentLoadOp loadOpOf(AttachmentLoad load) noexcept {
  switch (load) {
  case AttachmentLoad::Clear:
    return vk::AttachmentLoadOp::eClear;
  case AttachmentLoad::Load:
    return vk::AttachmentLoadOp::eLoad;
  case AttachmentLoad::DontCare:
    break;
  }
  return vk::AttachmentLoadOp::eDontCare;
}

/**
 * The name a pass's zone is recorded under. The profiler keeps the pointer for as long as the program runs, so the text lives in a table
 * that does: a node of an unordered set never moves, and a pass has the same name every frame.
 */
char const *zoneNameOf(std::string const &pass) {
  static std::mutex mutex;
  static std::unordered_set<std::string> names;
  std::lock_guard lock(mutex);
  return names.insert("render.record." + pass).first->c_str();
}

} // namespace

vk::ImageMemoryBarrier2 toImageBarrier(Barrier const &barrier, vk::Image image, vk::ImageAspectFlags aspect) noexcept {
  return vk::ImageMemoryBarrier2{
      .srcStageMask = barrier.srcStage,
      .srcAccessMask = barrier.srcAccess,
      .dstStageMask = barrier.dstStage,
      .dstAccessMask = barrier.dstAccess,
      .oldLayout = barrier.oldLayout,
      .newLayout = barrier.newLayout,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange = {.aspectMask = aspect,
                           .baseMipLevel = 0,
                           .levelCount = vk::RemainingMipLevels,
                           .baseArrayLayer = 0,
                           .layerCount = vk::RemainingArrayLayers},
  };
}

vk::MemoryBarrier2 toMemoryBarrier(Barrier const &barrier) noexcept {
  return vk::MemoryBarrier2{.srcStageMask = barrier.srcStage,
                            .srcAccessMask = barrier.srcAccess,
                            .dstStageMask = barrier.dstStage,
                            .dstAccessMask = barrier.dstAccess};
}

// ---------------------------------------------------------------------------------------------------------------------------------
// TransientPool
// ---------------------------------------------------------------------------------------------------------------------------------

TransientPool::TransientPool(Device &device, BindlessSet *bindless, std::uint32_t slots, std::uint32_t keepFrames)
    : device_(device), bindless_(bindless), keepFrames_(keepFrames), slots_(slots) {}

TransientPool::~TransientPool() { clear(); }

void TransientPool::drop(Entry &entry) noexcept {
  if (entry.slot && bindless_ != nullptr) {
    bindless_->release(*entry.slot);
  }
  entry.slot.reset();
  ++counters_.dropped;
}

void TransientPool::beginRound(std::uint32_t slot) {
  ENGINE_CHECK(slot < slots_.size(), "a frame slot past the transient pool's");
  if (slot >= slots_.size()) {
    return;
  }
  for (std::unique_ptr<Entry> const &entry : slots_[slot]) {
    entry->used = false;
  }
}

TransientPool::Entry *TransientPool::acquire(std::uint32_t slot, ImageDesc const &desc, vk::ImageUsageFlags usage) {
  ENGINE_CHECK(slot < slots_.size(), "a frame slot past the transient pool's");
  if (slot >= slots_.size()) {
    return nullptr;
  }
  if (desc.samples != vk::SampleCountFlagBits::e1) {
    logging::error(graphChannel, "a transient image of {} samples was asked for: multisampled images are not supported yet", vk::to_string(desc.samples));
    return nullptr;
  }
  for (std::unique_ptr<Entry> const &entry : slots_[slot]) {
    if (!entry->used && entry->desc == desc && entry->usage == usage) {
      entry->used = true;
      entry->idleRounds = 0;
      ++counters_.reused;
      return entry.get();
    }
  }
  std::expected<Image, std::string> image = Image::create(
      device_, ImageInfo{.extent = desc.extent, .format = desc.format, .usage = usage, .aspect = aspectOf(desc.format)});
  if (!image) {
    logging::error(graphChannel, "cannot make a transient image of {}x{} {}: {}", desc.extent.width, desc.extent.height, vk::to_string(desc.format),
                   image.error());
    return nullptr;
  }
  auto entry = std::make_unique<Entry>();
  entry->desc = desc;
  entry->usage = usage;
  entry->image = std::move(*image);
  entry->used = true;
  Entry *made = entry.get();
  slots_[slot].push_back(std::move(entry));
  ++counters_.made;
  return made;
}

void TransientPool::endRound(std::uint32_t slot) {
  if (slot >= slots_.size()) {
    return;
  }
  std::erase_if(slots_[slot], [&](std::unique_ptr<Entry> &entry) {
    if (entry->used) {
      entry->idleRounds = 0;
      return false;
    }
    ++entry->idleRounds;
    if (entry->idleRounds > keepFrames_) {
      drop(*entry);
      return true;
    }
    return false;
  });
}

std::uint32_t TransientPool::texture(Entry &entry) {
  if (entry.slot) {
    return entry.slot->index;
  }
  if (bindless_ == nullptr) {
    logging::warning(graphChannel, "a transient image was asked for as a texture, and the pool has no bindless set: the missing texture is shown");
    return BindlessSet::missingTexture;
  }
  std::optional<Slot> const slot = bindless_->acquire();
  if (!slot) {
    logging::warning(graphChannel, "no bindless slot is free for a transient image: the missing texture is shown");
    return BindlessSet::missingTexture;
  }
  bindless_->write(*slot, entry.image.view());
  entry.slot = slot;
  return slot->index;
}

void TransientPool::clear() {
  for (std::vector<std::unique_ptr<Entry>> &list : slots_) {
    for (std::unique_ptr<Entry> &entry : list) {
      drop(*entry);
    }
    list.clear();
  }
}

TransientPoolStats TransientPool::stats() const {
  TransientPoolStats result = counters_;
  result.images = 0;
  result.bytes = 0;
  result.textures = 0;
  for (std::vector<std::unique_ptr<Entry>> const &list : slots_) {
    for (std::unique_ptr<Entry> const &entry : list) {
      ++result.images;
      result.bytes += bytesOf(entry->desc);
      result.textures += entry->slot.has_value();
    }
  }
  return result;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// PassContext
// ---------------------------------------------------------------------------------------------------------------------------------

vk::Image PassContext::image(ImageId id) const {
  ENGINE_CHECK(id.index < executor_.resolved_.size(), "an image that is not in the graph");
  return id.index < executor_.resolved_.size() ? executor_.resolved_[id.index].image : vk::Image{};
}

vk::ImageView PassContext::view(ImageId id) const {
  ENGINE_CHECK(id.index < executor_.resolved_.size(), "an image that is not in the graph");
  return id.index < executor_.resolved_.size() ? executor_.resolved_[id.index].view : vk::ImageView{};
}

vk::Extent2D PassContext::extentOf(ImageId id) const {
  ENGINE_CHECK(id.index < executor_.resolved_.size(), "an image that is not in the graph");
  return id.index < executor_.resolved_.size() ? executor_.resolved_[id.index].extent : vk::Extent2D{};
}

std::uint32_t PassContext::textureOf(ImageId id) {
  bool const known = id.index < executor_.resolved_.size() && executor_.resolved_[id.index].entry != nullptr;
  ENGINE_CHECK(known, "a texture was asked for of an image that is not a transient of this frame");
  if (!known) {
    return BindlessSet::missingTexture;
  }
  return executor_.pool_.texture(*executor_.resolved_[id.index].entry);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Executor
// ---------------------------------------------------------------------------------------------------------------------------------

Executor::Executor(Device &device, BindlessSet *bindless, ExecutorOptions const &options)
    : pool_(device, bindless, options.framesInFlight, options.keepFrames), timestamps_(options.timestamps) {}

void Executor::recordBarriers(vk::raii::CommandBuffer &commands, Plan const &plan, std::vector<PlannedBarrier> const &barriers, ExecuteStats &stats) {
  if (barriers.empty()) {
    return;
  }
  imageBarriers_.clear();
  memoryBarriers_.clear();
  for (PlannedBarrier const &planned : barriers) {
    if (planned.kind == ResourceKind::Image) {
      imageBarriers_.push_back(toImageBarrier(planned.barrier, resolved_[planned.resource].image, aspectOf(plan.resources[planned.resource].desc.format)));
    } else {
      memoryBarriers_.push_back(toMemoryBarrier(planned.barrier));
    }
  }
  commands.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = static_cast<std::uint32_t>(memoryBarriers_.size()),
                                               .pMemoryBarriers = memoryBarriers_.data(),
                                               .imageMemoryBarrierCount = static_cast<std::uint32_t>(imageBarriers_.size()),
                                               .pImageMemoryBarriers = imageBarriers_.data()});
  stats.barriers += static_cast<std::uint32_t>(barriers.size());
  ++stats.barrierCalls;
}

void Executor::beginRendering(vk::raii::CommandBuffer &commands, PlannedPass const &pass) {
  colorAttachments_.clear();
  for (PlannedAttachment const &attachment : pass.colors) {
    colorAttachments_.push_back(vk::RenderingAttachmentInfo{
        .imageView = resolved_[attachment.image.index].view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = loadOpOf(attachment.op.load),
        .storeOp = attachment.store ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare,
        .clearValue = vk::ClearValue{vk::ClearColorValue{attachment.op.color}},
    });
  }
  vk::RenderingAttachmentInfo depth{};
  if (pass.depth) {
    PlannedAttachment const &attachment = *pass.depth;
    depth = vk::RenderingAttachmentInfo{
        .imageView = resolved_[attachment.image.index].view,
        .imageLayout = attachment.readOnly ? vk::ImageLayout::eDepthStencilReadOnlyOptimal : vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = loadOpOf(attachment.op.load),
        .storeOp = attachment.readOnly ? vk::AttachmentStoreOp::eNone : (attachment.store ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare),
        .clearValue = vk::ClearValue{vk::ClearDepthStencilValue{attachment.op.depth, attachment.op.stencil}},
    };
  }
  commands.beginRendering(vk::RenderingInfo{
      .renderArea = {{0, 0}, pass.renderArea},
      .layerCount = 1,
      .colorAttachmentCount = static_cast<std::uint32_t>(colorAttachments_.size()),
      .pColorAttachments = colorAttachments_.data(),
      .pDepthAttachment = pass.depth ? &depth : nullptr,
  });
  commands.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(pass.renderArea.width), static_cast<float>(pass.renderArea.height), 0.0f, 1.0f});
  commands.setScissor(0, vk::Rect2D{{0, 0}, pass.renderArea});
}

ExecuteStats Executor::run(Graph &graph, Frame const &frame) {
  ExecuteStats stats;
  Plan const &plan = graph.compiled() ? graph.plan() : graph.compile();
  stats.culled = plan.culledPasses;
  last_ = stats;
  if (!plan.ok()) {
    return stats;
  }
  bool const frameOk = frame.commands != nullptr && frame.slot < pool_.slotCount();
  ENGINE_CHECK(frameOk, "a frame with no commands or a slot past the executor's");
  if (!frameOk) {
    return stats;
  }

  // The images: an import is what its owner gave, a live transient is the slot's pool's.
  std::uint64_t const madeBefore = pool_.stats().made;
  pool_.beginRound(frame.slot);
  resolved_.assign(plan.resources.size(), Resolved{});
  bool resolvedAll = true;
  for (std::size_t i = 0; i < plan.resources.size() && resolvedAll; ++i) {
    PlannedResource const &resource = plan.resources[i];
    if (resource.kind != ResourceKind::Image || !resource.live()) {
      continue;
    }
    if (resource.origin == Origin::Imported) {
      bool const handled = resource.image != vk::Image{};
      ENGINE_CHECK(handled, std::format("the imported image '{}' has no handle", resource.name));
      resolvedAll = handled;
      resolved_[i] = Resolved{resource.image, resource.view, resource.desc.extent, nullptr};
      continue;
    }
    TransientPool::Entry *entry = pool_.acquire(frame.slot, resource.desc, resource.usage);
    if (entry == nullptr) {
      resolvedAll = false;
      break;
    }
    resolved_[i] = Resolved{entry->image.handle(), entry->image.view(), resource.desc.extent, entry};
    ++stats.transients;
  }
  pool_.endRound(frame.slot);
  stats.transientsMade = static_cast<std::uint32_t>(pool_.stats().made - madeBefore);
  if (!resolvedAll) {
    last_ = stats;
    return stats;
  }

  vk::raii::CommandBuffer &commands = *frame.commands;
  bool const profiling = profiler::enabled();
  // The GPU's time: a boundary before the first barrier, one after each pass and one after the final barriers (a pass's time includes the wait of
  // its own barriers, and what the pass before it left running).
  bool const timed = timestamps_ != nullptr && timestamps_->begin(frame);
  for (std::uint32_t p = 0; p < plan.passes.size(); ++p) {
    PlannedPass const &pass = plan.passes[p];
    if (pass.culled) {
      continue;
    }
    std::uint64_t const begin = profiling ? profiler::now() : 0;
    recordBarriers(commands, plan, pass.barriers, stats);
    RecordFunction record = graph.takeRecord(p);
    bool const raster = pass.kind == PassKind::Raster;
    if (raster) {
      beginRendering(commands, pass);
    }
    if (record) {
      PassContext context(*this, frame, pass, p);
      record(context);
    }
    if (raster) {
      commands.endRendering();
    }
    if (timed) {
      timestamps_->boundary(frame, pass.name);
    }
    ++stats.passes;
    if (profiling) {
      profiler::record(zoneNameOf(pass.name), begin, profiler::now());
    }
  }
  recordBarriers(commands, plan, plan.finalBarriers, stats);
  if (timed && !plan.finalBarriers.empty()) {
    timestamps_->boundary(frame, "final barriers");
  }
  stats.recorded = true;
  last_ = stats;
  return stats;
}

} // namespace rhi::graph
