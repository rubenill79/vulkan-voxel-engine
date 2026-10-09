#include "Engine/MeshPool.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <utility>

namespace {

// A page holds this many vertices and indices unless one mesh needs more. Meshes made of quads have 1.5
// indices per vertex, so both fill up at about the same time.
constexpr uint32_t PAGE_VERTICES = 1u << 21;
constexpr uint32_t PAGE_INDICES = 3u << 20;

// How much mesh data can be queued for upload in one frame before the pool has to stop and copy it at once. A
// typical chunk mesh is about 100 KB, so this is room for hundreds.
constexpr vk::DeviceSize STAGING_REGION_SIZE = vk::DeviceSize{16} * 1024 * 1024;

} // namespace

std::optional<uint32_t> RangeAllocator::allocate(uint32_t count) {
  if (count == 0) {
    return 0;
  }
  auto best = freeBySize.lower_bound({count, 0});
  if (best == freeBySize.end()) {
    return std::nullopt;
  }
  auto [size, first] = *best;
  freeBySize.erase(best);
  freeRanges.erase(first);
  if (size > count) {
    addFree(first + count, size - count);
  }
  used += count;
  return first;
}

void RangeAllocator::free(uint32_t first, uint32_t count) {
  if (count == 0) {
    return;
  }
  used -= count;

  // Merge with the free range that starts right after, and the one that ends right before.
  auto next = freeRanges.lower_bound(first);
  if (next != freeRanges.end() && first + count == next->first) {
    count += next->second;
    freeBySize.erase({next->second, next->first});
    next = freeRanges.erase(next);
  }
  if (next != freeRanges.begin()) {
    auto previous = std::prev(next);
    if (previous->first + previous->second == first) {
      freeBySize.erase({previous->second, previous->first});
      first = previous->first;
      count += previous->second;
      freeRanges.erase(previous);
    }
  }
  addFree(first, count);
}

MeshPool::MeshPool(Device const &device, uint32_t stagingRegions)
    : device(device), regionCount(std::max(1u, stagingRegions)) {
  staging = Buffer(device, STAGING_REGION_SIZE * regionCount, vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  stagingMapped = static_cast<std::byte *>(staging.map());
}

namespace {

// What the buffers of a page can also be used for when the GPU does ray tracing: addresses, and the input of acceleration structure builds (the
// vertices and indices are read as they are, by the builds and by the shaders that look at the triangles a ray hits).
vk::BufferUsageFlags rayTracingUsage(Device const &device) {
  return device.supportsRayTracing() ? vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
                                     : vk::BufferUsageFlags{};
}

} // namespace

MeshPool::Page::Page(Device const &device, uint32_t vertexCapacity, uint32_t indexCapacity)
    : vertexBuffer(device, vk::DeviceSize{vertexCapacity} * sizeof(Vertex),
                   vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst | rayTracingUsage(device),
                   vk::MemoryPropertyFlagBits::eDeviceLocal),
      indexBuffer(device, vk::DeviceSize{indexCapacity} * sizeof(uint32_t),
                  vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst | rayTracingUsage(device),
                  vk::MemoryPropertyFlagBits::eDeviceLocal),
      vertices(vertexCapacity), indices(indexCapacity) {}

MeshPoolStats MeshPool::getStats() const {
  MeshPoolStats stats;
  stats.pages = static_cast<uint32_t>(pages.size());
  for (auto const &page : pages) {
    stats.reservedBytes += uint64_t{page->vertices.getCapacity()} * sizeof(Vertex) +
                           uint64_t{page->indices.getCapacity()} * sizeof(uint32_t);
    stats.usedBytes += uint64_t{page->vertices.getUsed()} * sizeof(Vertex) +
                       uint64_t{page->indices.getUsed()} * sizeof(uint32_t);
  }
  stats.queuedUploadBytes = regionUsed;
  return stats;
}

MeshPool::Allocation MeshPool::create(std::span<Vertex const> vertices, std::span<uint32_t const> indices) {
  auto vertexCount = static_cast<uint32_t>(vertices.size());
  auto indexCount = static_cast<uint32_t>(indices.size());

  std::optional<Allocation> allocation;
  for (uint32_t page = 0; page < pages.size() && !allocation; ++page) {
    allocation = tryAllocate(page, vertexCount, indexCount);
  }
  if (!allocation) {
    // A mesh bigger than a standard page gets a page of its own.
    pages.push_back(std::make_unique<Page>(device, std::max(PAGE_VERTICES, vertexCount),
                                           std::max(PAGE_INDICES, indexCount)));
    allocation = tryAllocate(static_cast<uint32_t>(pages.size() - 1), vertexCount, indexCount);
  }

  try {
    upload(*pages[allocation->page], *allocation, vertices, indices);
  } catch (...) {
    release(*allocation, vertexCount, indexCount); // nothing has seen it yet
    throw;
  }
  return *allocation;
}

void MeshPool::destroy(Allocation const &allocation, uint32_t vertexCount, uint32_t indexCount) {
  deferred.push_back({allocation, vertexCount, indexCount, frameCount});
}

void MeshPool::release(Allocation const &allocation, uint32_t vertexCount, uint32_t indexCount) {
  Page &page = *pages[allocation.page];
  page.vertices.free(allocation.firstVertex, vertexCount);
  page.indices.free(allocation.firstIndex, indexCount);
}

std::optional<MeshPool::Allocation> MeshPool::tryAllocate(uint32_t page, uint32_t vertexCount,
                                                          uint32_t indexCount) {
  Page &target = *pages[page];
  std::optional<uint32_t> firstVertex = target.vertices.allocate(vertexCount);
  if (!firstVertex) {
    return std::nullopt;
  }
  std::optional<uint32_t> firstIndex = target.indices.allocate(indexCount);
  if (!firstIndex) {
    target.vertices.free(*firstVertex, vertexCount);
    return std::nullopt;
  }
  return Allocation{page, *firstVertex, *firstIndex};
}

void MeshPool::upload(Page &page, Allocation const &allocation, std::span<Vertex const> vertices,
                      std::span<uint32_t const> indices) {
  vk::DeviceSize vertexBytes = vertices.size_bytes();
  vk::DeviceSize indexBytes = indices.size_bytes();
  vk::DeviceSize bytes = vertexBytes + indexBytes;

  if (bytes > STAGING_REGION_SIZE) {
    // Too big for the staging buffer at all: rare, so it just waits for the GPU.
    uploadImmediately(page, allocation, vertices, indices);
    return;
  }
  if (regionUsed + bytes > STAGING_REGION_SIZE) {
    // This frame has queued more than a region holds: copy what is queued now, and start over.
    flushPending();
  }

  // Copy the data into this frame's staging region; the copy into the page is recorded later.
  vk::DeviceSize offset = STAGING_REGION_SIZE * region + regionUsed;
  regionUsed += bytes;
  std::memcpy(stagingMapped + offset, vertices.data(), vertexBytes);
  std::memcpy(stagingMapped + offset + vertexBytes, indices.data(), indexBytes);
  pending.push_back({page.vertexBuffer.getBuffer(),
                     {.srcOffset = offset,
                      .dstOffset = vk::DeviceSize{allocation.firstVertex} * sizeof(Vertex),
                      .size = vertexBytes}});
  pending.push_back({page.indexBuffer.getBuffer(),
                     {.srcOffset = offset + vertexBytes,
                      .dstOffset = vk::DeviceSize{allocation.firstIndex} * sizeof(uint32_t),
                      .size = indexBytes}});
}

void MeshPool::uploadImmediately(Page &page, Allocation const &allocation, std::span<Vertex const> vertices,
                                 std::span<uint32_t const> indices) {
  vk::DeviceSize vertexBytes = vertices.size_bytes();
  vk::DeviceSize indexBytes = indices.size_bytes();

  Buffer temporary(device, vertexBytes + indexBytes, vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  auto *mapped = static_cast<std::byte *>(temporary.map());
  std::memcpy(mapped, vertices.data(), vertexBytes);
  std::memcpy(mapped + vertexBytes, indices.data(), indexBytes);

  vk::raii::CommandBuffer commandBuffer = device.beginSingleTimeCommands();
  commandBuffer.copyBuffer(temporary.getBuffer(), page.vertexBuffer.getBuffer(),
                           vk::BufferCopy{.srcOffset = 0,
                                          .dstOffset = vk::DeviceSize{allocation.firstVertex} * sizeof(Vertex),
                                          .size = vertexBytes});
  commandBuffer.copyBuffer(temporary.getBuffer(), page.indexBuffer.getBuffer(),
                           vk::BufferCopy{.srcOffset = vertexBytes,
                                          .dstOffset = vk::DeviceSize{allocation.firstIndex} * sizeof(uint32_t),
                                          .size = indexBytes});
  device.endSingleTimeCommands(std::move(commandBuffer));
}

void MeshPool::recordCopies(vk::raii::CommandBuffer const &commandBuffer) {
  for (PendingCopy const &copy : pending) {
    commandBuffer.copyBuffer(staging.getBuffer(), copy.destination, copy.region);
  }
  pending.clear();
}

void MeshPool::recordUploads(vk::raii::CommandBuffer const &commandBuffer) {
  if (pending.empty()) {
    return;
  }
  recordCopies(commandBuffer);

  // The copies must finish before anything reads the new data as vertices or indices (in this frame or, for
  // meshes that aren't drawn yet, in a later one), and before a later copy into a range that was given back
  // and handed out again.
  vk::MemoryBarrier2 barrier{.srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                             .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                             .dstStageMask = vk::PipelineStageFlagBits2::eVertexInput |
                                             vk::PipelineStageFlagBits2::eTransfer,
                             .dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead |
                                              vk::AccessFlagBits2::eIndexRead |
                                              vk::AccessFlagBits2::eTransferWrite};
  vk::DependencyInfo dependency{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier};
  commandBuffer.pipelineBarrier2(dependency);
}

void MeshPool::endFrame() {
  region = (region + 1) % regionCount;
  regionUsed = 0;
  ++frameCount;

  // A mesh destroyed in frame N may still be in a draw list of frame N - 1 (or earlier), which the GPU can be
  // drawing for as long as the frames in flight last; regionCount is that number plus one.
  while (!deferred.empty() && deferred.front().frame + regionCount <= frameCount) {
    DeferredFree const &free = deferred.front();
    release(free.allocation, free.vertexCount, free.indexCount);
    deferred.pop_front();
  }
}

void MeshPool::flushPending() {
  if (!pending.empty()) {
    vk::raii::CommandBuffer commandBuffer = device.beginSingleTimeCommands();
    recordCopies(commandBuffer);
    device.endSingleTimeCommands(std::move(commandBuffer));
  }
  // The GPU is idle now, so the region can be filled again from the start.
  regionUsed = 0;
}
