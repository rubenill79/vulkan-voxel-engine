#pragma once

#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"
#include "RHI/RangeAllocator.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Upload.hpp"

/**
 * @file
 * Meshes in big pages of device memory (Docs/adr/010-drawing-a-scene.md, section D): a page is one buffer of vertex bytes and one of
 * `uint32` indices, a mesh is a range in each, and the ranges come from a VMA virtual block. A vertex shader pulls its vertices by
 * address, so a page can hold a 16-byte packed vertex and a 32-byte full one side by side; the index buffer is bound as usual.
 */
namespace rhi {

struct MeshPoolOptions {
  /** The vertex bytes of a page. A mesh larger than this gets a page of its own, as large as it needs. */
  vk::DeviceSize vertexBytesPerPage = vk::DeviceSize{64} << 20;
  /** The index bytes of a page (`uint32` indices, so a multiple of four). */
  vk::DeviceSize indexBytesPerPage = vk::DeviceSize{48} << 20;
};

enum class MeshError {
  /** The request is not a mesh: no vertices, no indices, an index count that is not a multiple of three, or an alignment that is not a power of two. */
  Invalid,
  /** The device refused a new page. */
  OutOfMemory,
  /** The upload path has no room now (`UploadError::StagingFull`); the same call can be made again after a frame. */
  StagingFull,
};

struct MeshPoolStats {
  std::uint32_t pages = 0;
  std::uint32_t meshes = 0;
  std::uint64_t vertexBytesUsed = 0;
  std::uint64_t vertexBytesCapacity = 0;
  std::uint64_t indexBytesUsed = 0;
  std::uint64_t indexBytesCapacity = 0;
};

class MeshPool;

/**
 * @brief A mesh in a pool: move-only, and the destructor gives its two ranges back **through the retirer**, so they are reusable only
 * once the frame that may still draw them has completed. It may outlive the `MeshPool` object (the pages stay while any mesh does).
 *
 * `ready()` is true once both copies that fill it have completed on the GPU; a draw of a mesh that is not ready is skipped by the caller.
 */
class Mesh {
public:
  Mesh() = default;
  Mesh(Mesh &&other) noexcept;
  Mesh &operator=(Mesh &&other) noexcept;
  Mesh(Mesh const &) = delete;
  Mesh &operator=(Mesh const &) = delete;
  ~Mesh();

  explicit operator bool() const noexcept { return page_ != nullptr; }
  bool ready() const noexcept { return pending_ && pending_->count.load(std::memory_order_acquire) == 0; }

  std::uint32_t vertexCount() const noexcept { return vertexCount_; }
  std::uint32_t indexCount() const noexcept { return indexCount_; }
  /** @brief The page's index buffer, to bind with `bindIndexBuffer(buffer, 0, eUint32)`. */
  vk::Buffer indexBuffer() const noexcept;
  /** @brief The index of this mesh's first index in that buffer (its offset in bytes divided by four): the `firstIndex` of the draw. */
  std::uint32_t firstIndex() const noexcept { return static_cast<std::uint32_t>(indexRange_.offset / sizeof(std::uint32_t)); }
  /** @brief The GPU address of this mesh's first vertex: indices in the mesh count from it, so the draw's vertex offset is zero. */
  vk::DeviceAddress vertexAddress() const noexcept;
  /** @brief The page's vertex buffer and this mesh's byte offset in it (for a test that reads it back). */
  vk::Buffer vertexBuffer() const noexcept;
  vk::DeviceSize vertexOffset() const noexcept { return vertexRange_.offset; }
  vk::DeviceSize vertexBytes() const noexcept { return vertexRange_.size; }
  /** @brief Which page it is in, counting from zero. */
  std::uint32_t pageIndex() const noexcept { return pageIndex_; }

private:
  friend class MeshPool;
  struct Page;
  struct State;
  /** What the mesh and the uploader's completions share: how many copies are still to complete, and whether the mesh was let go. */
  struct Pending {
    std::atomic<int> count{0};
    /** Set by `retire` before the ranges go to the retirer; the uploader drops a queued copy that finds it set. */
    std::atomic<bool> cancelled{false};
  };
  void retire() noexcept;

  std::shared_ptr<State> state_;
  Page *page_ = nullptr;
  std::uint32_t pageIndex_ = 0;
  Range vertexRange_{};
  Range indexRange_{};
  std::uint32_t vertexCount_ = 0;
  std::uint32_t indexCount_ = 0;
  /** `count` starts at two (the vertex copy and the index copy) and each completion takes one off; the uploader's completions and tokens hold it too. */
  std::shared_ptr<Pending> pending_;
};

/**
 * @brief The pages, and the making of meshes. `create` may be called from any thread; the uploader's `record` and `collect` belong to
 * the thread that runs the frames, as ever.
 */
class MeshPool {
public:
  MeshPool(Device &device, MeshPoolOptions options = {});
  ~MeshPool();
  MeshPool(MeshPool const &) = delete;
  MeshPool &operator=(MeshPool const &) = delete;

  /**
   * @brief A mesh of `vertexCount` vertices (`vertices` is all their bytes, whose first byte lands at a multiple of `vertexAlignment`)
   * and `indices` (`uint32`, three to a triangle, each counting from the mesh's first vertex). The copies are queued on `uploader`;
   * the mesh is `ready()` after the frames that carry them have completed and `collect` has run their completions.
   */
  std::expected<Mesh, MeshError> create(Uploader &uploader, std::span<std::uint8_t const> vertices, std::uint32_t vertexCount, std::uint32_t vertexAlignment,
                                        std::span<std::uint32_t const> indices);

  /** @brief The same, with the indices as the bytes of `uint32` values in the machine's order (a cooked model's blob), a multiple of twelve bytes. */
  std::expected<Mesh, MeshError> create(Uploader &uploader, std::span<std::uint8_t const> vertices, std::uint32_t vertexCount, std::uint32_t vertexAlignment,
                                        std::span<std::uint8_t const> indexBytes);

  MeshPoolStats stats() const;

private:
  std::shared_ptr<Mesh::State> state_;
};

} // namespace rhi
