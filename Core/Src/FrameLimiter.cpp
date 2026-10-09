#include "Engine/FrameLimiter.hpp"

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

// The last stretch of a wait is spent looking at the clock instead of asleep: a sleep can wake up this much late.
constexpr std::chrono::microseconds SPIN{1500};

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

void FrameLimiter::wait() {
  auto const now = Clock::now();
  if (limit <= 0) {
    target = now;
    return;
  }
  auto const period = std::chrono::nanoseconds(1'000'000'000LL / limit);
  target += period;
  if (target < now) {
    target = now; // late: the frame is not made up for
  } else if (target > now + period) {
    target = now + period; // (the limit was lowered, or the clock jumped)
  }
  sleepUntil(target - SPIN);
  while (Clock::now() < target) {
    std::this_thread::yield();
  }
}
