#include "Engine/FrameLimiter.hpp"

#include <algorithm>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace {

// The last stretch of a wait is spent looking at the clock instead of asleep: a sleep can wake up late. Never longer than this, never shorter than the other.
constexpr float MAX_SPIN_US = 1500.0f;
constexpr float MIN_SPIN_US = 250.0f;
// (What a high resolution timer is late by: about 200 to 300 microseconds half of the time, 500 in nine of ten, 800 or 900 in ninety-nine of a hundred: measured on
// the development machine, a Windows 11 laptop.)
constexpr float SPIN_MARGIN_US = 150.0f;

} // namespace

FrameLimiter::FrameLimiter() {
#ifdef _WIN32
  // (A system that is too old for the high resolution flag gives none: the sleep is then the ordinary one.)
  timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
}

FrameLimiter::~FrameLimiter() {
#ifdef _WIN32
  if (timer) {
    CloseHandle(static_cast<HANDLE>(timer));
  }
#endif
}

void FrameLimiter::sleepUntil(Clock::time_point when) {
  auto const now = Clock::now();
  if (when <= now) {
    return;
  }
#ifdef _WIN32
  if (timer) {
    LARGE_INTEGER due;
    // A negative number is a time from now, in units of 100 nanoseconds.
    due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(when - now).count() / 100;
    if (SetWaitableTimer(static_cast<HANDLE>(timer), &due, 0, nullptr, nullptr, FALSE)) {
      WaitForSingleObject(static_cast<HANDLE>(timer), INFINITE);
      return;
    }
  }
#endif
  std::this_thread::sleep_until(when);
}

void FrameLimiter::wait(int framesPerSecond) {
  auto const now = Clock::now();
  if (framesPerSecond <= 0) {
    target = now;
    return;
  }
  auto const period = std::chrono::nanoseconds(1'000'000'000LL / framesPerSecond);
  target += period;
  if (target < now) {
    target = now; // late: the frame is not made up for
  } else if (target > now + period) {
    target = now + period; // (the limit was lowered, or the clock jumped)
  }
  float const spinUs = std::clamp(lateness + SPIN_MARGIN_US, MIN_SPIN_US, MAX_SPIN_US);
  auto const wakeAt = target - std::chrono::microseconds(static_cast<long long>(spinUs));
  if (wakeAt > now) {
    sleepUntil(wakeAt);
    // How late it woke up: up to the longest stretch that is spent looking at the clock at once, and let go of slowly.
    float const late = std::chrono::duration<float, std::micro>(Clock::now() - wakeAt).count();
    lateness = std::max(std::min(late, MAX_SPIN_US), lateness * 0.97f);
  }
  while (Clock::now() < target) {
    std::this_thread::yield();
  }
}
