// The staging ring's bookkeeping, without a GPU: ranges are contiguous, aligned, never overlap while held, wrap at the end, come back in
// allocation order, and stay that way under 8 threads.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <latch>
#include <map>
#include <thread>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Math/Random.hpp"
#include "RHI/Ring.hpp"

using namespace rhi;

TEST_CASE("ranges_follow_each_other_from_the_start_of_the_ring_and_are_aligned_as_asked") {
  RingAllocator ring(1024);
  auto const a = ring.allocate(100);
  auto const b = ring.allocate(100, 64);
  auto const c = ring.allocate(1, 256);
  REQUIRE((a && b && c));
  CHECK(a->offset == 0);
  CHECK(a->size == 100);
  CHECK(b->offset == 128);
  CHECK(c->offset == 256);
  CHECK(a->ticket != b->ticket);
  CHECK(b->ticket != c->ticket);
  CHECK(ring.held() == 3);
  CHECK(ring.used() == 257);
}

TEST_CASE("a_request_of_nothing_or_more_than_the_ring_is_refused_and_one_as_large_as_the_ring_is_not") {
  RingAllocator ring(256);
  CHECK_FALSE(ring.allocate(0).has_value());
  CHECK_FALSE(ring.allocate(257).has_value());
  auto const all = ring.allocate(256);
  REQUIRE(all.has_value());
  CHECK(all->offset == 0);
  CHECK_FALSE(ring.allocate(1).has_value());
  CHECK(ring.release(all->ticket));
  CHECK(ring.allocate(256).has_value());
}

TEST_CASE("a_request_that_does_not_fit_before_the_end_starts_again_at_the_beginning_and_waits_for_the_oldest_range") {
  RingAllocator ring(100);
  auto const a = ring.allocate(60);
  auto const b = ring.allocate(30);
  REQUIRE((a && b));
  // 10 bytes are left at the end: a request of 20 would have to wrap, onto the range `a` still holds.
  CHECK_FALSE(ring.allocate(20).has_value());
  CHECK(ring.release(a->ticket));
  auto const c = ring.allocate(20);
  REQUIRE(c.has_value());
  CHECK(c->offset == 0);
  // The ten bytes skipped at the end are used until what comes after them is released.
  CHECK(ring.used() == 100 + 20 - 60);
  CHECK(ring.release(b->ticket));
  CHECK(ring.release(c->ticket));
  CHECK(ring.used() == 0);
}

TEST_CASE("a_wrapped_range_may_reach_the_oldest_held_byte_and_not_one_byte_further") {
  RingAllocator ring(100);
  auto const a = ring.allocate(60);
  auto const b = ring.allocate(30);
  REQUIRE((a && b));
  CHECK(ring.release(a->ticket));
  // `b` holds [60, 90). From the head at 90 a request wraps to 0, and its end may be at 60 but not at 61.
  CHECK_FALSE(ring.allocate(61).has_value());
  auto const fits = ring.allocate(60);
  REQUIRE(fits.has_value());
  CHECK(fits->offset == 0);
}

TEST_CASE("an_alignment_that_pushes_a_range_past_the_end_wraps_it") {
  RingAllocator ring(128);
  auto const a = ring.allocate(30);
  auto const b = ring.allocate(70);
  REQUIRE((a && b));
  CHECK(ring.release(a->ticket));
  // The head is at 100: 64-aligned that is 128, which leaves no room, so the range starts at 0 (there is room, the first 30 are free).
  auto const c = ring.allocate(16, 64);
  REQUIRE(c.has_value());
  CHECK(c->offset == 0);
}

TEST_CASE("a_ring_with_nothing_held_starts_again_at_the_beginning_whatever_came_before") {
  RingAllocator ring(100);
  auto const a = ring.allocate(80);
  REQUIRE(a.has_value());
  CHECK(ring.release(a->ticket));
  // The head had moved to 80; with nothing held a request as large as the ring still fits, at 0.
  auto const all = ring.allocate(100);
  REQUIRE(all.has_value());
  CHECK(all->offset == 0);
}

TEST_CASE("space_comes_back_in_allocation_order_whatever_the_order_of_the_releases") {
  RingAllocator ring(100);
  auto const a = ring.allocate(40);
  auto const b = ring.allocate(40);
  REQUIRE((a && b));
  CHECK_FALSE(ring.allocate(40).has_value());
  // The later one is released first: the earlier one still holds its place and everything behind it.
  CHECK(ring.release(b->ticket));
  CHECK(ring.held() == 1);
  CHECK_FALSE(ring.allocate(40).has_value());
  CHECK(ring.used() == 80);
  CHECK(ring.release(a->ticket));
  CHECK(ring.used() == 0);
  CHECK(ring.allocate(100).has_value());
}

TEST_CASE("a_ticket_is_released_once_and_a_ticket_never_given_out_is_refused") {
  RingAllocator ring(100);
  auto const a = ring.allocate(10);
  auto const b = ring.allocate(10);
  REQUIRE((a && b));
  CHECK_FALSE(ring.release(0));
  CHECK_FALSE(ring.release(b->ticket + 100));
  CHECK(ring.release(b->ticket));
  CHECK_FALSE(ring.release(b->ticket));
  CHECK(ring.release(a->ticket));
  // The first is no longer in the list at all: refused all the same.
  CHECK_FALSE(ring.release(a->ticket));
  CHECK(ring.held() == 0);
}

namespace {

std::atomic<int> failedChecks{0};

void countFailure(assertion::Failure const &) { failedChecks.fetch_add(1); }

} // namespace

TEST_CASE("an_alignment_that_is_not_a_power_of_two_and_a_ring_of_nothing_are_mistakes_the_ring_says_so_about") {
  assertion::ScopedHandler const handler(&countFailure);
  failedChecks = 0;
  RingAllocator ring(100);
  (void)ring.allocate(10, 3);
  CHECK(failedChecks == 1);
  (void)ring.allocate(10, 0);
  CHECK(failedChecks == 2);
  { RingAllocator const nothing(0); }
  CHECK(failedChecks == 3);
}

TEST_CASE("random_requests_and_releases_never_give_two_held_ranges_the_same_byte") {
  constexpr std::uint64_t capacity = 1000;
  RingAllocator ring(capacity);
  math::Stream random(0xBADC0FFEE, 1);
  std::vector<RingAllocator::Range> held;
  std::uint64_t allocations = 0;
  std::uint64_t refusals = 0;
  std::uint64_t wraps = 0;
  for (int step = 0; step < 20000; ++step) {
    if (held.empty() || random.below(3u) != 0) {
      std::uint64_t const size = 1 + random.below(120u);
      std::uint64_t const alignment = std::uint64_t{1} << random.below(5u);
      auto const range = ring.allocate(size, alignment);
      if (!range) {
        ++refusals;
        continue;
      }
      ++allocations;
      REQUIRE(range->size == size);
      REQUIRE(range->offset % alignment == 0);
      REQUIRE(range->offset + size <= capacity);
      for (auto const &other : held) {
        REQUIRE((range->offset + size <= other.offset || other.offset + other.size <= range->offset));
      }
      if (!held.empty() && range->offset < held.back().offset) {
        ++wraps;
      }
      held.push_back(*range);
    } else {
      std::size_t const which = random.below(static_cast<std::uint32_t>(held.size()));
      REQUIRE(ring.release(held[which].ticket));
      held.erase(held.begin() + static_cast<std::ptrdiff_t>(which));
    }
    REQUIRE(ring.held() == held.size());
    REQUIRE(ring.used() <= capacity);
  }
  // The run must have exercised what it is for: many ranges, refusals when full, and wrapping.
  CHECK(allocations > 3000);
  CHECK(refusals > 100);
  CHECK(wraps > 100);
}

TEST_CASE("eight_threads_taking_and_giving_back_ranges_never_hold_the_same_byte_at_once") {
  constexpr std::uint64_t capacity = 4096;
  constexpr int threadCount = 8;
  RingAllocator ring(capacity);
  std::vector<std::atomic<std::uint8_t>> owner(capacity);
  for (auto &cell : owner) {
    cell.store(0);
  }
  std::atomic<std::uint64_t> overlaps{0};
  std::atomic<std::uint64_t> taken{0};
  std::latch start(threadCount);
  std::vector<std::thread> threads;
  for (int t = 0; t < threadCount; ++t) {
    threads.emplace_back([&, t] {
      math::Stream random(0x1234, static_cast<std::uint64_t>(t));
      start.arrive_and_wait();
      for (int round = 0; round < 20000; ++round) {
        std::uint64_t const size = 1 + random.below(200u);
        auto const range = ring.allocate(size, std::uint64_t{1} << random.below(4u));
        if (!range) {
          continue;
        }
        taken.fetch_add(1);
        for (std::uint64_t i = 0; i < size; ++i) {
          if (owner[range->offset + i].exchange(static_cast<std::uint8_t>(t + 1)) != 0) {
            overlaps.fetch_add(1);
          }
        }
        for (std::uint64_t i = 0; i < size; ++i) {
          owner[range->offset + i].store(0);
        }
        if (!ring.release(range->ticket)) {
          overlaps.fetch_add(1);
        }
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  CHECK(overlaps.load() == 0);
  // That the ring gave out ranges often enough for the threads to have met in it, not a measure of speed: 300 runs on an idle machine took 21,500 to 76,288 ranges (median 44,309) and a run
  // with the machine busy 9,830, which failed the floor this had (10,000) once in a few hundred runs, found 2026-11-29. Five times under the busy run's number still fails a ring that refuses.
  CHECK(taken.load() > 2000);
  CHECK(ring.held() == 0);
  CHECK(ring.used() == 0);
}
