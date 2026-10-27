#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>

/**
 * @file
 * The bookkeeping of the upload staging ring (Docs/adr/010-drawing-a-scene.md, section G), without a GPU: offsets in a buffer of
 * a fixed size that jobs reserve, fill with bytes and hand to the frame, and that come back when the frame that read them has
 * completed.
 */
namespace rhi {

/**
 * @brief Hands out ranges of `[0, capacity)` in a ring and takes them back by ticket, in any order.
 *
 * A range is contiguous and aligned as asked; a request that does not fit before the end of the buffer starts again at 0 (the
 * space it skips is counted as used until the range after it is freed). Space comes back **in allocation order**: the oldest
 * range that is still held keeps everything after it from being reused, however many of those have been released. That is what a
 * ring is, and why `release` is cheap; the owner releases when a frame has completed, and frames complete in order.
 *
 * All calls take one small lock, so jobs may `allocate` while the frame thread `release`s.
 */
class RingAllocator {
public:
  struct Range {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    /** Names the range in `release`; never 0, never reused. */
    std::uint64_t ticket = 0;
  };

  explicit RingAllocator(std::uint64_t capacity);

  std::uint64_t capacity() const noexcept { return capacity_; }

  /**
   * @param alignment A power of two, or 1.
   * @return A range of `size` bytes, or nothing when `size` is 0 or more than the capacity, or when the ring has no room now (the
   * caller tries again after a release).
   */
  std::optional<Range> allocate(std::uint64_t size, std::uint64_t alignment = 1);

  /** @brief Give a range back. @return False for a ticket that was never handed out or has been released. */
  bool release(std::uint64_t ticket);

  /** @brief Bytes between the oldest range still held and the end of the newest, skipped space included. */
  std::uint64_t used() const;
  /** @brief Ranges handed out and not released. */
  std::size_t held() const;

private:
  struct Entry {
    std::uint64_t ticket;
    /** The end of the range as a position that only goes up (the buffer is `position % capacity`). */
    std::uint64_t end;
    bool released;
  };

  std::uint64_t const capacity_;
  mutable std::mutex mutex_;
  /** Positions grow without bound; `head_ - tail_` never exceeds `capacity_`. */
  std::uint64_t head_ = 0;
  std::uint64_t tail_ = 0;
  std::uint64_t nextTicket_ = 1;
  std::size_t held_ = 0;
  std::deque<Entry> entries_;
};

} // namespace rhi
