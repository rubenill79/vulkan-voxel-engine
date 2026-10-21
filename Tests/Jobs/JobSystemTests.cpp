#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <memory>
#include <mutex>
#include <random>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Jobs/JobSystem.hpp"

using jobs::JobGroup;
using jobs::JobSystem;
using jobs::Priority;

namespace {

// A test that waits for something that never happens must fail, not hang the whole run (CTest has a timeout too,
// but a failure that says which wait it was is better than a kill).
template <typename Predicate>
bool waitUntil(Predicate &&done, std::chrono::seconds limit = std::chrono::seconds(20)) {
  auto const deadline = std::chrono::steady_clock::now() + limit;
  while (!done()) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::yield();
  }
  return true;
}

// Keeps a worker busy for as long as the test wants, so that what is queued behind it stays queued.
struct Gate {
  std::atomic<int> arrived{0};
  std::atomic<bool> open{false};

  // For a job: say that it has started, then hold until the gate is opened (or give up after a while).
  void hold() noexcept {
    arrived.fetch_add(1);
    waitUntil([this] { return open.load(); });
  }
  void release() { open.store(true); }
};

// Opens the gate when the test ends, however it ends, so that a pool destroyed after a failure does not wait for
// a job that nobody will release. Declare it after the pool, which is then destroyed after it.
struct GateGuard {
  Gate &gate;
  ~GateGuard() { gate.release(); }
};

// Counts its own destruction once, however many times it was moved: a job that captures one shows when its
// captures are destroyed.
struct DropCounter {
  std::atomic<int> *counter;

  explicit DropCounter(std::atomic<int> &count) : counter(&count) {}
  DropCounter(DropCounter &&other) noexcept : counter(std::exchange(other.counter, nullptr)) {}
  DropCounter(DropCounter const &) = delete;
  DropCounter &operator=(DropCounter const &) = delete;
  DropCounter &operator=(DropCounter &&) = delete;
  ~DropCounter() {
    if (counter) {
      counter->fetch_add(1);
    }
  }
};

std::uint64_t mix(std::uint64_t x) noexcept { // splitmix64: the same numbers everywhere, unlike a library's engine
  x += 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

float valueAt(std::size_t index) noexcept {
  return static_cast<float>(mix(index) >> 40) * (1.0f / 16777216.0f) - 0.5f;
}

} // namespace

TEST_CASE("a_pool_without_workers_runs_a_group_on_the_waiting_thread") {
  JobSystem pool(0);
  CHECK(pool.workerCount() == 0);
  std::atomic<int> ran{0};
  std::array<std::thread::id, 100> ids{};
  JobGroup group;
  for (std::size_t i = 0; i < ids.size(); ++i) {
    pool.submit(group, [&ran, &ids, i]() noexcept {
      ids[i] = std::this_thread::get_id();
      ran.fetch_add(1);
    });
  }
  CHECK(ran == 0); // nothing runs until a thread waits
  pool.wait(group);
  CHECK(ran == 100);
  CHECK(group.isDone());
  bool allOnThisThread = true;
  for (std::thread::id const id : ids) {
    allOnThisThread = allOnThisThread && id == std::this_thread::get_id();
  }
  CHECK(allOnThisThread);
}

TEST_CASE("a_pool_without_workers_runs_jobs_nobody_waits_for_when_asked") {
  JobSystem pool(0);
  std::atomic<int> ran{0};
  for (int i = 0; i < 5; ++i) {
    pool.submit([&ran]() noexcept { ran.fetch_add(1); });
  }
  CHECK(ran == 0);
  CHECK(pool.runQueued() == 5);
  CHECK(ran == 5);

  // A job that submits another one: the follow-up runs in the same call.
  pool.submit([&pool, &ran]() noexcept {
    ran.fetch_add(1);
    pool.submit([&ran]() noexcept { ran.fetch_add(10); });
  });
  CHECK(pool.runQueued() == 2);
  CHECK(ran == 16);
  CHECK(pool.runQueued() == 0);
}

TEST_CASE("runQueued_stops_at_the_level_it_is_given") {
  JobSystem pool(0);
  std::vector<int> order;
  pool.submit([&order]() noexcept { order.push_back(3); }, Priority::Background);
  pool.submit([&order]() noexcept { order.push_back(2); }, Priority::Normal);
  pool.submit([&order]() noexcept { order.push_back(1); }, Priority::Immediate);
  CHECK(pool.runQueued(Priority::Normal) == 2);
  CHECK(order == std::vector<int>{1, 2});
  CHECK(pool.runQueued() == 1);
  CHECK(order == std::vector<int>{1, 2, 3});
}

TEST_CASE("workers_run_a_batch_and_wait_returns_after_every_job_finished") {
  JobSystem pool(4);
  constexpr std::size_t count = 2000;
  std::vector<std::uint64_t> results(count, 0); // each job writes its own slot, with no lock
  JobGroup group;
  for (std::size_t i = 0; i < count; ++i) {
    pool.submit(group, [&results, i]() noexcept { results[i] = mix(i); });
  }
  pool.wait(group);
  CHECK(group.isDone());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < count; ++i) {
    wrong += results[i] != mix(i) ? 1 : 0;
  }
  CHECK(wrong == 0); // what the jobs wrote is visible to the thread that waited
}

TEST_CASE("jobs_start_in_priority_order_and_in_submission_order_within_a_level") {
  Gate gate;
  std::vector<int> order; // only the one worker touches it, until the test has seen all the jobs finish
  std::latch finished(6);
  JobSystem pool(1);
  GateGuard guard{gate};
  pool.submit([&gate]() noexcept { gate.hold(); });
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() == 1; }));

  auto const record = [&order, &finished](int id) {
    return [&order, &finished, id]() noexcept {
      order.push_back(id);
      finished.count_down();
    };
  };
  pool.submit(record(1), Priority::Background);
  pool.submit(record(2), Priority::Normal);
  pool.submit(record(3), Priority::Immediate);
  pool.submit(record(4), Priority::Normal);
  pool.submit(record(5), Priority::Background);
  pool.submit(record(6), Priority::Immediate);

  JobSystem::Stats const stats = pool.sampleStats();
  CHECK(stats.queued[0] == 2);
  CHECK(stats.queued[1] == 2);
  CHECK(stats.queued[2] == 2);

  gate.release();
  REQUIRE(waitUntil([&finished] { return finished.try_wait(); }));
  CHECK(order == std::vector<int>{3, 6, 2, 4, 1, 5});
}

TEST_CASE("a_waiting_thread_runs_the_jobs_of_its_group_when_no_worker_is_free") {
  Gate gate;
  JobSystem pool(1);
  GateGuard guard{gate};
  pool.submit([&gate]() noexcept { gate.hold(); }); // the only worker is now busy until the gate opens
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() == 1; }));

  for (Priority level : {Priority::Immediate, Priority::Normal, Priority::Background}) {
    std::array<std::thread::id, 3> ids{};
    JobGroup group;
    for (std::size_t i = 0; i < ids.size(); ++i) {
      pool.submit(group, [&ids, i]() noexcept { ids[i] = std::this_thread::get_id(); }, level);
    }
    pool.wait(group);
    for (std::thread::id const id : ids) {
      INFO("priority " << static_cast<int>(level));
      CHECK(id == std::this_thread::get_id()); // whatever the level, the waiting thread had to run them
    }
  }
}

TEST_CASE("a_waiting_thread_leaves_alone_jobs_less_urgent_than_its_group") {
  struct Case {
    Priority group;
    Priority other;
  };
  for (Case const &c : {Case{Priority::Immediate, Priority::Normal}, Case{Priority::Normal, Priority::Background},
                        Case{Priority::Immediate, Priority::Background}}) {
    // Both workers are busy: one with a job outside the group, one with a job of the group, which is what the
    // waiting thread is waiting for. It has nothing of its own group to run, so it looks at the queue, where a job
    // less urgent than its group waits. That one must stay where it is.
    Gate plug;
    Gate member;
    std::atomic<int> other{0};
    std::atomic<int> otherBeforeRelease{-1};
    JobSystem pool(2);
    GateGuard plugGuard{plug};
    GateGuard memberGuard{member};
    JobGroup group;
    pool.submit([&plug]() noexcept { plug.hold(); }, Priority::Immediate);
    pool.submit(group, [&member]() noexcept { member.hold(); }, c.group);
    REQUIRE(waitUntil([&] { return plug.arrived.load() == 1 && member.arrived.load() == 1; }));
    pool.submit([&other]() noexcept { other.fetch_add(1); }, c.other);

    std::jthread releaser([&] {
      // Long enough for a waiting thread that is going to run the job to have done so.
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      otherBeforeRelease.store(other.load());
      member.release();
    });
    pool.wait(group);
    INFO("group priority " << static_cast<int>(c.group) << ", other priority " << static_cast<int>(c.other));
    CHECK(otherBeforeRelease == 0);

    plug.release();
    CHECK(waitUntil([&other] { return other.load() == 1; })); // a worker takes it once one is free
  }
}

TEST_CASE("a_group_forgets_its_least_urgent_job_once_a_wait_returned") {
  Gate plug;
  Gate member;
  std::atomic<int> ranBackground{0};
  std::atomic<int> other{0};
  std::atomic<int> otherBeforeRelease{-1};
  JobSystem pool(2);
  GateGuard plugGuard{plug};
  GateGuard memberGuard{member};
  pool.submit([&plug]() noexcept { plug.hold(); }, Priority::Immediate);
  REQUIRE(waitUntil([&plug] { return plug.arrived.load() == 1; }));

  JobGroup group;
  pool.submit(group, [&ranBackground]() noexcept { ranBackground.fetch_add(1); }, Priority::Background);
  pool.wait(group); // a group that held a Background job: until this returned it could help with all levels
  CHECK(ranBackground == 1);

  // The same group again, now with one Immediate job that holds the free worker. Its waiting thread may help with
  // Immediate jobs only, not with the Normal one that waits in the queue.
  pool.submit(group, [&member]() noexcept { member.hold(); }, Priority::Immediate);
  REQUIRE(waitUntil([&member] { return member.arrived.load() == 1; }));
  pool.submit([&other]() noexcept { other.fetch_add(1); }, Priority::Normal);
  std::jthread releaser([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    otherBeforeRelease.store(other.load());
    member.release();
  });
  pool.wait(group);
  CHECK(otherBeforeRelease == 0);

  plug.release();
  CHECK(waitUntil([&other] { return other.load() == 1; }));
}

TEST_CASE("an_idle_worker_wakes_up_for_a_submitted_job") {
  Gate gate;
  JobSystem pool(2);
  GateGuard guard{gate};
  // Two jobs that hold until both are running: both workers have started and have been through their first wait.
  pool.submit([&gate]() noexcept { gate.hold(); });
  pool.submit([&gate]() noexcept { gate.hold(); });
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() == 2; }));
  gate.release();

  std::atomic<int> ran{0};
  for (int round = 1; round <= 20; ++round) {
    // Time for the workers to finish and go to sleep, which is when a submit has to wake one of them.
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    pool.submit([&ran]() noexcept { ran.fetch_add(1); });
    INFO("round " << round);
    REQUIRE(waitUntil([&ran, round] { return ran.load() == round; }, std::chrono::seconds(5)));
  }
}

TEST_CASE("a_waiter_that_goes_to_sleep_as_the_last_job_finishes_is_not_left_asleep") {
  // The job runs on the worker for a time around the moment the waiting thread stops looking and goes to sleep, so
  // that the end of the job and the start of the sleep land on each other now and then. A wake-up lost there would
  // hang this test (CTest's timeout then fails it). Boxed in time, since how often they meet depends on the machine.
  JobSystem pool(1);
  std::mt19937 random(7);
  auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  int rounds = 0;
  while (std::chrono::steady_clock::now() < until && rounds < 200000) {
    JobGroup group;
    std::atomic<bool> started{false};
    auto const length = std::chrono::microseconds(random() % 80);
    pool.submit(group, [&started, length]() noexcept {
      started.store(true);
      auto const end = std::chrono::steady_clock::now() + length;
      while (std::chrono::steady_clock::now() < end) {
      }
    });
    while (!started.load()) { // (so that the worker has the job, and the waiting thread has none to run itself)
      std::this_thread::yield();
    }
    pool.wait(group);
    ++rounds;
  }
  CHECK(rounds > 100);
}

TEST_CASE("waiting_on_an_empty_group_returns_at_once_and_a_group_can_be_reused") {
  JobSystem pool(2);
  JobGroup group;
  pool.wait(group);
  CHECK(group.isDone());
  std::atomic<int> ran{0};
  for (int round = 0; round < 50; ++round) {
    for (int i = 0; i < 10; ++i) {
      pool.submit(group, [&ran]() noexcept { ran.fetch_add(1); });
    }
    pool.wait(group);
    CHECK(ran == (round + 1) * 10);
  }
}

TEST_CASE("a_job_can_submit_more_jobs_to_its_own_group") {
  JobSystem pool(3);
  std::atomic<int> ran{0};
  JobGroup group;
  // A chain: each job submits the next one before it finishes, so the group never looks done in between.
  struct Chain {
    JobSystem &pool;
    JobGroup &group;
    std::atomic<int> &ran;
    void operator()(int remaining) const {
      ran.fetch_add(1);
      if (remaining > 0) {
        pool.submit(group, [self = *this, remaining]() noexcept { self(remaining - 1); });
      }
    }
  };
  Chain chain{pool, group, ran};
  pool.submit(group, [chain]() noexcept { chain(100); });
  pool.wait(group);
  CHECK(ran == 101);
}

TEST_CASE("parallel_for_runs_every_index_exactly_once") {
  for (unsigned workers : {0u, 1u, 4u, 16u}) {
    JobSystem pool(workers);
    for (std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{255}, std::size_t{256},
                              std::size_t{257}, std::size_t{1000}, std::size_t{100000}}) {
      for (std::size_t grain : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{256}, std::size_t{5000}}) {
        std::vector<std::atomic<std::uint8_t>> hits(count);
        auto const body = [&hits](std::size_t first, std::size_t last) noexcept { // (a const callable works too)
          for (std::size_t i = first; i < last; ++i) {
            hits[i].fetch_add(1);
          }
        };
        pool.parallelFor(count, grain, body);
        std::size_t wrong = 0;
        for (std::atomic<std::uint8_t> const &hit : hits) {
          wrong += hit.load() != 1 ? 1 : 0;
        }
        INFO("workers " << workers << ", count " << count << ", grain " << grain);
        CHECK(wrong == 0);
      }
    }
  }
}

TEST_CASE("parallel_for_cuts_the_same_pieces_whatever_the_worker_count") {
  CHECK(JobSystem::rangeCount(0, 10) == 0);
  CHECK(JobSystem::rangeCount(1, 10) == 1);
  CHECK(JobSystem::rangeCount(10, 10) == 1);
  CHECK(JobSystem::rangeCount(11, 10) == 2);
  CHECK(JobSystem::rangeCount(5, 0) == 5);
  constexpr std::size_t count = 1003;
  constexpr std::size_t grain = 100;
  std::vector<std::pair<std::size_t, std::size_t>> expected;
  for (std::size_t first = 0; first < count; first += grain) {
    expected.emplace_back(first, std::min(count, first + grain));
  }
  CHECK(expected.size() == JobSystem::rangeCount(count, grain));

  for (unsigned workers : {0u, 1u, 2u, 5u, 16u}) {
    JobSystem pool(workers);
    std::mutex mutex;
    std::vector<std::pair<std::size_t, std::size_t>> pieces;
    pool.parallelFor(count, grain, [&mutex, &pieces](std::size_t first, std::size_t last) noexcept {
      std::lock_guard lock(mutex);
      pieces.emplace_back(first, last);
    });
    std::ranges::sort(pieces);
    INFO("workers " << workers);
    CHECK(pieces == expected);
  }
}

TEST_CASE("parallel_for_results_combined_in_piece_order_are_bit_identical_at_every_worker_count") {
  constexpr std::size_t count = 200000;
  constexpr std::size_t grain = 997;

  // A float sum depends on the order of its terms, so this only comes out the same if the pieces are the same
  // and are combined in the same order. The reference is made on this thread with the same pieces.
  auto const combine = [](std::vector<float> const &sums) {
    float total = 0.0f;
    for (float const sum : sums) {
      total += sum;
    }
    return std::bit_cast<std::uint32_t>(total);
  };
  std::vector<float> serial(JobSystem::rangeCount(count, grain), 0.0f);
  for (std::size_t first = 0; first < count; first += grain) {
    float sum = 0.0f;
    for (std::size_t i = first; i < std::min(count, first + grain); ++i) {
      sum += valueAt(i);
    }
    serial[first / grain] = sum;
  }
  std::uint32_t const reference = combine(serial);

  for (unsigned workers : {0u, 1u, 2u, 4u, 16u}) {
    JobSystem pool(workers);
    std::vector<float> sums(JobSystem::rangeCount(count, grain), 0.0f);
    pool.parallelFor(count, grain, [&sums](std::size_t first, std::size_t last) noexcept {
      float sum = 0.0f;
      for (std::size_t i = first; i < last; ++i) {
        sum += valueAt(i);
      }
      sums[first / grain] = sum;
    });
    INFO("workers " << workers);
    CHECK(combine(sums) == reference);
  }

  // And the check can fail: other pieces give another float sum (this is what a thread-count-dependent cut would do).
  std::vector<float> other(JobSystem::rangeCount(count, 331), 0.0f);
  for (std::size_t first = 0; first < count; first += 331) {
    float sum = 0.0f;
    for (std::size_t i = first; i < std::min(count, first + 331); ++i) {
      sum += valueAt(i);
    }
    other[first / 331] = sum;
  }
  CHECK(combine(other) != reference);
}

TEST_CASE("parallel_for_runs_its_pieces_on_several_threads_at_once") {
  JobSystem pool(3);
  std::atomic<int> entered{0};
  std::atomic<int> sawAll{0};
  // Each of the three pieces waits until all three have started, which only happens if three threads run them at
  // the same time: the calling thread and two of the workers.
  pool.parallelFor(3, 1, [&entered, &sawAll](std::size_t, std::size_t) noexcept {
    entered.fetch_add(1);
    if (waitUntil([&entered] { return entered.load() == 3; }, std::chrono::seconds(10))) {
      sawAll.fetch_add(1);
    }
  });
  CHECK(sawAll == 3);
}

TEST_CASE("a_job_can_run_a_parallel_for_even_on_a_pool_with_one_worker_or_none") {
  for (unsigned workers : {0u, 1u, 2u}) {
    JobSystem pool(workers);
    std::atomic<std::uint64_t> total{0};
    JobGroup group;
    // More outer jobs than workers, each starting work of its own and waiting for it.
    for (int job = 0; job < 8; ++job) {
      pool.submit(group, [&pool, &total]() noexcept {
        pool.parallelFor(10000, 100, [&total](std::size_t first, std::size_t last) noexcept {
          std::uint64_t sum = 0;
          for (std::size_t i = first; i < last; ++i) {
            sum += i;
          }
          total.fetch_add(sum);
        });
      });
    }
    pool.wait(group);
    INFO("workers " << workers);
    CHECK(total == 8ull * (10000ull * 9999ull / 2ull));
  }
}

TEST_CASE("a_parallel_for_inside_a_parallel_for_finishes") {
  for (unsigned workers : {0u, 1u, 3u}) {
    JobSystem pool(workers);
    std::atomic<std::uint64_t> total{0};
    pool.parallelFor(20, 1, [&pool, &total](std::size_t, std::size_t) noexcept {
      pool.parallelFor(500, 10, [&total](std::size_t first, std::size_t last) noexcept {
        total.fetch_add(last - first);
      });
    });
    INFO("workers " << workers);
    CHECK(total == 20ull * 500ull);
  }
}

TEST_CASE("a_wait_does_not_deadlock_when_every_worker_is_waiting_for_jobs_only_they_can_run") {
  JobSystem pool(2);
  std::atomic<int> ran{0};
  JobGroup outer;
  for (int i = 0; i < 2; ++i) {
    // Each of the two workers takes one of these and waits for its children, with no worker left over to run them.
    pool.submit(outer, [&pool, &ran]() noexcept {
      JobGroup children;
      for (int child = 0; child < 4; ++child) {
        pool.submit(children, [&ran]() noexcept { ran.fetch_add(1); });
      }
      pool.wait(children);
    });
  }
  pool.wait(outer);
  CHECK(ran == 8);
}

TEST_CASE("a_sleeping_waiter_wakes_for_a_job_of_its_group_submitted_after_it_went_to_sleep") {
  Gate gate;
  std::atomic<bool> helperRan{false};
  std::thread::id helperThread;
  JobSystem pool(1);
  GateGuard guard{gate};
  JobGroup group;
  // The only worker takes this and holds it, so the group is not done and nothing else can run it.
  pool.submit(group, [&gate]() noexcept { gate.hold(); });
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() == 1; }));

  std::jthread submitter([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // long enough for the waiter to be asleep
    pool.submit(group, [&] () noexcept {
      helperThread = std::this_thread::get_id();
      helperRan.store(true);
    });
    // The worker is still held, so only the waiter can run it. Release it if the waiter did not wake.
    waitUntil([&helperRan] { return helperRan.load(); }, std::chrono::seconds(10));
    gate.release();
  });
  pool.wait(group);
  CHECK(helperRan);
  CHECK(helperThread == std::this_thread::get_id()); // run by the woken waiter, not by the held worker
}

TEST_CASE("a_sleeping_waiter_wakes_when_the_last_job_of_its_group_finishes") {
  Gate gate;
  JobSystem pool(1);
  GateGuard guard{gate};
  JobGroup group;
  pool.submit(group, [&gate]() noexcept { gate.hold(); });
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() == 1; }));
  std::jthread opener([&gate] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    gate.release();
  });
  pool.wait(group); // asleep by then; the job ends on the worker
  CHECK(group.isDone());
}

TEST_CASE("a_jobs_captures_are_destroyed_before_the_wait_returns") {
  JobSystem pool(4);
  for (int round = 0; round < 500; ++round) {
    std::atomic<int> destroyed{0};
    JobGroup group;
    for (int i = 0; i < 8; ++i) {
      pool.submit(group, [guard = DropCounter(destroyed)]() noexcept { (void)guard; });
    }
    pool.wait(group);
    // A thread that waited may destroy whatever a job's captures referred to: they have to be gone by now.
    REQUIRE(destroyed == 8);
  }
}

TEST_CASE("many_threads_submitting_and_waiting_at_once") {
  JobSystem pool(4);
  std::atomic<std::uint64_t> total{0};
  constexpr int submitters = 4;
  constexpr int perThread = 5000;
  {
    std::vector<std::jthread> threads;
    for (int t = 0; t < submitters; ++t) {
      threads.emplace_back([&pool, &total] {
        JobGroup group;
        for (int i = 0; i < perThread; ++i) {
          pool.submit(group, [&total, i]() noexcept { total.fetch_add(static_cast<std::uint64_t>(i)); },
                      static_cast<Priority>(i % 3));
        }
        pool.wait(group);
      });
    }
  }
  CHECK(total == submitters * (static_cast<std::uint64_t>(perThread) * (perThread - 1) / 2));
}

TEST_CASE("destroying_the_pool_drops_queued_jobs_finishes_running_ones_and_refuses_new_ones") {
  constexpr int queuedJobs = 10;
  std::atomic<int> dropped{0};
  std::atomic<int> ran{0};
  std::atomic<int> refusedRan{0};
  std::atomic<bool> started{false};
  JobGroup group;
  auto pool = std::make_unique<JobSystem>(1);
  JobSystem *const raw = pool.get();
  // The only worker runs this until the pool is being destroyed, which it sees by the queued jobs being dropped.
  raw->submit([&]() noexcept {
    started.store(true);
    waitUntil([&dropped] { return dropped.load() >= queuedJobs; });
    // A job that still runs when the pool is going away may submit more: those are dropped as well.
    raw->submit(group, [guard = DropCounter(dropped), &refusedRan]() noexcept { refusedRan.fetch_add(1); });
  });
  REQUIRE(waitUntil([&started] { return started.load(); }));
  for (int i = 0; i < queuedJobs; ++i) {
    raw->submit(group, [guard = DropCounter(dropped), &ran]() noexcept { ran.fetch_add(1); });
  }
  pool.reset(); // waits for the running job, which waits for the drops
  CHECK(ran == 0);
  CHECK(refusedRan == 0);
  CHECK(dropped == queuedJobs + 1);
  CHECK(group.isDone()); // a dropped job counts as finished, or the group could never be destroyed
}

TEST_CASE("the_statistics_count_jobs_by_label_and_the_queue_by_priority") {
  CHECK(JobSystem::recommendedWorkerCount() >= 1);
  CHECK(JobSystem::recommendedWorkerCount() <= 12);

  JobSystem pool(2);
  std::latch finished(150);
  for (int i = 0; i < 100; ++i) {
    pool.submit([&finished]() noexcept { finished.count_down(); }, Priority::Normal, "alpha");
  }
  for (int i = 0; i < 50; ++i) {
    pool.submit([&finished]() noexcept { finished.count_down(); }, Priority::Background, "beta");
  }
  REQUIRE(waitUntil([&finished] { return finished.try_wait(); }));

  auto const kindFinished = [](JobSystem::Stats const &stats, std::string_view label) {
    for (JobSystem::Stats::Kind const &kind : stats.kinds) {
      if (kind.label == label) {
        return kind.finished;
      }
    }
    return std::uint64_t{0};
  };
  // A job is counted just after its body returns, so the numbers settle a moment after the last body ran. (A
  // sample reads the workers one after another while they run, so one taken during the settling can be a job off
  // between its parts: once the labels add up, every job is completely counted, and a new sample is exact.)
  REQUIRE(waitUntil([&] {
    JobSystem::Stats const sample = pool.sampleStats();
    return kindFinished(sample, "alpha") == 100 && kindFinished(sample, "beta") == 50;
  }));
  JobSystem::Stats const stats = pool.sampleStats();
  std::uint64_t byWorkers = 0;
  for (JobSystem::Stats::Worker const &worker : stats.workers) {
    byWorkers += worker.jobsFinished;
  }
  CHECK(stats.workers.size() == 2);
  CHECK(byWorkers == 150);
  CHECK(stats.queued == std::array<std::size_t, 3>{0, 0, 0});

  // The calling thread's share of a parallelFor is counted under its label too (a pool of none: all of it).
  JobSystem none(0);
  none.parallelFor(1000, 100, [](std::size_t, std::size_t) noexcept {}, Priority::Normal, "pieces");
  CHECK(kindFinished(none.sampleStats(), "pieces") >= 1);
}

TEST_CASE("a_random_mix_of_nested_work_from_several_threads_adds_up") {
  JobSystem pool(3);
  std::atomic<std::uint64_t> total{0};

  // One thread's run: a seeded sequence of the ways to use the pool, nested and mixed. It returns what the
  // pool must have added to `total` for it.
  auto const program = [&pool, &total](std::uint64_t seed) {
    std::mt19937_64 random(seed);
    std::uint64_t expected = 0;
    for (int step = 0; step < 150; ++step) {
      auto const priority = static_cast<Priority>(random() % 3);
      switch (random() % 4) {
      case 0: { // a parallelFor adding its indices
        std::size_t const count = random() % 3000;
        std::size_t const grain = 1 + random() % 200;
        pool.parallelFor(count, grain, [&total](std::size_t first, std::size_t last) noexcept {
          std::uint64_t sum = 0;
          for (std::size_t i = first; i < last; ++i) {
            sum += i;
          }
          total.fetch_add(sum);
        }, priority);
        expected += count == 0 ? 0 : static_cast<std::uint64_t>(count) * (count - 1) / 2;
        break;
      }
      case 1: { // a batch of jobs
        std::uint64_t const jobCount = random() % 40;
        JobGroup group;
        for (std::uint64_t i = 0; i < jobCount; ++i) {
          pool.submit(group, [&total, i]() noexcept { total.fetch_add(i); }, priority);
          expected += i;
        }
        pool.wait(group);
        break;
      }
      case 2: { // a batch of jobs that each run a parallelFor
        JobGroup group;
        std::uint64_t const jobCount = random() % 6;
        for (std::uint64_t i = 0; i < jobCount; ++i) {
          pool.submit(group, [&pool, &total, i]() noexcept {
            pool.parallelFor(300, 30, [&total](std::size_t first, std::size_t last) noexcept {
              total.fetch_add(last - first);
            });
            total.fetch_add(i);
          }, priority);
          expected += 300 + i;
        }
        pool.wait(group);
        break;
      }
      default: { // a job that submits a child to its own group and waits for a group of its own
        JobGroup group;
        pool.submit(group, [&pool, &group, &total]() noexcept {
          pool.submit(group, [&total]() noexcept { total.fetch_add(1); });
          JobGroup inner;
          pool.submit(inner, [&total]() noexcept { total.fetch_add(2); });
          pool.wait(inner);
        }, priority);
        expected += 3;
        pool.wait(group);
        break;
      }
      }
    }
    return expected;
  };

  std::array<std::uint64_t, 3> expected{};
  {
    std::vector<std::jthread> threads;
    for (std::size_t t = 0; t < expected.size(); ++t) {
      threads.emplace_back([&program, &expected, t] { expected[t] = program(0xA11CE + t); });
    }
  }
  CHECK(total == expected[0] + expected[1] + expected[2]);
}

// ---- cancellation (Docs/adr/007-task-graph-and-budgets.md, C)

TEST_CASE("cancelling_a_group_skips_the_jobs_that_have_not_started_and_lets_the_one_that_runs_finish") {
  constexpr int queuedJobs = 6;
  Gate gate;
  JobSystem pool(1);
  GateGuard guard{gate};
  JobGroup group;
  std::atomic<int> ran{0};
  std::atomic<int> destroyed{0};
  std::atomic<bool> runningFinished{false};
  pool.submit(group, [&gate, &runningFinished]() noexcept {
    gate.hold();
    runningFinished.store(true);
  });
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() == 1; })); // the only worker is in the first job
  for (int i = 0; i < queuedJobs; ++i) {
    pool.submit(group, [&ran, guard = DropCounter(destroyed)]() noexcept { ran.fetch_add(1); }, Priority::Normal, "cancel.queued");
  }
  std::uint64_t const skippedBefore = pool.sampleStats().skipped;

  CHECK_FALSE(group.cancelled());
  group.cancel();
  CHECK(group.cancelled());
  CHECK(runningFinished == false); // asking does not interrupt a job that is running
  gate.release();
  pool.wait(group);

  CHECK(runningFinished == true);
  CHECK(ran == 0);
  CHECK(destroyed == queuedJobs); // the captures of a skipped job are gone before the wait returns, as for one that ran
  CHECK(pool.sampleStats().skipped - skippedBefore == queuedJobs);
  CHECK_FALSE(group.cancelled()); // the wait that returned cleared the request
}

TEST_CASE("jobs_given_to_a_cancelled_group_are_skipped_too_and_the_group_works_again_after_the_wait") {
  JobSystem pool(0); // everything runs on the waiting thread, so the order is not left to a scheduler
  JobGroup group;
  std::atomic<int> ran{0};
  group.cancel();
  for (int i = 0; i < 5; ++i) {
    pool.submit(group, [&ran]() noexcept { ran.fetch_add(1); });
  }
  pool.wait(group);
  CHECK(ran == 0);
  CHECK(pool.sampleStats().skipped == 5);
  CHECK_FALSE(group.cancelled());

  for (int i = 0; i < 5; ++i) {
    pool.submit(group, [&ran]() noexcept { ran.fetch_add(1); });
  }
  pool.wait(group);
  CHECK(ran == 5);
  CHECK(pool.sampleStats().skipped == 5);
}

TEST_CASE("cancelling_a_group_leaves_the_groups_beside_it_alone") {
  JobSystem pool(0);
  JobGroup doomed;
  JobGroup spared;
  std::atomic<int> doomedRan{0};
  std::atomic<int> sparedRan{0};
  for (int i = 0; i < 4; ++i) {
    pool.submit(doomed, [&doomedRan]() noexcept { doomedRan.fetch_add(1); });
    pool.submit(spared, [&sparedRan]() noexcept { sparedRan.fetch_add(1); });
  }
  doomed.cancel();
  pool.wait(spared);
  CHECK(sparedRan == 4);
  CHECK(doomedRan == 0); // not run by the other wait either: whoever takes a job of that group skips it
  pool.wait(doomed);
  CHECK(doomedRan == 0);
  CHECK(pool.sampleStats().skipped == 4);
}

TEST_CASE("a_skipped_job_is_not_counted_as_finished_under_its_label") {
  JobSystem pool(0);
  JobGroup group;
  group.cancel();
  pool.submit(group, []() noexcept {}, Priority::Normal, "cancel.never_counted");
  pool.wait(group);
  for (JobSystem::Stats::Kind const &kind : pool.sampleStats().kinds) {
    CHECK_MESSAGE(std::string_view(kind.label) != "cancel.never_counted", "a skipped job was counted as finished");
  }
  CHECK(pool.sampleStats().skipped == 1);
}

TEST_CASE("a_job_that_polls_its_group_can_stop_early_when_it_is_cancelled") {
  Gate gate;
  JobSystem pool(1);
  GateGuard guard{gate};
  JobGroup group;
  std::atomic<int> pieces{0};
  pool.submit(group, [&]() noexcept {
    // A long job: it looks at the request between its pieces, as the docs say a long job may.
    for (int piece = 0; piece < 1000000 && !group.cancelled(); ++piece) {
      pieces.fetch_add(1);
      gate.arrived.fetch_add(1);
      std::this_thread::yield();
    }
  });
  REQUIRE(waitUntil([&gate] { return gate.arrived.load() >= 3; }));
  group.cancel();
  pool.wait(group);
  CHECK(pieces >= 3);
  CHECK(pieces < 1000000);
}
