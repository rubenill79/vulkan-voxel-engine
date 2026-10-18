#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory_resource>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Memory/Category.hpp"
#include "Support/CountingResource.hpp"

using memory::Arena;
using memory::ArenaOptions;
using memory::ScratchScope;

namespace {

// Only the tests of assertions use these, and an assertion exists only without NDEBUG.
[[maybe_unused]] int reportedFailures = 0;
[[maybe_unused]] void countFailure(assertion::Failure const &) { ++reportedFailures; }

/**
 * Reads a byte of memory that an arena has given back. Under AddressSanitizer the arena has poisoned that memory, on
 * purpose, so this function is the one place that must not be checked by it.
 */
__attribute__((noinline, no_sanitize("address"))) std::uint8_t readGivenBack(void const *pointer, std::size_t index) {
  return static_cast<std::uint8_t const *>(pointer)[index];
}

struct Allocation {
  std::byte *pointer;
  std::size_t bytes;
  std::uint8_t pattern;
};

void fill(Allocation const &allocation) { std::memset(allocation.pointer, allocation.pattern, allocation.bytes); }

bool intact(Allocation const &allocation) {
  for (std::size_t i = 0; i < allocation.bytes; ++i) {
    if (static_cast<std::uint8_t>(allocation.pointer[i]) != allocation.pattern) {
      return false;
    }
  }
  return true;
}

bool disjoint(std::vector<Allocation> allocations) {
  std::ranges::sort(allocations, {}, &Allocation::pointer);
  for (std::size_t i = 1; i < allocations.size(); ++i) {
    if (allocations[i - 1].pointer + allocations[i - 1].bytes > allocations[i].pointer) {
      return false;
    }
  }
  return true;
}

} // namespace

TEST_CASE("an_arena_hands_out_aligned_memory_that_does_not_overlap") {
  Arena arena({.blockBytes = 1024});
  math::Stream rng(11);
  std::vector<Allocation> allocations;
  for (int i = 0; i < 400; ++i) {
    std::size_t const alignment = std::size_t{1} << rng.below(9u); // 1 to 256
    std::size_t const bytes = 1 + rng.below(300u);
    Allocation allocation{static_cast<std::byte *>(arena.allocate(bytes, alignment)), bytes, static_cast<std::uint8_t>(i)};
    CHECK(reinterpret_cast<std::uintptr_t>(allocation.pointer) % alignment == 0);
    fill(allocation);
    allocations.push_back(allocation);
  }
  CHECK(disjoint(allocations));
  for (Allocation const &allocation : allocations) {
    CHECK(intact(allocation)); // nothing a later allocation did reached an earlier one
  }
  CHECK(arena.blockCount() > 10); // 400 allocations of 150 bytes on average, in blocks of 1,024
}

TEST_CASE("a_request_bigger_than_a_block_gets_a_block_of_its_own") {
  Arena arena({.blockBytes = 1024});
  void *const small = arena.allocate(100);
  CHECK(arena.blockCount() == 1);
  std::byte *const big = static_cast<std::byte *>(arena.allocate(5000, 16));
  CHECK(arena.blockCount() == 2);
  CHECK(arena.reservedBytes() >= 1024 + 5000);
  std::memset(big, 0x5A, 5000);
  std::memset(small, 0xA5, 100);
  CHECK(static_cast<std::uint8_t>(big[0]) == 0x5A);
  CHECK(static_cast<std::uint8_t>(big[4999]) == 0x5A);
  CHECK(readGivenBack(small, 99) == 0xA5);
}

TEST_CASE("rewinding_to_a_mark_gives_the_same_memory_out_again") {
  Arena arena({.blockBytes = 256});
  static_cast<void>(arena.allocate(40));
  Arena::Marker const marker = arena.mark();
  std::size_t const usedAtMark = arena.usedBytes();

  // Enough to move through several blocks.
  std::vector<void *> first;
  for (int i = 0; i < 20; ++i) {
    first.push_back(arena.allocate(100));
  }
  std::size_t const blocks = arena.blockCount();
  CHECK(blocks >= 5);
  arena.rewind(marker);
  CHECK(arena.usedBytes() == usedAtMark);
  CHECK(arena.mark() == marker);
  CHECK(arena.blockCount() == blocks); // the blocks are kept

  std::vector<void *> second;
  for (int i = 0; i < 20; ++i) {
    second.push_back(arena.allocate(100));
  }
  CHECK(second == first); // the same places, in the same order
  CHECK(arena.blockCount() == blocks);
}

TEST_CASE("reset_keeps_the_blocks_and_release_gives_them_back_to_the_upstream") {
  memory::Category upstream("test.arena.upstream");
  {
    Arena arena({.blockBytes = 512, .upstream = &upstream});
    CHECK(upstream.liveBytes() == 0); // nothing is taken until something is allocated
    for (int i = 0; i < 10; ++i) {
      static_cast<void>(arena.allocate(200));
    }
    std::uint64_t const held = upstream.liveBytes();
    std::uint64_t const taken = upstream.stats().allocations;
    CHECK(held >= 2000);
    CHECK(arena.reservedBytes() == held);

    arena.reset();
    CHECK(arena.usedBytes() == 0);
    CHECK(upstream.liveBytes() == held); // kept for the next round
    for (int i = 0; i < 10; ++i) {
      static_cast<void>(arena.allocate(200));
    }
    CHECK(upstream.stats().allocations == taken); // and the next round asked for nothing
    CHECK(upstream.liveBytes() == held);

    arena.release();
    CHECK(arena.blockCount() == 0);
    CHECK(arena.usedBytes() == 0);
    CHECK(upstream.liveBytes() == 0);

    static_cast<void>(arena.allocate(10)); // still works after a release
    CHECK(arena.blockCount() == 1);
  }
  CHECK(upstream.liveBytes() == 0); // and the destructor gives the rest back
  CHECK(upstream.stats().liveBlocks == 0);
}

TEST_CASE("an_arena_that_poisons_fills_what_it_gives_back_and_one_that_does_not_leaves_it_alone") {
  for (bool const poison : {true, false}) {
    Arena arena({.blockBytes = 256, .poisonFreed = poison});
    Arena::Marker const marker = arena.mark();
    // Across blocks, so that the fill has to cover the used part of one and all of the next.
    std::vector<std::byte *> places;
    for (int i = 0; i < 6; ++i) {
      std::byte *const pointer = static_cast<std::byte *>(arena.allocate(100));
      std::memset(pointer, 0x11, 100);
      places.push_back(pointer);
    }
    arena.rewind(marker);
    for (std::byte *const pointer : places) {
      for (std::size_t i = 0; i < 100; ++i) {
        CHECK(readGivenBack(pointer, i) == (poison ? Arena::poisonByte : 0x11));
      }
    }
  }
}

TEST_CASE("a_partial_rewind_only_poisons_what_is_after_the_mark") {
  Arena arena({.blockBytes = 1024, .poisonFreed = true});
  std::byte *const kept = static_cast<std::byte *>(arena.allocate(64));
  std::memset(kept, 0x22, 64);
  Arena::Marker const marker = arena.mark();
  std::byte *const gone = static_cast<std::byte *>(arena.allocate(64));
  std::memset(gone, 0x33, 64);
  arena.rewind(marker);
  CHECK(readGivenBack(kept, 0) == 0x22);
  CHECK(readGivenBack(kept, 63) == 0x22);
  CHECK(readGivenBack(gone, 0) == Arena::poisonByte);
  CHECK(readGivenBack(gone, 63) == Arena::poisonByte);
  // The next allocation lands where `gone` was.
  CHECK(arena.allocate(64) == gone);
}

TEST_CASE("a_marker_that_is_ahead_of_the_cursor_asserts_and_changes_nothing") {
#ifdef NDEBUG
  MESSAGE("skipped: an assert exists only without NDEBUG");
  return;
#else
  reportedFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  Arena arena({.blockBytes = 256});
  static_cast<void>(arena.allocate(50));
  Arena::Marker const early = arena.mark();
  static_cast<void>(arena.allocate(50));
  Arena::Marker const late = arena.mark();
  arena.rewind(early);
  Arena::Marker const cursor = arena.mark();
  CHECK(reportedFailures == 0);

  arena.rewind(late); // late was made after the cursor now is
  CHECK(reportedFailures == 1);
  CHECK(arena.mark() == cursor); // and nothing moved

  static_cast<void>(arena.allocate(20));
  Arena::Marker const afterAllocation = arena.mark();
  arena.reset();
  arena.rewind(afterAllocation); // a marker from before a reset
  CHECK(reportedFailures == 2);
  CHECK(arena.usedBytes() == 0);

  Arena empty;
  empty.rewind(Arena::Marker{.block = 0, .offset = 7}); // a marker into an arena that has no blocks
  CHECK(reportedFailures == 3);
#endif
}

TEST_CASE("an_arena_over_an_upstream_that_refuses_throws_and_stays_usable") {
  support::CountingResource upstream;
  Arena arena({.blockBytes = 256, .upstream = &upstream});
  void *const first = arena.allocate(100);
  upstream.allowed.store(0);
  CHECK_THROWS_AS(static_cast<void>(arena.allocate(1000)), std::bad_alloc); // needs a new block, and cannot have one
  CHECK(arena.blockCount() == 1);
  CHECK(arena.usedBytes() == 100);
  void *const second = arena.allocate(100); // still fits in the block it has
  CHECK(second != nullptr);
  CHECK(second != first);

  upstream.allowed.store(-1);
  CHECK(arena.allocate(1000) != nullptr);
  CHECK(arena.blockCount() == 2);
}

TEST_CASE("a_request_too_large_for_the_address_space_throws_and_so_does_a_bad_alignment") {
  Arena arena;
  CHECK_THROWS_AS(static_cast<void>(arena.allocate(std::numeric_limits<std::size_t>::max(), 64)), std::bad_alloc);
  CHECK_THROWS_AS(static_cast<void>(arena.allocate(std::numeric_limits<std::size_t>::max() - 10, 16)), std::bad_alloc);
  CHECK(arena.blockCount() == 0);
  reportedFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  volatile std::size_t notAPowerOfTwo = 3; // not a constant: the compiler checks a constant alignment itself
  CHECK_THROWS_AS(static_cast<void>(arena.allocate(16, notAPowerOfTwo)), std::bad_alloc);
#ifndef NDEBUG
  CHECK(reportedFailures == 1); // and in a build with assertions the mistake is reported too
#endif
}

TEST_CASE("an_arena_is_the_memory_resource_of_containers") {
  Arena arena({.blockBytes = 4096});
  Arena::Marker const marker = arena.mark();
  {
    std::pmr::vector<int> numbers(&arena);
    numbers.reserve(500);
    for (int i = 0; i < 500; ++i) {
      numbers.push_back(i * 3);
    }
    std::pmr::string text("a string long enough to need room of its own, not the small buffer", &arena);
    CHECK(numbers[499] == 1497);
    CHECK(text.size() > 40);
    CHECK(arena.usedBytes() >= 500 * sizeof(int));
  }
  CHECK(arena.usedBytes() >= 500 * sizeof(int)); // destroying a container gives nothing back: the arena does
  arena.rewind(marker);
  CHECK(arena.usedBytes() == 0);
}

TEST_CASE("an_arena_agrees_with_a_plain_record_of_what_it_has_given_out") {
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    Arena arena({.blockBytes = 256});
    math::Stream rng(seed, 3);
    std::vector<Allocation> live;
    struct Mark {
      Arena::Marker marker;
      std::size_t liveCount;
    };
    std::vector<Mark> marks;
    std::uint8_t pattern = 1;
    for (int step = 0; step < 400; ++step) {
      std::uint32_t const choice = rng.below(10u);
      if (choice < 6) {
        std::size_t const alignment = std::size_t{1} << rng.below(7u); // 1 to 64
        std::size_t const bytes = 1 + rng.below(rng.below(4u) == 0 ? 700u : 90u); // some bigger than a block
        Allocation allocation{static_cast<std::byte *>(arena.allocate(bytes, alignment)), bytes, pattern++};
        CHECK(reinterpret_cast<std::uintptr_t>(allocation.pointer) % alignment == 0);
        fill(allocation);
        live.push_back(allocation);
      } else if (choice < 8) {
        marks.push_back({arena.mark(), live.size()});
      } else if (!marks.empty()) {
        std::size_t const which = rng.below(static_cast<std::uint32_t>(marks.size()));
        arena.rewind(marks[which].marker);
        live.resize(marks[which].liveCount); // what was allocated after the mark is gone
        marks.resize(which + 1);             // and so are the marks made after it (this one is at the cursor: still good)
      }
      CHECK(disjoint(live));
      for (Allocation const &allocation : live) {
        REQUIRE(intact(allocation));
      }
    }
  }
}

TEST_CASE("scratch_scopes_give_back_what_was_allocated_inside_and_nest") {
  Arena arena({.blockBytes = 1024});
  void *const before = arena.allocate(10);
  Arena::Marker const start = arena.mark();
  void *outerFirst = nullptr;
  void *innerFirst = nullptr;
  {
    ScratchScope outer(arena);
    CHECK(&outer.resource() == &arena);
    outerFirst = outer.resource().allocate(100);
    {
      ScratchScope inner(arena);
      innerFirst = inner.resource().allocate(100);
      CHECK(innerFirst != outerFirst);
    }
    CHECK(arena.allocate(100) == innerFirst); // the inner scope's memory is free again, the outer's is not
    CHECK(outerFirst != nullptr);
  }
  CHECK(arena.mark() == start);
  CHECK(arena.allocate(100) == outerFirst);
  CHECK(before != nullptr);
}

TEST_CASE("each_thread_has_a_scratch_arena_of_its_own") {
  memory::Arena *const mine = &memory::threadScratch();
  CHECK(&memory::threadScratch() == mine); // the same one every time
  memory::Arena *other = nullptr;
  std::thread thread([&other] { other = &memory::threadScratch(); });
  thread.join();
  CHECK(other != nullptr);
  CHECK(other != mine);
  ScratchScope scope; // the default is this thread's arena
  CHECK(&scope.resource() == mine);
}

TEST_CASE("jobs_use_their_scratch_memory_at_the_same_time_without_touching_each_others") {
  jobs::JobSystem pool(4);
  std::atomic<std::uint64_t> damaged{0};
  std::atomic<std::uint64_t> leftBehind{0};
  pool.parallelFor(
      2000, 1,
      [&](std::size_t begin, std::size_t end) noexcept {
        for (std::size_t i = begin; i < end; ++i) {
          std::size_t const usedBefore = memory::threadScratch().usedBytes();
          {
            ScratchScope scratch;
            Allocation allocation{static_cast<std::byte *>(scratch.resource().allocate(512)), 512,
                                  static_cast<std::uint8_t>(i % 251 + 1)};
            fill(allocation);
            std::this_thread::yield(); // let the other workers fill theirs meanwhile
            if (!intact(allocation)) {
              damaged.fetch_add(1);
            }
          }
          if (memory::threadScratch().usedBytes() != usedBefore) {
            leftBehind.fetch_add(1);
          }
        }
      },
      jobs::Priority::Normal, "test.scratch");
  CHECK(damaged.load() == 0);
  CHECK(leftBehind.load() == 0);
}

TEST_CASE("a_request_that_fills_the_rest_of_a_block_exactly_stays_in_it") {
  Arena arena({.blockBytes = 256, .poisonFreed = false});
  static_cast<void>(arena.allocate(100, 1));
  static_cast<void>(arena.allocate(156, 1)); // 100 + 156 = 256: the block is full, and no second one is made
  CHECK(arena.blockCount() == 1);
  CHECK(arena.usedBytes() == 256);
  static_cast<void>(arena.allocate(1, 1));
  CHECK(arena.blockCount() == 2);
}

TEST_CASE("an_oversize_block_has_room_for_the_padding_of_a_request_aligned_more_than_the_block_is") {
  for (int round = 0; round < 40; ++round) {
    Arena arena({.blockBytes = 64, .poisonFreed = false});
    static_cast<void>(arena.allocate(static_cast<std::size_t>(1 + round), 1)); // moves the addresses the heap gives about
    void *const pointer = arena.allocate(1000, 4096); // blocks are aligned to 64 only: up to 4,032 bytes of padding
    CHECK(reinterpret_cast<std::uintptr_t>(pointer) % 4096 == 0);
    std::memset(pointer, 0x11, 1000);
  }
}

TEST_CASE("an_arena_is_equal_only_to_itself_as_a_memory_resource") {
  Arena a;
  Arena b;
  CHECK(a.is_equal(a));
  CHECK_FALSE(a.is_equal(b));
  CHECK_FALSE(b.is_equal(a));
}

TEST_CASE("after_a_release_the_arena_starts_again_from_the_beginning") {
  Arena arena({.blockBytes = 128, .poisonFreed = false});
  static_cast<void>(arena.allocate(100, 1));
  static_cast<void>(arena.allocate(100, 1)); // a second block
  CHECK(arena.blockCount() == 2);
  arena.release();
  CHECK(arena.mark() == Arena::Marker{});
  CHECK(arena.usedBytes() == 0);
  CHECK(arena.reservedBytes() == 0);
  static_cast<void>(arena.allocate(8, 1));
  CHECK(arena.mark() == Arena::Marker{0, 8});
}

TEST_CASE("the_used_bytes_count_the_blocks_the_cursor_has_moved_past_whole") {
  Arena arena({.blockBytes = 128, .poisonFreed = false});
  CHECK(arena.usedBytes() == 0);
  static_cast<void>(arena.allocate(100, 1));
  CHECK(arena.usedBytes() == 100);
  static_cast<void>(arena.allocate(100, 1)); // does not fit in the 28 left: the second block
  CHECK(arena.blockCount() == 2);
  CHECK(arena.usedBytes() == 128 + 100);
  CHECK(arena.reservedBytes() == 256);
}
