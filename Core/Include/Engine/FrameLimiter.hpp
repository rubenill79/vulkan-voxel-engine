#pragma once

#include <chrono>

/**
 * @brief Holds the main loop to a number of frames a second: call wait() once at the end of each frame, and it returns when the frame has lasted as long as the
 * limit says it should.
 *
 * Most of the wait is a sleep (on Windows a timer of the finest resolution the system has, since the ordinary sleep wakes up as much as 15 ms late, which is more than a
 * frame at 165 a second); the last stretch is spent looking at the clock, so that the frames are as even as the limit asks. How long that stretch is follows how late the
 * sleep has been waking up lately (a machine's timer is a few hundred microseconds late; a stretch longer than that is a core spinning for nothing, a few percent of every
 * frame at 144 a second). A frame that took longer than the limit is not made up for: the next one starts at once and the limiter does not try to catch up.
 */
class FrameLimiter {
public:
  FrameLimiter();
  ~FrameLimiter();

  FrameLimiter(FrameLimiter const &) = delete;
  FrameLimiter &operator=(FrameLimiter const &) = delete;

  /**
   * @brief Set the most frames a second to show.
   * @param framesPerSecond The limit; 0 (or less) means no limit.
   */
  void setLimit(int framesPerSecond) { limit = framesPerSecond > 0 ? framesPerSecond : 0; }

  /**
   * @brief Get the limit.
   * @return The frames a second, or 0 for none.
   */
  int getLimit() const { return limit; }

  /**
   * @brief Wait until the frame that is ending has lasted as long as the limit makes it.
   */
  void wait() { wait(limit); }

  /**
   * @brief The same for another limit than the one that is set (a game that is in the background is held to fewer frames, whatever the setting says).
   * @param framesPerSecond The limit for this frame; 0 means none.
   */
  void wait(int framesPerSecond);

private:
  using Clock = std::chrono::steady_clock;

  int limit = 0;
  Clock::time_point target = Clock::now(); // when the frame that is ending should be over
  void *timer = nullptr;                   // (Windows) a waitable timer with a high resolution
  // How late the sleeps wake up, in microseconds: quickly followed up, slowly let go (the stretch that is spent looking at the clock follows it).
  float lateness = 600.0f;

  void sleepUntil(Clock::time_point when);
};
