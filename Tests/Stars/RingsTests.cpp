// The light of a body's rings (Docs/adr/027-rings.md): the slab's formulas against an integral over the slab, the surge against the numbers of the formula, and Saturn with its rings from
// `sol.system.json` against the almanac's brightness for it.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Serialization/Convert.hpp"
#include "Stars/BodyLight.hpp"
#include "Stars/Rings.hpp"
#include "Support/RingReference.hpp"
#include "Universe/Bodies.hpp"
#include "Universe/BodyPhysics.hpp"

namespace {

constexpr double degree = std::numbers::pi / 180.0;

universe::BuiltSystem solSystem() {
  std::filesystem::path const path = std::filesystem::path(ENGINE_SOURCE_DIR) / "Game/Resources/systems/sol.system.json";
  std::ifstream file(path, std::ios::binary);
  REQUIRE_MESSAGE(file.good(), "the file is there: ", path.string());
  std::string const text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  universe::SystemFile document;
  auto const report = serialization::loadJson(text, document);
  REQUIRE(report.has_value());
  REQUIRE(report->errors == 0);
  auto built = universe::buildSystem(document);
  if (!built) {
    FAIL(built.error());
  }
  return std::move(*built);
}

/** Single scattering through a slab summed layer by layer (Simpson): the light that reaches the depth `t`, scatters there and gets out toward the viewer. */
double slabByIntegral(double albedo, double tau, double mu, double mu0, bool litSide) {
  int const steps = 200000;
  double const h = tau / steps;
  double sum = 0.0;
  for (int i = 0; i <= steps; ++i) {
    double const t = i * h;
    double const in = std::exp(-t / mu0);
    double const out = std::exp(-(litSide ? t : tau - t) / mu);
    double const weight = i == 0 || i == steps ? 1.0 : (i % 2 == 1 ? 4.0 : 2.0);
    sum += weight * in * out;
  }
  return 2.0 * albedo * sum * h / 3.0 / mu;
}

stars::BodyGeometry seen(double phaseDegrees, double starLatitudeDegrees, double observerLatitudeDegrees) {
  stars::BodyGeometry geometry;
  geometry.starDistance = universe::astronomicalUnit;
  geometry.observerDistance = universe::astronomicalUnit;
  geometry.phaseAngle = phaseDegrees * degree;
  geometry.starLatitude = starLatitudeDegrees * degree;
  geometry.observerLatitude = observerLatitudeDegrees * degree;
  return geometry;
}

/** Saturn as the game draws it, seen with the sun and the viewer at those elevations over the rings and that angle between them. */
support::RingedGlobe saturnSeen(universe::BodyInfo const &saturn, stars::BodyGeometry const &geometry) {
  double const sun = geometry.starLatitude;
  double const view = geometry.observerLatitude;
  double const cosine = (std::cos(geometry.phaseAngle) - std::sin(view) * std::sin(sun)) / (std::cos(view) * std::cos(sun));
  double const azimuth = std::acos(std::clamp(cosine, -1.0, 1.0));
  support::RingedGlobe scene;
  scene.radius = saturn.radius;
  scene.bands = saturn.rings;
  scene.viewer = {std::cos(view), 0.0, std::sin(view)};
  scene.sun = {std::cos(sun) * std::cos(azimuth), std::cos(sun) * std::sin(azimuth), std::sin(sun)};
  scene.globeReflectance = stars::lambertReflectance(saturn) * stars::phaseFactor(saturn, geometry);
  scene.ringFactor = stars::ringSurge(saturn, geometry);
  return scene;
}

/** The drawn light over the formula's, both at 1 AU from the Sun and from the viewer: `I/F` times area over `pi AU^2` is the fraction of the Sun's illuminance. */
double drawnOverFormula(universe::BodyInfo const &saturn, stars::BodyGeometry const &geometry, support::RingedGlobe const &scene) {
  double const drawn = support::ringedLight(scene, 500) / (std::numbers::pi * universe::astronomicalUnit * universe::astronomicalUnit);
  return drawn / stars::bodyIrradianceRatio(saturn, stars::solarLuminosity, geometry);
}

} // namespace

TEST_CASE("a_bands_light_is_what_single_scattering_through_a_slab_gives_on_both_of_its_sides") {
  struct Case {
    double tau;
    double mu;
    double mu0;
  };
  for (Case const &c : {Case{0.05, 0.3, 0.6}, Case{0.5, 0.45, 0.45}, Case{1.45, 0.2, 0.05}, Case{1.45, 0.05, 0.2}, Case{3.0, 0.9, 0.9000001}, Case{3.0, 0.9000001, 0.9},
                        Case{100.0, 0.1, 1.0}, Case{100.0, 1.0, 0.1}, Case{0.7, 1.0, 1.0}}) {
    for (bool const litSide : {true, false}) {
      CAPTURE(c.tau);
      CAPTURE(c.mu);
      CAPTURE(c.mu0);
      CAPTURE(litSide);
      double const expected = slabByIntegral(0.4, c.tau, c.mu, c.mu0, litSide);
      double const got = stars::ringReflectance(0.4, c.tau, c.mu, c.mu0, litSide);
      CHECK(std::isfinite(got));
      CHECK(std::abs(got - expected) <= 1e-8 * expected + 1e-30);
    }
  }
}

TEST_CASE("a_bands_light_has_its_limits_and_is_nothing_without_depth_albedo_sun_or_view") {
  // Opaque, the sun and the viewer equally high: the albedo itself, as the file means it.
  CHECK(stars::ringReflectance(0.5, 80.0, 0.4, 0.4, true) == doctest::Approx(0.5).epsilon(1e-12));
  // Thin: in proportion to the depth along the viewer's path.
  CHECK(stars::ringReflectance(0.5, 1e-7, 0.4, 0.8, true) == doctest::Approx(1.0 * 1e-7 / 0.4).epsilon(1e-6));
  CHECK(stars::ringReflectance(0.5, 1e-7, 0.4, 0.8, false) == doctest::Approx(1.0 * 1e-7 / 0.4).epsilon(1e-6));
  // The two sines equal on the unlit side: the limit, and no jump beside it.
  double const equal = stars::ringReflectance(0.5, 1.2, 0.3, 0.3, false);
  CHECK(equal == doctest::Approx(1.0 * (1.2 / 0.3) * std::exp(-1.2 / 0.3)).epsilon(1e-14));
  CHECK(stars::ringReflectance(0.5, 1.2, 0.3, 0.3 * (1.0 + 1e-12), false) == doctest::Approx(equal).epsilon(1e-9));
  CHECK(stars::ringReflectance(0.5, 1.2, 0.3, 0.3 * (1.0 - 1e-12), false) == doctest::Approx(equal).epsilon(1e-9));
  for (bool const litSide : {true, false}) {
    CHECK(stars::ringReflectance(0.0, 1.0, 0.5, 0.5, litSide) == 0.0);
    CHECK(stars::ringReflectance(-0.5, 1.0, 0.5, 0.5, litSide) == 0.0);
    CHECK(stars::ringReflectance(0.5, 0.0, 0.5, 0.5, litSide) == 0.0);
    CHECK(stars::ringReflectance(0.5, -1.0, 0.5, 0.5, litSide) == 0.0);
    CHECK(stars::ringReflectance(0.5, 1.0, 0.0, 0.5, litSide) == 0.0);
    CHECK(stars::ringReflectance(0.5, 1.0, 0.5, 0.0, litSide) == 0.0);
  }
}

TEST_CASE("what_comes_through_a_band_falls_with_its_depth_along_the_line") {
  CHECK(stars::ringTransmission(1.0, 1.0) == doctest::Approx(std::exp(-1.0)).epsilon(1e-15));
  CHECK(stars::ringTransmission(0.7, 0.25) == doctest::Approx(std::exp(-2.8)).epsilon(1e-15));
  CHECK(stars::ringTransmission(0.0, 0.5) == 1.0);
  CHECK(stars::ringTransmission(0.0, 0.0) == 1.0);
  CHECK(stars::ringTransmission(0.5, 0.0) == 0.0);
}

TEST_CASE("a_bands_light_is_the_same_with_the_sun_and_the_viewer_changed_over") {
  // The flux a patch of ring sends is its area seen (`mu`) times its brightness, and light retraces its path.
  for (bool const litSide : {true, false}) {
    for (double const tau : {0.1, 1.45, 20.0}) {
      CAPTURE(tau);
      CAPTURE(litSide);
      CHECK(0.2 * stars::ringReflectance(0.5, tau, 0.2, 0.7, litSide) == doctest::Approx(0.7 * stars::ringReflectance(0.5, tau, 0.7, 0.2, litSide)).epsilon(1e-13));
    }
  }
}

TEST_CASE("the_rings_surge_is_the_formulas_ring_light_with_its_surge_over_the_same_without") {
  universe::BuiltSystem const sol = solSystem();
  universe::BodyInfo const &saturn = *sol.find("saturn");
  // Saturn's published terms: -1.825 for each sine of the tilt, and -0.378 more at opposition, fading by exp(-2.25) for each degree.
  auto const expected = [](double phaseDegrees, double tiltDegrees) {
    double const sine = std::sin(tiltDegrees * degree);
    return (std::pow(10.0, 0.4 * (1.825 + 0.378 * std::exp(-2.25 * phaseDegrees)) * sine) - 1.0) / (std::pow(10.0, 0.4 * 1.825 * sine) - 1.0);
  };
  CHECK(stars::ringSurge(saturn, seen(0.0, 27.0, 27.0)) == doctest::Approx(expected(0.0, 27.0)).epsilon(1e-12));
  CHECK(stars::ringSurge(saturn, seen(0.0, 27.0, 27.0)) == doctest::Approx(1.320).epsilon(1e-3));
  CHECK(stars::ringSurge(saturn, seen(1.0, 10.0, 10.0)) == doctest::Approx(expected(1.0, 10.0)).epsilon(1e-12));
  CHECK(stars::ringSurge(saturn, seen(2.4, 27.0, 27.0)) < 1.01);
  CHECK(stars::ringSurge(saturn, seen(2.4, 27.0, 27.0)) > 1.0);
  // Past the segment that has rings, none.
  CHECK(stars::ringSurge(saturn, seen(6.6, 27.0, 27.0)) == 1.0);
  CHECK(stars::ringSurge(saturn, seen(170.0, 27.0, 27.0)) == 1.0);
  // The tilt is the root of the product of the two latitudes, on one side or the other.
  CHECK(stars::ringSurge(saturn, seen(0.0, 10.0, 30.0)) == doctest::Approx(expected(0.0, std::sqrt(300.0))).epsilon(1e-12));
  CHECK(stars::ringSurge(saturn, seen(0.0, -10.0, -30.0)) == doctest::Approx(expected(0.0, std::sqrt(300.0))).epsilon(1e-12));
  // Seen from the other side, or edge on: the formula has no ring light to raise.
  CHECK(stars::ringSurge(saturn, seen(0.5, -10.0, 10.0)) == 1.0);
  CHECK(stars::ringSurge(saturn, seen(0.0, 0.0, 20.0)) == 1.0);
  // No photometry, rings whose term dims the body, and a surge that takes all their light.
  CHECK(stars::ringSurge(*sol.find("jupiter"), seen(0.0, 3.0, 3.0)) == 1.0);
  universe::BodyInfo bare = saturn;
  bare.photometry.reset();
  CHECK(stars::ringSurge(bare, seen(0.0, 27.0, 27.0)) == 1.0);
  universe::BodyInfo dimming = saturn;
  dimming.photometry->segments.front().rings->perSineTilt = 1.0;
  CHECK(stars::ringSurge(dimming, seen(0.0, 27.0, 27.0)) == 1.0);
  universe::BodyInfo swallowed = saturn;
  swallowed.photometry->segments.front().rings->surge = 3.0;
  CHECK(stars::ringSurge(swallowed, seen(0.0, 27.0, 27.0)) == 0.0);
  // A ring term that gives no light of its own has none to raise.
  universe::BodyInfo tiltless = saturn;
  tiltless.photometry->segments.front().rings->perSineTilt = 0.0;
  CHECK(stars::ringSurge(tiltless, seen(0.0, 27.0, 27.0)) == 1.0);
  // A segment without a ring term has no surge, even at the angle where the term it once had was strongest.
  universe::BodyInfo stripped = saturn;
  stripped.photometry->segments.front().rings.reset();
  CHECK(stars::ringSurge(stripped, seen(0.0, 27.0, 27.0)) == 1.0);
  // The last angle of a segment is still in it, as it is for the body's own light.
  universe::BodyInfo edged = saturn;
  stars::BodyGeometry atTheEdge = seen(0.0, 27.0, 27.0);
  atTheEdge.phaseAngle = 0.05;
  edged.photometry->segments.front().upTo = atTheEdge.phaseAngle * (180.0 / std::numbers::pi);
  CHECK(stars::ringSurge(edged, atTheEdge) > 1.0);
}

TEST_CASE("saturn_with_its_rings_is_as_bright_as_the_almanacs_formula_within_a_few_per_cent") {
  universe::BuiltSystem const sol = solSystem();
  universe::BodyInfo const &saturn = *sol.find("saturn");
  REQUIRE(saturn.rings.size() == 4);
  // Measured 2026-12-05 over these, with nothing fitted: 0.98 to 1.03 up to 3 degrees of phase, 1.03 to 1.07 at 6 (the formula's own slope in phase is the whole system's).
  struct Case {
    double phase;
    double sun;
    double view;
    double bar;
  };
  for (Case const &c : {Case{0.0, 5.0, 5.0, 0.035}, Case{0.0, 15.0, 15.0, 0.035}, Case{0.0, 27.0, 27.0, 0.035}, Case{1.0, 5.0, 5.0, 0.035}, Case{1.0, 15.0, 15.0, 0.035},
                        Case{1.0, 27.0, 27.0, 0.035}, Case{3.0, 5.0, 5.0, 0.035}, Case{3.0, 15.0, 15.0, 0.035}, Case{3.0, 27.0, 27.0, 0.035}, Case{6.0, 5.0, 5.0, 0.08},
                        Case{6.0, 15.0, 15.0, 0.08}, Case{6.0, 27.0, 27.0, 0.08}, Case{5.0, 20.0, 16.0, 0.08}, Case{5.0, -20.0, -16.0, 0.08}}) {
    stars::BodyGeometry const geometry = seen(c.phase, c.sun, c.view);
    double const ratio = drawnOverFormula(saturn, geometry, saturnSeen(saturn, geometry));
    CAPTURE(c.phase);
    CAPTURE(c.sun);
    CAPTURE(c.view);
    MESSAGE("phase ", c.phase, " sun ", c.sun, " view ", c.view, ": drawn over formula ", ratio);
    CHECK(std::abs(ratio - 1.0) < c.bar);
  }
}

TEST_CASE("without_its_rings_or_their_surge_saturn_is_far_from_the_formula") {
  universe::BuiltSystem const sol = solSystem();
  universe::BodyInfo const &saturn = *sol.find("saturn");
  stars::BodyGeometry const open = seen(3.0, 27.0, 27.0);
  support::RingedGlobe bare = saturnSeen(saturn, open);
  bare.bands.clear();
  CHECK(drawnOverFormula(saturn, open, bare) < 0.5);
  stars::BodyGeometry const opposition = seen(0.0, 27.0, 27.0);
  support::RingedGlobe flat = saturnSeen(saturn, opposition);
  flat.ringFactor = 1.0;
  CHECK(drawnOverFormula(saturn, opposition, flat) < 0.88);
}
