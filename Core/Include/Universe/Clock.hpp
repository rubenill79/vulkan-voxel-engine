#pragma once

#include <cmath>
#include <compare>
#include <cstdint>
#include <limits>

#include "Assert/Assert.hpp"
#include "Math/Integer.hpp"

namespace universe {

/*
 * The universe's clock is an integer (Docs/adr/008-numeric-model-frames-and-time.md, decision 4): a count of ticks of 2^-20
 * of a second (0.95 microseconds) in an `int64_t`, which reaches 278,000 years either side of the start. A `double` of
 * seconds is 1.2e-7 s coarse at 32 years and 1.2e-4 s at 32,000 years, and the Earth moves 30 km a second: 3.6 mm and 3.6 m
 * of orbit. An integer is exact, associative and the same on every machine, so a save holds it as it is and an orbit's
 * phase is `ticks mod period` in integers, converted to a `double` only at the end.
 *
 * `Time` is a moment and `Duration` a length, so that the two are not added by mistake. Arithmetic **saturates** at the ends
 * of the range (the same value on every machine, never undefined), and a conversion from a `double` is a floor of
 * `ticks + 1/2` that saturates too, a NaN being 0. Only the tick's own unit is a power of two: a simulation step of 64 Hz is
 * 16,384 ticks exactly; one of 60 Hz is not (17,476.27), so a simulation at 60 Hz counts its steps and asks `ofSteps` for the
 * time of the n-th, which is exact with no drift.
 */

inline constexpr int ticksPerSecondLog2 = 20;
inline constexpr std::int64_t ticksPerSecond = std::int64_t{1} << ticksPerSecondLog2;

/** @brief A length of time, in ticks. */
struct Duration {
  std::int64_t ticks = 0;
  friend constexpr auto operator<=>(Duration, Duration) = default;
};

/** @brief A moment of the universe's time, in ticks from its start (negative before it). */
struct Time {
  std::int64_t ticks = 0;
  friend constexpr auto operator<=>(Time, Time) = default;
};

namespace detail {

constexpr std::int64_t saturatingAdd(std::int64_t a, std::int64_t b) noexcept {
  std::int64_t sum = 0;
  if (__builtin_add_overflow(a, b, &sum)) {
    return a < 0 ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
  }
  return sum;
}

constexpr std::int64_t saturatingNegate(std::int64_t a) noexcept {
  return a == std::numeric_limits<std::int64_t>::min() ? std::numeric_limits<std::int64_t>::max() : -a;
}

// A 128-bit signed integer, for the products of a tick count and a rate, which do not fit in 64 bits.
__extension__ typedef __int128 Int128;

constexpr std::int64_t saturate(Int128 value) noexcept {
  if (value > std::numeric_limits<std::int64_t>::max()) {
    return std::numeric_limits<std::int64_t>::max();
  }
  if (value < std::numeric_limits<std::int64_t>::min()) {
    return std::numeric_limits<std::int64_t>::min();
  }
  return static_cast<std::int64_t>(value);
}

/** @brief floor(a / b) for a positive `b`, in 128 bits. */
constexpr Int128 floorDiv128(Int128 a, Int128 b) noexcept {
  Int128 quotient = a / b;
  if ((a % b) < 0) {
    --quotient;
  }
  return quotient;
}

} // namespace detail

constexpr Duration operator-(Duration d) noexcept { return {detail::saturatingNegate(d.ticks)}; }
constexpr Duration operator+(Duration a, Duration b) noexcept { return {detail::saturatingAdd(a.ticks, b.ticks)}; }
constexpr Duration operator-(Duration a, Duration b) noexcept { return a + (-b); }
constexpr Time operator+(Time t, Duration d) noexcept { return {detail::saturatingAdd(t.ticks, d.ticks)}; }
constexpr Time operator-(Time t, Duration d) noexcept { return t + (-d); }
/** @brief The length from `from` to `to`: `from + (to - from) == to` unless it saturates. */
constexpr Duration operator-(Time to, Time from) noexcept {
  std::int64_t difference = 0;
  if (__builtin_sub_overflow(to.ticks, from.ticks, &difference)) {
    return {to.ticks < from.ticks ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max()};
  }
  return {difference};
}

/** @brief A number of seconds as a duration: the nearest tick (a half goes up), saturating; NaN is 0. */
inline Duration durationFromSeconds(double seconds) noexcept {
  // A scaling by a power of two is exact, and so is the fraction left over by a floor: nothing is rounded but the result. (A
  // fraction of a half or more means |scaled| is under 2^52, where the floor is far from the end of the range: no overflow.)
  double const scaled = seconds * static_cast<double>(ticksPerSecond);
  double const floored = std::floor(scaled);
  std::int64_t ticks = math::floorToInt64(floored);
  if (scaled - floored >= 0.5) {
    ++ticks;
  }
  return {ticks};
}

/** @brief A duration in seconds, rounded once: exact while it is under 2^53 ticks (272 years). */
inline double toSeconds(Duration d) noexcept { return static_cast<double>(d.ticks) * (1.0 / static_cast<double>(ticksPerSecond)); }

/** @brief A moment in seconds from the start, rounded once (the same exactness as `toSeconds(Duration)`). */
inline double toSeconds(Time t) noexcept { return toSeconds(Duration{t.ticks}); }

/**
 * @brief The length of `steps` steps of a simulation that runs `stepsPerSecond` times a second: floor(steps * 2^20 / rate),
 * exact in 128 bits, saturating. A 60 Hz simulation asks for the time of its n-th step and gets no drift, whatever the
 * length of the run. The rate must be positive.
 */
inline Duration ofSteps(std::int64_t steps, std::int64_t stepsPerSecond) noexcept {
  ENGINE_ASSERT(stepsPerSecond > 0, "a simulation rate is positive");
  if (stepsPerSecond <= 0) {
    return {};
  }
  return {detail::saturate(detail::floorDiv128(static_cast<detail::Int128>(steps) * ticksPerSecond, stepsPerSecond))};
}

/**
 * @brief The fraction of a period that `time` has run, from 0 up to but not including 1: `(ticks mod period) / period`.
 *
 * The remainder is taken in integers, so the phase has the digits of a `double` however old the universe is; both numbers
 * of the quotient are exact below 2^53 ticks (272 years: a period of Pluto's is under it), and rounded once above, where a
 * remainder a few ticks short of the period would round up to 1: that one is held at the largest double below 1. The
 * remainder is never negative, so a time before the start gives the phase that a full period earlier would. The period must
 * be positive.
 */
inline double phaseOf(Time time, Duration period) noexcept {
  ENGINE_ASSERT(period.ticks > 0, "a period is positive");
  if (period.ticks <= 0) {
    return 0.0;
  }
  double const phase = static_cast<double>(math::floorMod(time.ticks, period.ticks)) / static_cast<double>(period.ticks);
  return phase < 1.0 ? phase : 0x1.fffffffffffffp-1;
}

/**
 * @brief Time that runs faster or slower than the real one by a rational factor, with no drift.
 *
 * `advance(real)` returns `real * numerator / denominator` rounded down to a tick and keeps what it rounded away, to add to the
 * next one, so that the sum of any number of steps is the floor of the sum of the exact products: a million steps of a
 * 60 Hz frame at a warp of 1/3 end on the very tick that the whole run would have. A factor of 0 stops time and a negative
 * one runs it backwards. The remainder is lost, once, when the factor is changed (it is counted in the old denominator).
 */
class Warp {
public:
  /** @brief A warp by `numerator / denominator`; the denominator must be positive. */
  constexpr Warp(std::int64_t numerator = 1, std::int64_t denominator = 1) noexcept
      : numerator_(numerator), denominator_(denominator > 0 ? denominator : 1) {
    ENGINE_ASSERT(denominator > 0, "a warp's denominator is positive");
  }

  /** @brief The universe's time that passes while `real` of the real one does. A result out of range saturates. */
  constexpr Duration advance(Duration real) noexcept {
    detail::Int128 const total = static_cast<detail::Int128>(real.ticks) * numerator_ + carry_;
    detail::Int128 const whole = detail::floorDiv128(total, denominator_);
    std::int64_t const result = detail::saturate(whole);
    // (Past the range the remainder means nothing: the result is already the edge.)
    carry_ = result == whole ? static_cast<std::int64_t>(total - whole * denominator_) : 0;
    return {result};
  }

  /** @brief Change the factor; what was left over from the old one is dropped. */
  constexpr void set(std::int64_t numerator, std::int64_t denominator) noexcept {
    ENGINE_ASSERT(denominator > 0, "a warp's denominator is positive");
    numerator_ = numerator;
    denominator_ = denominator > 0 ? denominator : 1;
    carry_ = 0;
  }

  constexpr std::int64_t numerator() const noexcept { return numerator_; }
  constexpr std::int64_t denominator() const noexcept { return denominator_; }
  /** @brief What is waiting for the next step, in units of 1/denominator of a tick (0 up to denominator - 1). */
  constexpr std::int64_t carry() const noexcept { return carry_; }

private:
  std::int64_t numerator_;
  std::int64_t denominator_;
  std::int64_t carry_ = 0;
};

} // namespace universe
