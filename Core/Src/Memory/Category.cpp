#include "Memory/Category.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <new>
#include <utility>

#include "Assert/Assert.hpp"

namespace memory {

namespace {

constexpr std::size_t noShard = ~std::size_t{0};

/** Threads are numbered as they first allocate, and the numbers wrap over the shards: the 33rd thread shares one. */
std::size_t shardOfThisThread(std::size_t shardCount) noexcept {
  static std::atomic<std::size_t> nextThread{0};
  constinit thread_local std::size_t shard = noShard;
  if (shard == noShard) {
    shard = nextThread.fetch_add(1, std::memory_order_relaxed) % shardCount;
  }
  return shard;
}

} // namespace

std::string formatBytes(std::uint64_t bytes) {
  if (bytes < 1024) {
    return std::format("{} B", bytes);
  }
  constexpr char const *units[] = {"KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
  constexpr std::size_t unitCount = sizeof(units) / sizeof(units[0]);
  double value = static_cast<double>(bytes) / 1024.0;
  std::size_t unit = 0;
  // 1023.96 KiB would be written as 1024.0 KiB: it is 1.0 MiB.
  while (std::round(value * 10.0) / 10.0 >= 1024.0 && unit + 1 < unitCount) {
    value /= 1024.0;
    ++unit;
  }
  return std::format("{:.1f} {}", value, units[unit]);
}

Category::Category(std::string name, CategoryOptions const &options)
    : name_(std::move(name)), limit_(options.limit), budget_(options.budget),
      upstream_(options.upstream != nullptr ? options.upstream : std::pmr::new_delete_resource()) {}

bool Category::reserve(std::uint64_t bytes) noexcept {
  if (bytes > limit_) {
    return false;
  }
  // A compare-and-swap and not an add that is undone when it went too far: the live bytes are never over the limit, not even
  // for a moment, so nobody (a reader of `stats`, another allocation) sees a number the cap forbids.
  std::uint64_t live = exactLive_.load(std::memory_order_relaxed);
  do {
    if (live > limit_ - bytes) {
      return false;
    }
  } while (!exactLive_.compare_exchange_weak(live, live + bytes, std::memory_order_relaxed));
  std::uint64_t const now = live + bytes;
  std::uint64_t peak = exactPeak_.load(std::memory_order_relaxed);
  while (peak < now && !exactPeak_.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {
  }
  return true;
}

void *Category::tryAllocate(std::size_t bytes, std::size_t alignment) noexcept {
  if (limit_ != 0 && !reserve(bytes)) {
    refused_.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  void *pointer = nullptr;
  try {
    pointer = upstream_->allocate(bytes, alignment);
  } catch (...) {
    pointer = nullptr;
  }
  if (pointer == nullptr) {
    if (limit_ != 0) {
      exactLive_.fetch_sub(bytes, std::memory_order_relaxed);
    }
    refused_.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  Shard &shard = shards_[shardOfThisThread(shardCount)];
  shard.allocatedBytes.fetch_add(bytes, std::memory_order_relaxed);
  shard.allocations.fetch_add(1, std::memory_order_relaxed);
  return pointer;
}

void *Category::do_allocate(std::size_t bytes, std::size_t alignment) {
  void *const pointer = tryAllocate(bytes, alignment);
  if (pointer == nullptr) {
    throw std::bad_alloc();
  }
  return pointer;
}

void Category::do_deallocate(void *pointer, std::size_t bytes, std::size_t alignment) {
  // The memory goes back first and the count after, so the limit never lets in more than the upstream has really got back.
  upstream_->deallocate(pointer, bytes, alignment);
  Shard &shard = shards_[shardOfThisThread(shardCount)];
  shard.freedBytes.fetch_add(bytes, std::memory_order_relaxed);
  shard.frees.fetch_add(1, std::memory_order_relaxed);
  if (limit_ != 0) {
    exactLive_.fetch_sub(bytes, std::memory_order_relaxed);
  }
}

void Category::note(std::uint64_t bytes) noexcept {
  ENGINE_ASSERT(limit_ == 0, "note() counts a block that is already allocated, which a limit cannot refuse");
  Shard &shard = shards_[shardOfThisThread(shardCount)];
  shard.allocatedBytes.fetch_add(bytes, std::memory_order_relaxed);
  shard.allocations.fetch_add(1, std::memory_order_relaxed);
}

void Category::unnote(std::uint64_t bytes) noexcept {
  Shard &shard = shards_[shardOfThisThread(shardCount)];
  shard.freedBytes.fetch_add(bytes, std::memory_order_relaxed);
  shard.frees.fetch_add(1, std::memory_order_relaxed);
}

bool Category::do_is_equal(std::pmr::memory_resource const &other) const noexcept { return this == &other; }

Category::Totals Category::totals() const noexcept {
  Totals sum;
  // What was freed is read before what was allocated: a block is counted as allocated before it can be counted as freed, so
  // read in this order the live count can only come out too high for a moment, never below what is really there.
  for (Shard const &shard : shards_) {
    sum.freedBytes += shard.freedBytes.load(std::memory_order_relaxed);
    sum.frees += shard.frees.load(std::memory_order_relaxed);
  }
  for (Shard const &shard : shards_) {
    sum.allocatedBytes += shard.allocatedBytes.load(std::memory_order_relaxed);
    sum.allocations += shard.allocations.load(std::memory_order_relaxed);
  }
  return sum;
}

std::uint64_t Category::liveBytes() const noexcept {
  if (limit_ != 0) {
    return exactLive_.load(std::memory_order_relaxed);
  }
  Totals const sum = totals();
  return sum.allocatedBytes > sum.freedBytes ? sum.allocatedBytes - sum.freedBytes : 0;
}

CategoryStats Category::stats() const {
  Totals const sum = totals();
  CategoryStats stats;
  stats.name = name_;
  stats.limit = limit_;
  stats.budget = budget_;
  stats.liveBytes = limit_ != 0 ? exactLive_.load(std::memory_order_relaxed)
                                : (sum.allocatedBytes > sum.freedBytes ? sum.allocatedBytes - sum.freedBytes : 0);
  stats.liveBlocks = sum.allocations > sum.frees ? sum.allocations - sum.frees : 0;
  stats.allocations = sum.allocations;
  stats.refused = refused_.load(std::memory_order_relaxed);
  if (limit_ != 0) {
    // The peak is recorded just after the live bytes go up, so a reader in between sees the live bytes first.
    stats.peakBytes = std::max(exactPeak_.load(std::memory_order_relaxed), stats.liveBytes);
  } else {
    std::uint64_t peak = sampledPeak_.load(std::memory_order_relaxed);
    while (peak < stats.liveBytes && !sampledPeak_.compare_exchange_weak(peak, stats.liveBytes, std::memory_order_relaxed)) {
    }
    stats.peakBytes = std::max(peak, stats.liveBytes);
  }
  return stats;
}

} // namespace memory
