// A star system as data (Docs/adr/022-bodies-as-data.md): the checks of `buildSystem`, the frames it makes, the IAU's orientation, the numbers that follow from a body's numbers, and the
// real solar system held to facts that nobody put in its file (the Earth's distance and the Sun's declination at the clock's zero, the tilts of the planets' poles to their orbits, the
// periods Kepler's third law gives, the Moon's pole 1.54 degrees from the ecliptic's). Those are checks of consistency of what was typed in against what the sources publish elsewhere:
// they say that the conversions are right and that no number is far off, not that every digit is.

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include "Math/Hash.hpp"
#include "Serialization/Convert.hpp"
#include "Universe/Bodies.hpp"
#include "Universe/BodyPhysics.hpp"
#include "Universe/Clock.hpp"
#include "Universe/FrameData.hpp"
#include "Universe/Pose.hpp"

#ifndef ENGINE_SOURCE_DIR
#error "ENGINE_SOURCE_DIR is the repository's root: Tests/CMakeLists.txt defines it"
#endif

namespace {

using universe::BodyEntry;
using universe::BodyKind;
using universe::BodyOrbit;
using universe::BodyRotation;
using universe::BuiltFrames;
using universe::BuiltSystem;
using universe::FrameId;
using universe::Pose;
using universe::SystemFile;
using universe::Time;

constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double toDegrees = 180.0 / pi;
constexpr double toRadians = pi / 180.0;
constexpr double day = 86'400.0;

/** A number within an absolute tolerance of another (doctest's `Approx` has a relative `epsilon` only), printed with both in a failure. */
struct Near {
  double expected;
  double tolerance;
};
bool operator==(double value, Near const &near) { return std::abs(value - near.expected) <= near.tolerance; }
std::ostream &operator<<(std::ostream &out, Near const &near) { return out << near.expected << " within " << near.tolerance; }

Time timeAt(double seconds) { return Time{universe::durationFromSeconds(seconds).ticks}; }

bool contains(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

double wrap180(double degrees) {
  double x = std::fmod(degrees, 360.0);
  if (x > 180.0) {
    x -= 360.0;
  }
  if (x <= -180.0) {
    x += 360.0;
  }
  return x;
}

double lengthOf(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double dot(glm::dvec3 const &a, glm::dvec3 const &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
glm::dvec3 unitOf(glm::dvec3 const &v) { return v / lengthOf(v); }
double angleBetweenDegrees(glm::dvec3 const &a, glm::dvec3 const &b) {
  glm::dvec3 const cross = universe::crossProduct(a, b);
  return std::atan2(lengthOf(cross), dot(a, b)) * toDegrees;
}

std::string readRepositoryFile(std::string const &relative) {
  std::filesystem::path const path = std::filesystem::path(ENGINE_SOURCE_DIR) / relative;
  std::ifstream file(path, std::ios::binary);
  REQUIRE_MESSAGE(file.good(), "the file is there: ", path.string());
  return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

/** A system document read from the repository, built into its frames and its tree. */
struct Loaded {
  SystemFile file;
  BuiltSystem system;
  BuiltFrames frames;

  FrameId frame(std::string const &name) const {
    std::optional<FrameId> const id = frames.find(name);
    REQUIRE_MESSAGE(id.has_value(), "the frame exists: ", name);
    return *id;
  }
  glm::dvec3 positionOf(std::string const &name, double seconds) const { return frames.tree.worldPose(frame(name), timeAt(seconds)).position; }
  glm::dvec3 axisOf(std::string const &frameName, glm::dvec3 const &local, double seconds) const {
    return universe::rotate(frames.tree.worldPose(frame(frameName), timeAt(seconds)).orientation, local);
  }
};

Loaded load(std::string const &relative) {
  Loaded result;
  std::string const text = readRepositoryFile(relative);
  auto const report = serialization::loadJson(text, result.file);
  REQUIRE_MESSAGE(report.has_value(), "the file parses");
  REQUIRE_MESSAGE(report->errors == 0, "the file reads without an error");
  REQUIRE_MESSAGE(report->warnings == 0, "the file reads without a warning (an unknown key is one)");
  auto built = universe::buildSystem(result.file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  result.system = std::move(*built);
  auto frames = universe::buildFrames(result.system.frames);
  REQUIRE_MESSAGE(frames.has_value(), frames.error());
  result.frames = std::move(*frames);
  return result;
}

/** A small valid system: a star, a planet that turns, and a moon of the planet. */
SystemFile tiny() {
  SystemFile file;
  BodyEntry sun;
  sun.name = "sun";
  sun.kind = BodyKind::Star;
  sun.radius = 7.0e8;
  sun.gm = 1.3e20;
  sun.luminosity = 3.8e26;
  sun.colour = {10.0f, 8.0f, 4.0f};
  file.bodies.push_back(sun);

  BodyEntry planet;
  planet.name = "p";
  planet.parent = "sun";
  planet.kind = BodyKind::Planet;
  planet.radius = 6.0e6;
  planet.gm = 4.0e14;
  planet.orbit = BodyOrbit{.semiMajorAxis = 1.5e11, .eccentricity = 0.1, .inclination = 2.0, .longitudeOfAscendingNode = 30.0, .argumentOfPeriapsis = 40.0, .meanAnomalyAtEpoch = 50.0, .periodSeconds = 0.0, .rates = {}};
  planet.rotation = BodyRotation{.poleRightAscension = 10.0, .poleDeclination = 70.0, .primeMeridianAtEpoch = 20.0, .periodSeconds = 80'000.0};
  file.bodies.push_back(planet);

  BodyEntry moon;
  moon.name = "m";
  moon.parent = "p";
  moon.kind = BodyKind::Moon;
  moon.radius = 1.5e6;
  moon.gm = 5.0e12;
  moon.orbit = BodyOrbit{.semiMajorAxis = 4.0e8, .eccentricity = 0.05, .inclination = 5.0, .longitudeOfAscendingNode = 60.0, .argumentOfPeriapsis = 70.0, .meanAnomalyAtEpoch = 80.0, .periodSeconds = 0.0, .rates = {}};
  file.bodies.push_back(moon);
  return file;
}

std::string refusal(SystemFile const &file) {
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(!built.has_value(), "the system is refused");
  return built.error();
}

} // namespace

// ---- The numbers that follow ----

TEST_CASE("body_physics_the_derived_numbers_are_the_textbook_ones") {
  double const sunGm = 1.3271244004193938e20;
  double const earthGm = 3.9860043543609598e14;
  double const moonGm = 4.9028000661637961e12;
  CHECK(universe::surfaceGravity(earthGm, 6.371e6) == doctest::Approx(9.8208).epsilon(1e-4));
  CHECK(universe::escapeSpeed(earthGm, 6.371e6) == doctest::Approx(11'186.0).epsilon(1e-3));
  CHECK(universe::escapeSpeed(moonGm, 1.7374e6) == doctest::Approx(2'375.6).epsilon(1e-3));
  // Kepler's third law: a year (the sun's and the earth's together) and a month (the earth's and the moon's, at the mean distance: 0.14% shorter than the real one, which the Sun's pull lengthens).
  CHECK(universe::orbitalPeriod(1.495978707e11, sunGm + earthGm) / day == doctest::Approx(365.2563).epsilon(1e-5));
  CHECK(universe::orbitalPeriod(3.84399e8, earthGm + moonGm) / day == doctest::Approx(27.2845).epsilon(1e-4));
  // The solar constant at 1 AU, and the temperature a body with the Earth's albedo settles at there.
  double const flux = universe::solarFlux(3.828e26, universe::astronomicalUnit);
  CHECK(flux == doctest::Approx(1361.0).epsilon(1e-3));
  CHECK(universe::equilibriumTemperature(flux, 0.306) == doctest::Approx(254.0).epsilon(5e-3));
  CHECK(universe::equilibriumTemperature(flux, 0.0) == doctest::Approx(278.6).epsilon(2e-3));
  // The Earth's Hill sphere, 1.5 million kilometres.
  CHECK(universe::hillRadius(universe::astronomicalUnit, 0.0167, earthGm, sunGm) == doctest::Approx(1.47e9).epsilon(0.02));
}

TEST_CASE("body_physics_the_cube_root_is_exact_where_it_can_be_and_the_same_for_every_sign_and_size") {
  CHECK(universe::cubeRoot(0.0) == 0.0);
  CHECK(universe::cubeRoot(27.0) == doctest::Approx(3.0).epsilon(1e-15));
  CHECK(universe::cubeRoot(8.0) == doctest::Approx(2.0).epsilon(1e-15));
  CHECK(universe::cubeRoot(1.0) == 1.0);
  CHECK(universe::cubeRoot(-27.0) == -universe::cubeRoot(27.0));
  CHECK(universe::cubeRoot(1.0e-30) == doctest::Approx(1.0e-10).epsilon(1e-14));
  CHECK(universe::cubeRoot(1.0e60) == doctest::Approx(1.0e20).epsilon(1e-14));
  CHECK(universe::cubeRoot(0.125) == doctest::Approx(0.5).epsilon(1e-15));
  // A ratio of a moon's mass to three of its star's, the kind of number a Hill radius takes (1e-6 to 1e-12).
  double const x = 3.0e-8;
  double const root = universe::cubeRoot(x);
  CHECK(root * root * root == doctest::Approx(x).epsilon(1e-14));
}

// ---- The IAU's orientation ----

TEST_CASE("pole_orientation_puts_z_at_the_pole_and_x_at_the_node_of_the_equator") {
  struct Case {
    double ra;
    double dec;
  };
  for (Case const c : {Case{0.0, 90.0}, Case{270.0, 66.5607089}, Case{30.0, 40.0}, Case{200.0, -15.0}, Case{359.0, 1.0}, Case{90.0, -89.0}}) {
    CAPTURE(c.ra);
    CAPTURE(c.dec);
    glm::dquat const q = universe::poleOrientation(c.ra, c.dec);
    glm::dvec3 const z = universe::rotate(q, {0.0, 0.0, 1.0});
    double const a = c.ra * toRadians;
    double const d = c.dec * toRadians;
    CHECK(z.x == doctest::Approx(std::cos(d) * std::cos(a)).epsilon(1e-12).scale(1.0));
    CHECK(z.y == doctest::Approx(std::cos(d) * std::sin(a)).epsilon(1e-12).scale(1.0));
    CHECK(z.z == doctest::Approx(std::sin(d)).epsilon(1e-12).scale(1.0));
    // The body's +x is on the ICRF's equator, 90 degrees of right ascension past the pole's.
    glm::dvec3 const x = universe::rotate(q, {1.0, 0.0, 0.0});
    CHECK(x.x == doctest::Approx(-std::sin(a)).epsilon(1e-12).scale(1.0));
    CHECK(x.y == doctest::Approx(std::cos(a)).epsilon(1e-12).scale(1.0));
    CHECK(std::abs(x.z) < 1e-12);
    // And the three axes are a right-handed set.
    glm::dvec3 const y = universe::rotate(q, {0.0, 1.0, 0.0});
    glm::dvec3 const cross = universe::crossProduct(x, y);
    CHECK(lengthOf(cross - z) < 1e-12);
  }
}

TEST_CASE("pole_orientation_of_the_ecliptic_is_the_obliquity_about_the_x_axis") {
  universe::AxisAngleDegrees const turn = universe::axisAngleOf(universe::poleOrientation(270.0, 66.5607089));
  CHECK(turn.degrees == doctest::Approx(23.4392911).epsilon(1e-12));
  CHECK(turn.axis.x == doctest::Approx(1.0).epsilon(1e-12));
  CHECK(std::abs(turn.axis.y) < 1e-12);
  CHECK(std::abs(turn.axis.z) < 1e-12);
}

TEST_CASE("axis_angle_of_reads_back_what_axis_angle_made") {
  universe::AxisAngleDegrees const none = universe::axisAngleOf(glm::dquat{1.0, 0.0, 0.0, 0.0});
  CHECK(none.degrees == 0.0);
  CHECK(none.axis.z == 1.0);
  for (glm::dvec3 const &axis : {glm::dvec3{1.0, 0.0, 0.0}, glm::dvec3{0.0, 1.0, 0.0}, glm::dvec3{0.0, 0.0, 1.0}, unitOf({1.0, 2.0, 3.0}), unitOf({-3.0, 1.0, -2.0})}) {
    for (double const degrees : {1.0, 23.4, 90.0, 120.0, 179.0}) {
      CAPTURE(degrees);
      universe::AxisAngleDegrees const back = universe::axisAngleOf(universe::axisAngle(axis, degrees * toRadians));
      CHECK(back.degrees == doctest::Approx(degrees).epsilon(1e-12));
      CHECK(lengthOf(back.axis - axis) < 1e-12);
    }
  }
  // A turn of more than half a turn is the same turn the other way round (the angle stays from 0 to 180: the quaternion's sign is not one of its facts).
  universe::AxisAngleDegrees const back = universe::axisAngleOf(universe::axisAngle({0.0, 0.0, 1.0}, 270.0 * toRadians));
  CHECK(back.degrees == doctest::Approx(90.0).epsilon(1e-12));
  CHECK(back.axis.z == doctest::Approx(-1.0).epsilon(1e-12));
  // A quaternion that is not of length 1 is a turn all the same.
  universe::AxisAngleDegrees const scaled = universe::axisAngleOf(glm::dquat{2.0 * std::cos(0.25), 2.0 * std::sin(0.25), 0.0, 0.0});
  CHECK(scaled.degrees == doctest::Approx(0.5 * toDegrees).epsilon(1e-12));
}

// ---- What a system builds ----

TEST_CASE("a_small_system_builds_its_frames_parents_first_with_the_names_that_were_promised") {
  SystemFile const file = tiny();
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  std::vector<std::string> names;
  for (universe::FrameEntry const &frame : built->frames) {
    names.push_back(frame.name);
  }
  // The root, its plane, the planet and its body frame, the moon (which has no rotation, so no body frame).
  CHECK(names == std::vector<std::string>{"sun", "sun.plane", "p", "p.body", "m"});
  CHECK(built->frames[0].parent.empty());
  CHECK(built->frames[1].parent == "sun");
  CHECK(built->frames[2].parent == "sun.plane");
  CHECK(built->frames[3].parent == "p");
  CHECK(built->frames[4].parent == "p");
  CHECK(built->frames[2].motion == universe::FrameMotion::Orbit);
  CHECK(built->frames[3].motion == universe::FrameMotion::Spin);
  CHECK(built->frames[4].motion == universe::FrameMotion::Orbit);
  CHECK(built->bodies.size() == 3);
  CHECK(built->bodies[1].orbitFrame == "p");
  CHECK(built->bodies[1].bodyFrame == "p.body");
  CHECK(built->bodies[2].bodyFrame.empty());
  CHECK(built->find("m") == &built->bodies[2]);
  CHECK(built->find("nobody") == nullptr);
  CHECK(built->warnings.empty());
  auto frames = universe::buildFrames(built->frames);
  CHECK_MESSAGE(frames.has_value(), frames.error());
}

TEST_CASE("the_root_may_turn_and_gets_a_body_frame_in_the_icrf_before_the_plane") {
  SystemFile file = tiny();
  file.bodies[0].rotation = BodyRotation{.poleRightAscension = 286.13, .poleDeclination = 63.87, .primeMeridianAtEpoch = 84.176, .periodSeconds = 2.19e6};
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  std::vector<std::string> names;
  for (universe::FrameEntry const &frame : built->frames) {
    names.push_back(frame.name);
  }
  CHECK(names == std::vector<std::string>{"sun", "sun.body", "sun.plane", "p", "p.body", "m"});
  CHECK(built->frames[1].parent == "sun");
  CHECK(built->frames[1].motion == universe::FrameMotion::Spin);
  CHECK(built->frames[1].spin.phaseAtEpoch == 84.176);
  CHECK(universe::buildFrames(built->frames).has_value());
}

TEST_CASE("the_plane_frame_is_the_ecliptic_a_turn_of_the_obliquity_about_x_of_the_root") {
  SystemFile file = tiny();
  auto built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  universe::FrameEntry const plane = built->frames[1];
  CHECK(plane.name == "sun.plane");
  // The default plane's pole is the ecliptic's.
  CHECK(plane.angle == doctest::Approx(23.4392911).epsilon(1e-12));
  CHECK(plane.axis.x == doctest::Approx(1.0).epsilon(1e-12));
  // A system on the equator (a pole at the celestial pole) has no turn at all.
  file.plane.poleRightAscension = 0.0;
  file.plane.poleDeclination = 90.0;
  built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  CHECK(std::abs(wrap180(built->frames[1].angle - 90.0)) < 1e-9); // (Rz(90 degrees): the axes of the root turned a quarter about z)
}

TEST_CASE("a_retrograde_body_spins_about_minus_z_with_the_phase_negated_and_a_positive_period") {
  SystemFile file = tiny();
  file.bodies[1].rotation->periodSeconds = -80'000.0;
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  universe::FrameEntry const &body = built->frames[3];
  CHECK(body.name == "p.body");
  CHECK(body.spin.axis.z == -1.0);
  CHECK(body.spin.phaseAtEpoch == -20.0);
  CHECK(body.spin.periodSeconds == 80'000.0);
}

TEST_CASE("a_body_remembers_what_follows_from_its_numbers_and_a_moon_has_its_planets_light") {
  SystemFile const file = tiny();
  auto built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  universe::BodyInfo const &sun = built->bodies[0];
  universe::BodyInfo const &planet = built->bodies[1];
  universe::BodyInfo const &moon = built->bodies[2];
  CHECK(sun.semiMajorAxis == 0.0);
  CHECK(sun.orbitalPeriod == 0.0);
  CHECK(sun.solarFlux == 0.0);
  CHECK(sun.hillRadius == 0.0);
  CHECK(sun.surfaceGravity == universe::surfaceGravity(1.3e20, 7.0e8));
  CHECK(planet.derivedPeriod == universe::orbitalPeriod(1.5e11, 1.3e20 + 4.0e14));
  CHECK(planet.orbitalPeriod == planet.derivedPeriod);
  CHECK(planet.distanceFromStar == 1.5e11);
  CHECK(planet.solarFlux == universe::solarFlux(3.8e26, 1.5e11));
  CHECK(planet.equilibriumTemperature == universe::equilibriumTemperature(planet.solarFlux, 0.3));
  CHECK(planet.hillRadius == universe::hillRadius(1.5e11, 0.1, 4.0e14, 1.3e20));
  CHECK(planet.escapeSpeed == universe::escapeSpeed(4.0e14, 6.0e6));
  CHECK(moon.distanceFromStar == 1.5e11); // its planet's, not the moon's own 4e8
  CHECK(moon.solarFlux == planet.solarFlux);
  CHECK(moon.orbitalPeriod == universe::orbitalPeriod(4.0e8, 4.0e14 + 5.0e12));
  CHECK(moon.hillRadius == universe::hillRadius(4.0e8, 0.05, 5.0e12, 4.0e14));
  CHECK(moon.colour == glm::vec3(0.5f));
  CHECK(sun.colour == glm::vec3(10.0f, 8.0f, 4.0f));
}

TEST_CASE("a_given_period_is_used_and_a_given_period_far_from_keplers_is_a_warning_and_not_a_refusal") {
  SystemFile file = tiny();
  double const derived = universe::orbitalPeriod(1.5e11, 1.3e20 + 4.0e14);
  file.bodies[1].orbit->periodSeconds = derived * 1.005;
  auto built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  CHECK(built->warnings.empty());
  CHECK(built->bodies[1].orbitalPeriod == derived * 1.005);
  CHECK(built->bodies[1].derivedPeriod == derived);
  CHECK(built->frames[2].orbit.periodSeconds == derived * 1.005);

  file.bodies[1].orbit->periodSeconds = derived * 2.0;
  built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  REQUIRE(built->warnings.size() == 1);
  CHECK(contains(built->warnings[0], "$.bodies[1] (\"p\").orbit.periodSeconds is "));
  CHECK(contains(built->warnings[0], "Kepler's third law"));
  CHECK(built->frames[2].orbit.periodSeconds == derived * 2.0);

  file.bodies[1].orbit->periodSeconds = derived * 0.98;
  built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  CHECK(built->warnings.size() == 1);
  file.bodies[1].orbit->periodSeconds = derived * 0.995;
  built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  CHECK(built->warnings.empty());
}

TEST_CASE("a_moon_that_would_not_stay_in_its_planets_hill_sphere_is_a_warning") {
  SystemFile file = tiny();
  file.bodies[2].orbit->semiMajorAxis = 5.0e10;
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  REQUIRE(built->warnings.size() == 1);
  CHECK(contains(built->warnings[0], "$.bodies[2] (\"m\").orbit.semiMajorAxis"));
  CHECK(contains(built->warnings[0], "Hill sphere of \"p\""));
  file.bodies[2].orbit->semiMajorAxis = 4.0e8;
  built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  CHECK(built->warnings.empty());
}

// ---- Every refusal, with the words ----

TEST_CASE("system_refusals_name_the_body_and_the_field_in_the_path_a_file_reader_would_give") {
  // Exact sentences for a few, so that the shape of the path is pinned.
  {
    SystemFile file = tiny();
    file.bodies[2].orbit->eccentricity = 1.2;
    CHECK(refusal(file) == "$.bodies[2] (\"m\").orbit.eccentricity is 1.2, not from 0 to 0.99");
  }
  {
    SystemFile file = tiny();
    file.bodies[1].radius = 0.0;
    CHECK(refusal(file) == "$.bodies[1] (\"p\").radius is 0, not a length above zero in metres");
  }
  {
    SystemFile file = tiny();
    file.bodies.clear();
    CHECK(refusal(file) == "$.bodies is empty: a system has at least its star");
  }
  {
    SystemFile file = tiny();
    file.plane.poleDeclination = 91.0;
    CHECK(refusal(file) == "$.plane.poleDeclination is 91, not from -90 to 90 degrees");
  }
}

TEST_CASE("system_refusals_one_for_each_check") {
  struct Case {
    std::string what;
    void (*mutate)(SystemFile &);
    std::string expected;
  };
  std::vector<Case> const cases = {
      {"plane right ascension", [](SystemFile &f) { f.plane.poleRightAscension = notANumber; }, "$.plane.poleRightAscension is not finite"},
      {"plane declination below", [](SystemFile &f) { f.plane.poleDeclination = -90.5; }, "$.plane.poleDeclination is -90.5"},
      {"plane declination nan", [](SystemFile &f) { f.plane.poleDeclination = notANumber; }, "$.plane.poleDeclination is nan"},
      {"root with a parent", [](SystemFile &f) { f.bodies[0].parent = "x"; }, "the first body is the root and has no parent"},
      {"root that is a planet", [](SystemFile &f) { f.bodies[0].kind = BodyKind::Planet; f.bodies[0].luminosity = 0.0; }, "the first body is the root, and the light comes from it"},
      {"root with an orbit", [](SystemFile &f) { f.bodies[0].orbit = BodyOrbit{}; }, "$.bodies[0] (\"sun\").orbit is set: the root has no orbit"},
      {"empty name", [](SystemFile &f) { f.bodies[1].name.clear(); }, "$.bodies[1] (\"\").name is empty"},
      {"long name", [](SystemFile &f) { f.bodies[1].name = std::string(universe::maxBodyNameBytes + 1, 'x'); }, "bytes long, over the most a body's name may be"},
      {"duplicate name", [](SystemFile &f) { f.bodies[2].name = "p"; }, "$.bodies[2] (\"p\").name is used by an earlier body"},
      {"a name that is another's body frame", [](SystemFile &f) { f.bodies[2].name = "p.body"; }, "makes the frame \"p.body\", which another body's frame already is"},
      {"a name that is the plane's frame", [](SystemFile &f) { f.bodies[2].name = "sun.plane"; }, "makes the frame \"sun.plane\""},
      {"radius nan", [](SystemFile &f) { f.bodies[1].radius = notANumber; }, "$.bodies[1] (\"p\").radius is nan"},
      {"radius negative", [](SystemFile &f) { f.bodies[0].radius = -1.0; }, "$.bodies[0] (\"sun\").radius is -1"},
      {"gm zero", [](SystemFile &f) { f.bodies[1].gm = 0.0; }, "$.bodies[1] (\"p\").gm is 0, not a gravitational parameter above zero"},
      {"gm infinite", [](SystemFile &f) { f.bodies[1].gm = infinity; }, "$.bodies[1] (\"p\").gm is inf"},
      {"albedo over 1", [](SystemFile &f) { f.bodies[1].bondAlbedo = 1.5; }, "$.bodies[1] (\"p\").bondAlbedo is 1.5, not from 0 to 1"},
      {"albedo negative", [](SystemFile &f) { f.bodies[1].bondAlbedo = -0.1; }, "bondAlbedo is -0.1"},
      {"albedo nan", [](SystemFile &f) { f.bodies[1].bondAlbedo = notANumber; }, "bondAlbedo is nan"},
      {"colour negative", [](SystemFile &f) { f.bodies[1].colour.y = -0.5f; }, "$.bodies[1] (\"p\").colour has a component that is not finite or is negative"},
      {"colour nan", [](SystemFile &f) { f.bodies[1].colour.z = std::numeric_limits<float>::quiet_NaN(); }, "colour has a component"},
      {"colour infinite", [](SystemFile &f) { f.bodies[1].colour.x = std::numeric_limits<float>::infinity(); }, "colour has a component"},
      {"star with no luminosity", [](SystemFile &f) { f.bodies[0].luminosity = 0.0; }, "$.bodies[0] (\"sun\").luminosity is 0, not a power above zero in watts: a star shines"},
      {"star with a nan luminosity", [](SystemFile &f) { f.bodies[0].luminosity = notANumber; }, "luminosity is nan"},
      {"planet that shines", [](SystemFile &f) { f.bodies[1].luminosity = 5.0; }, "$.bodies[1] (\"p\").luminosity is 5, not 0: only a star has a luminosity"},
      {"no parent", [](SystemFile &f) { f.bodies[1].parent.clear(); }, "$.bodies[1] (\"p\").parent is empty: only the first body is the root"},
      {"unknown parent", [](SystemFile &f) { f.bodies[1].parent = "nowhere"; }, "parent is \"nowhere\", which is not the name of an earlier body"},
      {"a parent that comes later", [](SystemFile &f) { f.bodies[1].parent = "m"; }, "parent is \"m\", which is not the name of an earlier body"},
      {"planet of a planet", [](SystemFile &f) { f.bodies[2].kind = BodyKind::Planet; }, "$.bodies[2] (\"m\").parent is \"p\", which is not a star: a planet orbits a star"},
      {"moon of a star", [](SystemFile &f) { f.bodies[1].kind = BodyKind::Moon; }, "$.bodies[1] (\"p\").parent is \"sun\", which is a star: a moon orbits a planet or another moon"},
      {"no orbit", [](SystemFile &f) { f.bodies[1].orbit.reset(); }, "$.bodies[1] (\"p\").orbit is missing: only the first body has none"},
      {"axis zero", [](SystemFile &f) { f.bodies[1].orbit->semiMajorAxis = 0.0; }, "orbit.semiMajorAxis is 0, not a positive length in metres"},
      {"axis nan", [](SystemFile &f) { f.bodies[1].orbit->semiMajorAxis = notANumber; }, "orbit.semiMajorAxis is nan"},
      {"eccentricity one", [](SystemFile &f) { f.bodies[1].orbit->eccentricity = 1.0; }, "orbit.eccentricity is 1, not from 0 to 0.99"},
      {"eccentricity negative", [](SystemFile &f) { f.bodies[1].orbit->eccentricity = -0.1; }, "orbit.eccentricity is -0.1"},
      {"eccentricity nan", [](SystemFile &f) { f.bodies[1].orbit->eccentricity = notANumber; }, "orbit.eccentricity is nan"},
      {"inclination", [](SystemFile &f) { f.bodies[1].orbit->inclination = infinity; }, "orbit.inclination is not finite"},
      {"node", [](SystemFile &f) { f.bodies[1].orbit->longitudeOfAscendingNode = notANumber; }, "orbit.longitudeOfAscendingNode is not finite"},
      {"periapsis argument", [](SystemFile &f) { f.bodies[1].orbit->argumentOfPeriapsis = infinity; }, "orbit.argumentOfPeriapsis is not finite"},
      {"mean anomaly", [](SystemFile &f) { f.bodies[1].orbit->meanAnomalyAtEpoch = notANumber; }, "orbit.meanAnomalyAtEpoch is not finite"},
      {"period nan", [](SystemFile &f) { f.bodies[1].orbit->periodSeconds = notANumber; }, "orbit.periodSeconds is nan, not 0 (derive it)"},
      {"period negative", [](SystemFile &f) { f.bodies[1].orbit->periodSeconds = -5.0; }, "orbit.periodSeconds is -5, not 0 (derive it)"},
      {"period under a tick", [](SystemFile &f) { f.bodies[1].orbit->periodSeconds = 1.0e-9; }, "orbit.periodSeconds is 1e-09, not 0 (derive it)"},
      {"periapsis inside the star", [](SystemFile &f) { f.bodies[1].orbit->semiMajorAxis = 7.0e8; }, "$.bodies[1] (\"p\").orbit.semiMajorAxis gives a periapsis of "},
      {"periapsis touching the planet", [](SystemFile &f) { f.bodies[2].orbit->semiMajorAxis = 7.0e6; f.bodies[2].orbit->eccentricity = 0.0; }, "plus its own"},
      {"pole right ascension", [](SystemFile &f) { f.bodies[1].rotation->poleRightAscension = notANumber; }, "rotation.poleRightAscension is not finite"},
      {"pole declination", [](SystemFile &f) { f.bodies[1].rotation->poleDeclination = 95.0; }, "rotation.poleDeclination is 95, not from -90 to 90 degrees"},
      {"pole declination nan", [](SystemFile &f) { f.bodies[1].rotation->poleDeclination = notANumber; }, "rotation.poleDeclination is nan"},
      {"prime meridian", [](SystemFile &f) { f.bodies[1].rotation->primeMeridianAtEpoch = infinity; }, "rotation.primeMeridianAtEpoch is not finite"},
      {"rotation period zero", [](SystemFile &f) { f.bodies[1].rotation->periodSeconds = 0.0; }, "rotation.periodSeconds is 0, not a number of seconds that is not zero"},
      {"rotation period nan", [](SystemFile &f) { f.bodies[1].rotation->periodSeconds = notANumber; }, "rotation.periodSeconds is nan"},
      {"rotation period under a tick", [](SystemFile &f) { f.bodies[1].rotation->periodSeconds = -1.0e-9; }, "rotation.periodSeconds is -1e-09"},
      {"root rotation", [](SystemFile &f) { f.bodies[0].rotation = BodyRotation{.poleRightAscension = 0.0, .poleDeclination = 120.0}; }, "$.bodies[0] (\"sun\").rotation.poleDeclination is 120"},
      {"an air that is not one", [](SystemFile &f) { f.bodies[1].atmosphere = atmosphere::AtmosphereDesc{}; f.bodies[1].atmosphere->height = 0.0; }, "$.bodies[1] (\"p\").atmosphere is not usable: an atmosphere's height is 0"},
      {"an air taller than the planet allows", [](SystemFile &f) { f.bodies[1].radius = 1.0e5; f.bodies[1].atmosphere = atmosphere::AtmosphereDesc{}; }, "$.bodies[1] (\"p\").atmosphere is not usable: an atmosphere's height is 60000"},
  };
  for (Case const &c : cases) {
    INFO("case: ", c.what);
    SystemFile file = tiny();
    c.mutate(file);
    std::string const message = refusal(file);
    CHECK_MESSAGE(contains(message, c.expected), "got: ", message);
  }
}

TEST_CASE("a_system_is_checked_in_the_order_of_the_file_so_the_first_problem_is_the_first_body_that_has_one") {
  SystemFile file = tiny();
  file.bodies[2].radius = 0.0;
  file.bodies[1].gm = -1.0;
  std::string const first = refusal(file);
  CHECK(contains(first, "$.bodies[1] (\"p\").gm"));
  file.bodies[1].gm = 4.0e14;
  CHECK(contains(refusal(file), "$.bodies[2] (\"m\").radius"));
}

TEST_CASE("a_body_name_of_the_longest_allowed_size_still_makes_frames_the_tree_accepts") {
  SystemFile file = tiny();
  file.bodies[1].name = std::string(universe::maxBodyNameBytes, 'q');
  file.bodies[2].parent = file.bodies[1].name;
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  auto frames = universe::buildFrames(built->frames);
  CHECK_MESSAGE(frames.has_value(), frames.error());
  // The root's plane frame is the longest name of all: the root's name at the limit also fits.
  file.bodies[0].name = std::string(universe::maxBodyNameBytes, 'r');
  file.bodies[1].parent = file.bodies[0].name;
  built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  frames = universe::buildFrames(built->frames);
  CHECK_MESSAGE(frames.has_value(), frames.error());
}

TEST_CASE("a_system_document_writes_and_reads_back_to_the_same_text") {
  SystemFile const file = tiny();
  auto text = serialization::dumpJson(file);
  REQUIRE(text.has_value());
  SystemFile back;
  auto report = serialization::loadJson(*text, back);
  REQUIRE(report.has_value());
  CHECK(report->errors == 0);
  CHECK(report->warnings == 0);
  auto again = serialization::dumpJson(back);
  REQUIRE(again.has_value());
  CHECK(*again == *text);
  CHECK(back.bodies.size() == 3);
  CHECK(back.bodies[1].orbit.has_value());
  CHECK(!back.bodies[2].rotation.has_value());
}

// ---- The solar system of the repository ----

TEST_CASE("sol_loads_and_builds_with_ten_bodies_and_no_warning") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  CHECK(sol.system.bodies.size() == 10);
  CHECK(sol.system.warnings.empty());
  for (char const *name : {"sol", "mercury", "venus", "earth", "moon", "mars", "jupiter", "saturn", "uranus", "neptune"}) {
    CAPTURE(name);
    CHECK(sol.system.find(name) != nullptr);
    CHECK(sol.frames.find(name).has_value());
    CHECK(sol.frames.find(std::string(name) + ".body").has_value()); // every one of them turns
  }
  CHECK(sol.frames.find("sol.plane").has_value());
  CHECK(sol.system.find("sol")->kind == BodyKind::Star);
  CHECK(sol.system.find("moon")->kind == BodyKind::Moon);
  CHECK(sol.system.find("earth")->atmosphere.has_value());
  CHECK(!sol.system.find("mars")->atmosphere.has_value());
  // The Earth's air is the model's own default: `"atmosphere": {}` in the file.
  CHECK(*sol.system.find("earth")->atmosphere == atmosphere::earthAtmosphere());
}

TEST_CASE("sol_the_argument_of_periapsis_and_the_mean_anomaly_are_the_tables_longitudes_subtracted") {
  // Standish's Table 1 (J2000 row): L, the longitude of the perihelion and the longitude of the node, which the file's conversion has to reproduce.
  struct Row {
    char const *name;
    double a;
    double e;
    double inclination;
    double meanLongitude;
    double perihelion;
    double node;
  };
  std::array<Row, 8> const table = {{
      {"mercury", 0.38709927, 0.20563593, 7.00497902, 252.25032350, 77.45779628, 48.33076593},
      {"venus", 0.72333566, 0.00677672, 3.39467605, 181.97909950, 131.60246718, 76.67984255},
      {"earth", 1.00000261, 0.01671123, -0.00001531, 100.46457166, 102.93768193, 0.0},
      {"mars", 1.52371034, 0.09339410, 1.84969142, -4.55343205, -23.94362959, 49.55953891},
      {"jupiter", 5.20288700, 0.04838624, 1.30439695, 34.39644051, 14.72847983, 100.47390909},
      {"saturn", 9.53667594, 0.05386179, 2.48599187, 49.95424423, 92.59887831, 113.66242448},
      {"uranus", 19.18916464, 0.04725744, 0.77263783, 313.23810451, 170.95427630, 74.01692503},
      {"neptune", 30.06992276, 0.00859048, 1.77004347, -55.12002969, 44.96476227, 131.78422574},
  }};
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  for (Row const &row : table) {
    CAPTURE(row.name);
    BodyEntry const *entry = nullptr;
    for (BodyEntry const &body : sol.file.bodies) {
      if (body.name == row.name) {
        entry = &body;
      }
    }
    REQUIRE(entry != nullptr);
    REQUIRE(entry->orbit.has_value());
    BodyOrbit const &o = *entry->orbit;
    CHECK(o.semiMajorAxis == doctest::Approx(row.a * universe::astronomicalUnit).epsilon(1e-10));
    CHECK(o.eccentricity == row.e);
    CHECK(o.inclination == row.inclination);
    CHECK(o.longitudeOfAscendingNode == row.node);
    CHECK(std::abs(wrap180(o.argumentOfPeriapsis - (row.perihelion - row.node))) < 1e-8);
    CHECK(std::abs(wrap180(o.meanAnomalyAtEpoch - (row.meanLongitude - row.perihelion))) < 1e-8);
  }
}

TEST_CASE("sol_the_rates_and_the_period_are_the_tables_rates_with_the_longitudes_subtracted_and_the_anomalistic_period") {
  // Standish's Table 1, the rates under each row, per Julian century: a (au), e, I (degrees), L, the longitude of the perihelion and the longitude of the node (degrees).
  // A file's rate of the argument of periapsis is `perihelion - node` and its period is that of the mean anomaly, 360 degrees over `L - perihelion` (ADR 023).
  struct Rates {
    char const *name;
    double a;
    double e;
    double inclination;
    double meanLongitude;
    double perihelion;
    double node;
  };
  std::array<Rates, 8> const table = {{
      {"mercury", 0.00000037, 0.00001906, -0.00594749, 149472.67411175, 0.16047689, -0.12534081},
      {"venus", 0.00000390, -0.00004107, -0.00078890, 58517.81538729, 0.00268329, -0.27769418},
      {"earth", 0.00000562, -0.00004392, -0.01294668, 35999.37244981, 0.32327364, 0.0},
      {"mars", 0.00001847, 0.00007882, -0.00813131, 19140.30268499, 0.44441088, -0.29257343},
      {"jupiter", -0.00011607, -0.00013253, -0.00183714, 3034.74612775, 0.21252668, 0.20469106},
      {"saturn", -0.00125060, -0.00050991, 0.00193609, 1222.49362201, -0.41897216, -0.28867794},
      {"uranus", -0.00196176, -0.00004397, -0.00242939, 428.48202785, 0.40805281, 0.04240589},
      {"neptune", 0.00026291, 0.00005105, 0.00035372, 218.45945325, -0.32241464, -0.00508664},
  }};
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  for (Rates const &row : table) {
    CAPTURE(row.name);
    BodyEntry const *entry = nullptr;
    for (BodyEntry const &body : sol.file.bodies) {
      if (body.name == row.name) {
        entry = &body;
      }
    }
    REQUIRE(entry != nullptr);
    REQUIRE(entry->orbit.has_value());
    universe::OrbitRatesData const &r = entry->orbit->rates;
    CHECK(r.semiMajorAxis == doctest::Approx(row.a * universe::astronomicalUnit).epsilon(1e-9));
    CHECK(r.eccentricity == row.e);
    CHECK(r.inclination == row.inclination);
    CHECK(r.longitudeOfAscendingNode == row.node);
    CHECK(r.argumentOfPeriapsis == doctest::Approx(row.perihelion - row.node).epsilon(1e-9));
    double const anomalisticSeconds = 360.0 / (row.meanLongitude - row.perihelion) * 36'525.0 * 86'400.0;
    CHECK(entry->orbit->periodSeconds == doctest::Approx(anomalisticSeconds).epsilon(1e-12));
    // It is the sidereal period lengthened by the perihelion's advance: within 0.4% of Kepler's third law for the table's axis (Neptune's is the worst, a fit that is 0.15% off).
    CHECK(sol.system.find(row.name)->orbitalPeriod == doctest::Approx(sol.system.find(row.name)->derivedPeriod).epsilon(4e-3));
  }
}

TEST_CASE("sol_the_moons_rates_are_meeuss_with_the_node_and_the_precession_taken_into_the_j2000_ecliptic") {
  // Meeus, chapter 47: the mean elements are referred to the equinox of date; the file's plane is the J2000 ecliptic, so the precession in longitude (1.3969713 degrees a century) is taken off
  // the node's regression (-1934.1362891) and the perigee's advance (L' - M': 481267.88123421 - 477198.8675055), and the argument of periapsis, their difference, does not have it.
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  BodyEntry const *moon = nullptr;
  for (BodyEntry const &body : sol.file.bodies) {
    if (body.name == "moon") {
      moon = &body;
    }
  }
  REQUIRE(moon != nullptr);
  REQUIRE(moon->orbit.has_value());
  universe::OrbitRatesData const &r = moon->orbit->rates;
  CHECK(r.longitudeOfAscendingNode == doctest::Approx(-1934.1362891 - 1.3969713).epsilon(1e-9));
  CHECK(r.argumentOfPeriapsis == doctest::Approx((481267.88123421 - 477198.8675055) + 1934.1362891).epsilon(1e-9));
  CHECK(r.semiMajorAxis == 0.0);
  CHECK(r.eccentricity == 0.0);
  CHECK(r.inclination == 0.0);
  // The period is the anomalistic month, 27.554550 days, and the sidereal one (the longitude's) is what the sum of the node's, the periapsis's and the anomaly's rates gives.
  double const anomalisticDays = moon->orbit->periodSeconds / day;
  CHECK(anomalisticDays == doctest::Approx(27.554550).epsilon(1e-7));
  double const siderealRate = 360.0 / anomalisticDays + (r.longitudeOfAscendingNode + r.argumentOfPeriapsis) / 36'525.0; // degrees a day
  CHECK(360.0 / siderealRate == doctest::Approx(27.321662).epsilon(1e-6));
}

TEST_CASE("sol_kepler_gives_each_planets_sidereal_period_to_seven_parts_in_ten_thousand") {
  // The observed sidereal periods, in days. The table's semi-major axes of the outer planets are fits over 1800 to 2050 (Uranus's gives a period 0.06% long), so the bar is 7e-4.
  struct Row {
    char const *name;
    double days;
  };
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  for (Row const row : {Row{"mercury", 87.969}, Row{"venus", 224.701}, Row{"earth", 365.256}, Row{"mars", 686.980}, Row{"jupiter", 4332.589}, Row{"saturn", 10759.22}, Row{"uranus", 30685.4},
                        Row{"neptune", 60189.0}}) {
    CAPTURE(row.name);
    double const derived = sol.system.find(row.name)->derivedPeriod / day; // the period the file gives is the anomalistic one since ADR 023, and is checked in its own case
    CHECK(derived == doctest::Approx(row.days).epsilon(7e-4));
  }
  // The Moon's is given, the anomalistic month, and is within a hundredth of Kepler's for its mean distance (the warning bar: 0.99%): Kepler's is 0.14% short of the sidereal month.
  CHECK(sol.system.find("moon")->orbitalPeriod / day == doctest::Approx(27.554550).epsilon(1e-7));
  CHECK(sol.system.find("moon")->derivedPeriod / day == doctest::Approx(27.2845).epsilon(1e-4));
}

TEST_CASE("sol_at_the_clocks_zero_the_earth_is_at_0_9833_au_and_the_sun_stands_23_degrees_south_of_the_equator") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  glm::dvec3 const earth = sol.positionOf("earth", 0.0);
  // Perihelion was on 3 January 2000: two days before it the Earth was 0.9833 AU from the Sun.
  CHECK(lengthOf(earth) / universe::astronomicalUnit == doctest::Approx(0.98333).epsilon(1e-4));
  // The Sun's declination at noon on 1 January 2000 was -23.03 degrees, its right ascension about 18 h 45 m: numbers that are in no field of the file, but come out of the tilt, the pole's
  // right ascension, the elements and the date together.
  glm::dvec3 const toSun = unitOf(-earth);
  double const declination = std::asin(toSun.z) * toDegrees;
  double rightAscension = std::atan2(toSun.y, toSun.x) * toDegrees;
  if (rightAscension < 0.0) {
    rightAscension += 360.0;
  }
  CHECK(declination == doctest::Approx(-23.03).epsilon(0.002));
  CHECK(rightAscension == doctest::Approx(281.3).epsilon(0.003));
  // Half a year later the Earth is about at aphelion, 1.0167 AU out, and the Sun is north of the equator again (July: +23.1 degrees).
  glm::dvec3 const july = sol.positionOf("earth", 182.5 * day);
  CHECK(lengthOf(july) / universe::astronomicalUnit == doctest::Approx(1.0167).epsilon(1e-3));
  CHECK(std::asin(unitOf(-july).z) * toDegrees == Near{23.0, 0.7});
}

TEST_CASE("sol_the_earths_axis_is_the_celestial_pole_and_it_lies_23_44_degrees_from_its_orbit_s_normal") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  for (double const seconds : {0.0, 1.0e7, 2.0e7, -3.0e8}) {
    CAPTURE(seconds);
    glm::dvec3 const pole = sol.axisOf("earth.body", {0.0, 0.0, 1.0}, seconds);
    CHECK(lengthOf(pole - glm::dvec3(0.0, 0.0, 1.0)) < 1e-12);
  }
  glm::dvec3 const r0 = sol.positionOf("earth", 0.0);
  glm::dvec3 const r1 = sol.positionOf("earth", 10.0 * day);
  glm::dvec3 const normal = unitOf(universe::crossProduct(r0, r1));
  CHECK(angleBetweenDegrees({0.0, 0.0, 1.0}, normal) == doctest::Approx(23.44).epsilon(0.002));
}

namespace {

/** The angle between a body's spin axis and the normal of its orbit at the clock's zero, degrees. The spin axis is the IAU's north pole, or the opposite one for a retrograde body. */
double obliquityOf(Loaded const &sol, std::string const &name) {
  universe::BodyInfo const *info = sol.system.find(name);
  REQUIRE(info != nullptr);
  double const period = info->orbitalPeriod;
  glm::dvec3 const normal = unitOf(universe::crossProduct(sol.positionOf(name, 0.0), sol.positionOf(name, period / 50.0)));
  glm::dvec3 pole = sol.axisOf(name + ".body", {0.0, 0.0, 1.0}, 0.0);
  for (BodyEntry const &body : sol.file.bodies) {
    if (body.name == name && body.rotation && body.rotation->periodSeconds < 0.0) {
      pole = -pole;
    }
  }
  return angleBetweenDegrees(pole, normal);
}

} // namespace

TEST_CASE("sol_every_planets_axis_lies_where_nasa_says_from_its_orbit_s_normal") {
  // The obliquity to orbit of the planets' fact sheets (degrees). Nothing in the file says them: they follow from the IAU pole and the orbit's elements together. Venus and Uranus turn
  // backwards, so their spin axis is the pole's opposite (177.36 and 97.77). Mars is left out here: see the next case.
  struct Row {
    char const *name;
    double obliquity;
  };
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  for (Row const row : {Row{"venus", 177.36}, Row{"earth", 23.44}, Row{"jupiter", 3.13}, Row{"saturn", 26.73}, Row{"uranus", 97.77}, Row{"neptune", 28.32}}) {
    INFO("planet: ", row.name);
    CHECK(obliquityOf(sol, row.name) == Near{row.obliquity, 0.2});
  }
  // Mercury's is the smallest of all (0.03 degrees): within a fifth of a degree of its orbit's normal.
  CHECK(obliquityOf(sol, "mercury") < 0.2);
}

TEST_CASE("sol_mars_with_the_iau_2009_pole_has_the_fact_sheets_obliquity_and_with_the_2015_pole_1_3_degrees_less") {
  // NASA's 25.19 degrees is made from the IAU 2009 pole (317.68143, 52.8865); the 2015 pole, which the file has (read from NAIF's pck00011.tpc), is 1.5 degrees from it. Putting the old
  // pole in gives the fact sheet's number, which holds the whole chain (the orbit's plane, the pole's orientation, the frames) to a source that has nothing to do with the new pole.
  Loaded sol = load("Game/Resources/systems/sol.system.json");
  CHECK(obliquityOf(sol, "mars") == Near{23.9, 0.2});
  for (BodyEntry &body : sol.file.bodies) {
    if (body.name == "mars") {
      body.rotation->poleRightAscension = 317.68143;
      body.rotation->poleDeclination = 52.88650;
    }
  }
  auto built = universe::buildSystem(sol.file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  sol.system = std::move(*built);
  auto frames = universe::buildFrames(sol.system.frames);
  REQUIRE_MESSAGE(frames.has_value(), frames.error());
  sol.frames = std::move(*frames);
  CHECK(obliquityOf(sol, "mars") == Near{25.19, 0.1});
}

TEST_CASE("sol_the_moon_s_pole_lies_1_54_degrees_from_the_ecliptics_and_its_orbit_is_5_degrees_off_it") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  glm::dvec3 const ecliptic = sol.axisOf("sol.plane", {0.0, 0.0, 1.0}, 0.0);
  CHECK(lengthOf(ecliptic - glm::dvec3(0.0, -std::sin(23.4392911 * toRadians), std::cos(23.4392911 * toRadians))) < 1e-9);
  glm::dvec3 const pole = sol.axisOf("moon.body", {0.0, 0.0, 1.0}, 0.0);
  CHECK(angleBetweenDegrees(pole, ecliptic) == Near{1.54, 0.05});
  // The Moon's orbit, from two positions a day apart, is inclined 5.145 degrees (the Earth moves too, so the Moon's own is taken in the Earth's frame).
  glm::dvec3 const a = sol.positionOf("moon", 0.0) - sol.positionOf("earth", 0.0);
  glm::dvec3 const b = sol.positionOf("moon", 1.0 * day) - sol.positionOf("earth", 1.0 * day);
  glm::dvec3 const normal = unitOf(universe::crossProduct(a, b));
  CHECK(angleBetweenDegrees(normal, ecliptic) == Near{5.145, 0.15});
}

// ---- The invented system of the repository ----

TEST_CASE("aurelia_loads_with_no_warning_and_has_the_numbers_its_file_promises") {
  Loaded const system = load("Game/Resources/systems/aurelia.system.json");
  CHECK(system.system.bodies.size() == 3);
  CHECK(system.system.warnings.empty());
  universe::BodyInfo const *aurelia = system.system.find("aurelia");
  universe::BodyInfo const *cinder = system.system.find("cinder");
  universe::BodyInfo const *tyr = system.system.find("tyr");
  REQUIRE(aurelia != nullptr);
  REQUIRE(cinder != nullptr);
  REQUIRE(tyr != nullptr);
  CHECK(aurelia->surfaceGravity == Near{11.9, 0.05});
  CHECK(aurelia->solarFlux / 1361.0 == Near{1.07, 0.01});
  CHECK(aurelia->equilibriumTemperature == Near{257.0, 2.0});
  CHECK(aurelia->orbitalPeriod / day == Near{155.0, 1.0});
  CHECK(cinder->orbitalPeriod / day == Near{10.7, 0.05});
  CHECK(cinder->hillRadius < aurelia->hillRadius);
  CHECK(cinder->semiMajorAxis < aurelia->hillRadius / 3.0);
  CHECK(aurelia->atmosphere.has_value());
  CHECK(!cinder->atmosphere.has_value());
  CHECK(tyr->luminosity / 3.828e26 == Near{0.29, 0.005});
  // The plane's pole, Tyr's own north (RA 140, Dec 35), is the plane frame's +z in the root's axes.
  glm::dvec3 const planePole = system.axisOf("tyr.plane", {0.0, 0.0, 1.0}, 0.0);
  CHECK(lengthOf(planePole - glm::dvec3(std::cos(35.0 * toRadians) * std::cos(140.0 * toRadians), std::cos(35.0 * toRadians) * std::sin(140.0 * toRadians), std::sin(35.0 * toRadians))) < 1e-12);
  // Aurelia's axis is 29 degrees from the plane's normal and so within 1.2 degrees (its orbit's inclination) of 29 from its orbit's.
  glm::dvec3 const pole = system.axisOf("aurelia.body", {0.0, 0.0, 1.0}, 0.0);
  CHECK(angleBetweenDegrees(pole, planePole) == Near{29.0, 1e-9});
  double const obliquity = obliquityOf(system, "aurelia");
  CHECK(obliquity > 27.7);
  CHECK(obliquity < 30.3);
}

// ---- The same bits everywhere ----

namespace {

std::uint64_t systemHash(Loaded const &loaded) {
  math::Hasher64 hasher;
  std::vector<Pose> locals(loaded.frames.tree.size());
  std::vector<Pose> world(loaded.frames.tree.size());
  for (double const seconds : {0.0, 1.0e5, 3.0e7, -1.0e9, 4.0e9}) {
    loaded.frames.tree.evaluateLocal(timeAt(seconds), locals);
    loaded.frames.tree.evaluateWorld(locals, world);
    for (Pose const &pose : world) {
      hasher.addFloat(pose.position.x);
      hasher.addFloat(pose.position.y);
      hasher.addFloat(pose.position.z);
      hasher.addFloat(pose.orientation.w);
      hasher.addFloat(pose.orientation.x);
      hasher.addFloat(pose.orientation.y);
      hasher.addFloat(pose.orientation.z);
    }
  }
  for (universe::BodyInfo const &body : loaded.system.bodies) {
    for (double const value : {body.radius, body.gm, body.semiMajorAxis, body.eccentricity, body.orbitalPeriod, body.derivedPeriod, body.distanceFromStar, body.solarFlux,
                               body.equilibriumTemperature, body.hillRadius, body.surfaceGravity, body.escapeSpeed}) {
      hasher.addFloat(value);
    }
  }
  return hasher.digest();
}

// This code's own output on the machine it was written on (every value behind it is checked against the sources above): it says that Windows, Linux and a compiler allowed to fuse give the same bits.
// Changed from 0x893bffcf4990da1e on 2026-11-29 for a stated reason (ADR 023): `sol.system.json` now has secular rates and the anomalistic periods, so every planet and the Moon are
// elsewhere at the sampled moments. Aurelia has no rates and its half of the hash is the old one.
constexpr std::uint64_t golden = 0x8fa332a6deb5867bull;

} // namespace

// ---- The edges of the ranges ----

TEST_CASE("system_values_on_the_edge_of_their_ranges_are_accepted_and_just_past_it_are_not") {
  auto const accepts = [](SystemFile const &file) {
    auto const built = universe::buildSystem(file);
    INFO("refused with: ", built ? std::string() : built.error());
    return built.has_value();
  };
  CHECK(accepts(tiny()));

  // Declinations of the plane's pole and of a body's from -90 to 90, both ends in.
  for (double const declination : {-90.0, 90.0, 0.0}) {
    SystemFile plane = tiny();
    plane.plane.poleDeclination = declination;
    CHECK(accepts(plane));
    SystemFile body = tiny();
    body.bodies[1].rotation->poleDeclination = declination;
    CHECK(accepts(body));
  }
  for (double const declination : {-90.001, 90.001}) {
    SystemFile plane = tiny();
    plane.plane.poleDeclination = declination;
    CHECK(!accepts(plane));
    SystemFile body = tiny();
    body.bodies[1].rotation->poleDeclination = declination;
    CHECK(!accepts(body));
  }

  // An albedo from 0 to 1, both ends in; a colour that is black is a colour.
  for (double const albedo : {0.0, 1.0}) {
    SystemFile file = tiny();
    file.bodies[1].bondAlbedo = albedo;
    CHECK(accepts(file));
  }
  SystemFile black = tiny();
  black.bodies[1].colour = {0.0f, 0.0f, 0.0f};
  CHECK(accepts(black));

  // An eccentricity up to 0.99 (the solver's limit), and not past it.
  SystemFile steep = tiny();
  steep.bodies[1].orbit->eccentricity = 0.99;
  CHECK(accepts(steep));
  steep.bodies[1].orbit->eccentricity = 0.991;
  CHECK(!accepts(steep));

  // A periapsis that clears the parent's radius and the body's own by the least a double can show is an orbit; one that touches them is not.
  SystemFile touching = tiny();
  touching.bodies[1].orbit->eccentricity = 0.0;
  double const contact = touching.bodies[0].radius + touching.bodies[1].radius;
  touching.bodies[1].orbit->semiMajorAxis = contact;
  CHECK(!accepts(touching));
  touching.bodies[1].orbit->semiMajorAxis = std::nextafter(contact, 1.0e30);
  CHECK(accepts(touching));

  // A period of the rotation as short as the clock can count (a tick is 2^-20 s), in either direction, and a half second is not too short; under half a tick is.
  for (double const period : {0.5, 1.0 / 1048576.0, -0.5, -1.0 / 1048576.0}) {
    SystemFile file = tiny();
    file.bodies[1].rotation->periodSeconds = period;
    CHECK(accepts(file));
  }
  for (double const period : {0.4 / 1048576.0, -0.4 / 1048576.0, 0.0}) {
    SystemFile file = tiny();
    file.bodies[1].rotation->periodSeconds = period;
    CHECK(!accepts(file));
  }
}

// ---- What the survivors of the first mutation pass asked for ----

TEST_CASE("a_moon_whose_apoapsis_is_outside_its_planets_hill_sphere_is_a_warning_and_still_a_system") {
  SystemFile file = tiny();
  auto const base = universe::buildSystem(file);
  REQUIRE(base.has_value());
  double const hill = base->find("p")->hillRadius;
  REQUIRE(hill > 0.0);
  // The moon's eccentricity is 0.05: a / 1.025 puts the apoapsis 2.4% outside the sphere and the periapsis 7% inside it, a / 1.075 puts the apoapsis 2.3% inside.
  file.bodies[2].orbit->semiMajorAxis = hill / 1.025;
  auto const outside = universe::buildSystem(file);
  REQUIRE(outside.has_value());
  REQUIRE(outside->warnings.size() == base->warnings.size() + 1);
  std::string const &warning = outside->warnings.back();
  CHECK(warning.find("$.bodies[2] (\"m\").orbit.semiMajorAxis gives an apoapsis of") == 0);
  CHECK(warning.find("outside the Hill sphere of \"p\"") != std::string::npos);
  file.bodies[2].orbit->semiMajorAxis = hill / 1.075;
  auto const inside = universe::buildSystem(file);
  REQUIRE(inside.has_value());
  CHECK(inside->warnings.size() == base->warnings.size());
}

TEST_CASE("the_axis_and_angle_of_a_half_turn_keep_the_axis_the_quaternion_gave") {
  // w is exactly 0: the turn is 180 degrees about either end of the axis, and the sign of w is no reason to flip it.
  universe::AxisAngleDegrees const x = universe::axisAngleOf(glm::dquat{0.0, 1.0, 0.0, 0.0});
  CHECK(x.degrees == Near{180.0, 1e-12});
  CHECK(x.axis == glm::dvec3(1.0, 0.0, 0.0));
  universe::AxisAngleDegrees const y = universe::axisAngleOf(glm::dquat{0.0, 0.0, 1.0, 0.0});
  CHECK(y.axis == glm::dvec3(0.0, 1.0, 0.0));
}

TEST_CASE("a_rotation_defaults_to_the_earths_sidereal_day_and_the_longest_name_still_makes_its_frames") {
  CHECK(BodyRotation{}.periodSeconds == 86'164.0905);
  // The root makes `<name>.plane`, six bytes longer than its name: the longest name is the frame table's longest minus them, and its frames are accepted.
  CHECK(universe::maxBodyNameBytes + 6 == universe::maxFrameNameBytes);
  SystemFile file = tiny();
  file.bodies[0].name = std::string(universe::maxBodyNameBytes, 'x');
  file.bodies[1].parent = file.bodies[0].name;
  auto const built = universe::buildSystem(file);
  REQUIRE(built.has_value());
  CHECK(universe::buildFrames(built->frames).has_value());
}

// ---- The text of the table and of a body ----

namespace {

std::vector<std::string> linesOf(std::string const &text) {
  std::vector<std::string> lines;
  std::size_t begin = 0;
  while (begin < text.size()) {
    std::size_t const end = text.find('\n', begin);
    lines.push_back(text.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
    if (end == std::string::npos) {
      break;
    }
    begin = end + 1;
  }
  return lines;
}

std::vector<std::string> wordsOf(std::string const &line) {
  std::vector<std::string> words;
  std::size_t begin = 0;
  while (begin < line.size()) {
    std::size_t const start = line.find_first_not_of(' ', begin);
    if (start == std::string::npos) {
      break;
    }
    std::size_t const end = line.find(' ', start);
    words.push_back(line.substr(start, end == std::string::npos ? std::string::npos : end - start));
    if (end == std::string::npos) {
      break;
    }
    begin = end;
  }
  return words;
}

bool hasPart(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

using Words = std::vector<std::string>;

} // namespace

TEST_CASE("the_system_table_has_a_header_a_row_for_each_body_and_a_line_for_each_warning") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  std::vector<std::string> const lines = linesOf(universe::formatSystem(sol.system));
  REQUIRE(lines.size() == 11);
  CHECK(wordsOf(lines[0]) == Words{"body", "kind", "radius", "km", "g", "m/s^2", "period", "d", "distance", "light", "Teq", "K"});
  // The rows come in the file's order, the star's with a dash where it has no orbit, and the columns line up.
  for (std::size_t i = 0; i < sol.system.bodies.size(); ++i) {
    CHECK(wordsOf(lines[1 + i]).front() == sol.system.bodies[i].name);
    CHECK(lines[1 + i].size() == lines[0].size());
  }
  CHECK(wordsOf(lines[1]) == Words{"sol", "star", "695700.0", "274.20", "-", "-", "-", "-"});
  CHECK(wordsOf(lines[4]) == Words{"earth", "planet", "6371.0", "9.82", "365.2596", "1.0000", "AU", "1", "254"}); // the anomalistic year, since ADR 023
  // A moon's distance is in kilometres from its planet, and its light is its planet's.
  CHECK(wordsOf(lines[5]) == Words{"moon", "moon", "1737.4", "1.62", "27.5545", "384399", "km", "1", "270"});
  CHECK(wordsOf(lines[7]) == Words{"jupiter", "planet", "69911.0", "25.93", "4333.1206", "5.2029", "AU", "0.03695", "102"});
  CHECK(wordsOf(lines[10]).front() == "neptune");

  // A warning of the build is a line of its own after the rows.
  BuiltSystem warned = sol.system;
  warned.warnings.push_back("a made-up warning");
  std::string const text = universe::formatSystem(warned);
  CHECK(text.ends_with("warning: a made-up warning\n"));
  CHECK(linesOf(text).size() == 12);
}

TEST_CASE("the_text_of_a_body_says_what_it_is_and_what_follows_from_it") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  std::vector<std::string> const earth = linesOf(universe::formatBody(*sol.system.find("earth")));
  REQUIRE(earth.size() == 7);
  CHECK(earth[0] == "earth (planet of sol)");
  CHECK(hasPart(earth[1], "radius 6371.000 km"));
  CHECK(hasPart(earth[1], "surface gravity 9.820 m/s^2"));
  CHECK(hasPart(earth[1], "escape speed 11.186 km/s"));
  CHECK(hasPart(earth[2], "bond albedo 0.306, colour 0.20 0.35 0.70, with an atmosphere"));
  CHECK(hasPart(earth[3], "orbit: a 1.495983e+11 m, e 0.01671, period 365.25965 d"));
  CHECK(hasPart(earth[4], "the star's light here 1361.16 W/m^2 (1 of the Earth's, at 1.495983e+11 m), equilibrium temperature 254.0 K"));
  CHECK(earth[5] == "  brightness (V): V(1,0) -3.990, phase segments 1 to 180.0 degrees");
  CHECK(earth[6] == "  frames: \"earth\" and \"earth.body\"");
  CHECK(linesOf(universe::formatBody(*sol.system.find("saturn")))[5] == "  brightness (V): V(1,0) -8.914, phase segments 2 to 150.0 degrees, rings");
  CHECK(linesOf(universe::formatBody(*sol.system.find("uranus")))[5] == "  brightness (V): V(1,0) -7.110, phase segments 2 to 154.0 degrees, sub-latitude term");

  // A star has a luminosity and no orbit, no albedo and no parent.
  std::vector<std::string> const star = linesOf(universe::formatBody(*sol.system.find("sol")));
  REQUIRE(star.size() == 4);
  CHECK(star[0] == "sol (star)");
  CHECK(hasPart(star[2], "luminosity 3.8280e+26 W, colour 14.00 10.00 4.00"));
  CHECK(!hasPart(universe::formatBody(*sol.system.find("sol")), "orbit:"));
  CHECK(!hasPart(universe::formatBody(*sol.system.find("sol")), "albedo"));

  // A moon: its planet, no air, and Kepler's third law beside the period the file gives (the anomalistic month is 1% longer than the law with the mean distance says).
  std::string const moon = universe::formatBody(*sol.system.find("moon"));
  CHECK(hasPart(moon, "moon (moon of earth)"));
  CHECK(hasPart(moon, "no atmosphere"));
  CHECK(hasPart(moon, "period 27.55455 d (Kepler's third law: 27.28450 d)"));

  // A body with no rotation has one frame, and one with a rotation two.
  auto const built = universe::buildSystem(tiny());
  REQUIRE(built.has_value());
  CHECK(linesOf(universe::formatBody(*built->find("m"))).back() == "  frames: \"m\"");
  CHECK(!hasPart(universe::formatBody(*built->find("p")), "brightness"));
  CHECK(linesOf(universe::formatBody(*built->find("p"))).back() == "  frames: \"p\" and \"p.body\"");
}

// ---- Brightness (ADR 024) ----

namespace {

/** `p` of the small system with a photometry of two segments, rings in the first and a latitude slope (it has a rotation). */
universe::BodyPhotometry twoSegments() {
  universe::BodyPhotometry photometry;
  universe::PhaseSegment first;
  first.upTo = 30.0;
  first.magnitude = -1.0;
  first.coefficients = {0.01};
  first.rings = universe::RingLight{-1.0, -0.5, 2.0};
  universe::PhaseSegment second;
  second.upTo = 120.0;
  second.magnitude = -0.5;
  second.flux = {1.0, -0.5};
  photometry.segments = {first, second};
  photometry.perDegreeOfSubLatitude = -0.001;
  return photometry;
}

SystemFile bright() {
  SystemFile file = tiny();
  file.bodies[1].photometry = twoSegments();
  return file;
}

} // namespace

TEST_CASE("a_photometry_is_carried_to_the_body_and_the_pole_beside_it") {
  auto const built = universe::buildSystem(bright());
  REQUIRE(built.has_value());
  universe::BodyInfo const &p = *built->find("p");
  REQUIRE(p.photometry.has_value());
  REQUIRE(p.photometry->segments.size() == 2);
  CHECK(p.photometry->segments[1].flux == std::vector<double>{1.0, -0.5});
  CHECK(p.photometry->perDegreeOfSubLatitude == -0.001);
  REQUIRE(p.pole.has_value());
  CHECK(p.pole->x == Near{std::cos(70.0 * toRadians) * std::cos(10.0 * toRadians), 1e-14});
  CHECK(p.pole->y == Near{std::cos(70.0 * toRadians) * std::sin(10.0 * toRadians), 1e-14});
  CHECK(p.pole->z == Near{std::sin(70.0 * toRadians), 1e-14});
  CHECK(!built->find("m")->photometry.has_value());
  CHECK(!built->find("m")->pole.has_value());
  CHECK(!built->find("sun")->pole.has_value());
}

TEST_CASE("a_bodys_pole_is_the_z_axis_of_its_body_frame_in_the_roots_axes") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  int turning = 0;
  for (universe::BodyInfo const &body : sol.system.bodies) {
    REQUIRE(body.pole.has_value());
    glm::dvec3 const axis = sol.axisOf(body.bodyFrame, {0.0, 0.0, 1.0}, 0.0);
    // A retrograde body's frame turns about -z, but its +z is still the north pole the file gives.
    CAPTURE(body.name);
    CHECK(angleBetweenDegrees(axis, *body.pole) < 1e-9);
    ++turning;
  }
  CHECK(turning == 10);
}

TEST_CASE("a_system_with_a_photometry_writes_and_reads_back_to_the_same_text") {
  SystemFile const file = bright();
  auto const text = serialization::dumpJson(file);
  REQUIRE(text.has_value());
  CHECK(contains(*text, "\"photometry\""));
  CHECK(contains(*text, "\"surgeRate\": 2.0"));
  SystemFile read;
  auto const report = serialization::loadJson(*text, read);
  REQUIRE(report.has_value());
  CHECK(report->warnings == 0);
  auto const again = serialization::dumpJson(read);
  REQUIRE(again.has_value());
  CHECK(*again == *text);
}

TEST_CASE("a_photometry_is_refused_for_each_thing_that_cannot_be_one") {
  struct Case {
    std::string what;
    void (*mutate)(SystemFile &);
    std::string expected;
  };
  std::vector<Case> const cases = {
      {"a star's", [](SystemFile &f) { f.bodies[0].photometry = twoSegments(); }, "$.bodies[0] (\"sun\").photometry is set: a star's light is its luminosity"},
      {"no segment", [](SystemFile &f) { f.bodies[1].photometry->segments.clear(); }, "$.bodies[1] (\"p\").photometry.segments has 0 segments, not from 1 to 8"},
      {"nine segments", [](SystemFile &f) {
         f.bodies[1].photometry->segments.clear();
         for (int i = 1; i <= 9; ++i) {
           universe::PhaseSegment segment;
           segment.upTo = 10.0 * i;
           f.bodies[1].photometry->segments.push_back(segment);
         }
       }, "photometry.segments has 9 segments, not from 1 to 8"},
      {"up to zero", [](SystemFile &f) { f.bodies[1].photometry->segments[0].upTo = 0.0; }, "photometry.segments[0].upTo is 0, not above 0 (where the segment starts) and at most 180 degrees"},
      {"not above the one before", [](SystemFile &f) { f.bodies[1].photometry->segments[1].upTo = 30.0; }, "photometry.segments[1].upTo is 30, not above 30 (where the segment starts)"},
      {"over 180", [](SystemFile &f) { f.bodies[1].photometry->segments[1].upTo = 180.5; }, "segments[1].upTo is 180.5"},
      {"up to nan", [](SystemFile &f) { f.bodies[1].photometry->segments[0].upTo = notANumber; }, "segments[0].upTo is nan"},
      {"magnitude", [](SystemFile &f) { f.bodies[1].photometry->segments[1].magnitude = notANumber; }, "photometry.segments[1].magnitude is not finite"},
      {"thirteen coefficients", [](SystemFile &f) { f.bodies[1].photometry->segments[0].coefficients.assign(13, 0.0); }, "photometry.segments[0].coefficients has 13 terms, over 12"},
      {"coefficient", [](SystemFile &f) { f.bodies[1].photometry->segments[0].coefficients = {0.0, infinity}; }, "photometry.segments[0].coefficients[1] is not finite"},
      {"thirteen flux terms", [](SystemFile &f) { f.bodies[1].photometry->segments[1].flux.assign(13, 1.0); }, "photometry.segments[1].flux has 13 terms, over 12"},
      {"flux term", [](SystemFile &f) { f.bodies[1].photometry->segments[1].flux = {notANumber}; }, "photometry.segments[1].flux[0] is not finite"},
      {"rings' tilt", [](SystemFile &f) { f.bodies[1].photometry->segments[0].rings->perSineTilt = infinity; }, "photometry.segments[0].rings has a magnitude that is not finite"},
      {"rings' surge", [](SystemFile &f) { f.bodies[1].photometry->segments[0].rings->surge = notANumber; }, "photometry.segments[0].rings has a magnitude that is not finite"},
      {"surge rate negative", [](SystemFile &f) { f.bodies[1].photometry->segments[0].rings->surgeRate = -1.0; }, "photometry.segments[0].rings.surgeRate is -1, not a rate of 0 or more"},
      {"surge rate infinite", [](SystemFile &f) { f.bodies[1].photometry->segments[0].rings->surgeRate = infinity; }, "rings.surgeRate is inf"},
      {"latitude slope", [](SystemFile &f) { f.bodies[1].photometry->perDegreeOfSubLatitude = notANumber; }, "photometry.perDegreeOfSubLatitude is not finite"},
      {"rings without a rotation", [](SystemFile &f) {
         f.bodies[2].photometry = twoSegments();
         f.bodies[2].photometry->perDegreeOfSubLatitude = 0.0;
       }, "$.bodies[2] (\"m\").photometry.segments[0].rings needs a `rotation`: the rings' tilt is measured from the pole"},
      {"a latitude slope without a rotation", [](SystemFile &f) {
         f.bodies[2].photometry = twoSegments();
         f.bodies[2].photometry->segments[0].rings.reset();
       }, "$.bodies[2] (\"m\").photometry.perDegreeOfSubLatitude needs a `rotation`: the latitudes are measured from the pole"},
  };
  for (Case const &c : cases) {
    INFO("case: ", c.what);
    SystemFile file = bright();
    c.mutate(file);
    std::string const message = refusal(file);
    CHECK_MESSAGE(contains(message, c.expected), "got: ", message);
  }
}

TEST_CASE("a_photometry_on_the_edge_of_its_ranges_is_accepted") {
  SystemFile file = bright();
  universe::BodyPhotometry &photometry = *file.bodies[1].photometry;
  photometry.segments.clear();
  for (int i = 1; i <= 8; ++i) {
    universe::PhaseSegment segment;
    segment.upTo = i == 8 ? 180.0 : 1e-3 * i;
    segment.coefficients.assign(12, 0.0);
    segment.flux.assign(12, 1.0);
    segment.rings = universe::RingLight{0.0, 0.0, 0.0};
    photometry.segments.push_back(segment);
  }
  auto const built = universe::buildSystem(file);
  CHECK(built.has_value());
  // A body with no rotation may have segments with neither rings nor a latitude slope.
  universe::BodyPhotometry plain;
  universe::PhaseSegment segment;
  segment.upTo = 90.0;
  plain.segments = {segment};
  file.bodies[2].photometry = plain;
  CHECK(universe::buildSystem(file).has_value());
}

TEST_CASE("the_golden_hash_of_the_two_systems_is_the_same_on_every_machine") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  Loaded const aurelia = load("Game/Resources/systems/aurelia.system.json");
  math::Hasher64 both;
  both.add(systemHash(sol));
  both.add(systemHash(aurelia));
  MESSAGE("golden hash: ", std::format("{:#018x}", both.digest()));
  CHECK(both.digest() == golden);
}

// ---- Rings (ADR 027) ----

namespace {

/** `p` of the small system (radius 6,000 km, with a rotation) with two rings: one from its surface out, and one after a gap. */
SystemFile ringed() {
  SystemFile file = tiny();
  file.bodies[1].rings = {universe::RingBand{6.0e6, 9.0e6, 0.5, 0.25}, universe::RingBand{1.0e7, 1.4e7, 2.0, 0.5}};
  return file;
}

} // namespace

TEST_CASE("rings_are_carried_to_the_body_and_printed_with_it") {
  auto const built = universe::buildSystem(ringed());
  REQUIRE(built.has_value());
  universe::BodyInfo const &p = *built->find("p");
  REQUIRE(p.rings.size() == 2);
  CHECK(p.rings[0].inner == 6.0e6);
  CHECK(p.rings[0].outer == 9.0e6);
  CHECK(p.rings[0].opticalDepth == 0.5);
  CHECK(p.rings[0].albedo == 0.25);
  CHECK(p.rings[1].inner == 1.0e7);
  CHECK(built->find("m")->rings.empty());
  CHECK(built->find("sun")->rings.empty());
  CHECK(contains(universe::formatBody(p), "  rings: 2 bands from 6000 to 14000 km\n"));
  CHECK(!contains(universe::formatBody(*built->find("m")), "rings:"));
}

TEST_CASE("saturn_of_the_solar_system_has_its_four_ring_bands_and_nothing_else_has_rings") {
  Loaded const sol = load("Game/Resources/systems/sol.system.json");
  for (universe::BodyInfo const &body : sol.system.bodies) {
    CAPTURE(body.name);
    CHECK(body.rings.size() == (body.name == "saturn" ? 4u : 0u));
  }
  universe::BodyInfo const &saturn = *sol.system.find("saturn");
  // NASA's ring sheet: the C ring begins at 74,658 km and the A ring ends at 136,780 km, the B ring is the opaque one and the Cassini Division the thin one.
  CHECK(saturn.rings.front().inner == 74658000.0);
  CHECK(saturn.rings.back().outer == 136780000.0);
  CHECK(saturn.rings[1].opticalDepth > 3.0 * saturn.rings[0].opticalDepth);
  CHECK(saturn.rings[2].opticalDepth < 0.1);
  for (std::size_t i = 1; i < saturn.rings.size(); ++i) {
    CHECK(saturn.rings[i].inner == saturn.rings[i - 1].outer);
  }
}

TEST_CASE("a_system_with_rings_writes_and_reads_back_to_the_same_text") {
  auto const text = serialization::dumpJson(ringed());
  REQUIRE(text.has_value());
  CHECK(contains(*text, "\"opticalDepth\": 2.0"));
  SystemFile read;
  auto const report = serialization::loadJson(*text, read);
  REQUIRE(report.has_value());
  CHECK(report->warnings == 0);
  auto const again = serialization::dumpJson(read);
  REQUIRE(again.has_value());
  CHECK(*again == *text);
}

TEST_CASE("rings_are_refused_for_each_thing_that_cannot_be_them") {
  struct Case {
    std::string what;
    void (*mutate)(SystemFile &);
    std::string expected;
  };
  std::vector<Case> const cases = {
      {"a star's", [](SystemFile &f) { f.bodies[0].rings = f.bodies[1].rings; }, "$.bodies[0] (\"sun\").rings are set: a star has none"},
      {"seventeen bands", [](SystemFile &f) {
         f.bodies[1].rings.clear();
         for (int i = 0; i < 17; ++i) {
           f.bodies[1].rings.push_back(universe::RingBand{7.0e6 + i * 1.0e6, 7.5e6 + i * 1.0e6, 1.0, 0.5});
         }
       }, "$.bodies[1] (\"p\").rings has 17 bands, over 16"},
      {"without a rotation", [](SystemFile &f) { f.bodies[2].rings = {universe::RingBand{2.0e6, 3.0e6, 1.0, 0.5}}; },
       "$.bodies[2] (\"m\").rings needs a `rotation`: the rings lie in the plane of the equator"},
      {"inside the body", [](SystemFile &f) { f.bodies[1].rings[0].inner = 5.9e6; }, "$.bodies[1] (\"p\").rings[0].inner is 5900000 m, not at least 6000000 m (the body's surface)"},
      {"over the band before", [](SystemFile &f) { f.bodies[1].rings[1].inner = 8.9e6; }, "rings[1].inner is 8900000 m, not at least 9000000 m (the outer edge of the band before)"},
      {"inner nan", [](SystemFile &f) { f.bodies[1].rings[0].inner = notANumber; }, "rings[0].inner is nan"},
      {"no width", [](SystemFile &f) { f.bodies[1].rings[0].outer = 6.0e6; }, "rings[0].outer is 6000000 m, not above the inner edge at 6000000 m"},
      {"outer infinite", [](SystemFile &f) { f.bodies[1].rings[1].outer = infinity; }, "rings[1].outer is inf m, not above the inner edge"},
      {"outer nan", [](SystemFile &f) { f.bodies[1].rings[1].outer = notANumber; }, "rings[1].outer is nan"},
      {"no depth", [](SystemFile &f) { f.bodies[1].rings[1].opticalDepth = 0.0; }, "rings[1].opticalDepth is 0, not above 0 and at most 100"},
      {"too deep", [](SystemFile &f) { f.bodies[1].rings[0].opticalDepth = 100.5; }, "rings[0].opticalDepth is 100.5"},
      {"depth nan", [](SystemFile &f) { f.bodies[1].rings[0].opticalDepth = notANumber; }, "rings[0].opticalDepth is nan"},
      {"albedo under", [](SystemFile &f) { f.bodies[1].rings[0].albedo = -0.1; }, "rings[0].albedo is -0.1, not from 0 to 1"},
      {"albedo over", [](SystemFile &f) { f.bodies[1].rings[1].albedo = 1.1; }, "rings[1].albedo is 1.1, not from 0 to 1"},
      {"albedo nan", [](SystemFile &f) { f.bodies[1].rings[1].albedo = notANumber; }, "rings[1].albedo is nan"},
  };
  for (Case const &c : cases) {
    INFO("case: ", c.what);
    SystemFile file = ringed();
    c.mutate(file);
    std::string const message = refusal(file);
    CHECK_MESSAGE(contains(message, c.expected), "got: ", message);
  }
}

TEST_CASE("rings_on_the_edge_of_their_ranges_are_accepted") {
  SystemFile file = ringed();
  file.bodies[1].rings.clear();
  for (int i = 0; i < 16; ++i) {
    // Each from where the one before ends, the first from the surface itself.
    file.bodies[1].rings.push_back(universe::RingBand{6.0e6 + i * 1.0e5, 6.0e6 + (i + 1) * 1.0e5, i % 2 == 0 ? 100.0 : 1e-12, i % 2 == 0 ? 0.0 : 1.0});
  }
  auto const built = universe::buildSystem(file);
  CHECK_MESSAGE(built.has_value(), "refused with: ", built ? std::string() : built.error());
}
