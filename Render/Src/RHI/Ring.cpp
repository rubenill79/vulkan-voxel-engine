#include "RHI/Ring.hpp"

#include <algorithm>

#include "Assert/Assert.hpp"

namespace rhi {

RingAllocator::RingAllocator(std::uint64_t capacity) : capacity_(capacity) {
  ENGINE_CHECK(capacity > 0, "a ring with no room");
}

std::optional<RingAllocator::Range> RingAllocator::allocate(std::uint64_t size, std::uint64_t alignment) {
  bool const aligned = alignment != 0 && (alignment & (alignment - 1)) == 0;
  ENGINE_CHECK(aligned, "the alignment of a ring range is a power of two");
  if (!aligned || size == 0 || size > capacity_) {
    return std::nullopt;
  }
  std::lock_guard lock(mutex_);
  std::uint64_t const lap = head_ - head_ % capacity_;
  std::uint64_t offset = (head_ % capacity_ + alignment - 1) / alignment * alignment;
  if (offset + size > capacity_) {
    // It does not fit before the end of the buffer (or the alignment pushed it past): start again at the beginning, which is
    // aligned for anything the capacity allows.
    offset = 0;
    std::uint64_t const start = lap + capacity_;
    if (start + size - tail_ > capacity_) {
      return std::nullopt;
    }
    head_ = start + size;
  } else {
    std::uint64_t const start = lap + offset;
    if (start + size - tail_ > capacity_) {
      return std::nullopt;
    }
    head_ = start + size;
  }
  Range const range{.offset = offset, .size = size, .ticket = nextTicket_++};
  entries_.push_back(Entry{range.ticket, head_, false});
  ++held_;
  return range;
}

bool RingAllocator::release(std::uint64_t ticket) {
  std::lock_guard lock(mutex_);
  auto const found = std::ranges::lower_bound(entries_, ticket, {}, &Entry::ticket);
  if (found == entries_.end() || found->ticket != ticket || found->released) {
    return false;
  }
  found->released = true;
  --held_;
  while (!entries_.empty() && entries_.front().released) {
    tail_ = entries_.front().end;
    entries_.pop_front();
  }
  if (entries_.empty()) {
    // Nothing is held: the whole ring is free, the space skipped before the last range included, and the next range starts at 0.
    head_ = 0;
    tail_ = 0;
  }
  return true;
}

std::uint64_t RingAllocator::used() const {
  std::lock_guard lock(mutex_);
  return head_ - tail_;
}

std::size_t RingAllocator::held() const {
  std::lock_guard lock(mutex_);
  return held_;
}

} // namespace rhi
