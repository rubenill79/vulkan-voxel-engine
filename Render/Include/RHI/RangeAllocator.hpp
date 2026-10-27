#pragma once

#include <cstdint>
#include <mutex>
#include <optional>

/**
 * @file
 * Ranges of a big buffer handed out and taken back (Docs/adr/010-drawing-a-scene.md, section D): the free-list bookkeeping of a mesh
 * pool's page, as numbers only, with no GPU object. It is VMA's virtual block (the allocator's own TLSF free list), kept behind this
 * header so that nothing outside `Render/Src/RHI` includes VMA.
 */
struct VmaVirtualBlock_T;

namespace rhi {

/** @brief A place in the block: the `offset` and `size` in the block's units, and the allocator's own `handle` (give the whole value back to `release`). */
struct Range {
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
  std::uint64_t handle = 0;
};

struct RangeStats {
  std::uint64_t capacity = 0;
  std::uint64_t usedBytes = 0;
  std::uint32_t allocations = 0;
  std::uint32_t freeRanges = 0;
  /** The largest range that could be handed out now, ignoring alignment. */
  std::uint64_t largestFree = 0;
};

/**
 * @brief Best-fit ranges in `[0, capacity)`. `allocate` and `release` may be called from any thread (one mutex; a call is a few hundred
 * nanoseconds). A range given back twice, or one that was never handed out, is a mistake the allocator cannot see.
 */
class RangeAllocator {
public:
  explicit RangeAllocator(std::uint64_t capacity);
  ~RangeAllocator();
  RangeAllocator(RangeAllocator const &) = delete;
  RangeAllocator &operator=(RangeAllocator const &) = delete;

  /** @brief A range of `size` units whose offset is a multiple of `alignment` (a power of two), or nothing if no free range is big enough. */
  std::optional<Range> allocate(std::uint64_t size, std::uint64_t alignment = 1);

  /** @brief Give a range back; it can be handed out again at once. */
  void release(Range const &range);

  RangeStats stats() const;
  std::uint64_t capacity() const noexcept { return capacity_; }

private:
  std::uint64_t capacity_;
  mutable std::mutex mutex_;
  VmaVirtualBlock_T *block_ = nullptr;
};

} // namespace rhi
