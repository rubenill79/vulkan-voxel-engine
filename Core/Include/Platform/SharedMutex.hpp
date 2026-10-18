#pragma once

#if !defined(_WIN32)
#include <shared_mutex>
#endif

namespace platform {

/**
 * @brief A reader-writer lock: any number of readers at once, or one writer alone. Not recursive, not movable.
 *
 * Used the way `std::shared_mutex` is (`std::shared_lock` for readers, `std::unique_lock` for the writer), and it exists
 * because on Windows with this toolchain `std::shared_mutex` is built on winpthreads' read-write lock, which makes readers
 * queue behind each other: measured, a shared acquisition and release took 2 microseconds on one thread, and the readers'
 * total rate fell from 0.5 million a second to 0.1 million with 3 threads and with 8 (so reading an index from several
 * threads was slower than from one). Windows' own slim reader-writer lock took 5 ms for a million acquisitions on one
 * thread and 216 ms for 8 million on 8, so on Windows this is that; elsewhere it is `std::shared_mutex`, which on glibc is
 * the system's lock and does not have the problem (never measured here: the Linux build has never run). A lock must be
 * released by the thread that took it. Neither implementation promises an order between waiting readers and writers.
 */
class SharedMutex {
public:
  SharedMutex() = default;
  SharedMutex(SharedMutex const &) = delete;
  SharedMutex &operator=(SharedMutex const &) = delete;

  /** @brief Wait for the lock alone (a writer). */
  void lock();
  /** @brief Take the lock alone if nobody holds it, without waiting. */
  [[nodiscard]] bool try_lock();
  /** @brief Give up the lock taken with `lock`. */
  void unlock();

  /** @brief Wait for a share of the lock (a reader). */
  void lock_shared();
  /** @brief Take a share of the lock if no writer holds it, without waiting. */
  [[nodiscard]] bool try_lock_shared();
  /** @brief Give up a share taken with `lock_shared`. */
  void unlock_shared();

private:
#if defined(_WIN32)
  // The system's SRWLOCK is one pointer, initialised to zero; it is kept as that here so that this header does not need
  // <windows.h>, and the .cpp checks the size.
  void *state_ = nullptr;
#else
  std::shared_mutex state_;
#endif
};

} // namespace platform
