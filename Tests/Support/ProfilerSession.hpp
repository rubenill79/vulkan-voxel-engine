#pragma once

#include "Profiler/Profiler.hpp"

namespace support {

/**
 * The profiler belongs to the process, so a test that uses it starts from a known state and leaves one: at the start it is
 * on and empty, at the end off and empty, with the default sizes. `reset()` alone is the state "off and empty".
 */
struct ProfilerSession {
  ProfilerSession() {
    reset();
    profiler::setEnabled(true);
  }
  ~ProfilerSession() { reset(); }
  ProfilerSession(ProfilerSession const &) = delete;
  ProfilerSession &operator=(ProfilerSession const &) = delete;

  static void reset() {
    profiler::setEnabled(false);
    profiler::clear();
    profiler::configure({});
  }
};

/** Waits until the profiler's clock has moved, so that what is timed after this is later than what was timed before. */
inline void waitForTheClock() {
  std::uint64_t const start = profiler::now();
  while (profiler::now() == start) {
  }
}

} // namespace support
