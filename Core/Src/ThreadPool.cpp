#include "Engine/ThreadPool.hpp"

#include <algorithm>
#include <utility>

ThreadPool::ThreadPool(unsigned threadCount) {
  threadCount = std::max(1u, threadCount);
  threads.reserve(threadCount);
  for (unsigned i = 0; i < threadCount; ++i) {
    threads.emplace_back([this] { work(); });
  }
}

ThreadPool::~ThreadPool() {
  {
    std::lock_guard lock(mutex);
    stopping = true;
    jobs.clear();
  }
  wake.notify_all();
  for (std::thread &thread : threads) {
    thread.join();
  }
}

void ThreadPool::submit(std::function<void()> job) {
  {
    std::lock_guard lock(mutex);
    jobs.push_back(std::move(job));
  }
  wake.notify_one();
}

void ThreadPool::work() {
  while (true) {
    std::function<void()> job;
    {
      std::unique_lock lock(mutex);
      wake.wait(lock, [this] { return stopping || !jobs.empty(); });
      if (stopping) {
        return;
      }
      job = std::move(jobs.front());
      jobs.pop_front();
    }
    job();
  }
}
