#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Platform/SharedMutex.hpp"

namespace {

/** Runs `body` on a thread of its own and waits for it: a lock may be tried only from a thread that does not hold it. */
template <typename Body> void onAnotherThread(Body body) {
  std::thread thread(body);
  thread.join();
}

} // namespace

TEST_CASE("a_shared_mutex_held_by_a_reader_admits_other_readers_and_refuses_a_writer") {
  platform::SharedMutex mutex;
  std::shared_lock const reading(mutex);
  bool anotherReaderGotIn = false;
  bool aWriterGotIn = true;
  onAnotherThread([&] {
    anotherReaderGotIn = mutex.try_lock_shared();
    if (anotherReaderGotIn) {
      mutex.unlock_shared();
    }
    aWriterGotIn = mutex.try_lock();
    if (aWriterGotIn) {
      mutex.unlock();
    }
  });
  CHECK(anotherReaderGotIn);
  CHECK_FALSE(aWriterGotIn);
}

TEST_CASE("a_shared_mutex_held_by_a_writer_refuses_readers_and_writers_until_it_is_released") {
  platform::SharedMutex mutex;
  std::unique_lock writing(mutex);
  bool aReaderGotIn = true;
  bool aWriterGotIn = true;
  onAnotherThread([&] {
    aReaderGotIn = mutex.try_lock_shared();
    if (aReaderGotIn) {
      mutex.unlock_shared();
    }
    aWriterGotIn = mutex.try_lock();
    if (aWriterGotIn) {
      mutex.unlock();
    }
  });
  CHECK_FALSE(aReaderGotIn);
  CHECK_FALSE(aWriterGotIn);

  writing.unlock();
  bool readerAfter = false;
  bool writerAfter = false;
  onAnotherThread([&] {
    readerAfter = mutex.try_lock_shared();
    if (readerAfter) {
      mutex.unlock_shared();
    }
    writerAfter = mutex.try_lock();
    if (writerAfter) {
      mutex.unlock();
    }
  });
  CHECK(readerAfter);
  CHECK(writerAfter);
}

TEST_CASE("a_shared_mutex_lets_two_readers_be_inside_at_the_same_time") {
  platform::SharedMutex mutex;
  std::atomic<int> inside{0};
  std::atomic<int> sawBoth{0};
  auto const reader = [&] {
    std::shared_lock const reading(mutex);
    inside.fetch_add(1);
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (inside.load() < 2 && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::yield();
    }
    if (inside.load() == 2) {
      sawBoth.fetch_add(1);
    }
  };
  std::thread first(reader);
  std::thread second(reader);
  first.join();
  second.join();
  CHECK(sawBoth.load() == 2);
}

TEST_CASE("a_shared_mutex_makes_writers_exclusive_and_gives_readers_whole_updates") {
  platform::SharedMutex mutex;
  // Two numbers a writer keeps equal, with a pause between changing them: a reader that sees them differ was let in while
  // a writer was inside; a lost increment means two writers were.
  long first = 0;
  long second = 0;
  std::atomic<int> torn{0};
  constexpr int writerCount = 4;
  constexpr int readerCount = 4;
  // The writers run for a while and for at least a number of rounds, not for a fixed number of rounds: with five
  // thousand each, a runner with two cores (a single core, tried) needed minutes, since every hand-over of the lock
  // costs a switch between threads there (the first CI run on GitHub timed out at 120 s). This way the test is as hard
  // as the machine allows and ends on any machine.
  constexpr int minimumRounds = 20;
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  std::array<long, writerCount> rounds{};
  std::atomic<bool> writing{true};

  std::vector<std::thread> threads;
  for (int w = 0; w < writerCount; ++w) {
    threads.emplace_back([&, w] {
      for (long i = 0; i < minimumRounds || std::chrono::steady_clock::now() < deadline; ++i) {
        std::unique_lock const exclusive(mutex);
        long const next = first + 1;
        first = next;
        std::this_thread::yield();
        second = next;
        ++rounds[static_cast<std::size_t>(w)];
      }
    });
  }
  std::vector<std::thread> readers;
  for (int r = 0; r < readerCount; ++r) {
    readers.emplace_back([&] {
      while (writing.load()) {
        {
          std::shared_lock const shared(mutex);
          if (first != second) {
            torn.fetch_add(1);
          }
        }
        std::this_thread::yield(); // on a machine with few cores the writers need the processor too
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  writing.store(false);
  for (std::thread &thread : readers) {
    thread.join();
  }
  long total = 0;
  for (long const count : rounds) {
    CHECK(count >= minimumRounds);
    total += count;
  }
  CHECK(torn.load() == 0);
  CHECK(first == total); // a lost increment means two writers were inside at once
  CHECK(second == first);
}

TEST_CASE("a_shared_mutex_can_be_taken_again_and_again_in_both_modes") {
  platform::SharedMutex mutex;
  for (int i = 0; i < 10000; ++i) {
    {
      std::shared_lock const reading(mutex);
    }
    {
      std::unique_lock const writing(mutex);
    }
  }
  std::unique_lock lock(mutex, std::try_to_lock);
  CHECK(lock.owns_lock());
}
