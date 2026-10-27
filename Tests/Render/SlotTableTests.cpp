#include <atomic>
#include <cstdint>
#include <latch>
#include <thread>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "RHI/SlotTable.hpp"

using rhi::Slot;
using rhi::SlotTable;

namespace {

std::atomic<int> failedChecks{0};

void countFailure(assertion::Failure const &) { failedChecks.fetch_add(1); }

} // namespace

TEST_CASE("a_table_may_hold_every_index_but_the_one_that_means_none") {
  assertion::ScopedHandler const handler(&countFailure);
  failedChecks = 0;
  { SlotTable const largest(Slot::none - 1); }
  CHECK(failedChecks == 0);
  { SlotTable const tooLarge(Slot::none); }
  CHECK(failedChecks == 1);
}

TEST_CASE("slots_are_handed_out_in_order_with_generation_zero") {
  SlotTable table(4);
  for (std::uint32_t expected = 0; expected < 3; ++expected) {
    auto const slot = table.acquire();
    REQUIRE(slot.has_value());
    CHECK(slot->index == expected);
    CHECK(slot->generation == 0);
    CHECK(table.isLive(*slot));
  }
  SlotTable::Counts const counts = table.counts();
  CHECK(counts.live == 3);
  CHECK(counts.releasing == 0);
  CHECK(counts.available == 1);
}

TEST_CASE("a_released_slot_is_stale_at_once_and_is_not_given_out_until_it_is_reclaimed") {
  SlotTable table(2);
  Slot const a = *table.acquire();
  Slot const b = *table.acquire();
  REQUIRE(table.release(a));
  CHECK_FALSE(table.isLive(a));
  CHECK_FALSE(table.release(a));
  CHECK(table.isLive(b));

  // Every index is live or releasing: nothing to give out, though one is on its way back.
  CHECK_FALSE(table.acquire().has_value());
  CHECK(table.counts().releasing == 1);

  REQUIRE(table.reclaim(a.index));
  auto const again = table.acquire();
  REQUIRE(again.has_value());
  CHECK(again->index == a.index);
  CHECK(again->generation == a.generation + 1);
  CHECK_FALSE(table.isLive(a));
  CHECK(table.isLive(*again));
}

TEST_CASE("reclaimed_indices_come_back_last_in_first_out_and_before_unused_ones") {
  SlotTable table(10);
  Slot const first = *table.acquire();
  Slot const second = *table.acquire();
  Slot const third = *table.acquire();
  table.release(first);
  table.release(third);
  table.reclaim(first.index);
  table.reclaim(third.index);
  CHECK(table.acquire()->index == third.index);
  CHECK(table.acquire()->index == first.index);
  CHECK(table.acquire()->index == 3);
  CHECK(table.isLive(second));
}

TEST_CASE("a_handle_that_was_never_a_slot_is_refused_everywhere") {
  SlotTable table(4);
  Slot const live = *table.acquire();
  Slot const wrongGeneration{live.index, live.generation + 1};
  CHECK_FALSE(table.isLive(wrongGeneration));
  CHECK_FALSE(table.release(wrongGeneration));
  CHECK_FALSE(table.isLive(Slot{}));
  CHECK_FALSE(table.release(Slot{}));
  CHECK_FALSE(table.isLive(Slot{3, 0}));
  CHECK_FALSE(table.release(Slot{3, 0}));
  CHECK_FALSE(table.reclaim(Slot::none));
  CHECK_FALSE(table.reclaim(3));
  // The first index past the ones handed out so far (a read of it would be past the end of the table's storage; AddressSanitizer sees it).
  Slot const justPast{live.index + 1, 0};
  CHECK_FALSE(table.isLive(justPast));
  CHECK_FALSE(table.release(justPast));
  CHECK_FALSE(table.reclaim(justPast.index));
  // What a default slot is, and what `valid` says.
  CHECK(Slot::none == 0xFFFFFFFFu);
  CHECK_FALSE(Slot{}.valid());
  CHECK(Slot{}.generation == 0);
  CHECK(live.valid());
  // A live slot and a free one are not reclaimable; only a releasing one is.
  CHECK_FALSE(table.reclaim(live.index));
  CHECK(table.isLive(live));
  table.release(live);
  CHECK(table.reclaim(live.index));
  CHECK_FALSE(table.reclaim(live.index));
}

TEST_CASE("a_table_of_no_slots_gives_nothing") {
  SlotTable table(0);
  CHECK_FALSE(table.acquire().has_value());
  CHECK(table.counts().available == 0);
}

TEST_CASE("slots_taken_and_given_back_by_eight_threads_are_never_held_twice") {
  constexpr std::uint32_t capacity = 64;
  constexpr int threadCount = 8;
  constexpr int rounds = 4000;
  SlotTable table(capacity);
  std::vector<std::atomic<int>> holders(capacity);
  std::atomic<int> doubleHeld{0};
  std::atomic<int> refused{0};
  std::latch start(threadCount);
  std::vector<std::thread> threads;
  for (int t = 0; t < threadCount; ++t) {
    threads.emplace_back([&] {
      start.arrive_and_wait();
      for (int round = 0; round < rounds; ++round) {
        std::optional<Slot> const slot = table.acquire();
        if (!slot) {
          refused.fetch_add(1);
          continue;
        }
        if (holders[slot->index].fetch_add(1) != 0) {
          doubleHeld.fetch_add(1);
        }
        std::this_thread::yield();
        holders[slot->index].fetch_sub(1);
        if (!table.release(*slot)) {
          doubleHeld.fetch_add(1);
        }
        if (!table.reclaim(slot->index)) {
          doubleHeld.fetch_add(1);
        }
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  CHECK(doubleHeld.load() == 0);
  SlotTable::Counts const counts = table.counts();
  CHECK(counts.live == 0);
  CHECK(counts.releasing == 0);
  CHECK(counts.available == capacity);
}
