#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Jobs/JobSystem.hpp"
#include "Jobs/TaskGraph.hpp"

using jobs::Access;
using jobs::AccessMode;
using jobs::JobSystem;
using jobs::Priority;
using jobs::resourceKey;
using jobs::RunResult;
using jobs::TaskGraph;
using jobs::TaskId;

namespace {

std::atomic<int> reportedFailures{0};
void countFailure(assertion::Failure const &) { reportedFailures.fetch_add(1); }

// A test that waits for something that never happens must fail, not hang the whole run.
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

std::uint64_t mix(std::uint64_t x) noexcept { // splitmix64: the same numbers everywhere, unlike a library's engine
  x += 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

auto const nothing = []() noexcept {};

// The nodes of a graph a test built, as ids in the order they were added.
std::vector<TaskId> ids(std::initializer_list<std::uint32_t> indices) {
  std::vector<TaskId> list;
  for (std::uint32_t index : indices) {
    list.push_back(TaskId{index});
  }
  return list;
}

} // namespace

// ---- the keys

TEST_CASE("a_resource_key_is_the_same_everywhere_and_differs_with_the_name") {
  CHECK(resourceKey("test.graph.a") == resourceKey("test.graph.a"));
  CHECK(resourceKey("test.graph.a") != resourceKey("test.graph.b"));
  CHECK(resourceKey("") != resourceKey("a"));
  // Pinned: a key is made the same on every machine, and a graph built from names keeps its edges from one build to the next
  // (this code's own output, xxHash64 with the graph's seed: a golden, not a proof).
  CHECK(resourceKey("chunk.blocks") == 0xe1ea1c2a5274edc8ull);
}

// ---- the edges

TEST_CASE("the_edges_come_from_the_declared_reads_and_writes_in_the_order_the_nodes_were_added") {
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  auto const b = resourceKey("test.graph.b");
  TaskId const w1 = graph.add("w1", nothing, Priority::Normal, {Access::write(a)});
  TaskId const r1 = graph.add("r1", nothing, Priority::Normal, {Access::read(a)});
  TaskId const r2 = graph.add("r2", nothing, Priority::Normal, {Access::read(a)});
  TaskId const w2 = graph.add("w2", nothing, Priority::Normal, {Access::write(a)});
  TaskId const r3 = graph.add("r3", nothing, Priority::Normal, {Access::read(a)});
  TaskId const other = graph.add("other", nothing, Priority::Normal, {Access::read(b)});
  TaskId const w3 = graph.add("w3", nothing, Priority::Normal, {Access::write(b)});
  TaskId const w4 = graph.add("w4", nothing, Priority::Normal, {Access::write(a), Access::write(b)});
  graph.compile();

  CHECK(graph.size() == 8);
  CHECK(graph.predecessors(w1).empty());
  CHECK(graph.predecessors(r1) == std::vector{w1});              // a read after a write
  CHECK(graph.predecessors(r2) == std::vector{w1});              // readers are not ordered among themselves
  CHECK(graph.predecessors(w2) == std::vector{w1, r1, r2});      // a write after the write and the reads since
  CHECK(graph.predecessors(r3) == std::vector{w2});              // not after the earlier write or reads: w2 already is
  CHECK(graph.predecessors(other).empty());                      // another resource, nothing to wait for
  CHECK(graph.predecessors(w3) == std::vector{other});
  CHECK(graph.predecessors(w4) == std::vector{w2, r3, w3});      // both of its resources, sorted by node
  CHECK(graph.edgeCount() == 1 + 1 + 3 + 1 + 1 + 3);
}

TEST_CASE("writes_to_one_resource_form_a_chain_and_a_read_between_them_is_the_only_thing_a_write_waits_for_besides_the_last_write") {
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  TaskId const w1 = graph.add("w1", nothing, Priority::Normal, {Access::write(a)});
  TaskId const w2 = graph.add("w2", nothing, Priority::Normal, {Access::write(a)});
  TaskId const w3 = graph.add("w3", nothing, Priority::Normal, {Access::write(a)});
  TaskId const r = graph.add("r", nothing, Priority::Normal, {Access::read(a)});
  TaskId const w4 = graph.add("w4", nothing, Priority::Normal, {Access::write(a)});
  graph.compile();
  CHECK(graph.predecessors(w1).empty());
  CHECK(graph.predecessors(w2) == std::vector{w1});
  CHECK(graph.predecessors(w3) == std::vector{w2});
  CHECK(graph.predecessors(r) == std::vector{w3});
  CHECK(graph.predecessors(w4) == std::vector{w3, r});
}

TEST_CASE("a_resource_named_twice_by_one_node_counts_once_and_a_write_wins_over_a_read") {
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  TaskId const w = graph.add("w", nothing, Priority::Normal, {Access::write(a)});
  TaskId const mixed = graph.add("mixed", nothing, Priority::Normal, {Access::read(a), Access::write(a), Access::read(a)});
  TaskId const twice = graph.add("twice", nothing, Priority::Normal, {Access::read(a), Access::read(a)});
  TaskId const reader = graph.add("reader", nothing, Priority::Normal, {Access::read(a)});
  graph.compile();
  CHECK(graph.predecessors(mixed) == std::vector{w});
  CHECK(graph.predecessors(twice) == std::vector{mixed}); // `mixed` is a writer, though it also said read
  CHECK(graph.predecessors(reader) == std::vector{mixed});
  CHECK(graph.edgeCount() == 3);
}

TEST_CASE("accesses_built_at_run_time_work_like_a_written_out_list") {
  auto const a = resourceKey("test.graph.a");
  std::vector<Access> const accesses{Access::read(a)};
  TaskGraph graph;
  TaskId const w = graph.add("w", nothing, Priority::Normal, {Access::write(a)});
  TaskId const r = graph.add("r", nothing, Priority::Normal, std::span<Access const>(accesses));
  graph.compile();
  CHECK(graph.predecessors(r) == std::vector{w});
}

TEST_CASE("an_edge_that_is_not_about_data_is_added_with_after_and_counts_once_however_often_it_is_said") {
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  TaskId const n0 = graph.add("n0", nothing);
  TaskId const n1 = graph.add("n1", nothing);
  TaskId const n2 = graph.add("n2", nothing, Priority::Normal, {Access::write(a)});
  TaskId const n3 = graph.add("n3", nothing, Priority::Normal, {Access::read(a)});
  graph.after(n2, n0);
  graph.after(n1, n0);
  graph.after(n2, n0); // again
  graph.after(n3, n2); // the same edge the data already makes
  graph.compile();
  CHECK(graph.predecessors(n0).empty());
  CHECK(graph.predecessors(n1) == std::vector{n0});
  CHECK(graph.predecessors(n2) == std::vector{n0});
  CHECK(graph.predecessors(n3) == std::vector{n2});
  CHECK(graph.edgeCount() == 3);
}

TEST_CASE("an_edge_added_after_a_compile_changes_the_plan_and_the_predecessors_come_sorted_and_once") {
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  TaskId const n0 = graph.add("n0", nothing);
  TaskId const n1 = graph.add("n1", nothing);
  TaskId const n2 = graph.add("n2", nothing, Priority::Normal, {Access::write(a)});
  TaskId const n3 = graph.add("n3", nothing, Priority::Normal, {Access::read(a)});
  graph.compile();
  CHECK(graph.predecessors(n3) == std::vector{n2});

  graph.after(n3, n0); // the plan made above is stale now
  graph.after(n3, n2); // the data already says this one
  graph.compile();
  // The data edge was found first and the explicit ones come after it in the work, but the list is in the order of addition
  // and holds each node once.
  CHECK(graph.predecessors(n3) == std::vector{n0, n2});
  CHECK(graph.predecessors(n1).empty());
  CHECK(graph.edgeCount() == 2);
}

TEST_CASE("an_edge_must_go_from_a_node_to_one_added_after_it_and_a_wrong_one_is_refused_and_not_added") {
  reportedFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  TaskGraph graph;
  TaskId const n0 = graph.add("n0", nothing);
  TaskId const n1 = graph.add("n1", nothing);

  graph.after(n0, n1);           // backwards
  graph.after(n1, n1);           // onto itself
  graph.after(TaskId{}, n0);     // from nothing
  graph.after(n1, TaskId{});     // to nothing
  graph.after(TaskId{7}, n0);    // a node that is not there
  graph.after(TaskId{2}, n0);    // the first number that is not a node
  CHECK(reportedFailures == 6);
  graph.after(n1, n0); // the right way round
  CHECK(reportedFailures == 6);

  graph.compile();
  CHECK(graph.edgeCount() == 1);
  CHECK(graph.predecessors(n0).empty());
  CHECK(graph.predecessors(n1) == std::vector{n0});
}

TEST_CASE("a_node_without_a_job_is_refused_and_leaves_no_trace") {
  reportedFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  TaskGraph graph;
  TaskId const refused = graph.add("empty", JobSystem::Job{});
  CHECK(reportedFailures == 1);
  CHECK_FALSE(refused.valid());
  CHECK(graph.size() == 0);
  TaskId const fine = graph.add("fine", nothing);
  CHECK(fine == TaskId{0});
  CHECK(std::string_view(graph.label(fine)) == "fine");
}

// ---- running

TEST_CASE("a_run_executes_every_node_once_and_after_all_of_its_predecessors_at_every_worker_count") {
  constexpr std::uint32_t count = 40;
  for (unsigned workers : {0u, 1u, 4u, 16u}) {
    INFO("workers " << workers);
    JobSystem pool(workers);
    std::atomic<int> clock{0};
    std::vector<std::atomic<int>> runs(count);
    std::vector<int> started(count, -1);
    std::vector<int> finished(count, -1);
    TaskGraph graph;
    for (std::uint32_t i = 0; i < count; ++i) {
      // Three resources, every node reads one and every third writes it.
      Access const access = i % 3 == 0 ? Access::write(resourceKey(std::format("test.graph.r{}", i % 3 + i % 2)))
                                       : Access::read(resourceKey(std::format("test.graph.r{}", i % 3 + i % 2)));
      graph.add("test.graph.ordered", [&, i]() noexcept {
        started[i] = clock.fetch_add(1);
        runs[i].fetch_add(1);
        finished[i] = clock.fetch_add(1);
      }, Priority::Normal, {access});
    }
    graph.compile();
    RunResult const result = graph.run(pool);
    CHECK(result.executed == count);
    CHECK(result.skipped == 0);
    CHECK_FALSE(result.cancelled);
    for (std::uint32_t i = 0; i < count; ++i) {
      CHECK(runs[i] == 1);
      for (TaskId pred : graph.predecessors(TaskId{i})) {
        CHECK_MESSAGE(finished[pred.index] < started[i], "node " << i << " started before node " << pred.index << " finished");
      }
    }
  }
}

TEST_CASE("an_empty_graph_runs_and_does_nothing") {
  JobSystem pool(2);
  TaskGraph graph;
  RunResult const result = graph.run(pool);
  CHECK(result.executed == 0);
  CHECK(result.skipped == 0);
  CHECK_FALSE(result.cancelled);
  CHECK(graph.edgeCount() == 0);
}

TEST_CASE("nodes_that_only_read_the_same_resource_run_together") {
  JobSystem pool(3); // three workers and the thread that waits: four can be inside at once
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  std::atomic<int> arrived{0};
  std::atomic<bool> timedOut{false};
  graph.add("test.graph.writer", nothing, Priority::Normal, {Access::write(a)});
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.reader", [&]() noexcept {
      arrived.fetch_add(1);
      // Each holds until all three are in: a graph that ran them one after another would time out here.
      if (!waitUntil([&arrived] { return arrived.load() == 3; })) {
        timedOut = true;
      }
    }, Priority::Normal, {Access::read(a)});
  }
  graph.run(pool);
  CHECK(arrived == 3);
  CHECK_FALSE(timedOut);
}

TEST_CASE("nodes_that_touch_different_resources_run_together") {
  JobSystem pool(3);
  TaskGraph graph;
  std::atomic<int> arrived{0};
  std::atomic<bool> timedOut{false};
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.independent", [&]() noexcept {
      arrived.fetch_add(1);
      if (!waitUntil([&arrived] { return arrived.load() == 3; })) {
        timedOut = true;
      }
    }, Priority::Normal, {Access::write(resourceKey(std::format("test.graph.own{}", i)))});
  }
  graph.run(pool);
  CHECK(arrived == 3);
  CHECK_FALSE(timedOut);
}

TEST_CASE("a_node_that_writes_is_never_inside_with_another_node_that_touches_the_resource") {
  JobSystem pool(4);
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  std::atomic<int> readers{0};
  std::atomic<int> writers{0};
  std::atomic<int> violations{0};
  auto const linger = [] {
    for (int i = 0; i < 300; ++i) {
      std::this_thread::yield();
    }
  };
  auto const reader = [&]() noexcept {
    readers.fetch_add(1);
    if (writers.load() != 0) {
      violations.fetch_add(1);
    }
    linger();
    readers.fetch_sub(1);
  };
  auto const writer = [&]() noexcept {
    writers.fetch_add(1);
    if (readers.load() != 0 || writers.load() != 1) {
      violations.fetch_add(1);
    }
    linger();
    writers.fetch_sub(1);
  };
  // writer, 3 readers, writer, writer, 3 readers, writer
  graph.add("test.graph.w", writer, Priority::Normal, {Access::write(a)});
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.r", reader, Priority::Normal, {Access::read(a)});
  }
  graph.add("test.graph.w", writer, Priority::Normal, {Access::write(a)});
  graph.add("test.graph.w", writer, Priority::Normal, {Access::write(a)});
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.r", reader, Priority::Normal, {Access::read(a)});
  }
  graph.add("test.graph.w", writer, Priority::Normal, {Access::write(a)});
  for (int round = 0; round < 20; ++round) {
    graph.run(pool);
  }
  CHECK(violations == 0);
  CHECK(readers == 0);
  CHECK(writers == 0);
}

TEST_CASE("what_a_node_wrote_is_seen_by_the_next_one_without_any_atomics_of_the_test") {
  // Plain integers: under ThreadSanitizer this fails unless the graph's edges are synchronization, and without it a lost
  // update shows as a wrong sum.
  constexpr int nodes = 1000;
  JobSystem pool(4);
  TaskGraph graph;
  int shared = 0;
  auto const a = resourceKey("test.graph.a");
  for (int i = 0; i < nodes; ++i) {
    graph.add("test.graph.increment", [&shared]() noexcept { ++shared; }, Priority::Normal, {Access::write(a)});
  }
  for (int round = 1; round <= 5; ++round) {
    graph.run(pool);
    CHECK(shared == round * nodes);
  }
}

TEST_CASE("a_graph_runs_again_with_the_same_plan_and_a_node_added_later_takes_part_in_the_next_run") {
  JobSystem pool(2);
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  std::atomic<int> first{0};
  std::atomic<int> second{0};
  std::atomic<int> late{0};
  graph.add("test.graph.first", [&first]() noexcept { first.fetch_add(1); }, Priority::Normal, {Access::write(a)});
  graph.add("test.graph.second", [&second]() noexcept { second.fetch_add(1); }, Priority::Normal, {Access::read(a)});
  for (int i = 0; i < 3; ++i) {
    CHECK(graph.run(pool).executed == 2);
  }
  CHECK(first == 3);
  CHECK(second == 3);
  CHECK(graph.edgeCount() == 1);

  TaskId const added = graph.add("test.graph.late", [&late]() noexcept { late.fetch_add(1); }, Priority::Normal,
                                 {Access::write(a)});
  CHECK(graph.run(pool).executed == 3);
  CHECK(late == 1);
  CHECK(graph.edgeCount() == 3); // after the write and the read
  graph.compile();
  CHECK(graph.predecessors(added) == ids({0, 1}));
}

TEST_CASE("a_node_may_run_a_parallel_for_even_on_a_pool_with_one_worker_or_none") {
  for (unsigned workers : {0u, 1u, 3u}) {
    INFO("workers " << workers);
    JobSystem pool(workers);
    TaskGraph graph;
    std::atomic<std::uint64_t> total{0};
    auto const a = resourceKey("test.graph.a");
    for (int node = 0; node < 4; ++node) {
      graph.add("test.graph.pieces", [&pool, &total]() noexcept {
        pool.parallelFor(1000, 50, [&total](std::size_t begin, std::size_t end) noexcept {
          std::uint64_t sum = 0;
          for (std::size_t i = begin; i < end; ++i) {
            sum += i;
          }
          total.fetch_add(sum);
        });
      }, Priority::Normal, {Access::write(a)});
    }
    graph.run(pool);
    CHECK(total == 4 * (std::uint64_t{1000} * 999 / 2));
  }
}

TEST_CASE("a_graph_that_is_run_from_inside_its_own_node_is_refused") {
  reportedFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  JobSystem pool(0);
  TaskGraph graph;
  RunResult inner;
  inner.executed = 99;
  graph.add("test.graph.reentrant", [&]() noexcept { inner = graph.run(pool); });
  RunResult const outer = graph.run(pool);
  CHECK(reportedFailures == 1);
  CHECK(inner.executed == 0);
  CHECK(outer.executed == 1);
}

TEST_CASE("the_statistics_count_a_nodes_runs_under_its_label") {
  JobSystem pool(2);
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.counted", nothing, Priority::Normal, {Access::read(a)});
  }
  graph.run(pool);
  graph.run(pool);
  auto const finished = [&pool] {
    for (JobSystem::Stats::Kind const &kind : pool.sampleStats().kinds) {
      if (std::string_view(kind.label) == "test.graph.counted") {
        return kind.finished;
      }
    }
    return std::uint64_t{0};
  };
  CHECK(waitUntil([&] { return finished() == 6; })); // counted just after the body returns, so it settles a moment later
}

// ---- cancellation

TEST_CASE("a_cancel_from_a_node_skips_the_nodes_that_have_not_started_and_the_run_still_completes") {
  for (unsigned workers : {0u, 4u}) {
    INFO("workers " << workers);
    JobSystem pool(workers);
    TaskGraph graph;
    auto const a = resourceKey("test.graph.a");
    std::atomic<int> ran{0};
    graph.add("test.graph.first", [&]() noexcept {
      ran.fetch_add(1);
      graph.cancel();
    }, Priority::Normal, {Access::write(a)});
    for (int i = 0; i < 4; ++i) {
      graph.add("test.graph.later", [&ran]() noexcept { ran.fetch_add(1); }, Priority::Normal, {Access::write(a)});
    }
    RunResult const result = graph.run(pool);
    CHECK(ran == 1);
    CHECK(result.executed == 1);
    CHECK(result.skipped == 4);
    CHECK(result.cancelled);

    // The nodes after the cancel were never queued, not queued and dropped: the pool saw no job under their label.
    auto const finishedUnder = [&pool](std::string_view label) {
      for (JobSystem::Stats::Kind const &kind : pool.sampleStats().kinds) {
        if (std::string_view(kind.label) == label) {
          return kind.finished;
        }
      }
      return std::uint64_t{0};
    };
    CHECK(waitUntil([&] { return finishedUnder("test.graph.first") == 1; }));
    CHECK(finishedUnder("test.graph.later") == 0);
  }
}

TEST_CASE("a_cancel_drops_the_nodes_that_are_already_queued_and_not_only_the_ones_that_wait_for_a_predecessor") {
  JobSystem pool(0); // run() queues every node with no predecessor before any runs, and the waiting thread runs them in that order
  TaskGraph graph;
  std::atomic<int> ran{0};
  graph.add("test.graph.canceller", [&]() noexcept {
    ran.fetch_add(1);
    graph.cancel();
  });
  for (int i = 0; i < 4; ++i) {
    graph.add("test.graph.queued", [&ran]() noexcept { ran.fetch_add(1); });
  }
  RunResult const result = graph.run(pool);
  CHECK(ran == 1);
  CHECK(result.executed == 1);
  CHECK(result.skipped == 4);
  CHECK(result.cancelled);
}

TEST_CASE("a_node_runs_at_the_priority_it_was_added_with") {
  JobSystem pool(0); // one thread runs them, so the order is the queue's: the most urgent first
  TaskGraph graph;
  std::vector<int> order;
  graph.add("test.graph.background", [&order]() noexcept { order.push_back(2); }, Priority::Background);
  graph.add("test.graph.normal", [&order]() noexcept { order.push_back(1); }, Priority::Normal);
  graph.add("test.graph.immediate", [&order]() noexcept { order.push_back(0); }, Priority::Immediate);
  graph.run(pool);
  CHECK(order == std::vector{0, 1, 2});
}

TEST_CASE("a_cancel_while_no_run_is_going_on_is_for_nothing_and_the_next_run_starts_clean") {
  JobSystem pool(2);
  TaskGraph graph;
  std::atomic<int> ran{0};
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.node", [&ran]() noexcept { ran.fetch_add(1); });
  }
  graph.cancel();
  RunResult const result = graph.run(pool);
  CHECK(result.executed == 3);
  CHECK(result.skipped == 0);
  CHECK_FALSE(result.cancelled);
  CHECK(ran == 3);
}

TEST_CASE("a_cancel_that_comes_when_every_node_has_started_skips_nothing_and_does_not_leak_into_the_next_run") {
  JobSystem pool(1);
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  std::atomic<int> ran{0};
  graph.add("test.graph.first", [&ran]() noexcept { ran.fetch_add(1); }, Priority::Normal, {Access::write(a)});
  graph.add("test.graph.last", [&]() noexcept {
    ran.fetch_add(1);
    graph.cancel();
  }, Priority::Normal, {Access::write(a)});
  RunResult const cancelled = graph.run(pool);
  CHECK(cancelled.executed == 2);
  CHECK(cancelled.skipped == 0);
  CHECK(cancelled.cancelled);

  ran = 0;
  RunResult const next = graph.run(pool); // the last node cancels again, but the first one ran before it
  CHECK(next.executed == 2);
  CHECK(ran == 2);
}

TEST_CASE("a_cancel_from_another_thread_while_a_node_runs_lets_it_finish_and_skips_what_follows") {
  JobSystem pool(2);
  TaskGraph graph;
  auto const a = resourceKey("test.graph.a");
  std::atomic<bool> inside{false};
  std::atomic<bool> go{false};
  std::atomic<bool> firstFinished{false};
  std::atomic<int> followers{0};
  graph.add("test.graph.slow", [&]() noexcept {
    inside = true;
    waitUntil([&go] { return go.load(); });
    firstFinished = true;
  }, Priority::Normal, {Access::write(a)});
  for (int i = 0; i < 3; ++i) {
    graph.add("test.graph.follower", [&followers]() noexcept { followers.fetch_add(1); }, Priority::Normal,
              {Access::write(a)});
  }
  RunResult result;
  {
    std::jthread canceller([&] {
      waitUntil([&inside] { return inside.load(); });
      graph.cancel();
      go = true;
    });
    result = graph.run(pool);
  }
  CHECK(firstFinished);
  CHECK(followers == 0);
  CHECK(result.executed == 1);
  CHECK(result.skipped == 3);
  CHECK(result.cancelled);
}

// ---- the property: any schedule gives the sequential result

namespace {

struct Touch {
  std::size_t resource = 0;
  AccessMode mode = AccessMode::Read;
};

struct RandomGraph {
  std::size_t resources = 0;
  std::vector<std::vector<Touch>> touches; // by node
};

RandomGraph makeRandomGraph(std::uint64_t seed) {
  std::uint64_t counter = 0;
  auto const next = [&](std::uint64_t bound) { return mix(seed * 0x10000 + counter++) % bound; };
  RandomGraph graph;
  std::size_t const nodes = 1 + next(80);
  graph.resources = 1 + next(10);
  graph.touches.resize(nodes);
  for (std::vector<Touch> &list : graph.touches) {
    std::size_t const count = next(4); // some nodes touch nothing
    for (std::size_t i = 0; i < count; ++i) {
      list.push_back(Touch{static_cast<std::size_t>(next(graph.resources)), next(3) == 0 ? AccessMode::Write : AccessMode::Read});
    }
  }
  return graph;
}

// What the nodes work on: each node reads what it touches, and writes what it declared as written, as a function of
// everything it read, so one node that ran too early or too late changes what every later one sees.
struct World {
  explicit World(RandomGraph const &graph) : values(graph.resources), seen(graph.touches.size()) { reset(); }

  void reset() {
    for (std::size_t i = 0; i < values.size(); ++i) {
      values[i].store(i + 1, std::memory_order_relaxed);
    }
    std::ranges::fill(seen, 0);
  }

  // Atomic with relaxed order: a graph that gets the order wrong then gives a wrong result without being a data race, so the
  // test can show the failure instead of the sanitizer stopping it. A graph that is right needs no more than this from them:
  // its edges are what carry the visibility.
  std::vector<std::atomic<std::uint64_t>> values;
  std::vector<std::uint64_t> seen; // one slot a node
};

void step(RandomGraph const &graph, World &world, std::size_t node) {
  std::uint64_t hash = mix(node);
  for (Touch const &touch : graph.touches[node]) {
    hash = mix(hash ^ world.values[touch.resource].load(std::memory_order_relaxed));
  }
  world.seen[node] = hash;
  for (Touch const &touch : graph.touches[node]) {
    if (touch.mode == AccessMode::Write) {
      world.values[touch.resource].store(mix(hash + touch.resource), std::memory_order_relaxed);
    }
  }
}

bool writes(std::vector<Touch> const &list, std::size_t resource) {
  return std::ranges::any_of(list, [&](Touch const &t) { return t.resource == resource && t.mode == AccessMode::Write; });
}
bool touches(std::vector<Touch> const &list, std::size_t resource) {
  return std::ranges::any_of(list, [&](Touch const &t) { return t.resource == resource; });
}
bool conflict(RandomGraph const &graph, std::size_t earlier, std::size_t later) {
  for (std::size_t resource = 0; resource < graph.resources; ++resource) {
    if (touches(graph.touches[earlier], resource) && touches(graph.touches[later], resource) &&
        (writes(graph.touches[earlier], resource) || writes(graph.touches[later], resource))) {
      return true;
    }
  }
  return false;
}

} // namespace

TEST_CASE("any_schedule_of_a_random_graph_gives_the_sequential_result_and_the_edges_order_exactly_the_conflicts") {
  std::array<std::unique_ptr<JobSystem>, 4> pools;
  constexpr std::array<unsigned, 4> workerCounts{0, 1, 4, 16};
  for (std::size_t i = 0; i < pools.size(); ++i) {
    pools[i] = std::make_unique<JobSystem>(workerCounts[i]);
  }
  std::vector<std::uint64_t> resourceKeys;
  for (std::size_t i = 0; i < 10; ++i) {
    resourceKeys.push_back(resourceKey(std::format("test.graph.property{}", i)));
  }

  std::size_t totalNodes = 0;
  std::size_t totalEdges = 0;
  constexpr std::uint64_t graphs = 60;
  for (std::uint64_t seed = 1; seed <= graphs; ++seed) {
    RandomGraph const random = makeRandomGraph(seed);
    std::size_t const nodes = random.touches.size();
    totalNodes += nodes;

    World world(random);
    TaskGraph graph;
    for (std::size_t node = 0; node < nodes; ++node) {
      std::vector<Access> accesses;
      for (Touch const &touch : random.touches[node]) {
        accesses.push_back(Access{resourceKeys[touch.resource], touch.mode});
      }
      graph.add("test.graph.property", [&random, &world, node]() noexcept { step(random, world, node); },
                static_cast<Priority>(node % 3), std::span<Access const>(accesses));
    }
    graph.compile();
    totalEdges += graph.edgeCount();

    // The edges: they all go forward, and what they order, transitively, is exactly what conflicts: no pair that conflicts is
    // left free (that would be a race), and no pair that does not is held back (that would be lost parallelism).
    std::vector<std::bitset<128>> ordered(nodes);
    std::vector<std::bitset<128>> mustOrder(nodes);
    for (std::size_t later = 0; later < nodes; ++later) {
      for (TaskId pred : graph.predecessors(TaskId{static_cast<std::uint32_t>(later)})) {
        REQUIRE(pred.index < later);
        ordered[later] |= ordered[pred.index];
        ordered[later].set(pred.index);
      }
      for (std::size_t earlier = 0; earlier < later; ++earlier) {
        if (conflict(random, earlier, later)) {
          mustOrder[later] |= mustOrder[earlier];
          mustOrder[later].set(earlier);
        }
      }
      CHECK_MESSAGE(ordered[later] == mustOrder[later], "seed " << seed << ", node " << later);
    }

    // The result: the nodes in the order they were added, one after another, on this thread.
    World reference(random);
    for (std::size_t node = 0; node < nodes; ++node) {
      step(random, reference, node);
    }

    for (std::size_t p = 0; p < pools.size(); ++p) {
      for (int round = 0; round < 3; ++round) {
        world.reset();
        RunResult const result = graph.run(*pools[p]);
        REQUIRE(result.executed == nodes);
        bool same = world.seen == reference.seen;
        for (std::size_t resource = 0; resource < random.resources; ++resource) {
          same = same && world.values[resource].load() == reference.values[resource].load();
        }
        CHECK_MESSAGE(same, "seed " << seed << ", " << workerCounts[p] << " workers, round " << round);
      }
    }
  }
  // The graphs are not all trivial: there are nodes, and edges between some of them.
  CHECK(totalNodes > 1000);
  CHECK(totalEdges > 500);
}

TEST_CASE("control_a_node_that_touches_what_it_did_not_declare_gives_a_result_the_comparison_can_tell_apart") {
  // The reference: node 0 sets x to 1 and node 1 reads it, so node 1 sees 1.
  constexpr int reference = 1;

  // Declared: the graph orders them, and node 1 sees 1 at every worker count, every time.
  for (unsigned workers : {0u, 1u, 4u}) {
    JobSystem pool(workers);
    for (int round = 0; round < 30; ++round) {
      std::atomic<int> x{0};
      std::atomic<int> seen{-1};
      auto const key = resourceKey("test.graph.x");
      TaskGraph graph;
      graph.add("test.graph.set", [&x]() noexcept { x.store(1); }, Priority::Normal, {Access::write(key)});
      graph.add("test.graph.read", [&x, &seen]() noexcept { seen.store(x.load()); }, Priority::Normal, {Access::read(key)});
      graph.run(pool);
      CHECK(seen == reference);
    }
  }

  // Lying: the same two nodes with nothing declared. Node 0 waits until node 1 has read, which makes the order the opposite
  // one for certain (the graph has no edge, so both can be running; with 2 workers and the waiting thread they are).
  JobSystem pool(2);
  std::atomic<int> x{0};
  std::atomic<int> seen{-1};
  std::atomic<bool> read{false};
  TaskGraph graph;
  graph.add("test.graph.set", [&]() noexcept {
    waitUntil([&read] { return read.load(); });
    x.store(1);
  });
  graph.add("test.graph.read", [&]() noexcept {
    seen.store(x.load());
    read = true;
  });
  graph.run(pool);
  CHECK(seen == 0);
  CHECK(seen != reference);
}
