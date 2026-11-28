#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <string_view>
#include <thread>

#include <doctest/doctest.h>

#include "Exposure/Exposure.hpp"
#include "Jobs/JobSystem.hpp"

// The light meter (Docs/adr/021-stars-and-the-night-sky.md, section D): a light query costs 4 to 60 ms (found by a probe: the model's first version asked for it every frame), so a frame asks
// a meter, which measures on a job when the camera has moved and answers with the latest finished ratio.

namespace {

using exposure::LightMeter;
using exposure::LightQuery;

constexpr double degrees = std::numbers::pi / 180.0;

/** A camera `height` metres over an Earth with air and a sun `elevation` degrees up, a few steps so that a measurement is quick. */
LightQuery earth(double height, double elevation, std::uint32_t steps = 6) {
  LightQuery query;
  query.air = atmosphere::earthAtmosphere();
  query.planetRadius = 6371000.0;
  query.cameraHeight = height;
  query.up = {0.0, 1.0, 0.0};
  query.sun = {std::cos(elevation * degrees), std::sin(elevation * degrees), 0.0};
  query.steps = steps;
  return query;
}

/** A query whose sun has the cosine `mu` to the vertical. */
LightQuery withCosine(double mu, double height = 0.0) {
  LightQuery query = earth(height, 0.0);
  query.sun = {std::sqrt(1.0 - mu * mu), mu, 0.0};
  return query;
}

/** Measure `query` to the end on a pool that has no workers: the call that starts the measurement and then the wait that runs it. */
double measured(LightMeter &meter, LightQuery const &query) {
  meter.update(query);
  meter.waitIdle();
  return meter.ratio();
}

} // namespace

TEST_CASE("exposure_a_light_meter_answers_one_until_a_measurement_has_finished_and_then_the_ratio_of_the_query") {
  jobs::JobSystem pool(0);
  LightMeter meter(pool);
  CHECK(meter.ratio() == 1.0);
  CHECK_FALSE(meter.measuring());
  LightQuery const query = earth(1665.0, 20.0);

  CHECK(meter.update(query) == 1.0); // nothing has finished: the answer is one, and a measurement is on its way
  CHECK(meter.measuring());
  CHECK(meter.stats().started == 1);
  CHECK(meter.stats().finished == 0);
  CHECK(meter.update(query) == 1.0); // still in flight (no worker has run it)

  meter.waitIdle();
  CHECK_FALSE(meter.measuring());
  double const expected = exposure::lightRatio(query);
  CHECK(expected > 0.1);
  CHECK(expected < 1.0);
  CHECK(meter.ratio() == expected); // the same code on the same query: the same bits
  CHECK(meter.update(query) == expected);
  CHECK(meter.stats().started == 1);
  CHECK(meter.stats().finished == 1);
  CHECK(meter.stats().references == 1);
}

TEST_CASE("exposure_a_light_meter_measures_a_noon_as_one_and_a_deep_night_as_nothing") {
  jobs::JobSystem pool(0);
  LightMeter meter(pool);
  CHECK(measured(meter, earth(0.0, 90.0)) == doctest::Approx(1.0).epsilon(1e-9));
  CHECK(measured(meter, earth(0.0, -30.0)) < 1.0e-9);
  LightQuery airless = earth(0.0, 60.0);
  airless.air.reset();
  CHECK(measured(meter, airless) == doctest::Approx(0.8660254).epsilon(1e-6)); // the ground's cosine over the noon's 1
  airless.sun = {std::cos(-10.0 * degrees), std::sin(-10.0 * degrees), 0.0};
  CHECK(measured(meter, airless) == 0.0);
  // A query with no direction to the sun (or to the vertical) is no light, not a failure.
  LightQuery lost = earth(0.0, 30.0);
  lost.sun = {0.0, 0.0, 0.0};
  CHECK(measured(meter, lost) == 0.0);
  lost = earth(0.0, 30.0);
  lost.up = {0.0, 0.0, 0.0};
  CHECK(measured(meter, lost) == 0.0);
}

TEST_CASE("exposure_a_light_meter_does_not_measure_again_for_a_camera_that_has_hardly_moved") {
  jobs::JobSystem pool(0);
  LightMeter meter(pool);
  LightQuery const first = earth(0.0, 30.0);
  measured(meter, first);
  REQUIRE(meter.stats().started == 1);
  // Ten metres up (the tolerance is 20 m at the ground) and a twentieth of a degree of the sun (a cosine of 0.0008 at 30 degrees).
  LightQuery near = earth(10.0, 30.05);
  meter.update(near);
  CHECK_FALSE(meter.measuring());
  CHECK(meter.stats().started == 1);
  // The same query as often as a frame likes.
  for (int frame = 0; frame < 50; ++frame) {
    meter.update(first);
  }
  CHECK(meter.stats().started == 1);
  CHECK(meter.ratio() == exposure::lightRatio(first));
}

TEST_CASE("exposure_a_light_meter_measures_again_when_the_height_the_sun_or_the_world_moves") {
  jobs::JobSystem pool(0);
  LightMeter meter(pool);
  LightQuery base = earth(1000.0, 30.0);
  measured(meter, base);
  CHECK(meter.stats().started == 1);
  CHECK(meter.stats().references == 1);

  // The height: the tolerance is 20 m and two hundredths of the height, so 1,000 m allows 40 m.
  measured(meter, earth(1100.0, 30.0));
  CHECK(meter.stats().started == 2);
  // The sun: a degree.
  measured(meter, earth(1100.0, 31.0));
  CHECK(meter.stats().started == 3);
  // Neither the height nor the sun is the noon's luminance's: it is not made again.
  CHECK(meter.stats().references == 1);

  // The radius, the steps, the air and an airless ground's albedo are.
  LightQuery other = earth(1100.0, 31.0);
  other.planetRadius = 3400000.0;
  measured(meter, other);
  CHECK(meter.stats().started == 4);
  CHECK(meter.stats().references == 2);
  other.steps = 8;
  measured(meter, other);
  CHECK(meter.stats().started == 5);
  CHECK(meter.stats().references == 3);
  other.air->mieScaleHeight = 2400.0;
  measured(meter, other);
  CHECK(meter.stats().started == 6);
  CHECK(meter.stats().references == 4);
  other.air.reset();
  measured(meter, other);
  CHECK(meter.stats().started == 7);
  CHECK(meter.stats().references == 5);
  other.groundAlbedo = 0.5f;
  measured(meter, other);
  CHECK(meter.stats().started == 8);
  CHECK(meter.stats().references == 6);
  CHECK(meter.stats().finished == 8);
}

TEST_CASE("exposure_a_light_meter_starts_no_second_measurement_while_one_is_in_flight_and_asks_the_newest_query_after_it") {
  jobs::JobSystem pool(0);
  LightMeter meter(pool);
  LightQuery const first = earth(0.0, 40.0);
  LightQuery const second = earth(0.0, 10.0);
  meter.update(first);
  // The camera has moved a long way, but a measurement is on its way: the meter asks nothing more, and the answer is still one.
  CHECK(meter.update(second) == 1.0);
  CHECK(meter.stats().started == 1);
  meter.waitIdle();
  CHECK(meter.ratio() == exposure::lightRatio(first)); // the first's, not the second's
  // The next frame asks about where the camera is now.
  meter.update(second);
  CHECK(meter.stats().started == 2);
  meter.waitIdle();
  CHECK(meter.ratio() == exposure::lightRatio(second));
  CHECK(meter.ratio() < exposure::lightRatio(first));
}

TEST_CASE("exposure_a_light_meter_measures_on_a_worker_and_its_destructor_waits_for_the_measurement") {
  jobs::JobSystem pool(1);
  {
    LightMeter meter(pool);
    // 64 steps: about 60 ms, which no destructor that does not wait can have waited out.
    meter.update(earth(0.0, 5.0, 64));
    CHECK(meter.stats().started == 1);
  }
  jobs::JobSystem::Stats const stats = pool.sampleStats();
  std::uint64_t finished = 0;
  for (jobs::JobSystem::Stats::Kind const &kind : stats.kinds) {
    if (kind.label != nullptr && std::string_view(kind.label) == "light meter") {
      finished += kind.finished;
    }
  }
  CHECK(finished == 1);
}

TEST_CASE("exposure_a_light_meter_on_a_worker_finishes_without_anyone_waiting") {
  jobs::JobSystem pool(2);
  LightMeter meter(pool);
  LightQuery const query = earth(500.0, 25.0);
  meter.update(query);
  // The measurement is a few milliseconds on another thread: ask each frame, as a program does, until it has been answered.
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (meter.stats().finished == 0 && std::chrono::steady_clock::now() < deadline) {
    meter.update(query);
    std::this_thread::yield();
  }
  REQUIRE(meter.stats().finished == 1);
  CHECK(meter.update(query) == exposure::lightRatio(query));
  CHECK(meter.stats().started == 1);
}

TEST_CASE("exposure_the_meter_asks_again_by_a_rule_of_its_own_at_its_edges") {
  LightQuery const base = withCosine(0.5, 0.0);
  // The sun's cosine: 0.002 is the edge, and an edge is not moving.
  CHECK_FALSE(LightMeter::moved(base, withCosine(0.5019)));
  CHECK_FALSE(LightMeter::moved(base, withCosine(0.4981)));
  CHECK(LightMeter::moved(base, withCosine(0.5021)));
  CHECK(LightMeter::moved(base, withCosine(0.4979)));
  // The height: 20 m and two hundredths of the height asked about, so 100 km allows 2,020 m, and a camera at 0 allows 20.
  LightQuery const high = withCosine(0.5, 100000.0);
  LightQuery up = high;
  up.cameraHeight = 100000.0 + 2000.0;
  CHECK_FALSE(LightMeter::moved(high, up));
  up.cameraHeight = 100000.0 + 2100.0;
  CHECK(LightMeter::moved(high, up));
  up.cameraHeight = 100000.0 - 2100.0;
  CHECK(LightMeter::moved(high, up));
  LightQuery ground = withCosine(0.5, 0.0);
  ground.cameraHeight = 19.0;
  CHECK_FALSE(LightMeter::moved(base, ground));
  ground.cameraHeight = 21.0;
  CHECK(LightMeter::moved(base, ground));
  // A height under the ground is the ground's tolerance, not a smaller one; a height that is not a number is a move.
  LightQuery const below = withCosine(0.5, -5000.0);
  CHECK_FALSE(LightMeter::moved(below, withCosine(0.5, -4990.0)));
  CHECK(LightMeter::moved(below, withCosine(0.5, -4970.0)));
  ground.cameraHeight = std::numeric_limits<double>::quiet_NaN();
  CHECK(LightMeter::moved(base, ground));
  // A sun that has no direction against one that has, and two that have none: the first is a move and the second is not.
  LightQuery lost = base;
  lost.sun = {0.0, 0.0, 0.0};
  CHECK(LightMeter::moved(base, lost));
  CHECK(LightMeter::moved(lost, base));
  CHECK_FALSE(LightMeter::moved(lost, lost));
  // What the noon's luminance depends on: any change of it is a move.
  LightQuery other = base;
  other.air->height = 70000.0;
  CHECK(LightMeter::moved(base, other));
  other = base;
  other.planetRadius = 6371001.0;
  CHECK(LightMeter::moved(base, other));
  other = base;
  other.groundAlbedo = 0.31f;
  CHECK(LightMeter::moved(base, other));
  other = base;
  other.steps = base.steps + 1;
  CHECK(LightMeter::moved(base, other));
  other = base;
  other.air.reset();
  CHECK(LightMeter::moved(base, other));
  CHECK_FALSE(LightMeter::moved(base, base));
}

TEST_CASE("exposure_a_light_meter_over_a_ground_that_reflects_nothing_answers_zero_and_not_a_number") {
  jobs::JobSystem pool(0);
  LightMeter meter(pool);
  LightQuery query = earth(0.0, 40.0);
  query.air.reset();
  query.groundAlbedo = 0.0f;
  double const ratio = measured(meter, query);
  CHECK(ratio == 0.0);
  CHECK_FALSE(std::isnan(ratio));
  CHECK(meter.stats().references == 1);
  // A fresh meter's counters are zero, and so is a default `Stats`.
  CHECK(LightMeter::Stats{}.started == 0);
  CHECK(LightMeter::Stats{}.finished == 0);
  CHECK(LightMeter::Stats{}.references == 0);
}

TEST_CASE("exposure_the_edge_of_the_height_a_camera_may_move_is_not_a_move") {
  LightQuery const base = withCosine(0.5, 0.0);
  LightQuery edge = base;
  edge.cameraHeight = 20.0;
  CHECK_FALSE(LightMeter::moved(base, edge));
  edge.cameraHeight = 20.001;
  CHECK(LightMeter::moved(base, edge));
  edge.cameraHeight = -20.0;
  CHECK_FALSE(LightMeter::moved(base, edge));
  edge.cameraHeight = -20.001;
  CHECK(LightMeter::moved(base, edge));
}
