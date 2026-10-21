#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "Jobs/JobSystem.hpp"

namespace jobs {

/**
 * @brief What a node of a TaskGraph reads or writes, as a number the caller makes: the hash of a name (`resourceKey`), of a
 * component type, of a buffer's address. The jobs layer knows nothing about what it stands for.
 *
 * Two names that hash alike only add an edge between nodes that did not need one (they run one after the other instead of
 * together): a clash can slow a graph down and cannot make it wrong.
 */
using ResourceKey = std::uint64_t;

/** @brief The key for a name: xxHash64 of its bytes. The same on every machine. */
ResourceKey resourceKey(std::string_view name) noexcept;

/** @brief Whether a node only reads a resource or changes it. */
enum class AccessMode : std::uint8_t { Read, Write };

/** @brief One resource a node touches and how. */
struct Access {
  ResourceKey key = 0;
  AccessMode mode = AccessMode::Read;

  /** @brief The node reads the resource: nodes that only read it may run together. */
  static constexpr Access read(ResourceKey key) noexcept { return Access{key, AccessMode::Read}; }
  /** @brief The node changes the resource: it runs alone with respect to every other node that touches it. */
  static constexpr Access write(ResourceKey key) noexcept { return Access{key, AccessMode::Write}; }
};

/** @brief A node of a graph, by the order it was added in. */
struct TaskId {
  static constexpr std::uint32_t invalid = std::numeric_limits<std::uint32_t>::max();

  std::uint32_t index = invalid;

  constexpr bool valid() const noexcept { return index != invalid; }
  friend constexpr bool operator==(TaskId, TaskId) noexcept = default;
};

/** @brief What a run of a graph came to. */
struct RunResult {
  /** @brief Nodes whose job ran. */
  std::size_t executed = 0;
  /** @brief Nodes that did not run because the run was cancelled before they started (queued, waiting or never submitted). */
  std::size_t skipped = 0;
  /** @brief Whether `cancel()` was called during the run (even if every node had started by then). */
  bool cancelled = false;
};

/**
 * @brief Jobs with dependencies, run on a JobSystem, whose result does not depend on how the threads were scheduled
 * (Docs/adr/007-task-graph-and-budgets.md, A).
 *
 * Nodes are added in an order, and **that order is the reference**: running the graph gives the result of running the nodes
 * one after another in that order on one thread, whatever the number of workers and whatever the schedule, as long as every
 * node touches only what it declared. The edges come from the declarations: a node that writes a resource comes after every
 * earlier node that reads or writes it, a node that reads one comes after the last earlier node that wrote it, and nodes that
 * only read the same resource run together. `after` adds an edge that is not about data. An edge always goes from an earlier
 * node to a later one, so a graph has no cycles.
 *
 * Build it once, `compile()` it (done by the first `run` if it was not), run it as often as wanted: the plan is kept until a
 * node or an edge is added, and a run allocates nothing but what the job system itself queues. A node is a `noexcept` job
 * with a label (a string literal) and a priority, and so a zone of the profiler. Its function is *called*, not consumed:
 * whatever it captured must outlive every run, and is destroyed with the graph. The size rule of the job system holds for
 * nodes: about 50 microseconds and up (a node that makes its successors ready costs like a `submit`); finer work goes inside a
 * node as a `parallelFor`.
 *
 * The graph does not check that a node touches only what it declared. One that lies is a data race, which the golden
 * comparison of the tests and ThreadSanitizer can see and the graph cannot.
 *
 * Not thread-safe to build; one run at a time (`ENGINE_CHECK`). `cancel` may be called from any thread during a run.
 */
class TaskGraph {
public:
  TaskGraph();
  TaskGraph(TaskGraph const &) = delete;
  TaskGraph &operator=(TaskGraph const &) = delete;
  ~TaskGraph();

  /**
   * @brief Add a node after the ones already there.
   * @param label What to call the node in the profiler and the statistics; must stay valid (a string literal).
   * @param job What it does. Must not be empty.
   * @param priority How urgent it is.
   * @param accesses What it reads and writes. The same resource twice counts once, and a write wins over a read.
   * @return The node's id, to name it in `after`.
   */
  TaskId add(char const *label, JobSystem::Job job, Priority priority = Priority::Normal,
             std::initializer_list<Access> accesses = {});

  /** @brief `add` with the accesses in a list built at run time. */
  TaskId add(char const *label, JobSystem::Job job, Priority priority, std::span<Access const> accesses);

  /**
   * @brief Say that `later` must not start before `earlier` has finished, whatever they touch.
   * @param later A node.
   * @param earlier A node added before it. Anything else (itself, a later node, an id of nothing) is refused with an
   * `ENGINE_CHECK`, and the edge is not added.
   */
  void after(TaskId later, TaskId earlier);

  /** @brief Work out the edges from the declarations. Done by `run` if the graph changed since; call it to pay for it early. */
  void compile();

  /**
   * @brief Run every node once and return when all have finished, the calling thread helping like in `JobSystem::wait`.
   * With a pool of no workers this is the reference single-thread run.
   * @param jobs The pool to run on; it must outlive the call.
   * @return How many nodes ran and how many a cancel skipped.
   */
  RunResult run(JobSystem &jobs);

  /**
   * @brief Skip the nodes of the current run that have not started. The ones running finish, and the run still completes:
   * it stops walking the graph, so a node that is already queued is dropped when a thread comes to it and nothing more is
   * submitted (the cost is a queue round trip for each node that was queued, not a walk of the whole graph).
   * Does nothing when no run is going on (the next run starts clean). Any thread.
   */
  void cancel() noexcept { cancelled_.store(true, std::memory_order_relaxed); }

  /** @brief How many nodes there are. */
  std::size_t size() const noexcept { return nodes_.size(); }

  /** @brief The label a node was added with. */
  char const *label(TaskId id) const;

  /** @brief The nodes that must finish before this one starts, in order of addition; the graph must be compiled. */
  std::vector<TaskId> predecessors(TaskId id) const;

  /** @brief How many edges the compiled graph has. */
  std::size_t edgeCount() const noexcept { return predecessors_.size(); }

private:
  struct Node {
    char const *label = nullptr;
    JobSystem::Job job;
    Priority priority = Priority::Normal;
    // One entry for each resource, the write kept if both were declared.
    std::vector<Access> accesses;
  };

  void buildPlan();
  void submitNode(std::uint32_t index);
  void runNode(std::uint32_t index) noexcept;

  std::vector<Node> nodes_;
  // The edges `after` added: {earlier, later}.
  std::vector<std::pair<std::uint32_t, std::uint32_t>> explicitEdges_;

  // The plan, made by compile(): each node's predecessors and successors in compressed form (the entries of node i are
  // [offsets[i], offsets[i + 1]) of the array), each sorted by node.
  bool compiled_ = false;
  std::vector<std::uint32_t> predecessorOffsets_;
  std::vector<std::uint32_t> predecessors_;
  std::vector<std::uint32_t> successorOffsets_;
  std::vector<std::uint32_t> successors_;

  // The state of a run.
  std::unique_ptr<std::atomic<std::uint32_t>[]> remaining_;
  JobGroup group_;
  JobSystem *jobs_ = nullptr;
  std::atomic<bool> running_{false};
  std::atomic<bool> cancelled_{false};
  std::atomic<std::size_t> executed_{0};
};

} // namespace jobs
