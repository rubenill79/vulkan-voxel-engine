#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <memory_resource>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Buffer.hpp"
#include "Engine/Device.hpp"
#include "Engine/Mesh.hpp"

/**
 * @brief Hands out ranges of a numbered space (e.g. the vertices of a big buffer) and takes them back.
 *
 * Best fit: a request takes the smallest free range that is large enough (the lowest-addressed one of those), which
 * keeps big ranges whole, and finding it takes logarithmic time however fragmented the space is. Freed ranges are
 * merged with their free neighbours, so the space doesn't fragment into unusable slivers as long as
 * blocks are given back.
 */
class RangeAllocator {
public:
  /**
   * @brief Create an allocator with everything free.
   * @param capacity How many elements the space holds.
   */
  explicit RangeAllocator(uint32_t capacity = 0) : capacity(capacity) {
    if (capacity > 0) {
      addFree(0, capacity);
    }
  }

  /**
   * @brief Reserve a range of elements.
   * @param count How many elements to reserve.
   * @return The index of the range's first element, or nothing if no free range is large enough.
   */
  std::optional<uint32_t> allocate(uint32_t count);

  /**
   * @brief Give back a range obtained from allocate().
   * @param first The index of the range's first element.
   * @param count The range's size, as it was allocated.
   */
  void free(uint32_t first, uint32_t count);

  /**
   * @brief Get how many elements the space holds.
   * @return The capacity.
   */
  uint32_t getCapacity() const { return capacity; }

  /**
   * @brief Get how many elements are currently reserved.
   * @return The number of reserved elements.
   */
  uint32_t getUsed() const { return used; }

private:
  // The nodes of the two trees below come from a pool of their own (a range given out and given back is a node made and a node let go of in each, which were calls to the
  // heap: a part of what a frame that meshes chunks costs); it is on the heap itself, so that the allocator can be moved and the trees still know where it is.
  std::unique_ptr<std::pmr::unsynchronized_pool_resource> nodes = std::make_unique<std::pmr::unsynchronized_pool_resource>();
  // Free ranges, keyed by their first element, holding their size.
  std::pmr::map<uint32_t, uint32_t> freeRanges{nodes.get()};
  // The same ranges as (size, first element), to find the best fit.
  std::pmr::set<std::pair<uint32_t, uint32_t>> freeBySize{nodes.get()};
  uint32_t capacity;
  uint32_t used = 0;

  void addFree(uint32_t first, uint32_t size) {
    freeRanges.emplace(first, size);
    freeBySize.emplace(size, first);
  }
};

/**
 * @brief How much GPU memory the mesh pool holds, for the debug overlay.
 */
struct MeshPoolStats {
  /** @brief How many pages (pairs of big vertex and index buffers) exist. */
  uint32_t pages = 0;
  /** @brief Bytes of GPU memory the pages occupy. */
  uint64_t reservedBytes = 0;
  /** @brief Bytes of the pages that meshes are using. */
  uint64_t usedBytes = 0;
  /** @brief Bytes of new mesh data queued to be uploaded in the next frame. */
  uint64_t queuedUploadBytes = 0;
};

/**
 * @brief The GPU memory all meshes live in: a few big vertex and index buffers, shared by every mesh.
 *
 * A mesh is a range of one page's vertices and a range of its indices (see Mesh), so drawing many
 * meshes doesn't need a buffer bind each, and creating one doesn't cost a device memory allocation
 * (drivers cap how many of those can exist). Pages are added on demand.
 *
 * Creating a mesh doesn't wait for the GPU: its data is copied into a staging buffer in host memory, and the
 * copy into the page is recorded into the next frame's command buffer (see recordUploads()), ahead of
 * everything that draws. The staging buffer is split into a region for each frame that can be in flight at
 * once, plus one for the frame being built, so a region is never overwritten while the GPU still reads it.
 *
 * Destroying a mesh doesn't give its memory back at once: a frame that is still being drawn may use it. The
 * ranges are held for as many frames as there are staging regions (see endFrame()), which is longer than any
 * frame stays in flight, so what a draw list points at is never reused under the GPU.
 *
 * Not thread safe: create and destroy meshes from one thread.
 * A pool must outlive every mesh created in it.
 */
class MeshPool {
public:
  /**
   * @brief Create an empty pool; the first page is allocated when the first mesh is created.
   * @param device The device to create the buffers on (must outlive the pool).
   * @param stagingRegions How many staging regions to use: the number of frames in flight plus one.
   */
  MeshPool(Device const &device, uint32_t stagingRegions);

  MeshPool(MeshPool const &) = delete;
  MeshPool &operator=(MeshPool const &) = delete;

  /**
   * @brief Get how many pages there are (a Mesh's page index is below it).
   * @return The number of pages.
   */
  uint32_t getPageCount() const { return static_cast<uint32_t>(pages.size()); }

  /**
   * @brief Get a page's vertex buffer.
   * @param page The page index, from Mesh::getPage().
   * @return The buffer; a mesh's vertices start at Mesh::getFirstVertex() vertices into it.
   */
  vk::Buffer getVertexBuffer(uint32_t page) const { return pages[page]->vertexBuffer.getBuffer(); }

  /**
   * @brief Get a page's index buffer (32-bit indices, relative to the mesh's first vertex).
   * @param page The page index, from Mesh::getPage().
   * @return The buffer; a mesh's indices start at Mesh::getFirstIndex() indices into it.
   */
  vk::Buffer getIndexBuffer(uint32_t page) const { return pages[page]->indexBuffer.getBuffer(); }

  /**
   * @brief Get the address of a page's vertex buffer on the GPU (zero if the device has no ray tracing: the buffers are made without addresses then).
   * @param page The page index.
   * @return The address of the first vertex.
   */
  vk::DeviceAddress getVertexAddress(uint32_t page) const { return pages[page]->vertexBuffer.getAddress(); }

  /**
   * @brief Get the address of a page's index buffer on the GPU (zero without ray tracing).
   * @param page The page index.
   * @return The address of the first index.
   */
  vk::DeviceAddress getIndexAddress(uint32_t page) const { return pages[page]->indexBuffer.getAddress(); }

  /**
   * @brief Record the copies that upload every mesh created since the last call, and a barrier that makes
   * the new data readable by the draws that follow. Call it once a frame, at the start of the frame's command
   * buffer, before anything draws.
   * @param commandBuffer The frame's command buffer, in the recording state.
   */
  void recordUploads(vk::raii::CommandBuffer const &commandBuffer);

  /**
   * @brief Move on to the next staging region, and give back the memory of meshes destroyed long enough ago.
   * Call it once a frame, after that frame was submitted.
   */
  void endFrame();

  /**
   * @brief Get how much memory the pool holds and how much of it is used.
   * @return The statistics.
   */
  MeshPoolStats getStats() const;

private:
  friend class Mesh;

  uint32_t nextSerial = 1; // the serial of the next mesh made (see MeshRange::serial); zero is no mesh

  // Where a mesh lives: which page, and where in that page's vertex and index buffers.
  struct Allocation {
    uint32_t page;
    uint32_t firstVertex;
    uint32_t firstIndex;
  };

  struct Page {
    Page(Device const &device, uint32_t vertexCapacity, uint32_t indexCapacity);

    Buffer vertexBuffer;
    Buffer indexBuffer;
    RangeAllocator vertices;
    RangeAllocator indices;
  };

  // Memory of a destroyed mesh that isn't given back yet, and the frame it was destroyed in.
  struct DeferredFree {
    Allocation allocation;
    uint32_t vertexCount;
    uint32_t indexCount;
    uint64_t frame;
  };

  // A copy from the staging buffer into a page's buffer that hasn't been recorded yet.
  struct PendingCopy {
    vk::Buffer destination;
    vk::BufferCopy region;
  };

  Device const &device;
  std::vector<std::unique_ptr<Page>> pages;

  Buffer staging;
  std::byte *stagingMapped = nullptr;
  uint32_t regionCount;
  uint32_t region = 0;           // the region being filled
  vk::DeviceSize regionUsed = 0; // how much of it
  std::vector<PendingCopy> pending;
  uint64_t frameCount = 0; // frames ended so far
  std::deque<DeferredFree> deferred;

  // Reserve room for a mesh, queue its data for upload and return where it went.
  Allocation create(std::span<Vertex const> vertices, std::span<uint32_t const> indices);
  // Give back what create() reserved, once no frame in flight can be using it.
  void destroy(Allocation const &allocation, uint32_t vertexCount, uint32_t indexCount);
  // Give it back now.
  void release(Allocation const &allocation, uint32_t vertexCount, uint32_t indexCount);

  std::optional<Allocation> tryAllocate(uint32_t page, uint32_t vertexCount, uint32_t indexCount);
  void upload(Page &page, Allocation const &allocation, std::span<Vertex const> vertices,
              std::span<uint32_t const> indices);
  void uploadImmediately(Page &page, Allocation const &allocation, std::span<Vertex const> vertices,
                         std::span<uint32_t const> indices);
  void recordCopies(vk::raii::CommandBuffer const &commandBuffer);
  void flushPending();
};
