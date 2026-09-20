#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

/**
 * @brief A fixed set of worker threads that run submitted jobs in the order they were submitted.
 *
 * Jobs run on any of the threads, so they must not touch anything the caller changes meanwhile (give them
 * their own copy of their input) and must hand their results back through something thread safe. Destroying
 * the pool waits for the jobs that are running and drops the ones that haven't started.
 */
class ThreadPool {
public:
  /**
   * @brief Start the worker threads.
   * @param threadCount How many threads to run (at least one).
   */
  explicit ThreadPool(unsigned threadCount);

  ThreadPool(ThreadPool const &) = delete;
  ThreadPool &operator=(ThreadPool const &) = delete;

  ~ThreadPool();

  /**
   * @brief Queue a job to run on a worker thread.
   * @param job The job. It must not throw.
   */
  void submit(std::function<void()> job);

  /**
   * @brief Get how many worker threads there are.
   * @return The thread count.
   */
  unsigned getThreadCount() const { return static_cast<unsigned>(threads.size()); }

private:
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::function<void()>> jobs;
  bool stopping = false;
  std::vector<std::thread> threads;

  void work();
};
