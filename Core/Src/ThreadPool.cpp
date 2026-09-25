#include "Engine/ThreadPool.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "Engine/ThreadInfo.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {

// Make the calling thread yield to the program's other threads whenever they want a core.
void lowerCurrentThreadPriority() {
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
  // On Linux a thread's nice value is its own (setpriority takes a thread id here).
  setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5);
#endif
}

} // namespace

ThreadPool::ThreadPool(unsigned threadCount, bool lowerPriority, std::string const &name) {
  threadCount = std::max(1u, threadCount);
  // The states exist before any thread does, so that no thread sees the vector change.
  for (unsigned i = 0; i < threadCount; ++i) {
    states.push_back(std::make_unique<WorkerState>());
    states.back()->name = name + " " + std::to_string(i + 1);
  }
  threads.reserve(threadCount);
  for (unsigned i = 0; i < threadCount; ++i) {
    threads.emplace_back([this, i, lowerPriority] { work(i, lowerPriority); });
  }
}

ThreadPool::~ThreadPool() {
  {
    std::lock_guard lock(mutex);
    stopping = true;
    immediateJobs.clear();
    normalJobs.clear();
    backgroundJobs.clear();
  }
  wake.notify_all();
  for (std::thread &thread : threads) {
    thread.join();
  }
}

unsigned ThreadPool::recommendedThreadCount() {
  unsigned cores = std::thread::hardware_concurrency();
  return std::clamp(cores > 2 ? cores - 2 : 1u, 1u, 12u);
}

void ThreadPool::submit(std::function<void()> job, JobPriority priority, char const *label) {
  {
    std::lock_guard lock(mutex);
    (priority == JobPriority::Immediate ? immediateJobs : priority == JobPriority::Normal ? normalJobs : backgroundJobs)
        .push_back(Job{std::move(job), label});
  }
  wake.notify_one();
}

ThreadPoolStats ThreadPool::sampleStats() {
  ThreadPoolStats stats;
  for (std::unique_ptr<WorkerState> const &state : states) {
    stats.workers.push_back({state->name, static_cast<double>(state->busyNanoseconds.load()) * 1e-9,
                             static_cast<double>(state->cpuNanoseconds.load()) * 1e-9, state->jobsFinished.load(),
                             state->runningJob.load()});
  }
  {
    std::lock_guard lock(kindsMutex);
    for (KindState &kind : kindStates) {
      stats.kinds.push_back({kind.label, kind.finished, static_cast<double>(kind.totalNanoseconds) * 1e-9,
                             static_cast<double>(kind.longestNanoseconds) * 1e-9});
      kind.longestNanoseconds = 0;
    }
  }
  {
    std::lock_guard lock(mutex);
    stats.normalQueued = normalJobs.size();
    stats.backgroundQueued = backgroundJobs.size();
  }
  return stats;
}

void ThreadPool::recordJob(char const *label, uint64_t nanoseconds) {
  std::lock_guard lock(kindsMutex);
  auto found = std::ranges::find_if(kindStates, [label](KindState const &kind) { return kind.label == label; });
  if (found == kindStates.end()) {
    kindStates.push_back(KindState{label});
    found = kindStates.end() - 1;
  }
  ++found->finished;
  found->totalNanoseconds += nanoseconds;
  found->longestNanoseconds = std::max(found->longestNanoseconds, nanoseconds);
}

void ThreadPool::work(unsigned index, bool lowerPriority) {
  WorkerState &state = *states[index];
  setCurrentThreadName(state.name);
  if (lowerPriority) {
    lowerCurrentThreadPriority();
  }
  while (true) {
    Job job;
    {
      std::unique_lock lock(mutex);
      wake.wait(lock, [this] {
        return stopping || !immediateJobs.empty() || !normalJobs.empty() || !backgroundJobs.empty();
      });
      if (stopping) {
        return;
      }
      std::deque<Job> &queue = !immediateJobs.empty() ? immediateJobs : normalJobs.empty() ? backgroundJobs : normalJobs;
      job = std::move(queue.front());
      queue.pop_front();
    }

    state.runningJob.store(job.label);
    auto start = std::chrono::steady_clock::now();
    job.run();
    auto nanoseconds = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    state.busyNanoseconds.fetch_add(nanoseconds);
    state.jobsFinished.fetch_add(1);
    state.cpuNanoseconds.store(currentThreadCpuNanoseconds());
    state.runningJob.store(nullptr);
    recordJob(job.label, nanoseconds);
  }
}
