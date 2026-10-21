#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace jobs {

/**
 * @brief How urgent a job is. A worker always takes a waiting job of a more urgent level before a less urgent one;
 * within a level jobs start in the order they were submitted.
 */
enum class Priority : std::uint8_t {
  /** @brief Work the caller is waiting for right now, that must not queue behind the rest (a share of a frame's
   * culling). */
  Immediate,
  /** @brief Work someone needs soon (meshing a chunk, so that it shows up). */
  Normal,
  /** @brief Work that can wait for everything else (generating terrain far away). */
  Background,
};

/**
 * @brief A set of jobs that can be waited for together: a counter of the jobs submitted to it that have not finished.
 *
 * It lives wherever the caller wants (usually on the stack), allocates nothing, and can be reused once a wait has
 * returned. It must not be destroyed or moved while jobs of it are still pending: wait first (asserted in debug
 * builds).
 */
class JobGroup {
public:
  JobGroup() = default;
  JobGroup(JobGroup const &) = delete;
  JobGroup &operator=(JobGroup const &) = delete;
  ~JobGroup();

  /**
   * @brief Check if every job submitted to the group has finished.
   * @return True when none is pending. When it is true, everything those jobs wrote is visible to this thread.
   */
  bool isDone() const noexcept { return pending.load(std::memory_order_acquire) == 0; }

  /**
   * @brief Ask for the work of the group that has not started to be dropped (Docs/adr/007-task-graph-and-budgets.md, C).
   *
   * A queued job of the group is skipped when a thread comes to it: it does not run, its captures are destroyed there, and
   * it counts as finished, so the wait returns. A job that already runs finishes (a long one may poll `cancelled()` at the
   * boundaries of its pieces). Jobs the group is given after the call are skipped too. The request lasts until a `wait`
   * on the group returns, which clears it, so the group can be used again; a cancel that comes after that is for the next
   * round. Any thread.
   */
  void cancel() noexcept { cancelRequested.store(true, std::memory_order_relaxed); }

  /** @brief Whether `cancel` was called since the last wait on the group returned. Any thread. */
  bool cancelled() const noexcept { return cancelRequested.load(std::memory_order_relaxed); }

private:
  friend class JobSystem;

  std::atomic<std::uint32_t> pending{0};
  std::atomic<bool> cancelRequested{false};
  // The least urgent priority given to a job of the group since the last wait returned (a Priority's value). It is
  // what a thread waiting for the group may help with: every job of the group, so the wait can always finish.
  std::atomic<std::uint8_t> leastUrgent{0};
};

/**
 * @brief How a JobSystem starts.
 */
struct Options {
  /** @brief Whether the workers run at a slightly lower operating system priority than the rest of the program, so
   * that when every core is busy with jobs the main thread and the driver's threads are the ones that get to run. */
  bool lowerPriority = true;
  /** @brief What to call the worker threads: this and a number. */
  std::string name = "Worker";
};

/**
 * @brief A fixed set of worker threads that run submitted jobs, the more urgent ones first.
 *
 * Three ways to use it:
 * - submit(job): fire and forget. The job hands its result back through something thread safe (a queue that the
 *   owner drains at a defined point of the frame); a version or epoch stamp lets the owner ignore a result that
 *   went stale meanwhile.
 * - submit(group, job) and wait(group): a batch of jobs, waited for together.
 * - parallelFor(count, grain, body): the same work over a range of indices cut in fixed pieces, returning when all
 *   are done. The pieces depend only on count and grain, never on how many workers there are, which is what makes a
 *   result built per piece come out the same with 1, 4 or 16 threads.
 *
 * A thread that waits does not sit idle: until what it waits for is done it runs jobs from the queues itself, the
 * ones at least as urgent as the least urgent job it waits for. So a job may wait for other jobs (a parallelFor inside
 * a job), even on a pool with one worker or none: a wait never ties up a worker doing nothing. The price is that a
 * wait can run an unrelated job of its own level, so it can take as long as that job. With no workers at all,
 * everything runs on the threads that wait: a pool of zero is the reference "one thread" run.
 *
 * Jobs are `noexcept`: one that throws ends the program. A job runs on any thread, so it must not touch anything
 * its submitter changes meanwhile (give it a copy of its input) and must hand results back safely. The data a job
 * captured is destroyed before the job counts as finished, so a thread whose wait returned owns everything again.
 *
 * Destroying the pool waits for the jobs that are running and drops the ones that have not started (their groups
 * count them as finished). No thread may be inside a wait or a parallelFor of the pool when it is destroyed.
 */
class JobSystem {
public:
  /** @brief A unit of work. Must not throw. */
  using Job = std::move_only_function<void() noexcept>;

  /**
   * @brief What the pool has been doing, for the debug overlay. The totals count from the pool's creation; the reader
   * works out rates from two samples.
   */
  struct Stats {
    /** @brief One worker thread. */
    struct Worker {
      std::string name;
      /** @brief Wall clock time the thread spent running jobs, in seconds (a job in progress is not counted yet). */
      double busySeconds = 0.0;
      /** @brief How many jobs the thread has finished. */
      std::uint64_t jobsFinished = 0;
      /** @brief The label of the job the thread is running now, or nullptr if it is waiting for one. */
      char const *runningJob = nullptr;
    };

    /** @brief All the jobs that share a label, whichever thread ran them (a waiting thread included). */
    struct Kind {
      char const *label = nullptr;
      std::uint64_t finished = 0;
      /** @brief The total time the finished jobs took, in seconds. */
      double totalSeconds = 0.0;
      /** @brief The longest job since the previous sample, in seconds. */
      double longestSeconds = 0.0;
    };

    std::vector<Worker> workers;
    std::vector<Kind> kinds;
    /** @brief Jobs waiting for a thread, by priority (Priority's order). */
    std::array<std::size_t, 3> queued{};
    /** @brief How many jobs were skipped because their group was cancelled, since the pool's creation. */
    std::uint64_t skipped = 0;
  };

  /**
   * @brief Start the worker threads.
   * @param workerCount How many threads to run. Zero is valid: see the class comment.
   * @param options Thread names and operating system priority.
   */
  explicit JobSystem(unsigned workerCount, Options options = {});

  JobSystem(JobSystem const &) = delete;
  JobSystem &operator=(JobSystem const &) = delete;

  ~JobSystem();

  /**
   * @brief Queue a job that nobody waits for.
   * @param job The job.
   * @param priority How urgent it is.
   * @param label What to call this kind of job in the statistics; must stay valid (use a string literal).
   */
  void submit(Job job, Priority priority = Priority::Normal, char const *label = "job") {
    enqueue(nullptr, std::move(job), priority, label);
  }

  /**
   * @brief Queue a job as part of a group.
   * @param group The group; it must stay alive until wait() returns.
   * @param job The job. It may submit more jobs to the same group.
   * @param priority How urgent it is.
   * @param label What to call this kind of job in the statistics; must stay valid (use a string literal).
   */
  void submit(JobGroup &group, Job job, Priority priority = Priority::Normal, char const *label = "job") {
    enqueue(&group, std::move(job), priority, label);
  }

  /**
   * @brief Return when every job of the group has finished, running other jobs meanwhile (see the class comment).
   * @param group The group.
   */
  void wait(JobGroup &group);

  /**
   * @brief Run `body(first, last)` over the indices [0, count) cut in pieces of `grain`, on the workers and on the
   * calling thread, and return when all of it is done.
   *
   * The pieces are [i * grain, min(count, (i + 1) * grain)) for i = 0, 1, ..., rangeCount(count, grain) - 1, whatever
   * the number of workers. Which thread runs which piece changes from run to run, so a body writes only to what
   * belongs to its own piece (slot `first / grain` of a vector with rangeCount() slots, say), and the caller combines
   * the slots in order afterwards.
   * @param count How many indices.
   * @param grain How many indices to a piece (zero counts as one). Big enough that a piece is worth more than the
   * few hundred nanoseconds of handing it out.
   * @param body Called with the first index and one past the last of a piece, from several threads at once. Must
   * be `noexcept`, and must outlive the call (it does: this waits).
   * @param priority How urgent the pieces are.
   * @param label What to call this kind of job in the statistics; must stay valid (use a string literal).
   */
  template <typename Body>
  void parallelFor(std::size_t count, std::size_t grain, Body &&body, Priority priority = Priority::Normal,
                   char const *label = "parallel for") {
    static_assert(std::is_nothrow_invocable_v<Body &, std::size_t, std::size_t>,
                  "a parallelFor body must be noexcept (a throw out of a job ends the program)");
    parallelForImpl(count, grain, &invokeRange<std::remove_reference_t<Body>>,
                    const_cast<void *>(static_cast<void const *>(std::addressof(body))), priority, label);
  }

  /**
   * @brief Get how many pieces parallelFor(count, grain, ...) cuts the range in.
   * @param count How many indices.
   * @param grain How many indices to a piece (zero counts as one).
   * @return The number of pieces; zero when count is zero.
   */
  static constexpr std::size_t rangeCount(std::size_t count, std::size_t grain) noexcept {
    return grain <= 1 ? count : count / grain + (count % grain != 0 ? 1 : 0);
  }

  /**
   * @brief Run, on the calling thread, the queued jobs at least as urgent as `upTo`, until none is left.
   *
   * Mostly for a pool without workers, where a job nobody waits for would otherwise never run. Jobs that the running
   * ones submit meanwhile are run too.
   * @param upTo The least urgent level to run.
   * @return How many jobs ran.
   */
  std::size_t runQueued(Priority upTo = Priority::Background);

  /**
   * @brief Get how many worker threads there are.
   * @return The thread count (zero for a pool that runs everything on the threads that wait).
   */
  unsigned workerCount() const noexcept { return static_cast<unsigned>(workers.size()); }

  /**
   * @brief Read what the pool has been doing. Call it from one place only: it also restarts the "longest job" of
   * each kind.
   *
   * The workers are read one after another while they keep running, so the numbers can be a job or two out of step
   * with each other: good for an overlay, not for exact accounting.
   * @return The statistics.
   */
  Stats sampleStats();

  /**
   * @brief Get a thread count that suits this machine: its cores less two, which the main thread and the graphics
   * driver need, and at most twelve.
   * @return The thread count, at least one.
   */
  static unsigned recommendedWorkerCount();

private:
  struct Queued {
    Job run;
    char const *label = nullptr;
    JobGroup *group = nullptr;
  };

  // What the jobs of one label have added up to, on one thread.
  struct KindTally {
    char const *label = nullptr;
    std::uint64_t finished = 0;
    std::uint64_t totalNanoseconds = 0;
    std::uint64_t longestNanoseconds = 0;
  };

  // The kinds of jobs one kind of thread has run; the lock is its own, so a worker finishing a job never waits for
  // another worker (only for the thread that samples the statistics, rarely).
  struct Account {
    std::mutex mutex;
    std::vector<KindTally> kinds;

    void add(char const *label, std::uint64_t nanoseconds);
  };

  struct Worker {
    std::string name;
    std::atomic<std::uint64_t> busyNanoseconds{0};
    std::atomic<std::uint64_t> jobsFinished{0};
    std::atomic<char const *> runningJob{nullptr};
    // How many jobs this thread is inside of (a job that waits runs others): only its own thread touches it.
    unsigned depth = 0;
    Account account;
    std::thread thread;
  };

  using RangeFunction = void (*)(void *context, std::size_t first, std::size_t last) noexcept;

  template <typename Body> static void invokeRange(void *context, std::size_t first, std::size_t last) noexcept {
    (*static_cast<Body *>(context))(first, last);
  }

  void enqueue(JobGroup *group, Job job, Priority priority, char const *label);
  void parallelForImpl(std::size_t count, std::size_t grain, RangeFunction function, void *context,
                       Priority priority, char const *label);
  void workerMain(unsigned index, bool lowerPriority);
  void shutdown();
  bool popLocked(Priority level, Queued &out);
  bool anyQueuedLocked(Priority level) const;
  Worker *callerWorker() const;
  void execute(Queued &job, Worker *worker);
  void finish(JobGroup &group);

  std::mutex mutex;
  // Workers sleep on one condition variable and threads in wait() on another, so that waking "one worker" for a new
  // job can never wake a waiter that has no use for it instead.
  std::condition_variable workerWake;
  std::condition_variable waiterWake;
  // The queues, by Priority, and the count of threads asleep in wait(); all under `mutex`.
  std::array<std::deque<Queued>, 3> queues;
  unsigned waiters = 0;
  bool stopping = false;

  std::vector<std::unique_ptr<Worker>> workers;
  // What the threads that are not workers (the ones that wait) have run.
  Account external;
  std::atomic<std::uint64_t> skippedJobs{0};
};

} // namespace jobs
