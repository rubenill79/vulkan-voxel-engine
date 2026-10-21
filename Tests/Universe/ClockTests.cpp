#include <cmath>
#include <cstdint>
#include <limits>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Math/Random.hpp"
#include "Universe/Clock.hpp"

namespace {

constexpr std::int64_t maxTicks = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t minTicks = std::numeric_limits<std::int64_t>::min();

__extension__ typedef __int128 Int128;

int failures = 0;
void countFailure(assertion::Failure const &) { ++failures; }

} // namespace

TEST_CASE("the_clock_counts_ticks_of_two_to_the_minus_twenty_of_a_second") {
  static_assert(universe::ticksPerSecond == 1'048'576);
  CHECK(universe::toSeconds(universe::Duration{universe::ticksPerSecond}) == 1.0);
  CHECK(universe::toSeconds(universe::Duration{1}) == 0x1p-20);
  CHECK(universe::toSeconds(universe::Time{-universe::ticksPerSecond * 3}) == -3.0);
  CHECK(universe::Duration{} == universe::Duration{0});
  CHECK(universe::Time{3} < universe::Time{4});
  CHECK(universe::Duration{-1} < universe::Duration{0});
  // A step of 64 Hz is a whole number of ticks.
  CHECK(universe::ofSteps(1, 64).ticks == 16'384);
  CHECK(universe::ofSteps(64, 64).ticks == universe::ticksPerSecond);
}

TEST_CASE("a_number_of_seconds_becomes_the_nearest_tick_and_a_half_goes_up") {
  CHECK(universe::durationFromSeconds(1.0).ticks == universe::ticksPerSecond);
  CHECK(universe::durationFromSeconds(-2.0).ticks == -2 * universe::ticksPerSecond);
  CHECK(universe::durationFromSeconds(0.0).ticks == 0);
  CHECK(universe::durationFromSeconds(-0.0).ticks == 0);
  CHECK(universe::durationFromSeconds(0x1p-20).ticks == 1);
  CHECK(universe::durationFromSeconds(0x1p-21).ticks == 1);                  // half a tick: up
  CHECK(universe::durationFromSeconds(std::nextafter(0x1p-21, 0.0)).ticks == 0); // just under half: down
  CHECK(universe::durationFromSeconds(0x1.8p-20).ticks == 2);                // one and a half: up
  CHECK(universe::durationFromSeconds(-0x1p-21).ticks == 0);                 // minus half a tick: up, toward zero
  CHECK(universe::durationFromSeconds(std::nextafter(-0x1p-21, -1.0)).ticks == -1);
  CHECK(universe::durationFromSeconds(-0x1.8p-20).ticks == -1);              // minus one and a half: up
  // The nearest double below one half, whose sum with a half rounds up to one: the exact fraction decides.
  CHECK(universe::durationFromSeconds(0.49999999999999994 * 0x1p-20).ticks == 0);
}

TEST_CASE("a_number_of_seconds_out_of_range_saturates_and_nan_is_zero") {
  CHECK(universe::durationFromSeconds(1e30).ticks == maxTicks);
  CHECK(universe::durationFromSeconds(-1e30).ticks == minTicks);
  CHECK(universe::durationFromSeconds(std::numeric_limits<double>::infinity()).ticks == maxTicks);
  CHECK(universe::durationFromSeconds(-std::numeric_limits<double>::infinity()).ticks == minTicks);
  CHECK(universe::durationFromSeconds(std::numeric_limits<double>::quiet_NaN()).ticks == 0);
  CHECK(universe::durationFromSeconds(4398046511104.0).ticks == std::int64_t{1} << 62); // 2^42 s: still in range
  CHECK(universe::durationFromSeconds(8796093022208.0).ticks == maxTicks);              // 2^43 s: 2^63 ticks, out
}

TEST_CASE("ticks_become_seconds_exactly_below_two_to_the_fifty_three_and_rounded_once_above") {
  math::Stream stream(51, 1);
  for (int i = 0; i < 20'000; ++i) {
    universe::Duration const d{static_cast<std::int64_t>(stream.next() >> 12) - (std::int64_t{1} << 51)}; // under 2^52 in size
    CHECK(universe::durationFromSeconds(universe::toSeconds(d)) == d);
    CHECK(universe::toSeconds(d) * 1048576.0 == static_cast<double>(d.ticks));
  }
  // Above 2^53 the conversion to a double rounds to the nearest (to even): 2^53 + 1 is not a double.
  CHECK(universe::toSeconds(universe::Duration{(std::int64_t{1} << 53) + 1}) == 0x1p+33);
  CHECK(universe::toSeconds(universe::Duration{(std::int64_t{1} << 53) + 3}) == 0x1p+33 + 0x1p-18);
  CHECK(universe::toSeconds(universe::Time{std::int64_t{1} << 62}) == 4398046511104.0);
}

TEST_CASE("clock_arithmetic_saturates_at_the_ends_of_the_range_and_is_otherwise_exact") {
  using universe::Duration;
  using universe::Time;
  CHECK((Time{maxTicks} + Duration{1}).ticks == maxTicks);
  CHECK((Time{maxTicks - 1} + Duration{1}).ticks == maxTicks);
  CHECK((Time{minTicks} + Duration{-1}).ticks == minTicks);
  CHECK((Time{minTicks} - Duration{1}).ticks == minTicks);
  CHECK((Time{0} - Duration{minTicks}).ticks == maxTicks); // (minus the smallest saturates to the largest)
  CHECK((-Duration{minTicks}).ticks == maxTicks);
  CHECK((-Duration{5}).ticks == -5);
  CHECK((Duration{maxTicks} + Duration{maxTicks}).ticks == maxTicks);
  CHECK((Duration{minTicks} + Duration{minTicks}).ticks == minTicks);
  CHECK((Duration{minTicks} - Duration{1}).ticks == minTicks);
  CHECK((Time{maxTicks} - Time{minTicks}).ticks == maxTicks);
  CHECK((Time{minTicks} - Time{maxTicks}).ticks == minTicks);
  CHECK((Time{7} - Time{10}).ticks == -3);

  math::Stream stream(51, 2);
  for (int i = 0; i < 20'000; ++i) {
    Time const a{static_cast<std::int64_t>(stream.next()) / 4};
    Time const b{static_cast<std::int64_t>(stream.next()) / 4};
    CHECK(a + (b - a) == b);
    CHECK((a + Duration{3}) - Duration{3} == a);
  }
}

TEST_CASE("the_time_of_the_nth_step_is_exact_with_no_drift_at_a_rate_that_is_not_a_power_of_two") {
  // 10^13 steps of 60 Hz: the product with 2^20 needs more than 64 bits.
  CHECK(universe::ofSteps(10'000'000'000'000, 60).ticks == 174'762'666'666'666'666);
  CHECK(universe::ofSteps(0, 60).ticks == 0);
  CHECK(universe::ofSteps(60, 60).ticks == universe::ticksPerSecond);
  CHECK(universe::ofSteps(-1, 60).ticks == -17'477); // a floor: toward minus infinity
  CHECK(universe::ofSteps(1, 60).ticks == 17'476);
  CHECK(universe::ofSteps(3, 60).ticks == 52'428);
  CHECK(universe::ofSteps(maxTicks, 1).ticks == maxTicks);
  CHECK(universe::ofSteps(minTicks, 1).ticks == minTicks);
  CHECK(universe::ofSteps(std::int64_t{1} << 62, 60).ticks == maxTicks);
  // A year of steps at 60 Hz is not 60 times the step: the drift of adding the rounded step.
  std::int64_t const yearOfSteps = 60LL * 86'400 * 365;
  CHECK(universe::ofSteps(yearOfSteps, 60).ticks == 86'400LL * 365 * universe::ticksPerSecond);
  CHECK(universe::ofSteps(1, 60).ticks * yearOfSteps != universe::ofSteps(yearOfSteps, 60).ticks);
}

TEST_CASE("the_phase_of_a_period_is_taken_in_integers") {
  using universe::Duration;
  using universe::Time;
  Duration const period{1000};
  CHECK(universe::phaseOf(Time{0}, period) == 0.0);
  CHECK(universe::phaseOf(Time{250}, period) == 0.25);
  CHECK(universe::phaseOf(Time{999}, period) == 0.999);
  CHECK(universe::phaseOf(Time{1000}, period) == 0.0);
  CHECK(universe::phaseOf(Time{1001}, period) == 0.001);
  CHECK(universe::phaseOf(Time{-1}, period) == 0.999); // before the start: a floor, not a negative phase
  CHECK(universe::phaseOf(Time{-1000}, period) == 0.0);
  CHECK(universe::phaseOf(Time{-250}, period) == 0.75);
  CHECK(universe::phaseOf(Time{0}, Duration{1}) == 0.0);
  // Far from the start the phase has all its digits: a million periods and a quarter.
  CHECK(universe::phaseOf(Time{1'000'000'000'000 + 250}, period) == 0.25);
  CHECK(universe::phaseOf(Time{maxTicks}, Duration{maxTicks}) == 0.0);
  // (The remainder over the period rounds to 1 in a double: the phase is held at the largest double below it.)
  CHECK(universe::phaseOf(Time{maxTicks - 1}, Duration{maxTicks}) == 0x1.fffffffffffffp-1);
  CHECK(universe::phaseOf(Time{minTicks}, Duration{4}) == 0.0);
  // Never 1, however near the end of the period: the largest below is the largest double below one.
  double const nearEnd = universe::phaseOf(Time{(std::int64_t{1} << 53) - 1}, Duration{std::int64_t{1} << 53});
  CHECK(nearEnd < 1.0);
  CHECK(nearEnd == 1.0 - 0x1p-53);
}

TEST_CASE("a_warp_carries_what_it_rounds_away_so_that_any_number_of_steps_end_on_the_exact_tick") {
  // One third: a tick at a time gives nothing if each step is rounded down alone, and a third of the steps with the carry.
  universe::Warp third(1, 3);
  std::int64_t total = 0;
  for (int i = 0; i < 3000; ++i) {
    total += third.advance(universe::Duration{1}).ticks;
  }
  CHECK(total == 1000);
  CHECK(third.carry() == 0);

  // A million frames of 60 Hz at several warps: after every step the total is the floor of the exact product.
  struct Factor {
    std::int64_t numerator;
    std::int64_t denominator;
  };
  for (Factor const f : {Factor{1, 1}, Factor{1000, 1}, Factor{1, 3}, Factor{7, 13}, Factor{1'000'000, 1}, Factor{-3, 7}, Factor{0, 5}}) {
    CAPTURE(f.numerator);
    CAPTURE(f.denominator);
    universe::Warp warp(f.numerator, f.denominator);
    std::int64_t sum = 0;
    bool every = true;
    std::int64_t const step = universe::ofSteps(1, 60).ticks;
    for (std::int64_t i = 1; i <= 100'000; ++i) {
      sum += warp.advance(universe::Duration{step}).ticks;
      Int128 const exact = static_cast<Int128>(i) * step * f.numerator;
      Int128 expected = exact / f.denominator;
      if (exact % f.denominator < 0) {
        --expected;
      }
      every = every && (static_cast<Int128>(sum) == expected) && warp.carry() >= 0 && warp.carry() < f.denominator;
    }
    CHECK(every);
  }
}

TEST_CASE("a_warp_runs_backwards_stops_and_saturates") {
  universe::Warp backwards(-1, 2);
  CHECK(backwards.advance(universe::Duration{10}).ticks == -5);
  CHECK(backwards.advance(universe::Duration{1}).ticks == -1); // -0.5 floors to -1, leaving +0.5
  CHECK(backwards.advance(universe::Duration{1}).ticks == 0);  // the carry of a half, and -0.5: nothing, exactly
  universe::Warp stopped(0, 1);
  CHECK(stopped.advance(universe::Duration{123'456}).ticks == 0);
  universe::Warp fast(1'000'000'000'000'000'000, 1);
  CHECK(fast.advance(universe::Duration{1000}).ticks == maxTicks);
  CHECK(fast.carry() == 0);
  universe::Warp fastBackwards(-1'000'000'000'000'000'000, 1);
  CHECK(fastBackwards.advance(universe::Duration{1000}).ticks == minTicks);
  universe::Warp huge(maxTicks, maxTicks);
  CHECK(huge.advance(universe::Duration{maxTicks}).ticks == maxTicks); // (the factor is 1 and the product needs 126 bits)
  CHECK(huge.advance(universe::Duration{-12345}).ticks == -12345);
}

TEST_CASE("changing_a_warp_drops_the_carry") {
  universe::Warp warp(1, 3);
  CHECK(warp.advance(universe::Duration{1}).ticks == 0);
  CHECK(warp.carry() == 1);
  warp.set(2, 5);
  CHECK(warp.carry() == 0);
  CHECK(warp.numerator() == 2);
  CHECK(warp.denominator() == 5);
  CHECK(warp.advance(universe::Duration{5}).ticks == 2);
}

TEST_CASE("a_rate_a_period_or_a_denominator_that_is_not_positive_is_refused_without_dividing_by_it") {
  assertion::ScopedHandler const handler(&countFailure);
  failures = 0;
  // (Debug builds report each of these as a failed assertion and go on; a Release build has no assertion and goes on.)
  CHECK(universe::ofSteps(5, 0).ticks == 0);
  CHECK(universe::ofSteps(5, -60).ticks == 0);
  CHECK(universe::phaseOf(universe::Time{5}, universe::Duration{0}) == 0.0);
  CHECK(universe::phaseOf(universe::Time{5}, universe::Duration{-3}) == 0.0);
  universe::Warp zero(3, 0); // a denominator of 0 is taken as 1
  CHECK(zero.denominator() == 1);
  CHECK(zero.advance(universe::Duration{10}).ticks == 30);
  universe::Warp negative(1, -4);
  CHECK(negative.denominator() == 1);
  universe::Warp changed(1, 2);
  changed.set(7, 0);
  CHECK(changed.numerator() == 7);
  CHECK(changed.denominator() == 1);
  changed.set(2, -5);
  CHECK(changed.numerator() == 2);
  CHECK(changed.denominator() == 1);
#ifndef NDEBUG
  CHECK(failures == 8); // two for ofSteps, two for phaseOf, two constructors, two set calls
#endif
}

TEST_CASE("a_warp_that_saturates_leaves_no_carry_for_the_next_step") {
  universe::Warp warp(1'000'000'000'000'000'001, 3);
  CHECK(warp.advance(universe::Duration{1000}).ticks == maxTicks); // 10^21 / 3 ticks: far over the range
  CHECK(warp.carry() == 0);                                        // (the remainder of the product by 3 would be 2)
  universe::Warp backwards(-1'000'000'000'000'000'001, 3);
  CHECK(backwards.advance(universe::Duration{1000}).ticks == minTicks);
  CHECK(backwards.carry() == 0);
}
