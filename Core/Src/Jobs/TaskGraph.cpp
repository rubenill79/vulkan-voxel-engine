#include "Jobs/TaskGraph.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

#include "Assert/Assert.hpp"
#include "Math/Hash.hpp"
#include "Profiler/Profiler.hpp"

namespace jobs {

namespace {

// What the keys of the graph are hashed with, so that they differ from a hash of the same bytes made for another use.
constexpr std::uint64_t keySeed = 0x6a6f627367726170ull;

// What the compile step remembers about one resource while it walks the nodes in order.
struct KeyState {
  std::uint32_t lastWriter = TaskId::invalid;
  // The nodes that read it since that write.
  std::vector<std::uint32_t> readers;
};

} // namespace

ResourceKey resourceKey(std::string_view name) noexcept { return math::hashBytes(name.data(), name.size(), keySeed); }

TaskGraph::TaskGraph() = default;

TaskGraph::~TaskGraph() { ENGINE_ASSERT(!running_.load(), "a TaskGraph was destroyed while it was running"); }

TaskId TaskGraph::add(char const *label, JobSystem::Job job, Priority priority, std::initializer_list<Access> accesses) {
  return add(label, std::move(job), priority, std::span<Access const>(accesses.begin(), accesses.size()));
}

TaskId TaskGraph::add(char const *label, JobSystem::Job job, Priority priority, std::span<Access const> accesses) {
  ENGINE_ASSERT(!running_.load(), "a node was added to a TaskGraph that is running");
  ENGINE_CHECK(static_cast<bool>(job), "a task graph node needs a job to run");
  if (!job) {
    return {};
  }
  Node node;
  node.label = label;
  node.job = std::move(job);
  node.priority = priority;

  // One entry for each resource, a write kept over a read.
  node.accesses.assign(accesses.begin(), accesses.end());
  std::ranges::sort(node.accesses, {}, &Access::key);
  auto kept = node.accesses.begin();
  for (auto it = node.accesses.begin(); it != node.accesses.end();) {
    Access combined = *it++;
    while (it != node.accesses.end() && it->key == combined.key) {
      if (it->mode == AccessMode::Write) {
        combined.mode = AccessMode::Write;
      }
      ++it;
    }
    *kept++ = combined;
  }
  node.accesses.erase(kept, node.accesses.end());

  nodes_.push_back(std::move(node));
  compiled_ = false;
  return TaskId{static_cast<std::uint32_t>(nodes_.size() - 1)};
}

void TaskGraph::after(TaskId later, TaskId earlier) {
  ENGINE_ASSERT(!running_.load(), "an edge was added to a TaskGraph that is running");
  // An id of nothing is the largest number, so it fails both comparisons.
  bool const valid = earlier.index < later.index && later.index < nodes_.size();
  ENGINE_CHECK(valid, "a task graph edge must go from a node to one added after it");
  if (!valid) {
    return;
  }
  explicitEdges_.emplace_back(earlier.index, later.index);
  compiled_ = false;
}

void TaskGraph::compile() {
  ENGINE_ASSERT(!running_.load(), "a TaskGraph that is running was compiled");
  buildPlan();
}

void TaskGraph::buildPlan() {
  if (compiled_) {
    return;
  }
  auto const count = static_cast<std::uint32_t>(nodes_.size());

  // For each node, the earlier nodes it has to wait for: the data edges in one pass in declaration order, then the
  // explicit ones.
  std::vector<std::vector<std::uint32_t>> waitsFor(count);
  std::unordered_map<ResourceKey, KeyState> keys;
  for (std::uint32_t i = 0; i < count; ++i) {
    for (Access const &access : nodes_[i].accesses) {
      KeyState &state = keys[access.key];
      if (state.lastWriter != TaskId::invalid) {
        waitsFor[i].push_back(state.lastWriter);
      }
      if (access.mode == AccessMode::Write) {
        waitsFor[i].insert(waitsFor[i].end(), state.readers.begin(), state.readers.end());
        state.readers.clear();
        state.lastWriter = i;
      } else {
        state.readers.push_back(i);
      }
    }
  }
  for (auto const &[earlier, later] : explicitEdges_) {
    waitsFor[later].push_back(earlier);
  }

  predecessorOffsets_.assign(count + 1, 0);
  predecessors_.clear();
  std::vector<std::uint32_t> successorCounts(count, 0);
  for (std::uint32_t i = 0; i < count; ++i) {
    std::vector<std::uint32_t> &list = waitsFor[i];
    std::ranges::sort(list);
    list.erase(std::ranges::unique(list).begin(), list.end());
    predecessors_.insert(predecessors_.end(), list.begin(), list.end());
    predecessorOffsets_[i + 1] = static_cast<std::uint32_t>(predecessors_.size());
    for (std::uint32_t earlier : list) {
      ++successorCounts[earlier];
    }
  }

  // The same edges seen from the other side. Filled in order of the later node, so each node's list comes out sorted.
  successorOffsets_.assign(count + 1, 0);
  for (std::uint32_t i = 0; i < count; ++i) {
    successorOffsets_[i + 1] = successorOffsets_[i] + successorCounts[i];
  }
  successors_.assign(predecessors_.size(), 0);
  std::vector<std::uint32_t> cursor(successorOffsets_.begin(), successorOffsets_.end() - 1);
  for (std::uint32_t i = 0; i < count; ++i) {
    for (std::uint32_t at = predecessorOffsets_[i]; at < predecessorOffsets_[i + 1]; ++at) {
      successors_[cursor[predecessors_[at]]++] = i;
    }
  }

  remaining_ = std::make_unique<std::atomic<std::uint32_t>[]>(count);
  compiled_ = true;
}

RunResult TaskGraph::run(JobSystem &jobs) {
  bool expected = false;
  if (!running_.compare_exchange_strong(expected, true)) {
    ENGINE_CHECK(false, "a TaskGraph was run while it was already running");
    return {};
  }
  buildPlan();
  ENGINE_ZONE("jobs.graph");
  auto const count = static_cast<std::uint32_t>(nodes_.size());
  for (std::uint32_t i = 0; i < count; ++i) {
    remaining_[i].store(predecessorOffsets_[i + 1] - predecessorOffsets_[i], std::memory_order_relaxed);
  }
  executed_.store(0, std::memory_order_relaxed);
  cancelled_.store(false, std::memory_order_relaxed);
  jobs_ = &jobs;

  // The nodes that wait for nothing; the others are submitted by the last of their predecessors to finish. (All the counts
  // are set above, before any node can run.)
  for (std::uint32_t i = 0; i < count; ++i) {
    if (predecessorOffsets_[i + 1] == predecessorOffsets_[i]) {
      submitNode(i);
    }
  }
  jobs.wait(group_);

  // When nothing cancelled, every node ran; when something did, the ones that did not run are the skipped ones, whether they
  // were queued, waiting for a predecessor or never submitted.
  RunResult result;
  result.executed = executed_.load(std::memory_order_relaxed);
  result.skipped = nodes_.size() - result.executed;
  result.cancelled = cancelled_.load(std::memory_order_relaxed);
  jobs_ = nullptr;
  running_.store(false, std::memory_order_release);
  return result;
}

char const *TaskGraph::label(TaskId id) const {
  ENGINE_CHECK(id.index < nodes_.size(), "label() was given a node that is not in the graph");
  return id.index < nodes_.size() ? nodes_[id.index].label : nullptr;
}

std::vector<TaskId> TaskGraph::predecessors(TaskId id) const {
  ENGINE_CHECK(compiled_, "predecessors() needs a compiled graph");
  ENGINE_CHECK(id.index < nodes_.size(), "predecessors() was given a node that is not in the graph");
  std::vector<TaskId> list;
  if (!compiled_ || id.index >= nodes_.size()) {
    return list;
  }
  for (std::uint32_t at = predecessorOffsets_[id.index]; at < predecessorOffsets_[id.index + 1]; ++at) {
    list.push_back(TaskId{predecessors_[at]});
  }
  return list;
}

void TaskGraph::submitNode(std::uint32_t index) {
  if (cancelled_.load(std::memory_order_relaxed)) {
    return; // nobody will run it, and the run completes when the jobs already submitted have
  }
  Node const &node = nodes_[index];
  jobs_->submit(group_, JobSystem::Job([this, index]() noexcept { runNode(index); }), node.priority, node.label);
}

void TaskGraph::runNode(std::uint32_t index) noexcept {
  if (cancelled_.load(std::memory_order_relaxed)) {
    return; // a cancelled run does not walk the graph any further: its successors are not counted down or submitted
  }
  nodes_[index].job();
  executed_.fetch_add(1, std::memory_order_relaxed);
  // The last predecessor to finish makes a successor ready (acquire and release: what every predecessor wrote is visible to it).
  for (std::uint32_t at = successorOffsets_[index]; at < successorOffsets_[index + 1]; ++at) {
    std::uint32_t const next = successors_[at];
    if (remaining_[next].fetch_sub(1, std::memory_order_acq_rel) == 1) {
      submitNode(next);
    }
  }
}

} // namespace jobs
