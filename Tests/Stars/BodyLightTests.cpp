// How bright a body of a system is (Docs/adr/024-bodies-as-points-of-light.md): the arithmetic against closed forms, and `sol.system.json` through the frame tree held to the apparent
// magnitudes of JPL's Horizons at 26 dates from 1950 to 2050 (Tests/Support/HorizonsFixtures.hpp). The Horizons bars are **measured** (2026-12-03) and written beside the measurement, with
// room for the machine's last digits and no more; a control takes the rings and the sub-latitude term out and must be far outside them.

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Serialization/Convert.hpp"
#include "Stars/BodyLight.hpp"
#include "Stars/Photometry.hpp"
#include "Support/HorizonsFixtures.hpp"
#include "Universe/Bodies.hpp"
#include "Universe/BodyPhysics.hpp"
#include "Universe/Clock.hpp"
#include "Universe/FrameData.hpp"

#ifndef ENGINE_SOURCE_DIR
#error "ENGINE_SOURCE_DIR is the repository's root: Tests/CMakeLists.txt defines it"
#endif

namespace {

constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double degrees = pi / 180.0;
constexpr double au = universe::astronomicalUnit;
constexpr double infinity = std::numeric_limits<double>::infinity();

/** A planet of the given radius and Bond albedo, with no photometry. */
universe::BodyInfo lambertBody(double radius, double albedo) {
  universe::BodyInfo body;
  body.name = "p";
  body.kind = universe::BodyKind::Planet;
  body.radius = radius;
  body.bondAlbedo = albedo;
  return body;
}

universe::BodyInfo photometryBody(universe::BodyPhotometry photometry) {
  universe::BodyInfo body = lambertBody(1.0e6, 0.5);
  body.photometry = std::move(photometry);
  return body;
}

universe::PhaseSegment segmentOf(double upTo, double magnitude, std::vector<double> coefficients = {}) {
  universe::PhaseSegment segment;
  segment.upTo = upTo;
  segment.magnitude = magnitude;
  segment.coefficients = std::move(coefficients);
  return segment;
}

/** The body and the observer at 1 AU from the star and from each other, at a phase angle. */
stars::BodyGeometry at(double phaseDegrees, double r = 1.0, double d = 1.0) {
  stars::BodyGeometry geometry;
  geometry.starDistance = r * au;
  geometry.observerDistance = d * au;
  geometry.phaseAngle = phaseDegrees * degrees;
  return geometry;
}

double magnitudeAt(universe::BodyInfo const &body, stars::BodyGeometry const &geometry) { return stars::bodyMagnitude(body, stars::solarLuminosity, geometry); }

} // namespace

TEST_CASE("a_lambert_spheres_phase_is_one_when_full_and_nothing_when_new") {
  CHECK(stars::lambertPhase(0.0) == doctest::Approx(1.0).epsilon(1e-15));
  CHECK(stars::lambertPhase(pi / 2.0) == doctest::Approx(1.0 / pi).epsilon(1e-14));
  CHECK(stars::lambertPhase(pi / 3.0) == doctest::Approx((std::sqrt(3.0) / 2.0 + (2.0 * pi / 3.0) * 0.5) / pi).epsilon(1e-14));
  CHECK(stars::lambertPhase(pi) >= 0.0);
  CHECK(stars::lambertPhase(pi) < 1e-15);
  CHECK(stars::lambertPhase(-1.0) == stars::lambertPhase(0.0));
  CHECK(stars::lambertPhase(4.0) == stars::lambertPhase(pi));
  double before = 2.0;
  for (int step = 0; step <= 180; ++step) {
    double const value = stars::lambertPhase(step * degrees);
    CHECK(value < before);
    before = value;
  }
}

TEST_CASE("the_geometry_is_the_angles_between_the_star_the_observer_and_the_pole") {
  std::optional<glm::dvec3> const pole = glm::dvec3(0.0, 0.0, 1.0);
  stars::BodyGeometry const square = stars::bodyGeometry({2.0, 0.0, 0.0}, {0.0, 3.0, 0.0}, pole);
  CHECK(square.starDistance == 2.0);
  CHECK(square.observerDistance == 3.0);
  CHECK(square.phaseAngle == doctest::Approx(pi / 2.0).epsilon(1e-15));
  CHECK(square.starLatitude == 0.0);
  CHECK(square.observerLatitude == 0.0);

  CHECK(stars::bodyGeometry({1.0, 1.0, 0.0}, {2.0, 2.0, 0.0}, pole).phaseAngle == doctest::Approx(0.0));
  CHECK(stars::bodyGeometry({1.0, 1.0, 0.0}, {-2.0, -2.0, 0.0}, pole).phaseAngle == doctest::Approx(pi).epsilon(1e-15));
  // A tiny angle is kept (an arccosine of the dot product would lose it).
  CHECK(stars::bodyGeometry({1.0, 0.0, 0.0}, {1.0, 1e-9, 0.0}, pole).phaseAngle == doctest::Approx(1e-9).epsilon(1e-9));

  stars::BodyGeometry const tilted = stars::bodyGeometry({0.0, 0.0, 5.0}, {1.0, 0.0, -1.0}, pole);
  CHECK(tilted.starLatitude == doctest::Approx(pi / 2.0).epsilon(1e-15));
  CHECK(tilted.observerLatitude == doctest::Approx(-pi / 4.0).epsilon(1e-15));

  stars::BodyGeometry const poleless = stars::bodyGeometry({0.0, 0.0, 5.0}, {1.0, 0.0, -1.0}, std::nullopt);
  CHECK(poleless.starLatitude == 0.0);
  CHECK(poleless.observerLatitude == 0.0);
  CHECK(poleless.phaseAngle == doctest::Approx(3.0 * pi / 4.0).epsilon(1e-15));

  stars::BodyGeometry const nowhere = stars::bodyGeometry({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, pole);
  CHECK(nowhere.starDistance == 0.0);
  CHECK(nowhere.phaseAngle == 0.0);
  CHECK(nowhere.starLatitude == 0.0);
}

TEST_CASE("a_star_is_as_bright_as_its_luminosity_and_distance_make_it") {
  universe::BodyInfo star;
  star.kind = universe::BodyKind::Star;
  star.luminosity = stars::solarLuminosity;
  stars::BodyGeometry geometry;
  geometry.observerDistance = au;
  CHECK(stars::bodyIrradianceRatio(star, 0.0, geometry) == doctest::Approx(1.0).epsilon(1e-15));
  geometry.observerDistance = 2.0 * au;
  CHECK(stars::bodyIrradianceRatio(star, 0.0, geometry) == doctest::Approx(0.25).epsilon(1e-15));
  star.luminosity = 3.0 * stars::solarLuminosity;
  CHECK(stars::bodyIrradianceRatio(star, 0.0, geometry) == doctest::Approx(0.75).epsilon(1e-15));
  // The Sun from 1 AU is `sunMagnitude`.
  star.luminosity = stars::solarLuminosity;
  geometry.observerDistance = au;
  CHECK(stars::bodyMagnitude(star, 0.0, geometry) == doctest::Approx(stars::sunMagnitude).epsilon(1e-12));
}

TEST_CASE("a_body_without_a_formula_is_a_lambert_sphere_of_two_thirds_of_its_bond_albedo") {
  universe::BodyInfo const body = lambertBody(0.001 * au, 0.45);
  double const full = (2.0 / 3.0) * 0.45 * 1e-6;
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(0.0)) == doctest::Approx(full).epsilon(1e-13));
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(90.0)) == doctest::Approx(full / pi).epsilon(1e-13));
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(0.0, 2.0, 1.0)) == doctest::Approx(full / 4.0).epsilon(1e-13));
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(0.0, 1.0, 3.0)) == doctest::Approx(full / 9.0).epsilon(1e-13));
  CHECK(stars::bodyIrradianceRatio(body, 5.0 * stars::solarLuminosity, at(0.0)) == doctest::Approx(5.0 * full).epsilon(1e-13));
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(180.0)) < 1e-20);
  CHECK(magnitudeAt(body, at(0.0)) == doctest::Approx(stars::magnitudeOfRatio(full)).epsilon(1e-12));
}

TEST_CASE("a_formula_gives_the_magnitude_at_one_au_and_the_distances_add_to_it") {
  universe::BodyInfo const body = photometryBody({{segmentOf(180.0, -2.0, {0.02, 0.0001, -1e-7})}, 0.0});
  CHECK(magnitudeAt(body, at(0.0)) == doctest::Approx(-2.0).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(40.0)) == doctest::Approx(-2.0 + 0.8 + 0.16 - 0.0064).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(0.0, 2.0, 5.0)) == doctest::Approx(-2.0 + 5.0).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(0.0, 10.0, 1.0)) == doctest::Approx(3.0).epsilon(1e-12));
  // The star's light scales it.
  CHECK(stars::bodyIrradianceRatio(body, 2.0 * stars::solarLuminosity, at(0.0)) == doctest::Approx(2.0 * stars::irradianceRatio(-2.0)).epsilon(1e-13));
  // The radius and the albedo of a body with a formula are not read.
  universe::BodyInfo other = body;
  other.radius = 7.0e7;
  other.bondAlbedo = 0.01;
  CHECK(magnitudeAt(other, at(40.0)) == magnitudeAt(body, at(40.0)));
}

TEST_CASE("the_segment_of_a_phase_angle_is_the_first_that_goes_up_to_it") {
  universe::BodyInfo const body = photometryBody({{segmentOf(30.0, 1.0), segmentOf(90.0, 2.0), segmentOf(150.0, 3.0)}, 0.0});
  CHECK(magnitudeAt(body, at(0.0)) == doctest::Approx(1.0).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(29.999)) == doctest::Approx(1.0).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(30.001)) == doctest::Approx(2.0).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(89.999)) == doctest::Approx(2.0).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(90.001)) == doctest::Approx(3.0).epsilon(1e-12));
  // At exactly the angle it goes up to, a segment is the one (90 degrees survives the trip through radians to the last bit).
  REQUIRE(at(90.0).phaseAngle * (180.0 / pi) == 90.0);
  CHECK(magnitudeAt(body, at(90.0)) == doctest::Approx(2.0).epsilon(1e-12));
}

TEST_CASE("beyond_the_last_segment_the_light_falls_off_as_a_lambert_spheres") {
  universe::BodyInfo const body = photometryBody({{segmentOf(120.0, 1.0, {0.01})}, 0.0});
  double const atEnd = stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(120.0));
  CHECK(magnitudeAt(body, at(120.0)) == doctest::Approx(2.2).epsilon(1e-12));
  for (double const angle : {120.001, 140.0, 170.0}) {
    double const expected = atEnd * stars::lambertPhase(angle * degrees) / stars::lambertPhase(120.0 * degrees);
    CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(angle)) == doctest::Approx(expected).epsilon(1e-12));
  }
  // (`sin(pi)` is not zero in a `double`: a hair of light is left, 1e-17 of the value at the end.)
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, at(180.0)) < 1e-14 * atEnd);
  // A last segment that goes to 180 degrees has no tail: the formula's value at 180 is used.
  universe::BodyInfo const whole = photometryBody({{segmentOf(180.0, 1.0, {0.01})}, 0.0});
  CHECK(magnitudeAt(whole, at(180.0)) == doctest::Approx(2.8).epsilon(1e-12));
}

TEST_CASE("a_flux_polynomial_in_the_phase_over_180_degrees_is_added_as_a_magnitude") {
  universe::PhaseSegment segment = segmentOf(180.0, -1.0);
  segment.flux = {1.0, -0.5, -0.25, 0.1};
  universe::BodyInfo const body = photometryBody({{segment}, 0.0});
  CHECK(magnitudeAt(body, at(0.0)) == doctest::Approx(-1.0).epsilon(1e-12));
  double const share = 1.0 - 0.5 * 0.5 - 0.25 * 0.25 + 0.1 * 0.125;
  CHECK(magnitudeAt(body, at(90.0)) == doctest::Approx(-1.0 - 2.5 * std::log10(share)).epsilon(1e-12));
  // A share that is not above zero is no light.
  universe::PhaseSegment dark = segmentOf(180.0, -1.0);
  dark.flux = {1.0, -2.0};
  universe::BodyInfo const gone = photometryBody({{dark}, 0.0});
  CHECK(stars::bodyIrradianceRatio(gone, stars::solarLuminosity, at(90.0)) == 0.0);
  CHECK(stars::bodyIrradianceRatio(gone, stars::solarLuminosity, at(120.0)) == 0.0);
  CHECK(magnitudeAt(gone, at(120.0)) == infinity);
  CHECK(stars::bodyIrradianceRatio(gone, stars::solarLuminosity, at(45.0)) > 0.0);
}

TEST_CASE("the_rings_add_with_the_effective_tilt_and_only_when_both_see_the_same_side") {
  universe::PhaseSegment segment = segmentOf(180.0, 2.0);
  segment.rings = universe::RingLight{-1.5, -0.5, 2.0};
  universe::BodyInfo const body = photometryBody({{segment}, 0.0});
  auto const tilted = [&](double starDegrees, double observerDegrees, double phaseDegrees) {
    stars::BodyGeometry geometry = at(phaseDegrees);
    geometry.starLatitude = starDegrees * degrees;
    geometry.observerLatitude = observerDegrees * degrees;
    return magnitudeAt(body, geometry);
  };
  double const beta = std::sqrt(20.0 * 5.0) * degrees;
  CHECK(tilted(20.0, 5.0, 0.0) == doctest::Approx(2.0 - 2.0 * std::sin(beta)).epsilon(1e-12));
  CHECK(tilted(-20.0, -5.0, 0.0) == doctest::Approx(2.0 - 2.0 * std::sin(beta)).epsilon(1e-12));
  CHECK(tilted(20.0, 5.0, 3.0) == doctest::Approx(2.0 + (-1.5 - 0.5 * std::exp(-6.0)) * std::sin(beta)).epsilon(1e-12));
  CHECK(tilted(20.0, -5.0, 0.0) == doctest::Approx(2.0).epsilon(1e-12));
  CHECK(tilted(-20.0, 5.0, 0.0) == doctest::Approx(2.0).epsilon(1e-12));
  CHECK(tilted(0.0, 5.0, 0.0) == doctest::Approx(2.0).epsilon(1e-12));
}

TEST_CASE("the_sub_latitude_slope_takes_the_mean_of_the_sizes_of_the_latitudes_in_degrees") {
  universe::BodyInfo const body = photometryBody({{segmentOf(180.0, 5.0)}, -0.001});
  stars::BodyGeometry geometry = at(0.0);
  geometry.starLatitude = 60.0 * degrees;
  geometry.observerLatitude = -40.0 * degrees;
  CHECK(magnitudeAt(body, geometry) == doctest::Approx(4.95).epsilon(1e-12));
  geometry.starLatitude = -60.0 * degrees;
  CHECK(magnitudeAt(body, geometry) == doctest::Approx(4.95).epsilon(1e-12));
  CHECK(magnitudeAt(body, at(0.0)) == doctest::Approx(5.0).epsilon(1e-12));
}

TEST_CASE("a_stars_light_at_a_distance_is_its_luminosity_over_the_square_of_the_distance") {
  CHECK(stars::sunlightAt(stars::solarLuminosity, au) == doctest::Approx(1.0).epsilon(1e-15));
  CHECK(stars::sunlightAt(stars::solarLuminosity, 2.0 * au) == doctest::Approx(0.25).epsilon(1e-15));
  CHECK(stars::sunlightAt(3.0 * stars::solarLuminosity, 0.5 * au) == doctest::Approx(12.0).epsilon(1e-15));
  CHECK(stars::sunlightAt(stars::solarLuminosity, 30.0 * au) == doctest::Approx(1.0 / 900.0).epsilon(1e-15));
  CHECK(stars::sunlightAt(0.0, au) == 0.0);
  CHECK(stars::sunlightAt(stars::solarLuminosity, 0.0) == 0.0);
  CHECK(stars::sunlightAt(stars::solarLuminosity, -au) == 0.0);
}

TEST_CASE("the_geometric_albedo_is_the_full_phases_light_over_a_white_disks_and_a_proxy_reflects_one_and_a_half_of_it") {
  // With no photometry: two thirds of the Bond albedo, so the proxy reflects the Bond albedo.
  universe::BodyInfo const plain = lambertBody(2.0e6, 0.3);
  CHECK(stars::geometricAlbedo(plain) == doctest::Approx(0.2).epsilon(1e-14));
  CHECK(stars::lambertReflectance(plain) == doctest::Approx(0.3).epsilon(1e-14));
  // With photometry: the magnitude at full phase against the size, whatever the Bond albedo and the coefficients say.
  universe::BodyPhotometry photometry;
  photometry.segments.push_back(segmentOf(180.0, 1.5, {0.04, 0.001}));
  universe::BodyInfo const measured = photometryBody(photometry);
  double const size = measured.radius / au;
  double const expected = stars::irradianceRatio(1.5) / (size * size);
  CHECK(stars::geometricAlbedo(measured) == doctest::Approx(expected).epsilon(1e-13));
  CHECK(stars::lambertReflectance(measured) == doctest::Approx(1.5 * expected).epsilon(1e-13));
  universe::BodyInfo twice = measured;
  twice.radius *= 2.0;
  CHECK(stars::geometricAlbedo(twice) == doctest::Approx(expected / 4.0).epsilon(1e-13));
  // The flux polynomial counts at its value at full phase; the rings and the sub-latitude do not count, since the standard view sees the equator edge on.
  universe::BodyPhotometry extra = photometry;
  extra.segments.front().flux = {0.5, 1.0};
  universe::RingLight rings;
  rings.perSineTilt = -1.8;
  rings.surge = 0.5;
  rings.surgeRate = 0.1;
  extra.segments.front().rings = rings;
  extra.perDegreeOfSubLatitude = -0.01;
  universe::BodyInfo ringed = photometryBody(extra);
  ringed.pole = glm::dvec3(0.3, 0.4, std::sqrt(0.75));
  CHECK(stars::geometricAlbedo(ringed) == doctest::Approx(expected / 2.0).epsilon(1e-13));
  // A star reflects nothing, and nor does a body with no size.
  universe::BodyInfo star = plain;
  star.kind = universe::BodyKind::Star;
  star.luminosity = stars::solarLuminosity;
  CHECK(stars::geometricAlbedo(star) == 0.0);
  CHECK(stars::lambertReflectance(star) == 0.0);
  universe::BodyInfo none = measured;
  none.radius = 0.0;
  CHECK(stars::geometricAlbedo(none) == 0.0);
}

TEST_CASE("no_distance_is_no_light") {
  universe::BodyInfo const body = lambertBody(1.0e6, 0.5);
  stars::BodyGeometry geometry = at(0.0);
  geometry.observerDistance = 0.0;
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, geometry) == 0.0);
  geometry = at(0.0);
  geometry.starDistance = 0.0;
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, geometry) == 0.0);
  CHECK(magnitudeAt(body, geometry) == infinity);
  universe::BodyInfo star;
  star.kind = universe::BodyKind::Star;
  star.luminosity = stars::solarLuminosity;
  CHECK(stars::bodyIrradianceRatio(star, 0.0, geometry) > 0.0);
  geometry.observerDistance = 0.0;
  CHECK(stars::bodyIrradianceRatio(star, 0.0, geometry) == 0.0);
}

namespace {

/** The repository's `sol.system.json` and its frames. */
struct Sol {
  universe::SystemFile file;
  universe::BuiltSystem system;
  universe::BuiltFrames frames;

  glm::dvec3 positionOf(std::string const &name, double julianDate) const {
    std::optional<universe::FrameId> const id = frames.find(name);
    REQUIRE_MESSAGE(id.has_value(), "the frame exists: ", name);
    return frames.tree.worldPose(*id, universe::Time{universe::durationFromSeconds((julianDate - 2451545.0) * 86'400.0).ticks}).position;
  }

  universe::BodyInfo const &body(std::string const &name) const {
    universe::BodyInfo const *const found = system.find(name);
    REQUIRE(found != nullptr);
    return *found;
  }

  /** What `body` looks like from the centre of `from` at a date. */
  stars::BodyGeometry geometry(std::string const &name, std::string const &from, double julianDate) const {
    glm::dvec3 const here = positionOf(name, julianDate);
    return stars::bodyGeometry(positionOf("sol", julianDate) - here, positionOf(from, julianDate) - here, body(name).pole);
  }

  double magnitude(std::string const &name, std::string const &from, double julianDate) const {
    return stars::bodyMagnitude(body(name), system.bodies.front().luminosity, geometry(name, from, julianDate));
  }
};

Sol loadSol(void (*change)(universe::SystemFile &) = nullptr) {
  Sol sol;
  std::filesystem::path const path = std::filesystem::path(ENGINE_SOURCE_DIR) / "Game/Resources/systems/sol.system.json";
  std::ifstream file(path, std::ios::binary);
  REQUIRE_MESSAGE(file.good(), "the file is there: ", path.string());
  std::string const text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  auto const report = serialization::loadJson(text, sol.file);
  REQUIRE(report.has_value());
  REQUIRE(report->errors == 0);
  if (change != nullptr) {
    change(sol.file);
  }
  // (Not `REQUIRE_MESSAGE(built.has_value(), built.error())`: doctest's `-s` also reads the message of a check that passed.)
  auto built = universe::buildSystem(sol.file);
  if (!built) {
    FAIL(built.error());
  }
  sol.system = std::move(*built);
  auto frames = universe::buildFrames(sol.system.frames);
  if (!frames) {
    FAIL(frames.error());
  }
  sol.frames = std::move(*frames);
  return sol;
}

/** The worst differences from Horizons of one column of the samples over all dates (from `since` on). */
struct Worst {
  double magnitude = 0.0;
  double fromSun = 0.0;      // relative
  double fromObserver = 0.0; // relative
  double phase = 0.0;        // degrees
  std::string magnitudeAt;
};

Worst worstOf(Sol const &sol, std::size_t column, double since = 0.0) {
  support::horizons::Seen const &seen = support::horizons::magnitudeBodies[column];
  Worst worst;
  for (support::horizons::MagnitudeSample const &sample : support::horizons::magnitudes) {
    if (sample.julianDate < since) {
      continue;
    }
    support::horizons::Light const &expected = sample.bodies[column];
    stars::BodyGeometry const geometry = sol.geometry(seen.body, seen.from, sample.julianDate);
    double const off = std::abs(sol.magnitude(seen.body, seen.from, sample.julianDate) - expected.magnitude);
    if (off > worst.magnitude) {
      worst.magnitude = off;
      worst.magnitudeAt = sample.date;
    }
    worst.fromSun = std::max(worst.fromSun, std::abs(geometry.starDistance / au - expected.fromSun) / expected.fromSun);
    worst.fromObserver = std::max(worst.fromObserver, std::abs(geometry.observerDistance / au - expected.fromObserver) / expected.fromObserver);
    worst.phase = std::max(worst.phase, std::abs(geometry.phaseAngle / degrees - expected.phase));
  }
  return worst;
}

} // namespace

TEST_CASE("sol_from_the_frame_tree_is_as_bright_as_horizons_says") {
  Sol const sol = loadSol();
  // Magnitude, relative distances and phase (degrees): the measured worst over the 26 dates (2026-12-03, in the comment) with a margin.
  struct Bar {
    double magnitude;
    double distance;
    double phase;
  };
  std::array<Bar, 10> const bars = {{
      {0.003, 3e-4, 0.05},   // Mercury: 0.0019, 1.8e-4, 0.037
      {0.002, 3e-4, 0.025},  // Venus: 0.0009, 1.7e-4, 0.015
      {0.095, 1e-3, 0.02},   // Mars: 0.087 (its rotation and season terms, not here), 6.9e-4, 0.011
      {0.006, 1.5e-3, 0.025}, // Jupiter: 0.0040, 1.0e-3, 0.018
      {0.01, 2.5e-3, 0.035}, // Saturn: 0.0072, 1.8e-3, 0.024
      {0.004, 6e-4, 0.012},  // Uranus: 0.0028, 4.1e-4, 0.0072
      {0.12, 5e-4, 0.012},   // Neptune: 0.111 (before 2000, below), 3.5e-4, 0.0066
      {0.18, 0.02, 2.5},     // the Moon: 0.16 near new moon, 0.016 in distance and 2.3 degrees of phase (the mean Moon of ADR 023: no periodic terms)
      {0.0015, 4e-4, 0.015}, // the Earth from Venus: 0.0008, 2.7e-4, 0.0088
      {0.003, 1e-3, 0.035},  // the Earth from Mars: 0.0018, 7.0e-4, 0.025
  }};
  for (std::size_t column = 0; column < bars.size(); ++column) {
    support::horizons::Seen const &seen = support::horizons::magnitudeBodies[column];
    Worst const worst = worstOf(sol, column);
    std::string const name = std::string(seen.body) + " from " + seen.from;
    MESSAGE(name, ": magnitude ", worst.magnitude, " (", worst.magnitudeAt, "), from the Sun ", worst.fromSun, ", from the observer ", worst.fromObserver, ", phase ", worst.phase);
    CAPTURE(name);
    CHECK(worst.magnitude <= bars[column].magnitude);
    CHECK(worst.fromSun <= bars[column].distance);
    CHECK(worst.fromObserver <= bars[column].distance);
    CHECK(worst.phase <= bars[column].phase);
  }
}

TEST_CASE("neptune_after_2000_is_as_bright_as_horizons_says") {
  // The file has Neptune's brightness after 2000 (the paper's Eq. 16): from J2000 on it agrees, before it is up to 0.11 off (above).
  Sol const sol = loadSol();
  Worst const worst = worstOf(sol, 6, 2451544.5);
  MESSAGE("neptune after 2000: magnitude ", worst.magnitude, " (", worst.magnitudeAt, ")");
  CHECK(worst.magnitude <= 0.0015); // 0.0013 measured
}

TEST_CASE("without_the_rings_or_the_sub_latitude_saturn_and_uranus_are_not_horizons") {
  Sol const flat = loadSol([](universe::SystemFile &file) {
    for (universe::BodyEntry &body : file.bodies) {
      if (body.photometry) {
        body.photometry->perDegreeOfSubLatitude = 0.0;
        for (universe::PhaseSegment &segment : body.photometry->segments) {
          segment.rings.reset();
        }
      }
    }
  });
  Worst const saturn = worstOf(flat, 4);
  Worst const uranus = worstOf(flat, 5);
  MESSAGE("without them: saturn ", saturn.magnitude, ", uranus ", uranus.magnitude);
  CHECK(saturn.magnitude > 0.5);
  CHECK(uranus.magnitude > 0.05);
}

TEST_CASE("sol_reaches_the_extremes_the_almanacs_paper_names") {
  // Mallama and Hilton's statistics (their section 4: daily values to two decimals, the hour not said), computed by the paper's own formulas at the dates it names. Measured 2026-12-03: within
  // 0.0053 but for Mars (0.024 and 0.031: the paper's own Mars has the rotation and season terms), each bar written with room for the rounding of the published number.
  Sol const sol = loadSol();
  struct Extreme {
    char const *body;
    char const *from;
    double julianDate;
    double magnitude;
    double bar;
  };
  std::array<Extreme, 13> const extremes = {{
      {"mercury", "earth", 2462269.5, 7.25, 0.005},  // 2029-05-13
      {"venus", "earth", 2447879.5, -4.92, 0.005},   // 1989-12-19
      {"venus", "earth", 2450245.5, -3.14, 0.005},   // 1996-06-11
      {"mars", "earth", 2470033.5, -2.94, 0.04},    // 2050-08-15
      {"mars", "earth", 2464883.5, 1.86, 0.04},     // 2036-07-09
      {"jupiter", "earth", 2464236.5, -2.94, 0.008}, // 2034-10-01
      {"jupiter", "earth", 2457657.5, -1.66, 0.008}, // 2016-09-26
      {"saturn", "earth", 2463591.5, -0.55, 0.005},  // 2032-12-25
      {"saturn", "earth", 2460785.5, 1.17, 0.005},   // 2025-04-20
      {"uranus", "earth", 2454534.5, 6.03, 0.008},   // 2008-03-09
      {"neptune", "earth", 2467188.5, 7.67, 0.003},  // 2042-10-31
      {"earth", "venus", 2465427.5, -6.91, 0.003},   // 2038-01-04
      {"earth", "mars", 2453581.5, -2.55, 0.004},    // 2005-07-30
  }};
  for (Extreme const &extreme : extremes) {
    double const magnitude = sol.magnitude(extreme.body, extreme.from, extreme.julianDate);
    std::string const name = std::string(extreme.body) + " from " + extreme.from;
    MESSAGE(name, " at ", extreme.julianDate, ": ", magnitude, " (the paper ", extreme.magnitude, ")");
    CAPTURE(name);
    CHECK(std::abs(magnitude - extreme.magnitude) <= extreme.bar);
  }
}

TEST_CASE("a_bodys_phase_factor_is_its_globes_light_over_a_lambert_spheres_at_the_same_angle") {
  // A formula of 0.01 magnitudes a degree: the globe falls as 10^(-0.004 a), the Lambert sphere of the same full light as its phase function.
  universe::BodyInfo const body = photometryBody({.segments = {segmentOf(180.0, -5.0, {0.01})}});
  for (double const degreesAway : {0.0, 10.0, 60.0, 90.0, 120.0}) {
    double const expected = std::pow(10.0, -0.004 * degreesAway) / stars::lambertPhase(degreesAway * degrees);
    CAPTURE(degreesAway);
    CHECK(stars::phaseFactor(body, at(degreesAway)) == doctest::Approx(expected).epsilon(1e-12));
  }
  CHECK(stars::phaseFactor(body, at(0.0)) == doctest::Approx(1.0).epsilon(1e-12));
  // The distances are not read, even ones that give the body no light.
  CHECK(stars::phaseFactor(body, at(60.0, 30.0, 1.0e-4)) == stars::phaseFactor(body, at(60.0)));
  CHECK(stars::phaseFactor(body, at(60.0, 0.0, 0.0)) == stars::phaseFactor(body, at(60.0)));
  // The sphere with its factor is the point, wherever both are.
  for (double const degreesAway : {30.0, 100.0, 150.0}) {
    stars::BodyGeometry const geometry = at(degreesAway, 5.2, 4.2);
    double const size = body.radius / au;
    double const sphere = stars::geometricAlbedo(body) * stars::phaseFactor(body, geometry) * stars::lambertPhase(geometry.phaseAngle) * size * size / (5.2 * 5.2 * 4.2 * 4.2);
    CHECK(sphere == doctest::Approx(stars::bodyIrradianceRatio(body, stars::solarLuminosity, geometry)).epsilon(1e-12));
  }
}

TEST_CASE("a_lambert_body_and_a_star_have_a_factor_of_exactly_one") {
  universe::BodyInfo const plain = lambertBody(2.0e6, 0.4);
  universe::BodyInfo const noFormula = photometryBody({});
  universe::BodyInfo star = lambertBody(7.0e8, 0.0);
  star.kind = universe::BodyKind::Star;
  star.luminosity = stars::solarLuminosity;
  star.photometry = universe::BodyPhotometry{.segments = {segmentOf(180.0, -5.0, {0.01})}};
  for (double const degreesAway : {0.0, 45.0, 90.0, 179.0, 180.0}) {
    CAPTURE(degreesAway);
    CHECK(stars::phaseFactor(plain, at(degreesAway)) == 1.0);
    CHECK(stars::phaseFactor(noFormula, at(degreesAway)) == 1.0);
    CHECK(stars::phaseFactor(star, at(degreesAway)) == 1.0);
  }
}

TEST_CASE("a_spheres_factor_is_held_to_the_bound_and_is_nothing_where_the_formula_gives_no_light") {
  // A body as bright at every angle: its factor is one over the Lambert sphere's phase, which passes the bound near new.
  universe::BodyInfo const constant = photometryBody({.segments = {segmentOf(180.0, -5.0)}});
  auto const angleWhereLambertIs = [](double value) {
    double low = 0.0;
    double high = pi;
    for (int step = 0; step < 100; ++step) {
      double const mid = 0.5 * (low + high);
      (stars::lambertPhase(mid) > value ? low : high) = mid;
    }
    return low / degrees;
  };
  double const under = angleWhereLambertIs(1.0 / 99.0);
  double const over = angleWhereLambertIs(1.0 / 101.0);
  CHECK(stars::phaseFactor(constant, at(under)) == doctest::Approx(99.0).epsilon(1e-6));
  CHECK(stars::phaseFactor(constant, at(over)) == stars::maxPhaseFactor);
  CHECK(stars::phaseFactor(constant, at(180.0)) == stars::maxPhaseFactor);
  CHECK(stars::maxPhaseFactor == 100.0);
  // A flux polynomial that reaches nothing at a quarter: before it the factor is its share over the phase, after it nothing, at new too.
  universe::PhaseSegment fading = segmentOf(180.0, -5.0);
  fading.flux = {1.0, -2.0};
  universe::BodyInfo const dark = photometryBody({.segments = {fading}});
  CHECK(stars::phaseFactor(dark, at(45.0)) == doctest::Approx(0.5 / stars::lambertPhase(45.0 * degrees)).epsilon(1e-12));
  CHECK(stars::phaseFactor(dark, at(135.0)) == 0.0);
  CHECK(stars::phaseFactor(dark, at(180.0)) == 0.0);
  // And a formula that gives no light when full leaves a sphere of no albedo, whose factor where it gives none is nothing.
  universe::PhaseSegment rising = segmentOf(180.0, -5.0);
  rising.flux = {0.0, 1.0};
  CHECK(stars::phaseFactor(photometryBody({.segments = {rising}}), at(0.0)) == 0.0);
}

TEST_CASE("a_spheres_factor_leaves_the_rings_out_and_keeps_the_slope_over_the_latitudes") {
  universe::PhaseSegment ringed = segmentOf(180.0, -8.9, {0.026});
  ringed.rings = universe::RingLight{.perSineTilt = -1.825, .surge = -0.378, .surgeRate = 2.25};
  universe::BodyInfo const body = photometryBody({.segments = {ringed}, .perDegreeOfSubLatitude = -0.001});
  universe::BodyInfo globe = body;
  globe.photometry->segments.front().rings.reset();
  stars::BodyGeometry open = at(4.0);
  open.starLatitude = 20.0 * degrees;
  open.observerLatitude = 30.0 * degrees;
  stars::BodyGeometry const edge = at(4.0);
  // The rings count in the point and not in the sphere.
  CHECK(stars::bodyIrradianceRatio(body, stars::solarLuminosity, open) > 1.5 * stars::bodyIrradianceRatio(globe, stars::solarLuminosity, open));
  CHECK(stars::phaseFactor(body, open) == stars::phaseFactor(globe, open));
  // The slope over the latitudes is the globe's own: 0.001 magnitudes brighter a degree of their mean, 25 degrees.
  CHECK(stars::phaseFactor(body, open) / stars::phaseFactor(body, edge) == doctest::Approx(std::pow(10.0, 0.4 * 0.001 * 25.0)).epsilon(1e-12));
}

TEST_CASE("sols_spheres_with_their_factors_are_their_points_up_to_the_angles_where_the_bound_holds") {
  Sol const sol = loadSol();
  // The first angle (degrees) at which each factor reaches the bound; 0 for one that never does below 180. Measured 2026-12-05.
  struct Bound {
    char const *name;
    double from;
  };
  for (Bound const &bound : {Bound{"mercury", 179.07}, Bound{"venus", 171.76}, Bound{"earth", 176.10}, Bound{"moon", 178.18}, Bound{"mars", 0.0}, Bound{"jupiter", 0.0},
                             Bound{"saturn", 0.0}, Bound{"uranus", 0.0}, Bound{"neptune", 0.0}}) {
    universe::BodyInfo const &body = sol.body(bound.name);
    CAPTURE(bound.name);
    double const size = body.radius / au;
    double const albedo = stars::geometricAlbedo(body);
    double worst = 0.0;
    double least = 1.0e9;
    double most = 0.0;
    for (int step = 0; step < 18000; ++step) {
      double const degreesAway = 0.01 * step;
      stars::BodyGeometry const geometry = at(degreesAway, 1.5, 0.7);
      double const factor = stars::phaseFactor(body, geometry);
      least = std::min(least, factor);
      most = std::max(most, factor);
      if (factor < stars::maxPhaseFactor) {
        double const sphere = albedo * factor * stars::lambertPhase(geometry.phaseAngle) * size * size / (1.5 * 1.5 * 0.7 * 0.7);
        worst = std::max(worst, std::abs(sphere / stars::bodyIrradianceRatio(body, stars::solarLuminosity, geometry) - 1.0));
      }
    }
    CHECK(worst < 1e-9);
    CHECK(least > 0.15);
    if (bound.from > 0.0) {
      CHECK(stars::phaseFactor(body, at(bound.from - 0.05)) < stars::maxPhaseFactor);
      CHECK(stars::phaseFactor(body, at(bound.from + 0.05)) == stars::maxPhaseFactor);
    } else {
      CHECK(most < 5.0);
    }
    MESSAGE(bound.name, ": the factor from ", least, " to ", most, ", the sphere within ", worst, " of the point under the bound");
  }
  // The Moon at a quarter: its sphere would be three and a half times as bright without it.
  CHECK(stars::phaseFactor(sol.body("moon"), at(90.0)) == doctest::Approx(0.286).epsilon(0.01));
}

TEST_CASE("the_albedos_sols_photometry_gives_are_the_published_ones") {
  // Geometric albedos as NASA's planetary fact sheets list them (nssdc.gsfc.nasa.gov, read 2026-12-04); the bars are the measured differences with a margin. Two are further off for a reason the
  // sheets show: Mercury's own V(1,0) there, -0.613, which is the file's, gives 0.133 with its radius and not its 0.142; Neptune's V(1,0) there is -6.94, and the file has the -7.00 of after 2000.
  Sol const sol = loadSol();
  struct Albedo {
    char const *name;
    double published;
    double bar;
  };
  for (Albedo const &albedo : {Albedo{"mercury", 0.142, 0.07}, Albedo{"venus", 0.689, 0.017}, Albedo{"earth", 0.434, 0.012}, Albedo{"moon", 0.12, 0.012}, Albedo{"mars", 0.170, 0.01},
                               Albedo{"jupiter", 0.538, 0.022}, Albedo{"saturn", 0.499, 0.023}, Albedo{"uranus", 0.488, 0.006}, Albedo{"neptune", 0.442, 0.065}}) {
    double const got = stars::geometricAlbedo(sol.body(albedo.name));
    double const off = std::abs(got / albedo.published - 1.0);
    MESSAGE(albedo.name, ": ", got, " against ", albedo.published, ", off ", off);
    CAPTURE(albedo.name);
    CHECK(off <= albedo.bar);
  }
}
