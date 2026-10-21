#include "Jobs/JobSystem.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

#include "Assert/Assert.hpp"
#include "Crash/Crash.hpp"
#include "Platform/Thread.hpp"
#include "Profiler/Profiler.hpp"

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
#include <emmintrin.h>
#endif

namespace jobs {

namespace {

// The pool whose worker the calling thread is, if it is one, and which of its workers. Lets a job that waits
// know that it is running inside the pool, so that the jobs it helps with are counted against its worker.
thread_local JobSystem const *currentSystem = nullptr;
thread_local unsigned currentWorkerIndex = 0;

// How many times a waiting thread looks at its group before it goes to sleep: a job that is about to finish on
// another core is usually done within this, and a sleep and wake-up costs far more. Not tuned: the plan's
// scaling spike measures it.
constexpr unsigned spinIterations = 256;

void relaxCpu() noexcept {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
  _mm_pause();
#elif defined(__aarch64__)
  asm volatile("yield");
#else
  std::this_thread::yield();
#endif
}

std::size_t levelIndex(Priority priority) noexcept { return static_cast<std::size_t>(priority); }

// The pieces of one parallelFor, handed out one after another by an atomic counter to the calling thread and
// to the workers that get to it. A worker that comes late finds none left.
struct ParallelState {
  std::atomic<std::size_t> next{0};
  std::size_t count = 0;
  std::size_t grain = 1;
  std::size_t ranges = 0;
  void (*function)(void *context, std::size_t first, std::size_t last) noexcept = nullptr;
  void *context = nullptr;
};

void runRanges(ParallelState &state) noexcept {
  for (;;) {
    std::size_t const index = state.next.fetch_add(1, std::memory_order_relaxed);
    if (index >= state.ranges) {
      return;
    }
    std::size_t const first = index * state.grain;
    state.function(state.context, first, first + std::min(state.count - first, state.grain));
  }
}

} // namespace

JobGroup::~JobGroup() {
  ENGINE_ASSERT(pending.load() == 0, "a JobGroup was destroyed with jobs still pending: wait for it first");
}

void JobSystem::Account::add(char const *label, std::uint64_t nanoseconds) {
  std::lock_guard lock(mutex);
  auto found = std::ranges::find_if(
      kinds, [label](KindTally const &kind) { return kind.label == label || std::string_view(kind.label) == label; });
  if (found == kinds.end()) {
    kinds.push_back(KindTally{.label = label});
    found = std::prev(kinds.end());
  }
  ++found->finished;
  found->totalNanoseconds += nanoseconds;
  found->longestNanoseconds = std::max(found->longestNanoseconds, nanoseconds);
}

JobSystem::JobSystem(unsigned workerCount, Options options) {
  // The workers exist before any thread does, so that no thread sees the vector change.
  for (unsigned i = 0; i < workerCount; ++i) {
    workers.push_back(std::make_unique<Worker>());
    workers.back()->name = options.name + " " + std::to_string(i + 1);
  }
  try {
    for (unsigned i = 0; i < workerCount; ++i) {
      workers[i]->thread = std::thread([this, i, lower = options.lowerPriority] { workerMain(i, lower); });
    }
  } catch (...) {
    shutdown(); // the threads that did start must not outlive a pool that never finished being built
    throw;
  }
}

JobSystem::~JobSystem() { shutdown(); }

void JobSystem::shutdown() {
  std::array<std::deque<Queued>, 3> dropped;
  {
    std::lock_guard lock(mutex);
    ENGINE_ASSERT(waiters == 0, "a JobSystem was destroyed while a thread was waiting in it");
    stopping = true;
    for (std::size_t i = 0; i < queues.size(); ++i) {
      dropped[i].swap(queues[i]);
    }
  }
  // The jobs that have not started are dropped, and their groups told, before the threads are joined: a running job
  // may be waiting for exactly those, and it could not finish otherwise.
  for (std::deque<Queued> &queue : dropped) {
    for (Queued &job : queue) {
      job.run = nullptr;
      if (job.group) {
        finish(*job.group);
      }
    }
  }
  workerWake.notify_all();
  for (std::unique_ptr<Worker> const &worker : workers) {
    if (worker->thread.joinable()) {
      worker->thread.join();
    }
  }
}

unsigned JobSystem::recommendedWorkerCount() {
  unsigned const cores = std::thread::hardware_concurrency();
  return std::clamp(cores > 2 ? cores - 2 : 1u, 1u, 12u);
}

void JobSystem::enqueue(JobGroup *group, Job job, Priority priority, char const *label) {
  if (group) {
    group->pending.fetch_add(1, std::memory_order_relaxed);
    auto const level = static_cast<std::uint8_t>(priority);
    std::uint8_t seen = group->leastUrgent.load(std::memory_order_relaxed);
    while (seen < level && !group->leastUrgent.compare_exchange_weak(seen, level, std::memory_order_relaxed)) {
    }
  }
  bool accepted = false;
  bool wakeWaiters = false;
  {
    std::lock_guard lock(mutex);
    if (!stopping) {
      queues[levelIndex(priority)].push_back(Queued{.run = std::move(job), .label = label, .group = group});
      wakeWaiters = waiters > 0;
      accepted = true;
    }
  }
  if (!accepted) {
    // The pool is being destroyed: the job is dropped like the ones that were already waiting.
    job = nullptr;
    if (group) {
      finish(*group);
    }
    return;
  }
  workerWake.notify_one();
  if (wakeWaiters) {
    waiterWake.notify_all();
  }
}

bool JobSystem::popLocked(Priority level, Queued &out) {
  for (std::size_t i = 0; i <= levelIndex(level); ++i) {
    if (!queues[i].empty()) {
      out = std::move(queues[i].front());
      queues[i].pop_front();
      return true;
    }
  }
  return false;
}

bool JobSystem::anyQueuedLocked(Priority level) const {
  for (std::size_t i = 0; i <= levelIndex(level); ++i) {
    if (!queues[i].empty()) {
      return true;
    }
  }
  return false;
}

JobSystem::Worker *JobSystem::callerWorker() const {
  return currentSystem == this ? workers[currentWorkerIndex].get() : nullptr;
}

void JobSystem::workerMain(unsigned index, bool lowerPriority) {
  Worker &self = *workers[index];
  currentSystem = this;
  currentWorkerIndex = index;
  platform::setCurrentThreadName(self.name);
  crash::prepareCurrentThread(); // so that a stack overflow in a job is reported
  if (lowerPriority) {
    platform::lowerCurrentThreadPriority();
  }
  std::unique_lock lock(mutex);
  for (;;) {
    workerWake.wait(lock, [this] { return stopping || anyQueuedLocked(Priority::Background); });
    if (stopping) {
      return;
    }
    Queued job;
    popLocked(Priority::Background, job);
    lock.unlock();
    execute(job, &self);
    lock.lock();
  }
}

void JobSystem::execute(Queued &job, Worker *worker) {
  if (job.group != nullptr && job.group->cancelled()) {
    // Dropped without running: the captures go here, before the job counts as finished, like those of a job that ran.
    job.run = nullptr;
    skippedJobs.fetch_add(1, std::memory_order_relaxed);
    finish(*job.group);
    return;
  }
  char const *outer = nullptr;
  if (worker) {
    outer = worker->runningJob.load(std::memory_order_relaxed);
    worker->runningJob.store(job.label, std::memory_order_relaxed);
    ++worker->depth;
  }
  // The profiler's clock, so that the zone the job becomes costs no clock read of its own.
  std::uint64_t const start = profiler::now();
  job.run();
  // What the job captured goes now, before it counts as finished: a thread whose wait returns must be able to
  // destroy anything the job's captures referred to.
  job.run = nullptr;
  std::uint64_t const end = profiler::now();
  std::uint64_t const nanoseconds = end - start;
  if (profiler::enabled()) {
    profiler::record(job.label, start, end);
  }
  if (worker) {
    --worker->depth;
    worker->runningJob.store(outer, std::memory_order_relaxed);
    worker->jobsFinished.fetch_add(1, std::memory_order_relaxed);
    if (worker->depth == 0) {
      // (A job run by this worker inside another job's wait is already part of that job's time.)
      worker->busyNanoseconds.fetch_add(nanoseconds, std::memory_order_relaxed);
    }
  }
  (worker ? worker->account : external).add(job.label, nanoseconds);
  if (job.group) {
    finish(*job.group);
  }
}

void JobSystem::finish(JobGroup &group) {
  if (group.pending.fetch_sub(1, std::memory_order_acq_rel) != 1) {
    return;
  }
  // (The group may be gone as soon as its count is zero: nothing below touches it.) A waiter is either still to
  // check the count, which it will find zero, or asleep; taking the lock once makes sure that it is one or the
  // other, and not between the two.
  { std::lock_guard lock(mutex); }
  waiterWake.notify_all();
}

void JobSystem::wait(JobGroup &group) {
  Worker *const self = callerWorker();
  auto const level = [&group] { return static_cast<Priority>(group.leastUrgent.load(std::memory_order_relaxed)); };
  while (!group.isDone()) {
    Queued job;
    bool found = false;
    {
      std::lock_guard lock(mutex);
      found = popLocked(level(), job);
    }
    if (found) {
      execute(job, self);
      continue;
    }

    // Nothing to help with, so what the group waits for is running on other threads. Look at it for a moment
    // before sleeping.
    for (unsigned i = 0; i < spinIterations && !group.isDone(); ++i) {
      relaxCpu();
    }
    if (group.isDone()) {
      break;
    }
    std::unique_lock lock(mutex);
    ++waiters;
    waiterWake.wait(lock, [&] { return group.isDone() || anyQueuedLocked(level()); });
    --waiters;
  }
  group.leastUrgent.store(0, std::memory_order_relaxed);
  group.cancelRequested.store(false, std::memory_order_relaxed);
}

void JobSystem::parallelForImpl(std::size_t count, std::size_t grain, RangeFunction function, void *context,
                                Priority priority, char const *label) {
  if (count == 0) {
    return;
  }
  grain = std::max<std::size_t>(grain, 1);
  ParallelState state;
  state.count = count;
  state.grain = grain;
  state.ranges = rangeCount(count, grain);
  state.function = function;
  state.context = context;

  JobGroup group;
  // One helper for each piece the calling thread cannot take itself, and no more than there are workers.
  std::size_t const helpers = std::min<std::size_t>(state.ranges - 1, workers.size());
  for (std::size_t i = 0; i < helpers; ++i) {
    enqueue(&group, Job([&state]() noexcept { runRanges(state); }), priority, label);
  }
  Queued own{.run = Job([&state]() noexcept { runRanges(state); }), .label = label, .group = nullptr};
  execute(own, callerWorker());
  // (A helper that has not started yet is run by this wait, and finds nothing left to do.)
  wait(group);
}

std::size_t JobSystem::runQueued(Priority upTo) {
  Worker *const self = callerWorker();
  std::size_t ran = 0;
  for (;;) {
    Queued job;
    {
      std::lock_guard lock(mutex);
      if (!popLocked(upTo, job)) {
        return ran;
      }
    }
    execute(job, self);
    ++ran;
  }
}

JobSystem::Stats JobSystem::sampleStats() {
  Stats stats;
  std::vector<KindTally> merged;
  auto const mergeAccount = [&merged](Account &account) {
    std::lock_guard lock(account.mutex);
    for (KindTally &kind : account.kinds) {
      auto found = std::ranges::find_if(merged, [&kind](KindTally const &other) {
        return other.label == kind.label || std::string_view(other.label) == kind.label;
      });
      if (found == merged.end()) {
        merged.push_back(KindTally{.label = kind.label});
        found = std::prev(merged.end());
      }
      found->finished += kind.finished;
      found->totalNanoseconds += kind.totalNanoseconds;
      found->longestNanoseconds = std::max(found->longestNanoseconds, kind.longestNanoseconds);
      kind.longestNanoseconds = 0; // "the longest since the previous sample"
    }
  };
  for (std::unique_ptr<Worker> const &worker : workers) {
    stats.workers.push_back({.name = worker->name,
                             .busySeconds = static_cast<double>(worker->busyNanoseconds.load()) * 1e-9,
                             .jobsFinished = worker->jobsFinished.load(),
                             .runningJob = worker->runningJob.load()});
    mergeAccount(worker->account);
  }
  mergeAccount(external);
  for (KindTally const &kind : merged) {
    stats.kinds.push_back({.label = kind.label,
                           .finished = kind.finished,
                           .totalSeconds = static_cast<double>(kind.totalNanoseconds) * 1e-9,
                           .longestSeconds = static_cast<double>(kind.longestNanoseconds) * 1e-9});
  }
  {
    std::lock_guard lock(mutex);
    for (std::size_t i = 0; i < queues.size(); ++i) {
      stats.queued[i] = queues[i].size();
    }
  }
  stats.skipped = skippedJobs.load(std::memory_order_relaxed);
  return stats;
}

} // namespace jobs
