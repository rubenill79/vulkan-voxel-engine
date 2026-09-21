#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

/**
 * @brief Give the calling thread a name, which debuggers and ThreadMonitor show.
 * @param name The name; systems limit its length (Linux to 15 characters).
 */
void setCurrentThreadName(std::string const &name);

/**
 * @brief Get how much processor time the calling thread has used since it started (user and kernel).
 *
 * Unlike the time a thread has been running jobs, this doesn't count the time it was made to wait for a core, so
 * comparing the two shows a thread that is starved.
 * @return The processor time in nanoseconds, or 0 if the system can't tell.
 */
uint64_t currentThreadCpuNanoseconds();

/**
 * @brief Find out whether a debugger is attached to this program.
 *
 * It matters for performance: on Windows a program started under a debugger gets a debug heap, which makes every
 * memory allocation much slower (and slower the bigger the heap gets), and debuggers slow threads down in other ways.
 * @return True if one is attached.
 */
bool isDebuggerAttached();

/**
 * @brief One thread of this program, as ThreadMonitor saw it.
 */
struct ThreadSample {
  /** @brief The operating system's id for the thread. */
  uint64_t id = 0;
  /** @brief The name the thread gave itself (see setCurrentThreadName()); empty for threads that didn't, such as the
   * graphics driver's. */
  std::string name;
  /** @brief How much processor time the thread used in the last sampling interval, in percent of one core. */
  float cpuPercent = 0.0f;
};

/**
 * @brief Watches every thread of the program (its own, the graphics driver's, the window system's) and how busy
 * each one is, so that a starved or runaway thread can be spotted.
 *
 * Asking the system about all its threads is expensive (it lists every thread on the machine, which measured at
 * about a tenth of a core when done twice a second), so a thread of its own does it, once a second, at the lowest
 * priority and only while enabled; update() just picks up what that thread found.
 */
class ThreadMonitor {
public:
  ThreadMonitor();
  ~ThreadMonitor();

  ThreadMonitor(ThreadMonitor const &) = delete;
  ThreadMonitor &operator=(ThreadMonitor const &) = delete;

  /**
   * @brief Choose whether the monitor thread looks at the threads at all.
   * @param newEnabled True while the results are being shown.
   */
  void setEnabled(bool newEnabled) { enabled = newEnabled; }

  /**
   * @brief Pick up the latest sampling, if there is a new one. Cheap; call it every frame.
   */
  void update();

  /**
   * @brief Get the program's threads, busiest first.
   * @return The threads, as of the last sampling.
   */
  std::vector<ThreadSample> const &getThreads() const { return threads; }

  /**
   * @brief Get how much processor time the whole program used in the last sampling interval.
   * @return Percent of one core, so 400 means four cores' worth.
   */
  float getProcessCpuPercent() const { return processCpuPercent; }

  /**
   * @brief Get how many hardware threads the machine has.
   * @return The number of logical cores.
   */
  static unsigned getLogicalCores();

private:
  // What update() last picked up (used by the caller's thread only).
  std::vector<ThreadSample> threads;
  float processCpuPercent = 0.0f;
  uint64_t seenSampleCount = 0;

  // The latest sampling, handed over from the monitor thread.
  std::mutex mutex;
  std::vector<ThreadSample> sampledThreads;
  float sampledProcessCpuPercent = 0.0f;
  uint64_t sampleCount = 0;

  // Used by the monitor thread only: processor nanoseconds of each thread at the last sampling, and when that was.
  std::unordered_map<uint64_t, uint64_t> previousCpu;
  uint64_t previousProcessCpu = 0;
  std::chrono::steady_clock::time_point lastSampling;
  bool sampled = false;

  std::atomic<bool> enabled{false};
  std::condition_variable wake;
  bool stopping = false; // guarded by mutex
  std::thread thread;    // declared last: it uses everything above, so it must be stopped first

  void run();
  void sample();
};
