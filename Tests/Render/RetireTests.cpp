#include <atomic>
#include <cstdint>
#include <latch>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "RHI/Retire.hpp"

using rhi::Retirer;

namespace {

/** Counts how many are alive, so that a test sees a thing freed twice or never. */
struct Live {
  explicit Live(std::atomic<int> &count) : count(&count) { this->count->fetch_add(1); }
  Live(Live &&other) noexcept : count(std::exchange(other.count, nullptr)) {}
  Live &operator=(Live &&) = delete;
  ~Live() {
    if (count != nullptr) {
      count->fetch_sub(1);
    }
  }
  std::atomic<int> *count;
};

} // namespace

TEST_CASE("a_retired_thing_is_freed_when_its_frame_has_completed_and_not_before") {
  Retirer retirer;
  std::vector<int> freed;
  retirer.beginFrame(1);
  retirer.retire([&]() noexcept { freed.push_back(1); });
  retirer.beginFrame(2);
  retirer.retire([&]() noexcept { freed.push_back(2); });
  retirer.retire([&]() noexcept { freed.push_back(3); });

  CHECK(retirer.collect(0) == 0);
  CHECK(freed.empty());
  CHECK(retirer.collect(1) == 1);
  CHECK(freed == std::vector<int>{1});
  CHECK(retirer.collect(1) == 0);
  CHECK(retirer.collect(2) == 2);
  CHECK(freed == std::vector<int>{1, 2, 3}); // in the order they were retired
  CHECK(retirer.collect(100) == 0);
}

TEST_CASE("a_thing_retired_in_a_frame_is_freed_by_the_completion_of_that_frame_exactly") {
  Retirer retirer;
  int freed = 0;
  retirer.beginFrame(5);
  retirer.retire([&]() noexcept { ++freed; });
  CHECK(retirer.collect(4) == 0);
  CHECK(freed == 0);
  CHECK(retirer.collect(5) == 1); // the frame itself, not the one after
  CHECK(freed == 1);
}

TEST_CASE("things_of_one_frame_are_freed_in_the_order_they_were_retired_across_collects") {
  Retirer retirer;
  std::string order;
  retirer.beginFrame(3);
  retirer.retire([&]() noexcept { order += 'a'; });
  retirer.retire([&]() noexcept { order += 'b'; });
  retirer.collect(2); // takes them from the shared stack into the waiting list, frees none
  retirer.retire([&]() noexcept { order += 'c'; });
  retirer.retire([&]() noexcept { order += 'd'; });
  retirer.collect(3);
  CHECK(order == "abcd");
}

TEST_CASE("a_retired_object_is_destroyed_at_its_collect_and_not_when_it_was_retired") {
  Retirer retirer;
  std::atomic<int> alive{0};
  retirer.beginFrame(1);
  retirer.retireObject(Live(alive));
  CHECK(alive.load() == 1);
  retirer.collect(0);
  CHECK(alive.load() == 1);
  retirer.collect(1);
  CHECK(alive.load() == 0);
}

TEST_CASE("the_counters_say_how_many_were_retired_freed_and_are_waiting") {
  Retirer retirer;
  CHECK(retirer.counters().retired == 0);
  retirer.beginFrame(1);
  for (int i = 0; i < 5; ++i) {
    retirer.retire([]() noexcept {});
  }
  retirer.beginFrame(2);
  for (int i = 0; i < 3; ++i) {
    retirer.retire([]() noexcept {});
  }
  Retirer::Counters counters = retirer.counters();
  CHECK(counters.retired == 8);
  CHECK(counters.freed == 0);
  CHECK(counters.pending == 8);
  retirer.collect(1);
  counters = retirer.counters();
  CHECK(counters.retired == 8);
  CHECK(counters.freed == 5);
  CHECK(counters.pending == 3);
  CHECK(retirer.drain() == 3);
  CHECK(retirer.counters().pending == 0);
  CHECK(retirer.frame() == 2);
}

TEST_CASE("destroying_the_retirer_frees_what_is_left_and_a_deleter_that_retires_waits_for_the_next_collect") {
  std::atomic<int> alive{0};
  {
    Retirer retirer;
    retirer.beginFrame(9);
    retirer.retireObject(Live(alive));
    retirer.retireObject(Live(alive));
    CHECK(alive.load() == 2);
  }
  CHECK(alive.load() == 0);

  Retirer retirer;
  int innerFreed = 0;
  retirer.beginFrame(1);
  retirer.retire([&]() noexcept { retirer.retire([&]() noexcept { ++innerFreed; }); });
  CHECK(retirer.collect(1) == 1);
  CHECK(innerFreed == 0); // retired during the collect, in frame 1 (still the one in progress): the next collect
  CHECK(retirer.collect(1) == 1);
  CHECK(innerFreed == 1);
}

TEST_CASE("many_threads_retiring_at_once_lose_nothing_free_nothing_early_and_free_nothing_twice") {
  constexpr int threads = 8;
  constexpr int perThread = 12'500; // 100,000 in all
  Retirer retirer;
  std::atomic<int> alive{0};
  std::atomic<std::uint64_t> freedEarly{0};
  std::atomic<std::uint64_t> completed{0};
  std::latch ready(threads + 1);

  std::vector<std::thread> workers;
  for (int t = 0; t < threads; ++t) {
    workers.emplace_back([&] {
      ready.arrive_and_wait();
      for (int i = 0; i < perThread; ++i) {
        // The stamp is the frame in progress when the thing is retired; it must not be freed before that frame completes.
        std::uint64_t const stamp = retirer.frame();
        retirer.retire([&completed, &freedEarly, stamp, live = Live(alive)]() noexcept {
          if (completed.load(std::memory_order_acquire) < stamp) {
            freedEarly.fetch_add(1);
          }
          (void)live;
        });
      }
    });
  }

  ready.arrive_and_wait();
  // The frame loop: frames advance and the GPU "completes" the one before, while the threads retire.
  std::uint64_t freed = 0;
  for (std::uint64_t frame = 1; frame <= 200; ++frame) {
    retirer.beginFrame(frame);
    std::uint64_t const done = frame - 1;
    completed.store(done, std::memory_order_release);
    freed += retirer.collect(done);
    std::this_thread::yield();
  }
  for (std::thread &worker : workers) {
    worker.join();
  }
  completed.store(1000, std::memory_order_release);
  freed += retirer.drain();

  CHECK(freed == std::uint64_t{threads} * perThread);
  CHECK(freedEarly.load() == 0);
  CHECK(alive.load() == 0);
  CHECK(retirer.counters().retired == std::uint64_t{threads} * perThread);
  CHECK(retirer.counters().pending == 0);
}
