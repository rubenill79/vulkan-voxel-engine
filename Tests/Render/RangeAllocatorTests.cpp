// The ranges of a mesh pool's page (Docs/adr/010-drawing-a-scene.md, section D): never overlapping, aligned, reusable once given back,
// and all of it back at the end, also when eight threads take and give at once. No GPU: the allocator is VMA's virtual block.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <latch>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "RHI/RangeAllocator.hpp"

using namespace rhi;

TEST_CASE("ranges_fill_the_block_exactly_and_the_next_request_is_refused") {
  RangeAllocator allocator(1024);
  std::vector<Range> ranges;
  for (int i = 0; i < 16; ++i) {
    auto range = allocator.allocate(64);
    REQUIRE(range.has_value());
    CHECK(range->size == 64);
    CHECK(range->offset + range->size <= 1024);
    ranges.push_back(*range);
  }
  CHECK(allocator.stats().usedBytes == 1024);
  CHECK(allocator.stats().largestFree == 0);
  CHECK_FALSE(allocator.allocate(1).has_value());
  std::sort(ranges.begin(), ranges.end(), [](Range const &a, Range const &b) { return a.offset < b.offset; });
  for (std::size_t i = 0; i < ranges.size(); ++i) {
    CHECK(ranges[i].offset == i * 64);
    allocator.release(ranges[i]);
  }
  CHECK(allocator.stats().usedBytes == 0);
}

namespace {
int failedChecks = 0;
void countFailure(assertion::Failure const &) { ++failedChecks; }
} // namespace

TEST_CASE("a_request_larger_than_the_block_or_of_no_units_or_with_a_bad_alignment_is_refused_and_says_so") {
  assertion::ScopedHandler const handler(&countFailure);
  failedChecks = 0;
  RangeAllocator allocator(256);
  CHECK_FALSE(allocator.allocate(257).has_value());
  CHECK(failedChecks == 0);
  CHECK_FALSE(allocator.allocate(0).has_value());
  CHECK(failedChecks == 1);
  CHECK_FALSE(allocator.allocate(16, 24).has_value());
  CHECK(failedChecks == 2);
  CHECK_FALSE(allocator.allocate(16, 0).has_value());
  CHECK(failedChecks == 3);
  CHECK(allocator.stats().usedBytes == 0);
  // The largest request that fits does.
  auto whole = allocator.allocate(256);
  REQUIRE(whole.has_value());
  allocator.release(*whole);
}

TEST_CASE("an_allocator_destroyed_with_ranges_out_says_how_many_and_still_goes") {
  auto const sink = std::make_shared<logging::MemorySink>(64);
  logging::ScopedSink const scoped(sink);
  {
    RangeAllocator allocator(1000);
    (void)allocator.allocate(100);
    (void)allocator.allocate(50);
  }
  bool found = false;
  for (auto const &entry : sink->entries()) {
    if (entry.message.find("2 ranges (150 units) not given back") != std::string::npos) {
      found = true;
    }
  }
  CHECK(found);
  {
    RangeAllocator tidy(2000);
    auto range = tidy.allocate(100);
    REQUIRE(range.has_value());
    tidy.release(*range);
  }
  bool second = false;
  for (auto const &entry : sink->entries()) {
    if (entry.message.find("2000 units was destroyed") != std::string::npos) {
      second = true;
    }
  }
  CHECK_FALSE(second);
}

TEST_CASE("every_range_is_aligned_as_asked_and_a_freed_range_is_handed_out_again") {
  RangeAllocator allocator(1 << 20);
  std::vector<Range> ranges;
  for (std::uint64_t alignment : {1u, 4u, 16u, 256u, 4096u}) {
    for (int i = 0; i < 20; ++i) {
      auto range = allocator.allocate(100 + 7 * i, alignment);
      REQUIRE(range.has_value());
      CHECK(range->offset % alignment == 0);
      ranges.push_back(*range);
    }
  }
  std::uint32_t const before = allocator.stats().allocations;
  CHECK(before == ranges.size());
  allocator.release(ranges[10]);
  CHECK(allocator.stats().allocations == before - 1);
  allocator.release(ranges[11]);
  for (std::size_t i = 0; i < ranges.size(); ++i) {
    if (i != 10 && i != 11) {
      allocator.release(ranges[i]);
    }
  }
  CHECK(allocator.stats().usedBytes == 0);
  RangeStats const stats = allocator.stats();
  CHECK(stats.allocations == 0);
  CHECK(stats.freeRanges == 1);
  CHECK(stats.largestFree == 1 << 20);
}

TEST_CASE("the_only_hole_in_a_full_block_is_the_range_handed_out_for_a_request_of_its_size") {
  RangeAllocator allocator(4096);
  std::vector<Range> ranges;
  for (int i = 0; i < 16; ++i) {
    ranges.push_back(*allocator.allocate(256, 256));
  }
  for (std::size_t hole : {std::size_t{0}, std::size_t{7}, std::size_t{15}}) {
    Range const gone = ranges[hole];
    allocator.release(gone);
    auto again = allocator.allocate(256, 256);
    REQUIRE(again.has_value());
    CHECK(again->offset == gone.offset);
    ranges[hole] = *again;
  }
  for (Range const &range : ranges) {
    allocator.release(range);
  }
}

TEST_CASE("free_space_that_is_split_is_not_enough_for_one_big_request_until_the_neighbours_are_given_back") {
  RangeAllocator allocator(1024);
  Range a = *allocator.allocate(256);
  Range b = *allocator.allocate(256);
  Range c = *allocator.allocate(256);
  Range d = *allocator.allocate(256);
  allocator.release(a);
  allocator.release(c);
  CHECK(allocator.stats().usedBytes == 512);
  CHECK(allocator.stats().freeRanges == 2);
  CHECK(allocator.stats().largestFree == 256);
  CHECK_FALSE(allocator.allocate(512).has_value());
  allocator.release(b);
  // a, b and c are free and adjacent: they merge.
  CHECK(allocator.stats().largestFree == 768);
  auto big = allocator.allocate(768);
  REQUIRE(big.has_value());
  CHECK(big->offset == 0);
  allocator.release(*big);
  allocator.release(d);
  CHECK(allocator.stats().largestFree == 1024);
}

TEST_CASE("random_requests_never_overlap_and_everything_comes_back_checked_against_a_model") {
  constexpr std::uint64_t capacity = 1 << 16;
  RangeAllocator allocator(capacity);
  std::mt19937_64 random(12345);
  std::map<std::uint64_t, Range> live; // by offset
  std::uint64_t used = 0;
  for (int step = 0; step < 20000; ++step) {
    bool const take = live.empty() || (random() % 100) < 55;
    if (take) {
      std::uint64_t const size = 1 + random() % 700;
      std::uint64_t const alignment = std::uint64_t{1} << (random() % 8);
      auto range = allocator.allocate(size, alignment);
      if (!range) {
        // Refused: the model must agree that no free gap is large enough (an aligned one needs size + alignment - 1 of slack at worst).
        std::uint64_t largestGap = 0;
        std::uint64_t cursor = 0;
        for (auto const &[offset, held] : live) {
          largestGap = std::max(largestGap, offset - cursor);
          cursor = offset + held.size;
        }
        largestGap = std::max(largestGap, capacity - cursor);
        CHECK(largestGap < size + alignment);
        continue;
      }
      CHECK(range->offset % alignment == 0);
      CHECK(range->offset + range->size <= capacity);
      auto next = live.lower_bound(range->offset);
      if (next != live.end()) {
        CHECK(range->offset + range->size <= next->first);
      }
      if (next != live.begin()) {
        auto previous = std::prev(next);
        CHECK(previous->first + previous->second.size <= range->offset);
      }
      live.emplace(range->offset, *range);
      used += range->size;
    } else {
      auto victim = live.begin();
      std::advance(victim, static_cast<std::ptrdiff_t>(random() % live.size()));
      allocator.release(victim->second);
      used -= victim->second.size;
      live.erase(victim);
    }
    if (step % 1000 == 0) {
      CHECK(allocator.stats().usedBytes == used);
      CHECK(allocator.stats().allocations == live.size());
    }
  }
  for (auto const &[offset, range] : live) {
    allocator.release(range);
  }
  RangeStats const stats = allocator.stats();
  CHECK(stats.usedBytes == 0);
  CHECK(stats.allocations == 0);
  CHECK(stats.largestFree == capacity);
}

TEST_CASE("eight_threads_taking_and_giving_ranges_at_once_never_hand_out_the_same_byte_twice") {
  constexpr std::uint64_t capacity = 1 << 20;
  constexpr int threads = 8;
  RangeAllocator allocator(capacity);
  std::mutex registryMutex;
  std::map<std::uint64_t, std::uint64_t> registry; // offset -> size of everything handed out now
  std::latch start(threads);
  std::vector<std::thread> workers;
  std::atomic<int> overlaps{0};
  for (int t = 0; t < threads; ++t) {
    workers.emplace_back([&, t] {
      std::mt19937_64 random(1000 + t);
      std::vector<Range> mine;
      start.arrive_and_wait();
      for (int step = 0; step < 4000; ++step) {
        if (mine.empty() || random() % 100 < 55) {
          auto range = allocator.allocate(16 + random() % 400, std::uint64_t{1} << (random() % 6));
          if (!range) {
            continue;
          }
          std::lock_guard lock(registryMutex);
          auto next = registry.lower_bound(range->offset);
          if (next != registry.end() && range->offset + range->size > next->first) {
            ++overlaps;
          }
          if (next != registry.begin()) {
            auto previous = std::prev(next);
            if (previous->first + previous->second > range->offset) {
              ++overlaps;
            }
          }
          registry.emplace(range->offset, range->size);
          mine.push_back(*range);
        } else {
          std::size_t const index = random() % mine.size();
          Range const range = mine[index];
          {
            // Out of the registry first: once released the range may be handed out to another thread at once.
            std::lock_guard lock(registryMutex);
            registry.erase(range.offset);
          }
          allocator.release(range);
          mine[index] = mine.back();
          mine.pop_back();
        }
      }
      for (Range const &range : mine) {
        {
          std::lock_guard lock(registryMutex);
          registry.erase(range.offset);
        }
        allocator.release(range);
      }
    });
  }
  for (std::thread &worker : workers) {
    worker.join();
  }
  CHECK(overlaps.load() == 0);
  RangeStats const stats = allocator.stats();
  CHECK(stats.usedBytes == 0);
  CHECK(stats.largestFree == capacity);
}
