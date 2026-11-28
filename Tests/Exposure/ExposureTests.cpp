#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

#include <doctest/doctest.h>

#include "Exposure/Exposure.hpp"

// The exposure that follows the light of the scene (Docs/adr/021-stars-and-the-night-sky.md, section D): the ratio of what the camera stands in to the same at noon, the exposure that
// ratio asks for, and the eye's adaptation in time.

namespace {

using exposure::LightQuery;

constexpr double earthRadius = 6371000.0;
constexpr double degrees = std::numbers::pi / 180.0;

/** The query for a camera at `height` metres on an Earth with air, with the sun at `elevation` degrees over the horizon (the vertical is +y, the sun in the xy plane). */
LightQuery earth(double height, double elevation, std::uint32_t steps = 64) {
  LightQuery query;
  query.steps = steps;
  query.air = atmosphere::earthAtmosphere();
  query.planetRadius = earthRadius;
  query.cameraHeight = height;
  query.up = {0.0, 1.0, 0.0};
  query.sun = {std::cos(elevation * degrees), std::sin(elevation * degrees), 0.0};
  return query;
}

LightQuery airless(double elevation, float albedo = 0.3f) {
  LightQuery query = earth(0.0, elevation);
  query.air.reset();
  query.groundAlbedo = albedo;
  return query;
}

} // namespace

TEST_CASE("exposure_the_exposure_for_a_ratio_is_its_inverse_between_one_and_the_cap") {
  CHECK(exposure::exposureFor(1.0, 8000.0) == 1.0);
  CHECK(exposure::exposureFor(0.5, 8000.0) == 2.0);
  CHECK(exposure::exposureFor(0.001, 8000.0) == doctest::Approx(1000.0));
  CHECK(exposure::exposureFor(1.0e-4, 8000.0) == 8000.0);
  CHECK(exposure::exposureFor(1.0 / 8000.0, 8000.0) == doctest::Approx(8000.0));
  // Brighter than noon is not darker than 1.
  CHECK(exposure::exposureFor(2.0, 8000.0) == 1.0);
  // No light, a negative light and a light that is not a number are the cap.
  CHECK(exposure::exposureFor(0.0, 8000.0) == 8000.0);
  CHECK(exposure::exposureFor(-1.0, 8000.0) == 8000.0);
  CHECK(exposure::exposureFor(std::numeric_limits<double>::quiet_NaN(), 8000.0) == 8000.0);
  CHECK(exposure::exposureFor(std::numeric_limits<double>::infinity(), 8000.0) == 1.0);
  // A cap under 1 is 1, and a cap that is not a number is 1.
  CHECK(exposure::exposureFor(0.001, 0.5) == 1.0);
  CHECK(exposure::exposureFor(0.0, 0.0) == 1.0);
  CHECK(exposure::exposureFor(0.001, std::numeric_limits<double>::quiet_NaN()) == 1.0);
}

TEST_CASE("exposure_the_eye_adapts_in_the_logarithm_fast_to_light_and_slowly_to_dark") {
  // Falling (the view got brighter): one time constant closes 1 - 1/e of the distance in the logarithm.
  double const fell = exposure::adaptExposure(1000.0, 1.0, 1.5, 1.5, 6.0);
  CHECK(fell == doctest::Approx(std::pow(1000.0, std::exp(-1.0))).epsilon(1.0e-12));
  // Rising (darker): the slow constant.
  double const rose = exposure::adaptExposure(1.0, 1000.0, 6.0, 1.5, 6.0);
  CHECK(rose == doctest::Approx(std::pow(1000.0, 1.0 - std::exp(-1.0))).epsilon(1.0e-12));
  // The same time moves a rise less than a fall.
  double const slow = exposure::adaptExposure(1.0, 1000.0, 1.5, 1.5, 6.0);
  double const fast = exposure::adaptExposure(1000.0, 1.0, 1.5, 1.5, 6.0);
  CHECK(std::log(slow) < std::log(1000.0 / fast));
  CHECK(std::log(slow) == doctest::Approx(std::log(1000.0) * (1.0 - std::exp(-1.5 / 6.0))).epsilon(1.0e-12));
  // The target is reached in the end and never passed.
  double current = 1.0;
  for (int i = 0; i < 4000; ++i) {
    current = exposure::adaptExposure(current, 5000.0, 0.1, 1.5, 6.0);
    CHECK(current <= 5000.0);
  }
  CHECK(current == doctest::Approx(5000.0).epsilon(1.0e-6));
}

TEST_CASE("exposure_two_half_steps_are_one_step_and_the_edges_are_defined") {
  for (double target : {0.5, 3.0, 8000.0}) {
    double const whole = exposure::adaptExposure(20.0, target, 1.2, 1.5, 6.0);
    double const half = exposure::adaptExposure(exposure::adaptExposure(20.0, target, 0.6, 1.5, 6.0), target, 0.6, 1.5, 6.0);
    CHECK(half == doctest::Approx(whole).epsilon(1.0e-12));
  }
  // No time, or a time that goes backward, changes nothing.
  CHECK(exposure::adaptExposure(7.0, 1.0, 0.0, 1.5, 6.0) == 7.0);
  CHECK(exposure::adaptExposure(7.0, 1.0, -1.0, 1.5, 6.0) == 7.0);
  CHECK(exposure::adaptExposure(7.0, 1.0, std::numeric_limits<double>::quiet_NaN(), 1.5, 6.0) == 7.0);
  // A constant of zero or less is the target, for the direction it belongs to.
  CHECK(exposure::adaptExposure(7.0, 1.0, 0.1, 0.0, 6.0) == 1.0);
  CHECK(exposure::adaptExposure(7.0, 100.0, 0.1, 0.0, 6.0) != 100.0);
  CHECK(exposure::adaptExposure(7.0, 100.0, 0.1, 1.5, 0.0) == 100.0);
  CHECK(exposure::adaptExposure(7.0, 1.0, 0.1, 1.5, -1.0) != 1.0);
  // A current that is not usable is the target, and a target that is not usable is 1.
  CHECK(exposure::adaptExposure(0.0, 40.0, 0.1, 1.5, 6.0) == 40.0);
  CHECK(exposure::adaptExposure(-3.0, 40.0, 0.1, 1.5, 6.0) == 40.0);
  CHECK(exposure::adaptExposure(std::numeric_limits<double>::quiet_NaN(), 40.0, 0.1, 1.5, 6.0) == 40.0);
  CHECK(exposure::adaptExposure(std::numeric_limits<double>::infinity(), 40.0, 0.1, 1.5, 6.0) == 40.0);
  CHECK(exposure::adaptExposure(7.0, 0.0, 0.1, 1.5, 6.0) == 1.0);
  CHECK(exposure::adaptExposure(7.0, std::numeric_limits<double>::quiet_NaN(), 0.1, 1.5, 6.0) == 1.0);
  CHECK(exposure::adaptExposure(7.0, std::numeric_limits<double>::infinity(), 0.1, 1.5, 6.0) == 1.0);
  // A current equal to the target stays.
  CHECK(exposure::adaptExposure(12.0, 12.0, 3.0, 1.5, 6.0) == doctest::Approx(12.0).epsilon(1.0e-12));
}

TEST_CASE("exposure_noon_on_the_ground_is_a_ratio_of_one_with_or_without_air") {
  CHECK(exposure::lightRatio(earth(0.0, 90.0)) == doctest::Approx(1.0).epsilon(1.0e-9));
  CHECK(exposure::lightRatio(airless(90.0)) == doctest::Approx(1.0).epsilon(1.0e-12));
  CHECK(exposure::referenceLuminance(earth(0.0, 10.0)) == exposure::referenceLuminance(earth(5000.0, 80.0)));
  CHECK(exposure::referenceLuminance(earth(0.0, 10.0)) > 0.0);
  // The reference is the sun overhead at the sea level whatever the camera does.
  CHECK(exposure::sceneLuminance(earth(0.0, 90.0)) == doctest::Approx(exposure::referenceLuminance(earth(0.0, 0.0))).epsilon(1.0e-9));
}

TEST_CASE("exposure_without_air_the_ratio_is_the_cosine_of_the_sun_and_zero_under_the_horizon") {
  for (double elevation : {5.0, 30.0, 45.0, 60.0, 89.0}) {
    CHECK(exposure::lightRatio(airless(elevation)) == doctest::Approx(std::sin(elevation * degrees)).epsilon(1.0e-12));
  }
  CHECK(exposure::lightRatio(airless(0.0)) == doctest::Approx(0.0).epsilon(1.0e-12));
  CHECK(exposure::lightRatio(airless(-10.0)) == 0.0);
  CHECK(exposure::lightRatio(airless(-90.0)) == 0.0);
  // The albedo cancels.
  CHECK(exposure::lightRatio(airless(30.0, 0.9f)) == doctest::Approx(exposure::lightRatio(airless(30.0, 0.05f))).epsilon(1.0e-12));
  // No light is the cap of the exposure.
  CHECK(exposure::exposureFor(exposure::lightRatio(airless(-10.0)), 8000.0) == 8000.0);
}

TEST_CASE("exposure_the_light_falls_with_the_sun_through_dusk_to_a_night_the_exposure_caps_on") {
  // A sweep of 28 queries: at 16 steps (a query is 1.5 ms in Release and a second in Debug at 64, and a Debug run of 56 of them took 55 s).
  double previous = 0.0;
  for (int elevation = -20; elevation <= 90; elevation += 4) {
    double const ratio = exposure::lightRatio(earth(2.0, static_cast<double>(elevation), 16));
    CHECK(ratio >= previous * 0.99);
    CHECK(ratio >= 0.0);
    CHECK(ratio <= 1.5);
    previous = ratio;
  }
  // A high sun is about noon; a sun at 30 degrees a good part of it; a low sun a little; a sun well under the horizon a very little.
  CHECK(exposure::lightRatio(earth(2.0, 60.0)) > 0.6);
  CHECK(exposure::lightRatio(earth(2.0, 30.0)) > 0.2);
  CHECK(exposure::lightRatio(earth(2.0, 30.0)) < 0.9);
  CHECK(exposure::lightRatio(earth(2.0, 5.0)) < 0.2);
  CHECK(exposure::lightRatio(earth(2.0, -6.0)) < 0.01);
  CHECK(exposure::lightRatio(earth(2.0, -18.0)) < 1.0e-3);
  // The cap the exposure reaches at night is reached by a sun 18 degrees under, and at noon nothing is changed.
  CHECK(exposure::exposureFor(exposure::lightRatio(earth(2.0, -18.0)), 8000.0) > 1000.0);
  CHECK(exposure::exposureFor(exposure::lightRatio(earth(2.0, 90.0)), 8000.0) == 1.0);
}

TEST_CASE("exposure_the_air_lights_the_sky_after_the_ground_goes_dark") {
  // At the horizon the ground gets no sun but the sky overhead is still lit: the ratio is above that of an airless body, which is 0.
  double const withAir = exposure::lightRatio(earth(2.0, 0.0));
  CHECK(withAir > 0.0);
  CHECK(withAir > exposure::lightRatio(airless(0.0)));
  // A little under the horizon (a sun 3 degrees down) the sky is still lit and the ground is not.
  CHECK(exposure::lightRatio(earth(2.0, -3.0)) > 1.0e-4);
  CHECK(exposure::lightRatio(airless(-3.0)) == 0.0);
}

TEST_CASE("exposure_a_camera_high_over_the_day_side_sees_the_lit_ground_and_over_the_night_side_none") {
  // Over the day side, in space: the ground is lit as it is at the sea level and the sky is not there.
  double const orbit = exposure::lightRatio(earth(400000.0, 90.0));
  CHECK(orbit == doctest::Approx(1.0).epsilon(1.0e-6));
  double const slanted = exposure::lightRatio(earth(400000.0, 45.0));
  CHECK(slanted == doctest::Approx(exposure::lightRatio(earth(0.0, 45.0))).epsilon(0.35));
  CHECK(slanted > 0.3);
  // Over the night side nothing is lit and the exposure is the cap.
  CHECK(exposure::lightRatio(earth(400000.0, -45.0)) < 1.0e-6);
  CHECK(exposure::exposureFor(exposure::lightRatio(earth(400000.0, -45.0)), 8000.0) == 8000.0);
  // A height above the atmosphere is the same whatever it is: the sky is not there.
  CHECK(exposure::lightRatio(earth(400000.0, 45.0)) == doctest::Approx(exposure::lightRatio(earth(4.0e6, 45.0))).epsilon(1.0e-9));
}

TEST_CASE("exposure_the_directions_are_normalised_and_one_with_no_direction_is_no_light") {
  LightQuery const reference = earth(2.0, 30.0);
  LightQuery scaled = reference;
  scaled.up *= 7.0;
  scaled.sun *= 0.25;
  CHECK(exposure::lightRatio(scaled) == doctest::Approx(exposure::lightRatio(reference)).epsilon(1.0e-12));
  // The vertical and the sun in another frame: only the angle between them matters.
  LightQuery turned = reference;
  turned.up = {0.0, 0.0, 1.0};
  turned.sun = {std::cos(30.0 * degrees), 0.0, std::sin(30.0 * degrees)};
  CHECK(exposure::lightRatio(turned) == doctest::Approx(exposure::lightRatio(reference)).epsilon(1.0e-9));
  LightQuery nothing = reference;
  nothing.sun = {0.0, 0.0, 0.0};
  CHECK(exposure::sceneLuminance(nothing) == 0.0);
  CHECK(exposure::lightRatio(nothing) == 0.0);
  nothing = reference;
  nothing.up = {0.0, 0.0, 0.0};
  CHECK(exposure::sceneLuminance(nothing) == 0.0);
  nothing = reference;
  nothing.sun = {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
  CHECK(exposure::sceneLuminance(nothing) == 0.0);
  CHECK(exposure::luminanceOf({1.0, 1.0, 1.0}) == doctest::Approx(1.0).epsilon(1.0e-12));
  CHECK(exposure::luminanceOf({1.0, 0.0, 0.0}) == doctest::Approx(0.2126));
  CHECK(exposure::luminanceOf({0.0, 1.0, 0.0}) == doctest::Approx(0.7152));
  CHECK(exposure::luminanceOf({0.0, 0.0, 1.0}) == doctest::Approx(0.0722));
}

namespace {

/**
 * The luminance the header says a query has, worked from the model's own functions and the documented formula (the larger of the lit ground's `albedo * sun's light that reaches it * max(mu, 0) / pi` and
 * the zenith sky's), for a sun of cosine `mu` to the vertical and a camera at `height`: so a unit, the height's clamp, the steps and the sun's plane are each held to what the text says.
 */
double documentedLuminance(LightQuery const &query, double height, double mu) {
  atmosphere::AtmosphereDesc const &air = *query.air;
  atmosphere::Shell const shell = atmosphere::shellOf(air, query.planetRadius);
  glm::dvec3 const reaches = atmosphere::sunLightAt(air, shell, query.planetRadius, mu, query.steps);
  double const ground = exposure::luminanceOf(glm::dvec3(air.groundAlbedo)) * exposure::luminanceOf(reaches) * std::max(mu, 0.0) / std::numbers::pi;
  atmosphere::SkyQuery sky;
  sky.height = std::clamp(height, 0.0, air.height);
  sky.view = {0.0, 1.0, 0.0};
  sky.sun = {std::sqrt(1.0 - mu * mu), mu, 0.0};
  sky.steps = query.steps;
  return std::max(ground, exposure::luminanceOf(atmosphere::skyReference(air, shell, sky).inScattered));
}

} // namespace

TEST_CASE("exposure_the_scene_luminance_is_the_documented_one_in_its_units_with_and_without_air") {
  // Without air: albedo times the cosine over pi, to the last bits (the ratio cancels the pi, so only an absolute value shows it).
  for (float albedo : {0.1f, 0.3f, 0.8f}) {
    for (double elevation : {20.0, 50.0, 90.0}) {
      CHECK(exposure::sceneLuminance(airless(elevation, albedo)) == doctest::Approx(static_cast<double>(albedo) * std::sin(elevation * degrees) / std::numbers::pi).epsilon(1.0e-12));
    }
  }
  CHECK(exposure::sceneLuminance(airless(-20.0, 0.5f)) == 0.0);

  // With air, at places that tell the parts apart: the ground at noon, a camera in the middle of the air, a camera past its top (the height is held to the air's), and a sun at the horizon, a
  // little under it and well under it; each at 12 steps and 64 (the steps are the query's, not the model's 256).
  struct Place {
    double height;
    double elevation;
    std::uint32_t steps;
  };
  for (Place const &place : {Place{0.0, 90.0, 12}, Place{0.0, 90.0, 64}, Place{30000.0, 60.0, 12}, Place{30000.0, 5.0, 12}, Place{2.0, 0.0, 12}, Place{2.0, -4.0, 12}, Place{300000.0, 40.0, 12},
                             Place{5.0e8, 40.0, 12}, Place{-100.0, 30.0, 12}}) {
    LightQuery const query = earth(place.height, place.elevation, place.steps);
    double const mu = std::sin(place.elevation * degrees);
    double const documented = documentedLuminance(query, place.height, mu);
    CHECK(exposure::sceneLuminance(query) == doctest::Approx(documented).epsilon(1.0e-9));
  }
  // The magnitude, so that a unit is held too: the noon's luminance per unit of the sun's illuminance is the ground's 0.3 * transmittance / pi, about 0.07 to 0.09.
  double const noon = exposure::sceneLuminance(earth(0.0, 90.0));
  CHECK(noon > 0.05);
  CHECK(noon < 0.12);
  // A sun that is not in the plane's first quadrant: the sky's sun is built from the angle to the vertical alone, so the same luminance from the other side.
  LightQuery const left = [] {
    LightQuery query = earth(30000.0, 20.0, 12);
    query.sun.x = -query.sun.x;
    return query;
  }();
  CHECK(exposure::sceneLuminance(left) == doctest::Approx(exposure::sceneLuminance(earth(30000.0, 20.0, 12))).epsilon(1.0e-12));
}

TEST_CASE("exposure_a_ground_that_reflects_nothing_has_a_light_ratio_of_zero_and_not_a_number") {
  double const ratio = exposure::lightRatio(airless(40.0, 0.0f));
  CHECK(ratio == 0.0);
  CHECK(exposure::referenceLuminance(airless(40.0, 0.0f)) == 0.0);
  CHECK(exposure::exposureFor(ratio, 8000.0) == 8000.0);
  CHECK(LightQuery{}.steps == 64);
  CHECK(LightQuery{}.planetRadius == 6371000.0);
  CHECK(LightQuery{}.groundAlbedo == 0.3f);
}
