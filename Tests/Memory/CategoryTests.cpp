#include <algorithm>
#include <atomic>
#include <cstdint>
#include <latch>
#include <limits>
#include <memory_resource>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Random.hpp"
#include "Memory/Category.hpp"
#include "Support/CountingResource.hpp"

using memory::Category;
using memory::CategoryOptions;
using memory::CategoryStats;

TEST_CASE("a_category_counts_the_bytes_and_blocks_it_has_given_out_and_taken_back") {
  Category category("test.memory.counts");
  CHECK(category.name() == "test.memory.counts");
  void *const a = category.allocate(100);
  void *const b = category.allocate(200);
  void *const c = category.allocate(4096, 64);

  CategoryStats stats = category.stats();
  CHECK(stats.name == "test.memory.counts");
  CHECK(stats.liveBytes == 4396);
  CHECK(stats.liveBlocks == 3);
  CHECK(stats.allocations == 3);
  CHECK(stats.refused == 0);
  CHECK(stats.peakBytes == 4396);
  CHECK(category.liveBytes() == 4396);

  category.deallocate(b, 200);
  stats = category.stats();
  CHECK(stats.liveBytes == 4196);
  CHECK(stats.liveBlocks == 2);
  CHECK(stats.allocations == 3); // a total since the start: it does not go down
  CHECK(stats.peakBytes == 4396);

  category.deallocate(a, 100);
  category.deallocate(c, 4096, 64);
  stats = category.stats();
  CHECK(stats.liveBytes == 0);
  CHECK(stats.liveBlocks == 0);
  CHECK(stats.allocations == 3);
  CHECK(stats.peakBytes == 4396);
}

TEST_CASE("a_category_passes_the_alignment_through_to_its_upstream") {
  support::CountingResource upstream;
  Category category("test.memory.alignment", {.upstream = &upstream});
  for (std::size_t alignment = 1; alignment <= 4096; alignment *= 2) {
    void *const pointer = category.allocate(10, alignment);
    CHECK(reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0);
    CHECK(upstream.lastAlignment.load() == alignment);
    category.deallocate(pointer, 10, alignment);
  }
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("a_category_gives_every_block_to_the_upstream_it_was_given_and_takes_it_back_from_it") {
  support::CountingResource upstream;
  Category category("test.memory.upstream", {.upstream = &upstream});
  void *const a = category.allocate(300);
  void *const b = category.allocate(500);
  CHECK(upstream.allocations.load() == 2);
  CHECK(upstream.liveBytes.load() == 800);
  category.deallocate(a, 300);
  CHECK(upstream.frees.load() == 1);
  CHECK(upstream.liveBytes.load() == 500);
  category.deallocate(b, 500);
  CHECK(upstream.liveBytes.load() == 0);
}

TEST_CASE("a_category_serves_the_containers_that_take_a_memory_resource") {
  Category category("test.memory.containers");
  {
    std::pmr::vector<int> numbers(&category);
    for (int i = 0; i < 10000; ++i) {
      numbers.push_back(i);
    }
    CHECK(category.liveBytes() >= 10000 * sizeof(int));
    CHECK(category.stats().liveBlocks >= 1);
    std::pmr::string text(&category);
    text.assign(1000, 'x');
    CHECK(category.stats().liveBlocks >= 2);
    CHECK(numbers.back() == 9999);
  }
  CategoryStats const stats = category.stats();
  CHECK(stats.liveBytes == 0);
  CHECK(stats.liveBlocks == 0);
  CHECK(stats.allocations > 2); // the vector grew in steps
}

TEST_CASE("a_block_of_no_bytes_is_still_a_block_with_a_limit_or_without") {
  for (std::uint64_t const limit : {std::uint64_t{0}, std::uint64_t{16}}) {
    Category category(limit == 0 ? "test.memory.empty_unlimited" : "test.memory.empty_limited", {.limit = limit});
    void *const pointer = category.allocate(0);
    CHECK(pointer != nullptr);
    CHECK(category.stats().liveBlocks == 1);
    CHECK(category.stats().liveBytes == 0);
    category.deallocate(pointer, 0);
    CHECK(category.stats().liveBlocks == 0);
    CHECK(category.stats().allocations == 1);
  }
}

TEST_CASE("two_categories_are_two_different_memory_resources") {
  Category a("test.memory.equal_a");
  Category b("test.memory.equal_b");
  CHECK(a.is_equal(a));
  CHECK_FALSE(a.is_equal(b));
  CHECK_FALSE(b.is_equal(a));
}

TEST_CASE("an_allocation_over_the_limit_is_refused_and_changes_nothing") {
  Category category("test.memory.limit", {.limit = 1000});
  CHECK(category.limit() == 1000);
  void *const a = category.tryAllocate(600);
  REQUIRE(a != nullptr);

  CHECK(category.tryAllocate(500) == nullptr);
  CHECK_THROWS_AS(static_cast<void>(category.allocate(500)), std::bad_alloc);
  CategoryStats stats = category.stats();
  CHECK(stats.liveBytes == 600);
  CHECK(stats.liveBlocks == 1);
  CHECK(stats.allocations == 1);
  CHECK(stats.refused == 2);
  CHECK(stats.peakBytes == 600);

  void *const b = category.tryAllocate(400); // exactly up to the limit is allowed
  CHECK(b != nullptr);
  CHECK(category.liveBytes() == 1000);
  CHECK(category.tryAllocate(1) == nullptr); // and not one byte more
  category.deallocate(a, 600);
  void *const c = category.tryAllocate(600); // the room that was given back can be used again
  CHECK(c != nullptr);
  category.deallocate(b, 400);
  category.deallocate(c, 600);
  stats = category.stats();
  CHECK(stats.liveBytes == 0);
  CHECK(stats.peakBytes == 1000);
}

TEST_CASE("a_request_too_large_to_add_up_is_refused_without_wrapping_around") {
  Category category("test.memory.huge", {.limit = 1000});
  void *const a = category.tryAllocate(900);
  REQUIRE(a != nullptr);
  CHECK(category.tryAllocate(std::numeric_limits<std::size_t>::max()) == nullptr);
  CHECK(category.tryAllocate(std::numeric_limits<std::size_t>::max() - 100) == nullptr);
  CHECK(category.liveBytes() == 900);
  category.deallocate(a, 900);

  // The upstream says no, and the category does not wrap its counters. The upstream is one that refuses on purpose: the
  // runtime's own `operator new` does it too, but under a sanitizer it stops the program with a report for a request that
  // large instead (the first CI run on Linux, under ThreadSanitizer and AddressSanitizer, found it).
  support::CountingResource refusing;
  refusing.allowed = 0;
  Category unlimited("test.memory.huge_unlimited", {.upstream = &refusing});
  CHECK(unlimited.tryAllocate(std::numeric_limits<std::size_t>::max()) == nullptr);
  CHECK(unlimited.liveBytes() == 0);
  CHECK(unlimited.stats().refused == 1);
}

TEST_CASE("the_limit_is_exact_when_threads_race_for_it") {
  constexpr std::uint64_t blockBytes = 64;
  constexpr std::uint64_t blocks = 1000;
  constexpr std::uint64_t threads = 8;
  constexpr std::uint64_t attempts = 5000;
  Category category("test.memory.race", {.limit = blockBytes * blocks});

  std::latch go(1);
  std::vector<std::vector<void *>> held(threads);
  std::vector<std::thread> pool;
  for (std::uint64_t t = 0; t < threads; ++t) {
    pool.emplace_back([&, t] {
      go.wait();
      for (std::uint64_t i = 0; i < attempts; ++i) {
        if (void *const pointer = category.tryAllocate(blockBytes)) {
          held[t].push_back(pointer);
        }
      }
    });
  }
  go.count_down();
  for (std::thread &thread : pool) {
    thread.join();
  }

  std::uint64_t granted = 0;
  for (std::vector<void *> const &list : held) {
    granted += list.size();
  }
  CHECK(granted == blocks); // not one block more or fewer than the limit holds
  CategoryStats const stats = category.stats();
  CHECK(stats.liveBytes == blockBytes * blocks);
  CHECK(stats.peakBytes == blockBytes * blocks);
  CHECK(stats.allocations == blocks);
  CHECK(stats.refused == threads * attempts - blocks);
  for (std::vector<void *> const &list : held) {
    for (void *const pointer : list) {
      category.deallocate(pointer, blockBytes);
    }
  }
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("the_live_bytes_never_pass_the_limit_while_blocks_come_and_go") {
  constexpr std::uint64_t blockBytes = 256;
  constexpr std::uint64_t limit = blockBytes * 10;
  Category category("test.memory.churn", {.limit = limit});

  std::atomic<bool> done{false};
  std::atomic<std::uint64_t> violations{0};
  std::atomic<std::uint64_t> samples{0};
  std::thread sampler([&] {
    while (!done.load()) {
      CategoryStats const stats = category.stats();
      if (stats.liveBytes > limit || stats.peakBytes > limit) {
        violations.fetch_add(1);
      }
      samples.fetch_add(1);
    }
  });

  std::latch go(1);
  std::latch allTried(4);
  std::vector<std::thread> workers;
  for (std::uint64_t t = 0; t < 4; ++t) {
    workers.emplace_back([&, t] {
      math::Stream rng(77, t);
      void *held[4] = {};
      go.wait();
      // Everyone asks for all four blocks before anyone lets one go: 16 blocks against a room of 10, so at least six
      // are refused whatever the scheduler does. (Left to chance, a machine with two cores ran the threads one after the
      // other and nothing was ever refused: the first CI run on GitHub found it.)
      for (void *&slot : held) {
        slot = category.tryAllocate(blockBytes);
      }
      allTried.arrive_and_wait();
      for (int i = 0; i < 20000; ++i) {
        std::uint32_t const slot = rng.below(4u);
        if (held[slot] != nullptr) {
          category.deallocate(held[slot], blockBytes);
          held[slot] = nullptr;
        } else {
          held[slot] = category.tryAllocate(blockBytes);
        }
      }
      for (void *const pointer : held) {
        if (pointer != nullptr) {
          category.deallocate(pointer, blockBytes);
        }
      }
    });
  }
  go.count_down();
  for (std::thread &worker : workers) {
    worker.join();
  }
  done.store(true);
  sampler.join();

  CHECK(violations.load() == 0);
  CHECK(samples.load() > 0);
  CategoryStats const stats = category.stats();
  CHECK(stats.liveBytes == 0);
  CHECK(stats.liveBlocks == 0);
  CHECK(stats.peakBytes <= limit);
  CHECK(stats.peakBytes > blockBytes); // four threads holding up to four blocks each did fill it past one block
  CHECK(stats.refused >= 6);           // and 16 blocks asked for at once against a room of 10 did get refused
}

TEST_CASE("counts_from_many_threads_add_up_exactly") {
  Category category("test.memory.threads");
  constexpr std::uint64_t threads = 8;
  constexpr std::uint64_t rounds = 20000;
  std::latch go(1);
  std::vector<std::thread> pool;
  for (std::uint64_t t = 0; t < threads; ++t) {
    pool.emplace_back([&, t] {
      math::Stream rng(5, t);
      go.wait();
      for (std::uint64_t i = 0; i < rounds; ++i) {
        std::size_t const sizes[3] = {16 + rng.below(1000u), 16 + rng.below(1000u), 16 + rng.below(1000u)};
        void *blocks[3];
        for (int k = 0; k < 3; ++k) {
          blocks[k] = category.allocate(sizes[k]);
        }
        for (int k = 2; k >= 0; --k) {
          category.deallocate(blocks[k], sizes[k]);
        }
      }
    });
  }
  go.count_down();
  for (std::thread &thread : pool) {
    thread.join();
  }
  CategoryStats const stats = category.stats();
  CHECK(stats.allocations == threads * rounds * 3);
  CHECK(stats.liveBytes == 0);
  CHECK(stats.liveBlocks == 0);
  CHECK(stats.peakBytes == 0); // nobody called stats() while anything was held
}

TEST_CASE("a_block_freed_by_another_thread_than_the_one_that_allocated_it_is_counted") {
  // Once without a limit (the counters of the thread's shard) and once with one (the exact sum): both must balance.
  for (std::uint64_t const limit : {std::uint64_t{0}, std::uint64_t{1} << 30}) {
    Category category(limit == 0 ? "test.memory.cross_unlimited" : "test.memory.cross_limited", {.limit = limit});
    std::vector<std::pair<void *, std::size_t>> blocks;
    std::thread producer([&] {
      for (std::size_t i = 0; i < 5000; ++i) {
        std::size_t const bytes = 32 + i % 200;
        blocks.emplace_back(category.allocate(bytes), bytes);
      }
    });
    producer.join();
    std::uint64_t expected = 0;
    for (auto const &[pointer, bytes] : blocks) {
      expected += bytes;
    }
    CHECK(category.liveBytes() == expected);
    CHECK(category.stats().liveBlocks == 5000);

    std::thread consumer([&] {
      for (auto const &[pointer, bytes] : blocks) {
        category.deallocate(pointer, bytes);
      }
    });
    consumer.join();
    CategoryStats const stats = category.stats();
    CHECK(stats.liveBytes == 0);
    CHECK(stats.liveBlocks == 0);
    CHECK(stats.allocations == 5000);
  }
}

TEST_CASE("a_snapshot_taken_while_threads_allocate_never_wraps_to_a_huge_number") {
  // The counters are read one after the other while threads change them, so a reading may be a little off. It must still
  // be a number a program could hold, not a subtraction that went below zero.
  Category category("test.memory.snapshot");
  std::atomic<bool> done{false};
  std::atomic<std::uint64_t> wrapped{0};
  std::thread sampler([&] {
    while (!done.load()) {
      CategoryStats const stats = category.stats();
      if (stats.liveBytes > (std::uint64_t{1} << 40) || stats.liveBlocks > (std::uint64_t{1} << 40) ||
          stats.peakBytes > (std::uint64_t{1} << 40)) {
        wrapped.fetch_add(1);
      }
    }
  });
  std::vector<std::thread> workers;
  for (int t = 0; t < 4; ++t) {
    workers.emplace_back([&] {
      void *held[16] = {};
      for (int i = 0; i < 40000; ++i) {
        int const slot = i % 16;
        if (held[slot] != nullptr) {
          category.deallocate(held[slot], 1000);
        }
        held[slot] = category.allocate(1000);
      }
      for (void *const pointer : held) {
        category.deallocate(pointer, 1000);
      }
    });
  }
  for (std::thread &worker : workers) {
    worker.join();
  }
  done.store(true);
  sampler.join();
  CHECK(wrapped.load() == 0);
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("the_peak_of_a_limited_category_is_exact_and_of_the_others_is_the_highest_a_snapshot_saw") {
  Category limited("test.memory.peak_limited", {.limit = 1 << 20});
  void *const a = limited.allocate(100);
  void *const b = limited.allocate(200);
  limited.deallocate(b, 200);
  CHECK(limited.stats().peakBytes == 300); // nobody looked while it was at 300, and it is known
  limited.deallocate(a, 100);

  Category unlimited("test.memory.peak_sampled");
  void *const c = unlimited.allocate(100);
  void *const d = unlimited.allocate(200);
  unlimited.deallocate(d, 200);
  CHECK(unlimited.stats().peakBytes == 100); // the rise to 300 and the fall back were never seen
  void *const e = unlimited.allocate(500);
  CHECK(unlimited.stats().peakBytes == 600);
  unlimited.deallocate(e, 500);
  unlimited.deallocate(c, 100);
  CHECK(unlimited.stats().peakBytes == 600); // it stays when the bytes go
  CHECK(unlimited.stats().liveBytes == 0);
}

TEST_CASE("an_upstream_that_refuses_leaves_the_counts_as_they_were") {
  for (std::uint64_t const limit : {std::uint64_t{0}, std::uint64_t{1} << 20}) {
    support::CountingResource upstream;
    Category category(limit == 0 ? "test.memory.refusing_unlimited" : "test.memory.refusing_limited",
                      {.limit = limit, .upstream = &upstream});
    void *const a = category.allocate(100);
    upstream.allowed.store(0);
    CHECK(category.tryAllocate(50) == nullptr);
    CHECK_THROWS_AS(static_cast<void>(category.allocate(50)), std::bad_alloc);
    CategoryStats stats = category.stats();
    CHECK(stats.liveBytes == 100);
    CHECK(stats.liveBlocks == 1);
    CHECK(stats.allocations == 1);
    CHECK(stats.refused == 2);

    upstream.allowed.store(-1);
    void *const b = category.tryAllocate(50); // the room it did not use is still there, for a limit or without one
    CHECK(b != nullptr);
    CHECK(category.liveBytes() == 150);
    category.deallocate(a, 100);
    category.deallocate(b, 50);
    CHECK(category.liveBytes() == 0);
  }
}

TEST_CASE("a_budget_is_not_a_limit") {
  Category category("test.memory.budget", {.budget = 100});
  CHECK(category.budget() == 100);
  CHECK(category.limit() == 0);
  CHECK_FALSE(category.stats().overBudget());
  void *const a = category.allocate(500);
  CategoryStats const stats = category.stats();
  CHECK(stats.liveBytes == 500);
  CHECK(stats.budget == 100);
  CHECK(stats.overBudget());
  category.deallocate(a, 500);
  CHECK_FALSE(category.stats().overBudget());

  Category without("test.memory.no_budget");
  void *const b = without.allocate(500);
  CHECK_FALSE(without.stats().overBudget()); // no budget is never over
  without.deallocate(b, 500);
}

TEST_CASE("bytes_are_written_in_the_unit_that_reads_best") {
  CHECK(memory::formatBytes(0) == "0 B");
  CHECK(memory::formatBytes(1) == "1 B");
  CHECK(memory::formatBytes(1023) == "1023 B");
  CHECK(memory::formatBytes(1024) == "1.0 KiB");
  CHECK(memory::formatBytes(1536) == "1.5 KiB");
  CHECK(memory::formatBytes(10 * 1024) == "10.0 KiB");
  CHECK(memory::formatBytes(1024 * 1024 - 1) == "1.0 MiB"); // 1023.999 KiB: not "1024.0 KiB"
  CHECK(memory::formatBytes(1024 * 1024) == "1.0 MiB");
  CHECK(memory::formatBytes(std::uint64_t{5} * 1024 * 1024 * 1024 / 2) == "2.5 GiB");
  CHECK(memory::formatBytes(std::uint64_t{1} << 40) == "1.0 TiB");
  CHECK(memory::formatBytes(std::numeric_limits<std::uint64_t>::max()) == "16.0 EiB");
}

TEST_CASE("a_single_request_of_exactly_the_limit_is_granted_and_one_byte_more_is_not") {
  Category category("test.memory.exact_request", {.limit = 1000});
  CHECK(category.tryAllocate(1001) == nullptr);
  void *const whole = category.tryAllocate(1000);
  REQUIRE(whole != nullptr);
  CHECK(category.liveBytes() == 1000);
  CHECK(category.tryAllocate(1) == nullptr);
  category.deallocate(whole, 1000);
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("freeing_a_block_the_category_did_not_give_out_is_a_mistake_that_does_not_wrap_the_counts") {
  Category category("test.memory.foreign_free");
  std::pmr::memory_resource &heap = *std::pmr::new_delete_resource(); // the category's own upstream, so the memory is safe
  void *const foreign = heap.allocate(100);
  category.deallocate(foreign, 100); // 100 bytes freed that were never counted as allocated

  CHECK(category.liveBytes() == 0);
  CategoryStats stats = category.stats();
  CHECK(stats.liveBytes == 0);
  CHECK(stats.liveBlocks == 0);
  CHECK(stats.peakBytes == 0);

  void *const own = category.allocate(40); // 40 allocated against 100 freed: nothing live, not 2^64 - 60
  CHECK(category.liveBytes() == 0);
  stats = category.stats();
  CHECK(stats.liveBytes == 0);
  CHECK(stats.liveBlocks == 0);
  CHECK(stats.allocations == 1);
  category.deallocate(own, 40);
}

TEST_CASE("a_category_is_over_its_budget_only_above_it_and_never_without_one") {
  Category category("test.memory.over_budget", {.budget = 1000});
  void *const first = category.allocate(999);
  CHECK_FALSE(category.stats().overBudget());
  void *const second = category.allocate(1); // exactly the budget
  CHECK_FALSE(category.stats().overBudget());
  void *const third = category.allocate(1); // one byte over
  CHECK(category.stats().overBudget());
  category.deallocate(third, 1);
  CHECK_FALSE(category.stats().overBudget());
  category.deallocate(second, 1);
  category.deallocate(first, 999);

  Category unbudgeted("test.memory.no_budget");
  void *const block = unbudgeted.allocate(1);
  CHECK_FALSE(unbudgeted.stats().overBudget()); // no budget is not a budget of zero
  unbudgeted.deallocate(block, 1);
}

TEST_CASE("a_limited_category_counts_a_block_as_live_from_the_moment_it_is_reserved") {
  // An upstream that asks the category how much it holds while it is being asked for a block: the limit has been reserved
  // already (that is what keeps the live bytes under it), but the block is not counted as given out yet.
  struct Probe final : std::pmr::memory_resource {
    Category const *watched = nullptr;
    std::uint64_t seen = ~std::uint64_t{0};
    void *do_allocate(std::size_t bytes, std::size_t alignment) override {
      seen = watched->liveBytes();
      return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }
    void do_deallocate(void *pointer, std::size_t bytes, std::size_t alignment) override {
      std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
    }
    bool do_is_equal(std::pmr::memory_resource const &other) const noexcept override { return this == &other; }
  } probe;

  Category category("test.memory.in_flight", {.limit = 1000, .upstream = &probe});
  probe.watched = &category;
  void *const first = category.allocate(100);
  CHECK(probe.seen == 100);
  void *const second = category.allocate(50);
  CHECK(probe.seen == 150); // 100 held, 50 reserved
  CHECK(category.liveBytes() == 150);
  category.deallocate(first, 100);
  category.deallocate(second, 50);
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("a_category_counts_a_block_that_something_else_allocated_like_one_of_its_own") {
  // The way a GPU heap is counted: the driver allocates, the category only keeps the numbers.
  Category category("test.memory.noted", CategoryOptions{.budget = 1000});
  category.note(600);
  category.note(500);
  CategoryStats stats = category.stats();
  CHECK(stats.liveBytes == 1100);
  CHECK(stats.liveBlocks == 2);
  CHECK(stats.allocations == 2);
  CHECK(stats.refused == 0);
  CHECK(stats.peakBytes == 1100);
  CHECK(stats.overBudget());

  category.unnote(600);
  stats = category.stats();
  CHECK(stats.liveBytes == 500);
  CHECK(stats.liveBlocks == 1);
  CHECK(stats.peakBytes == 1100);
  CHECK_FALSE(stats.overBudget());
  category.unnote(500);
  CHECK(category.liveBytes() == 0);
  CHECK(category.stats().liveBlocks == 0);
}

TEST_CASE("a_noted_block_and_an_allocated_one_add_up_in_the_same_category") {
  Category category("test.memory.noted_and_allocated");
  void *const block = category.allocate(256);
  category.note(1024);
  CHECK(category.stats().liveBytes == 1280);
  CHECK(category.stats().liveBlocks == 2);
  category.unnote(1024);
  category.deallocate(block, 256);
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("noting_from_many_threads_at_once_loses_no_byte") {
  Category category("test.memory.noted_threads");
  constexpr int threads = 8;
  constexpr int rounds = 5000;
  std::latch ready(threads);
  std::vector<std::thread> workers;
  for (int t = 0; t < threads; ++t) {
    workers.emplace_back([&] {
      ready.arrive_and_wait();
      for (int i = 0; i < rounds; ++i) {
        category.note(8);
      }
    });
  }
  for (std::thread &worker : workers) {
    worker.join();
  }
  CHECK(category.liveBytes() == std::uint64_t{threads} * rounds * 8);
  CHECK(category.stats().liveBlocks == std::uint64_t{threads} * rounds);
}
