// The solar system file held to JPL's own ephemeris (Docs/adr/023-sol-against-the-ephemeris.md): the heliocentric positions of the planets, the Earth-Moon barycentre and the Moon's
// geocentric position at five dates between 1950 and 2050, read from Horizons (Tests/Support/HorizonsFixtures.hpp), against what `sol.system.json` and the frame tree give.
//
// The file is Standish's mean elements with their rates (a fit over 1800 to 2050, nominal errors of 15 to 600 arcseconds) and Meeus's mean Moon with no periodic terms, so the bars below
// are **measured** (2026-11-29) and written beside the measurement, with room for the machine's last digits and no more: the question is how far off it is, and where, and a change
// that makes it worse must say so. A control takes the rates out and must be far outside the bars, or the bars would say nothing.

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include <doctest/doctest.h>

#include "Serialization/Convert.hpp"
#include "Support/HorizonsFixtures.hpp"
#include "Universe/Bodies.hpp"
#include "Universe/BodyPhysics.hpp"
#include "Universe/Clock.hpp"
#include "Universe/FrameData.hpp"
#include "Universe/Pose.hpp"

#ifndef ENGINE_SOURCE_DIR
#error "ENGINE_SOURCE_DIR is the repository's root: Tests/CMakeLists.txt defines it"
#endif

namespace {

using support::horizons::Sample;
using support::horizons::Vector;

constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double toArcseconds = 180.0 / pi * 3600.0;

double lengthOf(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double dot(glm::dvec3 const &a, glm::dvec3 const &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

/** The angle between two directions in arcseconds, through the cross product (exact for small angles). */
double arcsecondsBetween(glm::dvec3 const &a, glm::dvec3 const &b) {
  glm::dvec3 const cross = universe::crossProduct(a, b);
  return std::atan2(lengthOf(cross), dot(a, b)) * toArcseconds;
}

glm::dvec3 metres(Vector const &v) { return glm::dvec3(v.x, v.y, v.z) * 1000.0; }

struct Sol {
  universe::SystemFile file;
  universe::BuiltSystem system;
  universe::BuiltFrames frames;

  glm::dvec3 positionOf(std::string const &name, double julianDate) const {
    std::optional<universe::FrameId> const id = frames.find(name);
    REQUIRE_MESSAGE(id.has_value(), "the frame exists: ", name);
    double const seconds = (julianDate - 2451545.0) * 86'400.0;
    return frames.tree.worldPose(*id, universe::Time{universe::durationFromSeconds(seconds).ticks}).position;
  }
};

/** The repository's `sol.system.json`; with `withRates` false every orbit's rates are zeroed first (the control). */
Sol loadSol(bool withRates = true) {
  Sol sol;
  std::filesystem::path const path = std::filesystem::path(ENGINE_SOURCE_DIR) / "Game/Resources/systems/sol.system.json";
  std::ifstream file(path, std::ios::binary);
  REQUIRE_MESSAGE(file.good(), "the file is there: ", path.string());
  std::string const text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  auto const report = serialization::loadJson(text, sol.file);
  REQUIRE(report.has_value());
  REQUIRE(report->errors == 0);
  if (!withRates) {
    for (universe::BodyEntry &body : sol.file.bodies) {
      if (body.orbit) {
        body.orbit->rates = {};
      }
    }
  }
  auto built = universe::buildSystem(sol.file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  sol.system = std::move(*built);
  auto frames = universe::buildFrames(sol.system.frames);
  REQUIRE_MESSAGE(frames.has_value(), frames.error());
  sol.frames = std::move(*frames);
  return sol;
}

/**
 * What a planet is held to. The first two are its direction from the Sun in arcseconds and its distance from the Sun relative to the truth; the second two are the same as seen from
 * the Earth's centre (0 for the Earth itself, which is the barycentre in the file).
 */
struct Bar {
  char const *name;
  Vector Sample::*member;
  double heliocentricArcseconds;
  double heliocentricDistance;
  double geocentricArcseconds;
  double geocentricDistance;
};

// Standish's nominal heliocentric errors for 1800 to 2050 are 15, 20, 20, 40, 400, 600, 50 and 10 arcseconds in longitude; the measured total direction errors below agree except for the two
// outer ice giants, whose heliocentric position differs from the one their barycentric fit gives by the Sun's own wobble (a million kilometres: 60 arcseconds at Neptune), and Mars at the
// end of the fit's interval. The comment on each row is the worst value measured over the five dates: direction, distance, direction from the Earth, distance from the Earth.
constexpr std::array<Bar, 8> bars = {{
    {"mercury", &Sample::mercury, 20.0, 1.0e-4, 10.0, 3.0e-4},       // 11.7", 2.4e-5, 6.1", 6.4e-5
    {"venus", &Sample::venus, 35.0, 1.0e-4, 10.0, 3.0e-4},           // 21.4", 2.7e-5, 5.7", 1.5e-4
    {"earth", &Sample::earthMoonBarycentre, 12.0, 5.0e-5, 0.0, 0.0}, // 6.0", 1.5e-5
    {"mars", &Sample::mars, 90.0, 1.5e-4, 70.0, 3.0e-4},             // 58.8" (2050), 6.0e-5, 42.5", 1.3e-4
    {"jupiter", &Sample::jupiter, 450.0, 1.2e-3, 500.0, 1.5e-3},    // 309", 7.0e-4, 343", 9.5e-4
    {"saturn", &Sample::saturn, 750.0, 2.0e-3, 800.0, 2.5e-3},       // 517", 1.33e-3, 572", 1.4e-3
    {"uranus", &Sample::uranus, 120.0, 6.0e-4, 120.0, 8.0e-4},       // 79.3", 3.9e-4, 80.9", 4.1e-4
    {"neptune", &Sample::neptune, 70.0, 3.0e-4, 70.0, 4.0e-4},       // 45.0", 1.6e-4, 44.2", 1.6e-4
}};

/** The worst of each kind of error over all five dates, for one planet. */
struct Worst {
  double heliocentricArcseconds = 0.0;
  double heliocentricDistance = 0.0;
  double geocentricArcseconds = 0.0;
  double geocentricDistance = 0.0;
};

Worst worstOf(Sol const &sol, Bar const &bar, bool check) {
  Worst worst;
  for (Sample const &sample : support::horizons::samples) {
    CAPTURE(sample.label);
    CAPTURE(bar.name);
    glm::dvec3 const truth = metres(sample.*(bar.member));
    glm::dvec3 const mine = sol.positionOf(bar.name, sample.julianDate);
    double const direction = arcsecondsBetween(truth, mine);
    double const distance = std::fabs(lengthOf(mine) / lengthOf(truth) - 1.0);
    worst.heliocentricArcseconds = std::fmax(worst.heliocentricArcseconds, direction);
    worst.heliocentricDistance = std::fmax(worst.heliocentricDistance, distance);
    if (check) {
      CHECK(direction <= bar.heliocentricArcseconds);
      CHECK(distance <= bar.heliocentricDistance);
    }
    if (bar.geocentricArcseconds > 0.0) {
      glm::dvec3 const earthTruth = metres(sample.earth);
      glm::dvec3 const earthMine = sol.positionOf("earth", sample.julianDate);
      double const seenDirection = arcsecondsBetween(truth - earthTruth, mine - earthMine);
      double const seenDistance = std::fabs(lengthOf(mine - earthMine) / lengthOf(truth - earthTruth) - 1.0);
      worst.geocentricArcseconds = std::fmax(worst.geocentricArcseconds, seenDirection);
      worst.geocentricDistance = std::fmax(worst.geocentricDistance, seenDistance);
      if (check) {
        CHECK(seenDirection <= bar.geocentricArcseconds);
        CHECK(seenDistance <= bar.geocentricDistance);
      }
    }
  }
  return worst;
}

/** The Moon from the Earth's centre: direction in degrees and distance relative to the truth, at the worst of the five dates. */
struct MoonError {
  double degrees = 0.0;
  double distance = 0.0;
};

MoonError moonErrorOf(Sol const &sol) {
  MoonError worst;
  for (Sample const &sample : support::horizons::samples) {
    glm::dvec3 const earthMine = sol.positionOf("earth", sample.julianDate);
    glm::dvec3 const truth = metres(sample.moon);
    glm::dvec3 const mine = sol.positionOf("moon", sample.julianDate) - earthMine;
    worst.degrees = std::fmax(worst.degrees, arcsecondsBetween(truth, mine) / 3600.0);
    worst.distance = std::fmax(worst.distance, std::fabs(lengthOf(mine) / lengthOf(truth) - 1.0));
  }
  return worst;
}

} // namespace

TEST_CASE("the_planets_of_the_solar_system_file_are_where_horizons_has_them_to_the_measured_bars_from_1950_to_2050") {
  Sol const sol = loadSol();
  for (Bar const &bar : bars) {
    Worst const worst = worstOf(sol, bar, true);
    MESSAGE(bar.name, ": worst direction ", worst.heliocentricArcseconds, " arcsec, distance ", worst.heliocentricDistance, "; from the Earth ", worst.geocentricArcseconds, " arcsec, ",
            worst.geocentricDistance);
  }
}

TEST_CASE("at_the_date_the_elements_are_for_the_inner_planets_are_within_25_arcseconds_and_the_scene_start_within_10") {
  Sol const sol = loadSol();
  Sample const &j2000 = support::horizons::samples[1];
  Sample const &start = support::horizons::samples[2];
  for (Bar const &bar : bars) {
    std::string const name = bar.name;
    if (name != "mercury" && name != "venus" && name != "earth" && name != "mars") {
      continue;
    }
    CAPTURE(name);
    CHECK(arcsecondsBetween(metres(j2000.*(bar.member)), sol.positionOf(name, j2000.julianDate)) <= 25.0);
    CHECK(arcsecondsBetween(metres(start.*(bar.member)), sol.positionOf(name, start.julianDate)) <= 10.0);
  }
}

TEST_CASE("the_moon_is_within_1_8_degrees_and_2_5_percent_of_horizons_from_1950_to_2050") {
  // Meeus's mean elements with the node's regression and the perigee's advance and no periodic term: the evection alone is 1.27 degrees, the variation 0.66, the annual equation 0.19.
  Sol const sol = loadSol();
  MoonError const worst = moonErrorOf(sol);
  MESSAGE("the Moon: worst direction ", worst.degrees, " degrees, distance ", worst.distance);
  CHECK(worst.degrees <= 1.8);    // measured 1.53 (2025)
  CHECK(worst.distance <= 0.025); // measured 0.0152 (2050)
  // At the date the elements are for, the mean Moon is 0.73 degrees from the real one: the periodic terms are what is missing.
  Sample const &j2000 = support::horizons::samples[1];
  glm::dvec3 const moonJ2000 = sol.positionOf("moon", j2000.julianDate) - sol.positionOf("earth", j2000.julianDate);
  CHECK(arcsecondsBetween(metres(j2000.moon), moonJ2000) / 3600.0 == doctest::Approx(0.73).epsilon(0.05));
}

TEST_CASE("without_the_rates_the_same_file_is_far_outside_the_bars_so_the_bars_say_something") {
  // The control of the tests above: the same file with every rate zeroed. The periods stay the anomalistic ones, so this is not the file of ADR 022 (which had the Moon's sidereal month and no rates, and was 14.8 degrees
  // out in 2050), but the node and the perihelion no longer turn and the elements no longer drift, and that alone has to show.
  Sol const fixed = loadSol(false);
  Sol const moving = loadSol(true);
  for (Bar const &bar : bars) {
    std::string const name = bar.name;
    // Venus (31 arcseconds without the rates, 21 with them) and Saturn (830 and 517) are left out on purpose: their elements hardly drift in fifty years and what is left is the fit's own
    // error, so the rates change little there and a bar of "twice as good" would be a false claim. Mercury, the Earth and Mars are where the rates are what is measured.
    if (name != "mercury" && name != "earth" && name != "mars") {
      continue;
    }
    CAPTURE(name);
    Worst const without = worstOf(fixed, bar, false);
    Worst const with = worstOf(moving, bar, false);
    MESSAGE(name, ": worst direction ", without.heliocentricArcseconds, " arcsec without the rates, ", with.heliocentricArcseconds, " with them");
    CHECK(without.heliocentricArcseconds > 2.0 * bar.heliocentricArcseconds);
    CHECK(without.heliocentricArcseconds > 2.0 * with.heliocentricArcseconds);
  }
  MoonError const withoutMoon = moonErrorOf(fixed);
  MoonError const withMoon = moonErrorOf(moving);
  MESSAGE("the Moon: worst direction ", withoutMoon.degrees, " degrees without the rates, ", withMoon.degrees, " with them");
  CHECK(withoutMoon.degrees > 2.0 * 1.8);
  CHECK(withoutMoon.degrees > 2.0 * withMoon.degrees);
}

TEST_CASE("the_ephemeris_fixtures_are_what_they_say_they_are") {
  // The reference is data typed by a script from Horizons' answers: each planet is about as far from the Sun as it should be at every date, and the Moon is a lunar distance from the Earth.
  for (Sample const &sample : support::horizons::samples) {
    CAPTURE(sample.label);
    auto const au = [](Vector const &v) { return lengthOf(metres(v)) / universe::astronomicalUnit; };
    CHECK(au(sample.mercury) == doctest::Approx(0.39).epsilon(0.25));
    CHECK(au(sample.venus) == doctest::Approx(0.72).epsilon(0.02));
    CHECK(au(sample.earthMoonBarycentre) == doctest::Approx(1.0).epsilon(0.02));
    CHECK(au(sample.earth) == doctest::Approx(1.0).epsilon(0.02));
    CHECK(au(sample.mars) == doctest::Approx(1.52).epsilon(0.1));
    CHECK(au(sample.jupiter) == doctest::Approx(5.2).epsilon(0.06));
    CHECK(au(sample.saturn) == doctest::Approx(9.54).epsilon(0.1));
    CHECK(au(sample.uranus) == doctest::Approx(19.2).epsilon(0.06));
    CHECK(au(sample.neptune) == doctest::Approx(30.05).epsilon(0.02));
    CHECK(lengthOf(metres(sample.moon)) / 1000.0 == doctest::Approx(384'400.0).epsilon(0.1));
    // The Earth's centre is the barycentre's neighbour: within the 4,671 km of the Earth's wobble.
    CHECK(lengthOf(metres(sample.earth) - metres(sample.earthMoonBarycentre)) / 1000.0 < 5'000.0);
  }
}
