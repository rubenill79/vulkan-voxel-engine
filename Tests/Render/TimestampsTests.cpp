// The arithmetic of a device's timestamps (Docs/adr/012-input-ui-and-gpu-timing.md, section F): what the valid bits mean, the ticks between two
// timestamps across a wrap of the counter, and the device's clock placed on the profiler's. Pure: no device. The pool on a real GPU is
// `Tests/RenderGpu/TimestampGpuTests.cpp`.

#include <cstdint>
#include <limits>

#include <doctest/doctest.h>

#include "Cvar/Cvar.hpp"
#include "RHI/RenderCvars.hpp"
#include "RHI/Timestamps.hpp"

using namespace rhi;

namespace {
constexpr std::uint64_t maxU64 = std::numeric_limits<std::uint64_t>::max();
} // namespace

TEST_CASE("the_valid_bits_of_a_timestamp_are_a_mask_and_64_or_more_is_every_bit") {
  CHECK(timestampMask(1) == 1);
  CHECK(timestampMask(8) == 0xFF);
  CHECK(timestampMask(36) == 0xF'FFFF'FFFF);
  CHECK(timestampMask(48) == 0xFFFF'FFFF'FFFF);
  CHECK(timestampMask(63) == (std::uint64_t{1} << 63) - 1);
  CHECK(timestampMask(64) == maxU64);
  CHECK(timestampMask(65) == maxU64); // not a value a device reports, and not undefined behaviour either
}

TEST_CASE("the_ticks_from_one_timestamp_to_a_later_one_are_right_across_a_wrap_of_the_counter") {
  for (std::uint32_t const bits : {36u, 48u, 64u}) {
    CAPTURE(bits);
    std::uint64_t const mask = timestampMask(bits);
    CHECK(elapsedTicks(100, 250, bits) == 150);
    CHECK(elapsedTicks(7, 7, bits) == 0);
    // The counter wraps between the two: begin is near the top, end has started again from zero.
    CHECK(elapsedTicks(mask - 9, 20, bits) == 30);
    CHECK(elapsedTicks(mask, 0, bits) == 1);
    CHECK(elapsedTicks(0, mask, bits) == mask);
  }
}

TEST_CASE("bits_above_the_valid_ones_are_not_part_of_the_difference") {
  // A device must give zeros there; a value that has garbage in them is still read as its valid bits.
  CHECK(elapsedTicks(0xAB00'0000'0000'0000ull | 100, 150, 48) == 50);
  CHECK(elapsedTicks(100, 0xCD00'0000'0000'0000ull | 150, 48) == 50);
}

TEST_CASE("the_signed_ticks_between_two_moments_are_the_short_way_round_the_counter") {
  for (std::uint32_t const bits : {36u, 48u, 64u}) {
    CAPTURE(bits);
    std::uint64_t const mask = timestampMask(bits);
    CHECK(signedElapsedTicks(1000, 1500, bits) == 500);
    CHECK(signedElapsedTicks(1500, 1000, bits) == -500);
    CHECK(signedElapsedTicks(5, 5, bits) == 0);
    // Across the wrap, both ways.
    CHECK(signedElapsedTicks(mask - 4, 10, bits) == 15);
    CHECK(signedElapsedTicks(10, mask - 4, bits) == -15);
    CHECK(signedElapsedTicks(mask, 0, bits) == 1);
    CHECK(signedElapsedTicks(0, mask, bits) == -1);
  }
}

TEST_CASE("the_signed_ticks_turn_at_half_the_counter") {
  for (std::uint32_t const bits : {36u, 48u}) {
    CAPTURE(bits);
    std::uint64_t const mask = timestampMask(bits);
    std::uint64_t const half = mask >> 1;
    CHECK(signedElapsedTicks(0, half, bits) == static_cast<std::int64_t>(half));         // the largest step forward
    CHECK(signedElapsedTicks(0, half + 1, bits) == -static_cast<std::int64_t>(half + 1)); // one more is the other way round
    CHECK(signedElapsedTicks(0, half + 1, bits) == -static_cast<std::int64_t>(mask - (half + 1) + 1));
  }
  // 64 bits: two's complement is the circle.
  CHECK(signedElapsedTicks(0, std::uint64_t{1} << 63, 64) == std::numeric_limits<std::int64_t>::min());
  CHECK(signedElapsedTicks(0, (std::uint64_t{1} << 63) - 1, 64) == std::numeric_limits<std::int64_t>::max());
  CHECK(signedElapsedTicks(maxU64, 1, 64) == 2);
}

TEST_CASE("a_device_timestamp_is_placed_on_the_profilers_clock_from_the_calibrated_pair") {
  GpuClock clock;
  clock.validBits = 64;
  clock.periodNs = 1.0;
  clock.calibrated = true;
  clock.deviceTicks = 1'000'000;
  clock.hostNs = 5'000'000;
  CHECK(clock.toHostNs(1'000'000) == 5'000'000);
  CHECK(clock.toHostNs(1'000'250) == 5'000'250);
  CHECK(clock.toHostNs(999'750) == 4'999'750); // before the calibration: the pair is not a boundary, only a point of reference

  clock.periodNs = 2.5; // a tick is 2.5 ns
  CHECK(clock.toHostNs(1'000'400) == 5'001'000);
  CHECK(clock.toHostNs(999'600) == 4'999'000);
}

TEST_CASE("the_placement_rounds_to_the_nearest_nanosecond_and_never_goes_below_zero") {
  GpuClock clock;
  clock.validBits = 64;
  clock.periodNs = 0.4;
  clock.deviceTicks = 100;
  clock.hostNs = 1000;
  CHECK(clock.toHostNs(103) == 1001); // 1.2 ns
  CHECK(clock.toHostNs(104) == 1002); // 1.6 ns
  CHECK(clock.toHostNs(100 - 3) == 999);
  clock.hostNs = 10;
  clock.periodNs = 1.0;
  CHECK(clock.toHostNs(100 - 50) == 0); // 40 ns before the start of the clock
}

TEST_CASE("the_placement_is_right_when_the_counter_wrapped_between_the_calibration_and_the_timestamp") {
  for (std::uint32_t const bits : {36u, 48u}) {
    CAPTURE(bits);
    std::uint64_t const mask = timestampMask(bits);
    GpuClock clock;
    clock.validBits = bits;
    clock.periodNs = 1.0;
    clock.calibrated = true;
    clock.deviceTicks = mask - 99;
    clock.hostNs = 1'000'000;
    CHECK(clock.toHostNs(mask) == 1'000'099);
    CHECK(clock.toHostNs(0) == 1'000'100);    // wrapped
    CHECK(clock.toHostNs(400) == 1'000'500);  // wrapped
    CHECK(clock.toHostNs(mask - 199) == 999'900); // before the calibration, no wrap needed
    // A timestamp from before a calibration that was taken just after the wrap.
    clock.deviceTicks = 50;
    CHECK(clock.toHostNs(mask - 9) == 1'000'000 - 60);
  }
}

TEST_CASE("the_placement_ignores_bits_above_the_valid_ones_in_the_timestamp") {
  GpuClock clock;
  clock.validBits = 48;
  clock.periodNs = 1.0;
  clock.deviceTicks = 1000;
  clock.hostNs = 50'000;
  CHECK(clock.toHostNs(0xFF00'0000'0000'0000ull | 1100) == 50'100);
}

TEST_CASE("gpu_timing_is_a_live_cvar_that_starts_off") {
  // Off because the measured cost of an empty frame was over the ADR's 1% (ADR 012, "Result"): the viewer times the GPU anyway while the debug windows
  // are shown or the profiler is on.
  cvar::Registry registry;
  RenderCvars const cvars(registry);
  registry.finishStartup();
  CHECK_FALSE(cvars.gpuTiming.get());
  CHECK(registry.set("render.gpu_timing", "true"));
  CHECK_FALSE(registry.info("render.gpu_timing")->pendingRestart);
  CHECK(cvars.gpuTiming.get());
  CHECK(registry.set("render.gpu_timing", "false"));
  CHECK_FALSE(cvars.gpuTiming.get());
}
