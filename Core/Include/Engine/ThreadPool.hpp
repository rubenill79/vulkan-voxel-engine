#pragma once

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
#include <vector>

/**
 * @brief How urgent a job is: a worker always takes a waiting Normal job before a Background one.
 */
enum class JobPriority {
  /** @brief Work the caller is waiting for right now, that must not queue behind the rest (a share of a frame's culling). */
  Immediate,
  /** @brief Work someone is waiting for (meshing a chunk, so that it shows up). */
  Normal,
  /** @brief Work that can wait for the rest to finish (generating terrain far away). */
  Background,
};

/**
 * @brief What a ThreadPool has been doing, for the debug overlay. The totals count from the pool's creation; the
 * reader works out rates from two samples.
 */
struct ThreadPoolStats {
  /** @brief One worker thread. */
  struct Worker {
    /** @brief The thread's name. */
    std::string name;
    /** @brief Wall clock time the thread has spent running jobs, in seconds (a job in progress isn't counted yet). */
    double busySeconds = 0.0;
    /** @brief Processor time the thread has used, in seconds: less than busySeconds when it was made to wait for a
     * core; 0 if the system can't tell. Updated when a job ends. */
    double cpuSeconds = 0.0;
    /** @brief How many jobs the thread has finished. */
    uint64_t jobsFinished = 0;
    /** @brief The label of the job the thread is running now, or nullptr if it is waiting for one. */
    char const *runningJob = nullptr;
  };

  /** @brief All the jobs that share a label, e.g. "generate column". */
  struct Kind {
    char const *label = nullptr;
    uint64_t finished = 0;
    /** @brief The total time the finished jobs took, in seconds. */
    double totalSeconds = 0.0;
    /** @brief The longest job since the previous sample, in seconds. */
    double longestSeconds = 0.0;
  };

  std::vector<Worker> workers;
  std::vector<Kind> kinds;
  /** @brief Jobs waiting for a worker, by priority. */
  std::size_t normalQueued = 0;
  std::size_t backgroundQueued = 0;
};

/**
 * @brief A fixed set of worker threads that run submitted jobs, the urgent ones first and the others in the
 * order they were submitted.
 *
 * Jobs run on any of the threads, so they must not touch anything the caller changes meanwhile (give them
 * their own copy of their input) and must hand their results back through something thread safe. Destroying
 * the pool waits for the jobs that are running and drops the ones that haven't started.
 *
 * The threads run at a slightly lower operating system priority than the rest of the program, so that when
 * every core is busy with jobs, the main thread and the driver's threads are the ones that get to run.
 */
class ThreadPool {
public:
  /**
   * @brief Start the worker threads.
   * @param threadCount How many threads to run (at least one).
   * @param lowerPriority Whether the threads run at a lower operating system priority than the main thread.
   * @param name What to call the threads: this and a number.
   */
  explicit ThreadPool(unsigned threadCount, bool lowerPriority = true, std::string const &name = "Worker");

  ThreadPool(ThreadPool const &) = delete;
  ThreadPool &operator=(ThreadPool const &) = delete;

  ~ThreadPool();

  /**
   * @brief Queue a job to run on a worker thread.
   * @param job The job. It must not throw.
   * @param priority How urgent it is.
   * @param label What to call this kind of job in the statistics; must stay valid (use a string literal).
   */
  void submit(std::function<void()> job, JobPriority priority = JobPriority::Normal, char const *label = "job");

  /**
   * @brief Get how many worker threads there are.
   * @return The thread count.
   */
  unsigned getThreadCount() const { return static_cast<unsigned>(threads.size()); }

  /**
   * @brief Read what the pool has been doing. Call it from one place only: it also restarts the "longest job" of
   * each kind.
   * @return The statistics.
   */
  ThreadPoolStats sampleStats();

  /**
   * @brief Get a thread count that suits this machine: its cores less a couple, which the main thread, the
   * driver and the window system need.
   * @return The thread count, at least one.
   */
  static unsigned recommendedThreadCount();

private:
  struct Job {
    std::function<void()> run;
    char const *label;
  };

  // What one worker reports; read by the thread that samples the statistics.
  struct WorkerState {
    std::string name;
    std::atomic<uint64_t> busyNanoseconds{0};
    std::atomic<uint64_t> cpuNanoseconds{0};
    std::atomic<uint64_t> jobsFinished{0};
    std::atomic<char const *> runningJob{nullptr};
  };

  struct KindState {
    char const *label;
    uint64_t finished = 0;
    uint64_t totalNanoseconds = 0;
    uint64_t longestNanoseconds = 0;
  };

  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> immediateJobs;
  std::deque<Job> normalJobs;
  std::deque<Job> backgroundJobs;
  bool stopping = false;
  std::vector<std::unique_ptr<WorkerState>> states;
  std::vector<std::thread> threads;

  std::mutex kindsMutex;
  std::vector<KindState> kindStates;

  void work(unsigned index, bool lowerPriority);
  void recordJob(char const *label, uint64_t nanoseconds);
};
