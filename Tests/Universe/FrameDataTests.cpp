// A frame tree as data (Docs/adr/012-input-ui-and-gpu-timing.md, section H): the entries of a file, checked and built into a `FrameTree`. What matters
// is that no file, however wrong, reaches an `ENGINE_CHECK` of `FrameTree::add` (which would stop the program), that each refusal names its frame and
// its field, and that a tree built from data is the very tree a program would build by hand.

#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Math/Hash.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Registry.hpp"
#include "Universe/FrameData.hpp"
#include "Universe/Pose.hpp"

namespace {

using universe::BuiltFrames;
using universe::FrameEntry;
using universe::FrameId;
using universe::FrameMotion;
using universe::FrameTree;
using universe::Pose;
using universe::Time;

constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double pi = 0x1.921fb54442d18p+1;

/** The document a file of frames is: an object with an array, which is how a scene file holds them. */
struct Document {
  std::vector<FrameEntry> frames;
};
ENGINE_TYPE(Document, "test.FrameDocument", 1, ENGINE_FIELD(frames))

FrameEntry entry(std::string name, std::string parent = "") {
  FrameEntry result;
  result.name = std::move(name);
  result.parent = std::move(parent);
  return result;
}

/** The star, a planet on an orbit, its body and a surface frame, and a moon: the tree of the demo scene. */
std::vector<FrameEntry> solar() {
  std::vector<FrameEntry> frames;
  frames.push_back(entry("sol"));
  FrameEntry earth = entry("earth", "sol");
  earth.motion = FrameMotion::Orbit;
  earth.orbit = {.semiMajorAxis = 1.495978707e11,
                 .eccentricity = 0.0167,
                 .inclination = 0.0,
                 .longitudeOfAscendingNode = 0.0,
                 .argumentOfPeriapsis = 102.9,
                 .meanAnomalyAtEpoch = 100.46,
                 .periodSeconds = 31'558'149.8, .rates = {}};
  frames.push_back(earth);
  FrameEntry body = entry("earth.body", "earth");
  body.motion = FrameMotion::Spin;
  body.spin = {.axis = {0.0, 0.0, 1.0}, .phaseAtEpoch = 12.5, .periodSeconds = 86'164.1};
  frames.push_back(body);
  FrameEntry surface = entry("earth.surface", "earth.body");
  surface.position = {0.0, 0.0, 6.371e6};
  frames.push_back(surface);
  FrameEntry moon = entry("moon", "earth");
  moon.motion = FrameMotion::Orbit;
  moon.orbit = {.semiMajorAxis = 3.844e8,
                .eccentricity = 0.0549,
                .inclination = 5.145,
                .longitudeOfAscendingNode = 125.08,
                .argumentOfPeriapsis = 318.15,
                .meanAnomalyAtEpoch = 135.27,
                .periodSeconds = 2'360'591.5, .rates = {}};
  frames.push_back(moon);
  return frames;
}

/** The text of the error of entries that must be refused. */
std::string refused(std::vector<FrameEntry> const &entries) {
  auto const built = universe::buildFrames(entries);
  REQUIRE_FALSE(built.has_value());
  return built.error();
}

bool contains(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

int failures = 0;
void countFailure(assertion::Failure const &) { ++failures; }

/** For a test that says no `ENGINE_CHECK` of the frame tree fires: the failures are counted instead of stopping the program, from zero. */
struct CountChecks {
  CountChecks() { failures = 0; }
  assertion::ScopedHandler handler{&countFailure};
};

} // namespace

TEST_CASE("a_list_of_frames_builds_a_tree_with_the_ids_in_the_order_of_the_entries") {
  auto const built = universe::buildFrames(solar());
  REQUIRE_MESSAGE(built.has_value(), built.error());
  REQUIRE(built->tree.size() == 5);
  CHECK(built->names == std::vector<std::string>{"sol", "earth", "earth.body", "earth.surface", "moon"});
  CHECK(built->find("sol") == 0);
  CHECK(built->find("earth.surface") == 3);
  CHECK(built->find("moon") == 4);
  CHECK_FALSE(built->find("Moon").has_value()); // names are case-sensitive, like paths
  CHECK_FALSE(built->find("mars").has_value());
  CHECK_FALSE(built->find("").has_value());
  CHECK(built->tree.parent(0) == universe::noFrame);
  CHECK(built->tree.parent(1) == 0);
  CHECK(built->tree.parent(2) == 1);
  CHECK(built->tree.parent(3) == 2);
  CHECK(built->tree.parent(4) == 1);
  CHECK(built->tree.depth(3) == 3);
}

TEST_CASE("a_tree_from_data_is_the_tree_a_program_would_build_by_hand_in_radians_and_ticks") {
  auto const built = universe::buildFrames(solar());
  REQUIRE(built.has_value());

  FrameTree byHand;
  universe::FrameDesc sol;
  byHand.add(sol);
  universe::FrameDesc earth;
  earth.parent = 0;
  earth.motion = universe::Motion::Orbit;
  earth.orbit.semiMajorAxis = 1.495978707e11;
  earth.orbit.eccentricity = 0.0167;
  earth.orbit.argumentOfPeriapsis = 102.9 * (pi / 180.0);
  earth.orbit.meanAnomalyAtEpoch = 100.46 * (pi / 180.0);
  earth.orbit.period = universe::durationFromSeconds(31'558'149.8);
  byHand.add(earth);
  universe::FrameDesc body;
  body.parent = 1;
  body.motion = universe::Motion::Spin;
  body.spin.phaseAtEpoch = 12.5 * (pi / 180.0);
  body.spin.period = universe::durationFromSeconds(86'164.1);
  byHand.add(body);
  universe::FrameDesc surface;
  surface.parent = 2;
  surface.fixed.position = {0.0, 0.0, 6.371e6};
  byHand.add(surface);
  universe::FrameDesc moon;
  moon.parent = 1;
  moon.motion = universe::Motion::Orbit;
  moon.orbit.semiMajorAxis = 3.844e8;
  moon.orbit.eccentricity = 0.0549;
  moon.orbit.inclination = 5.145 * (pi / 180.0);
  moon.orbit.longitudeOfAscendingNode = 125.08 * (pi / 180.0);
  moon.orbit.argumentOfPeriapsis = 318.15 * (pi / 180.0);
  moon.orbit.meanAnomalyAtEpoch = 135.27 * (pi / 180.0);
  moon.orbit.period = universe::durationFromSeconds(2'360'591.5);
  byHand.add(moon);

  for (std::int64_t const seconds : {0, 1, 86'400, 31'000'000, 123'456'789}) {
    CAPTURE(seconds);
    Time const time{seconds * universe::ticksPerSecond};
    for (FrameId frame = 0; frame < 5; ++frame) {
      Pose const a = built->tree.localPose(frame, time);
      Pose const b = byHand.localPose(frame, time);
      CHECK(std::bit_cast<std::uint64_t>(a.position.x) == std::bit_cast<std::uint64_t>(b.position.x));
      CHECK(std::bit_cast<std::uint64_t>(a.position.y) == std::bit_cast<std::uint64_t>(b.position.y));
      CHECK(std::bit_cast<std::uint64_t>(a.position.z) == std::bit_cast<std::uint64_t>(b.position.z));
      CHECK(std::bit_cast<std::uint64_t>(a.orientation.w) == std::bit_cast<std::uint64_t>(b.orientation.w));
      CHECK(std::bit_cast<std::uint64_t>(a.orientation.z) == std::bit_cast<std::uint64_t>(b.orientation.z));
    }
  }
  // The planet really is a year's orbit away at the start: near 1 AU from the star (the eccentricity allows 1.7% either way).
  glm::dvec3 const where = built->tree.localPose(1, Time{}).position;
  double const distance = std::sqrt(where.x * where.x + where.y * where.y + where.z * where.z);
  CHECK(distance > 1.495978707e11 * 0.98);
  CHECK(distance < 1.495978707e11 * 1.02);
}

TEST_CASE("a_fixed_frame_has_its_position_and_a_turn_of_degrees_about_an_axis_of_any_length") {
  std::vector<FrameEntry> frames{entry("root")};
  FrameEntry turned = entry("turned", "root");
  turned.position = {1.0, 2.0, 3.0};
  turned.axis = {0.0, 0.0, 5.0}; // not a unit vector: it is made one
  turned.angle = 90.0;
  frames.push_back(turned);
  FrameEntry flipped = entry("flipped", "root");
  flipped.axis = {0.0, 3.0, 0.0};
  flipped.angle = -180.0;
  frames.push_back(flipped);
  FrameEntry plain = entry("plain", "root");
  plain.axis = {0.0, 0.0, 0.0}; // a zero axis is nothing while the angle is zero
  frames.push_back(plain);
  auto const built = universe::buildFrames(frames);
  REQUIRE_MESSAGE(built.has_value(), built.error());

  Pose const a = built->tree.localPose(1, Time{});
  CHECK(a.position == glm::dvec3(1.0, 2.0, 3.0));
  glm::dquat const expected = universe::axisAngle({0.0, 0.0, 1.0}, pi / 2.0);
  CHECK(a.orientation.w == doctest::Approx(expected.w).epsilon(1e-15));
  CHECK(a.orientation.z == doctest::Approx(expected.z).epsilon(1e-15));
  CHECK(a.orientation.x == 0.0);
  // A quarter turn about +z takes +x to +y.
  glm::dvec3 const x = universe::rotate(a.orientation, {1.0, 0.0, 0.0});
  CHECK(x.x == doctest::Approx(0.0).epsilon(1e-15).scale(1.0));
  CHECK(x.y == doctest::Approx(1.0).epsilon(1e-15));

  Pose const b = built->tree.localPose(2, Time{});
  CHECK(std::abs(b.orientation.w) < 1e-15); // half a turn: cos 90 degrees is 0
  CHECK(b.orientation.y == doctest::Approx(-1.0).epsilon(1e-15)); // about -y: the sign of the angle is the direction of the turn
  Pose const c = built->tree.localPose(3, Time{});
  CHECK(c.orientation.w == 1.0);
  CHECK(c.orientation.x == 0.0);

  // An axis with an x part and a z part (3, 0, 4 has length 5): the length takes in every component, or the turn is not about the unit axis.
  std::vector<FrameEntry> slanted{entry("root")};
  FrameEntry tilted = entry("tilted", "root");
  tilted.axis = {3.0, 0.0, 4.0};
  tilted.angle = 60.0;
  slanted.push_back(tilted);
  auto const slantedBuilt = universe::buildFrames(slanted);
  REQUIRE_MESSAGE(slantedBuilt.has_value(), slantedBuilt.error());
  Pose const d = slantedBuilt->tree.localPose(1, Time{});
  CHECK(d.orientation.w == doctest::Approx(std::cos(pi / 6.0)).epsilon(1e-15));
  CHECK(d.orientation.x == doctest::Approx(0.6 * std::sin(pi / 6.0)).epsilon(1e-15));
  CHECK(d.orientation.y == 0.0);
  CHECK(d.orientation.z == doctest::Approx(0.8 * std::sin(pi / 6.0)).epsilon(1e-15));
}

TEST_CASE("a_spin_axis_of_any_length_is_made_a_unit_vector_and_the_frame_turns_about_it") {
  CountChecks const counting;
  std::vector<FrameEntry> frames{entry("root")};
  FrameEntry spun = entry("spun", "root");
  spun.motion = FrameMotion::Spin;
  spun.spin = {.axis = {0.0, 0.0, 7.5}, .phaseAtEpoch = 0.0, .periodSeconds = 100.0};
  frames.push_back(spun);
  auto const built = universe::buildFrames(frames);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  CHECK(failures == 0);
  // A quarter of the period turns it a quarter of a turn about +z.
  Pose const pose = built->tree.localPose(1, Time{25 * universe::ticksPerSecond});
  glm::dvec3 const x = universe::rotate(pose.orientation, {1.0, 0.0, 0.0});
  CHECK(x.x == doctest::Approx(0.0).scale(1.0).epsilon(1e-12));
  CHECK(x.y == doctest::Approx(1.0).epsilon(1e-12));

  // A slanted axis (3, 0, 4: length 5), an eighth of the period: the turn is 45 degrees about the unit axis, so its parts are 0.6 and 0.8 of the sine.
  FrameEntry slanted = entry("slanted", "root");
  slanted.motion = FrameMotion::Spin;
  slanted.spin = {.axis = {3.0, 0.0, 4.0}, .phaseAtEpoch = 0.0, .periodSeconds = 100.0};
  auto const slantedBuilt = universe::buildFrames(std::vector<FrameEntry>{entry("root"), slanted});
  REQUIRE_MESSAGE(slantedBuilt.has_value(), slantedBuilt.error());
  Pose const tilted = slantedBuilt->tree.localPose(1, Time{12 * universe::ticksPerSecond + universe::ticksPerSecond / 2});
  double const half = pi / 8.0; // half of 45 degrees
  CHECK(tilted.orientation.w == doctest::Approx(std::cos(half)).epsilon(1e-12));
  CHECK(tilted.orientation.x == doctest::Approx(0.6 * std::sin(half)).epsilon(1e-12));
  CHECK(tilted.orientation.z == doctest::Approx(0.8 * std::sin(half)).epsilon(1e-12));
}

TEST_CASE("an_empty_list_builds_an_empty_tree") {
  auto const built = universe::buildFrames(std::vector<FrameEntry>{});
  REQUIRE(built.has_value());
  CHECK(built->tree.size() == 0);
  CHECK(built->names.empty());
}

TEST_CASE("names_are_checked_and_the_message_names_the_frame_and_the_place") {
  CHECK(refused({entry("")}) == "$.frames[0] (\"\").name is empty");
  CHECK(refused({entry("root"), entry("a", "root"), entry("a", "root")}) == "$.frames[2] (\"a\").name is used by an earlier frame");
  std::string const longName(universe::maxFrameNameBytes + 1, 'x');
  CHECK(contains(refused({entry(longName)}), "name is 129 bytes long, over the most a name may be (128)"));
  // Exactly the most is fine.
  CHECK(universe::buildFrames(std::vector<FrameEntry>{entry(std::string(universe::maxFrameNameBytes, 'x'))}).has_value());
}

TEST_CASE("parents_are_names_of_earlier_frames_and_only_the_first_frame_is_the_root") {
  CHECK(refused({entry("root", "somebody")}) == "$.frames[0] (\"root\").parent is \"somebody\": the first frame is the root and has no parent");
  CHECK(refused({entry("root"), entry("other")}) == "$.frames[1] (\"other\").parent is empty: only the first frame is the root");
  CHECK(refused({entry("root"), entry("a", "nobody")}) == "$.frames[1] (\"a\").parent is \"nobody\", which is not the name of an earlier frame");
  // A frame that names itself: it is not earlier than itself.
  CHECK(contains(refused({entry("root"), entry("a", "a")}), "parent is \"a\", which is not the name of an earlier frame"));
  // A reference that points forward: `b` is listed after `a`, so `a` cannot have it as a parent (and so there can be no cycle).
  CHECK(contains(refused({entry("root"), entry("a", "b"), entry("b", "root")}), "$.frames[1] (\"a\").parent is \"b\""));
}

TEST_CASE("the_tree_may_be_32_levels_deep_and_not_33") {
  CountChecks const counting;
  auto const chain = [](std::size_t count) {
    std::vector<FrameEntry> frames{entry("f0")};
    for (std::size_t i = 1; i < count; ++i) {
      frames.push_back(entry(std::format("f{}", i), std::format("f{}", i - 1)));
    }
    return frames;
  };
  auto const ok = universe::buildFrames(chain(FrameTree::maxDepth));
  REQUIRE_MESSAGE(ok.has_value(), ok.error());
  CHECK(ok->tree.depth(static_cast<FrameId>(FrameTree::maxDepth - 1)) == FrameTree::maxDepth - 1);
  CHECK(failures == 0);
  CHECK(refused(chain(FrameTree::maxDepth + 1)) ==
        std::format("$.frames[{}] (\"f{}\").parent is \"f{}\", which makes the tree deeper than 32 levels", FrameTree::maxDepth, FrameTree::maxDepth,
                    FrameTree::maxDepth - 1));
}

TEST_CASE("numbers_that_are_not_finite_are_refused_where_they_are") {
  for (double const bad : {notANumber, infinity, -infinity}) {
    CAPTURE(bad);
    for (int component = 0; component < 3; ++component) { // each of x, y and z, since each has its own test
      CAPTURE(component);
      {
        FrameEntry e = entry("a", "root");
        e.position[component] = bad;
        CHECK(contains(refused({entry("root"), e}), "$.frames[1] (\"a\").position has a number that is not finite"));
      }
      {
        FrameEntry e = entry("a", "root");
        e.axis[component] = bad;
        CHECK(contains(refused({entry("root"), e}), "$.frames[1] (\"a\").axis has a number that is not finite"));
      }
      {
        FrameEntry e = entry("a", "root");
        e.motion = FrameMotion::Spin;
        e.spin.axis[component] = bad;
        CHECK(contains(refused({entry("root"), e}), "$.frames[1] (\"a\").spin.axis has a number that is not finite"));
      }
    }
    {
      FrameEntry e = entry("a", "root");
      e.angle = bad;
      CHECK(contains(refused({entry("root"), e}), "$.frames[1] (\"a\").angle is not finite"));
    }
  }
}

TEST_CASE("a_turn_needs_an_axis_with_a_direction") {
  FrameEntry e = entry("a", "root");
  e.angle = 30.0;
  e.axis = {0.0, 0.0, 0.0};
  CHECK(contains(refused({entry("root"), e}), "$.frames[1] (\"a\").axis has no direction"));
  e.axis = {1e300, 1e300, 1e300}; // its length overflows
  CHECK(contains(refused({entry("root"), e}), "axis has no direction"));
}

TEST_CASE("an_orbit_is_checked_field_by_field_with_the_edges_of_the_frame_tree") {
  CountChecks const counting;
  auto const orbitWith = [](auto change) {
    FrameEntry e = entry("body", "root");
    e.motion = FrameMotion::Orbit;
    e.orbit.periodSeconds = 1000.0;
    change(e.orbit);
    return std::vector<FrameEntry>{entry("root"), e};
  };
  CHECK(universe::buildFrames(orbitWith([](universe::OrbitData &) {})).has_value());

  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.semiMajorAxis = 0.0; })), "$.frames[1] (\"body\").orbit.semiMajorAxis is 0, not a positive length"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.semiMajorAxis = -5.0; })), "orbit.semiMajorAxis is -5"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.semiMajorAxis = notANumber; })), "orbit.semiMajorAxis"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.semiMajorAxis = infinity; })), "orbit.semiMajorAxis"));
  CHECK(universe::buildFrames(orbitWith([](universe::OrbitData &o) { o.semiMajorAxis = 1e-300; })).has_value()); // tiny and positive is allowed

  CHECK(universe::buildFrames(orbitWith([](universe::OrbitData &o) { o.eccentricity = 0.0; })).has_value());
  CHECK(universe::buildFrames(orbitWith([](universe::OrbitData &o) { o.eccentricity = 0.99; })).has_value());
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.eccentricity = 0.9900001; })), "orbit.eccentricity is 0.9900001, not from 0 to 0.99"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.eccentricity = -0.0000001; })), "orbit.eccentricity"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.eccentricity = 1.0; })), "orbit.eccentricity"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.eccentricity = notANumber; })), "orbit.eccentricity"));

  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.inclination = notANumber; })), "orbit.inclination is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.longitudeOfAscendingNode = infinity; })), "orbit.longitudeOfAscendingNode is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.argumentOfPeriapsis = -infinity; })), "orbit.argumentOfPeriapsis is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.meanAnomalyAtEpoch = notANumber; })), "orbit.meanAnomalyAtEpoch is not finite"));

  // The rates (ADR 023): each is checked where it is, and none is a refusal for being large or negative.
  CHECK(universe::buildFrames(orbitWith([](universe::OrbitData &o) { o.rates = {-1.0e6, -0.5, -100.0, 1.0e5, -1.0e5}; })).has_value());
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.rates.semiMajorAxis = notANumber; })), "$.frames[1] (\"body\").orbit.rates.semiMajorAxis is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.rates.eccentricity = infinity; })), "orbit.rates.eccentricity is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.rates.inclination = -infinity; })), "orbit.rates.inclination is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.rates.longitudeOfAscendingNode = notANumber; })), "orbit.rates.longitudeOfAscendingNode is not finite"));
  CHECK(contains(refused(orbitWith([](universe::OrbitData &o) { o.rates.argumentOfPeriapsis = infinity; })), "orbit.rates.argumentOfPeriapsis is not finite"));
  CHECK(failures == 0);
}

TEST_CASE("an_orbit_period_is_a_positive_number_of_seconds_of_at_least_a_tick") {
  CountChecks const counting;
  auto const periodOf = [](double seconds) {
    FrameEntry e = entry("body", "root");
    e.motion = FrameMotion::Orbit;
    e.orbit.periodSeconds = seconds;
    return std::vector<FrameEntry>{entry("root"), e};
  };
  CHECK(universe::buildFrames(periodOf(1000.0)).has_value());
  CHECK(universe::buildFrames(periodOf(1.0e-6)).has_value()); // 1.05 ticks
  CHECK(contains(refused(periodOf(1.0e-7)), "$.frames[1] (\"body\").orbit.periodSeconds is 1e-07 s, which is less than a tick of the clock"));
  CHECK(contains(refused(periodOf(0.0)), "orbit.periodSeconds is 0, not a positive number of seconds"));
  CHECK(contains(refused(periodOf(-1.0)), "orbit.periodSeconds is -1, not a positive number of seconds"));
  CHECK(contains(refused(periodOf(notANumber)), "orbit.periodSeconds is nan"));
  CHECK(contains(refused(periodOf(infinity)), "orbit.periodSeconds is inf"));
  // A period beyond the clock's range saturates to the largest tick count, which is still positive: allowed.
  CHECK(universe::buildFrames(periodOf(1.0e300)).has_value());
  CHECK(failures == 0);
}

TEST_CASE("a_spin_is_checked_field_by_field") {
  CountChecks const counting;
  auto const spinWith = [](auto change) {
    FrameEntry e = entry("body", "root");
    e.motion = FrameMotion::Spin;
    change(e.spin);
    return std::vector<FrameEntry>{entry("root"), e};
  };
  CHECK(universe::buildFrames(spinWith([](universe::SpinData &) {})).has_value());
  CHECK(contains(refused(spinWith([](universe::SpinData &s) { s.axis = {0.0, 0.0, 0.0}; })), "$.frames[1] (\"body\").spin.axis has no direction"));
  CHECK(contains(refused(spinWith([](universe::SpinData &s) { s.axis.x = notANumber; })), "spin.axis has a number that is not finite"));
  CHECK(contains(refused(spinWith([](universe::SpinData &s) { s.axis = {1e300, 1e300, 1e300}; })), "spin.axis has no direction"));
  CHECK(contains(refused(spinWith([](universe::SpinData &s) { s.phaseAtEpoch = infinity; })), "spin.phaseAtEpoch is not finite"));
  CHECK(contains(refused(spinWith([](universe::SpinData &s) { s.periodSeconds = 0.0; })), "spin.periodSeconds is 0, not a positive number of seconds"));
  CHECK(contains(refused(spinWith([](universe::SpinData &s) { s.periodSeconds = 1.0e-7; })), "spin.periodSeconds is 1e-07 s, which is less than a tick"));
  CHECK(failures == 0);
}

TEST_CASE("an_orbit_or_a_spin_that_a_frame_does_not_use_is_not_looked_at") {
  // A fixed frame carries an orbit and a spin that are nonsense: they are ignored, as the tree ignores them.
  FrameEntry e = entry("fixed", "root");
  e.orbit.eccentricity = 5.0;
  e.orbit.periodSeconds = -1.0;
  e.spin.axis = {0.0, 0.0, 0.0};
  CHECK(universe::buildFrames(std::vector<FrameEntry>{entry("root"), e}).has_value());
}

TEST_CASE("the_first_problem_is_the_one_reported_and_nothing_is_built") {
  CountChecks const counting;
  FrameEntry bad = entry("bad", "root");
  bad.position.x = notANumber;
  FrameEntry worse = entry("", "root");
  auto const built = universe::buildFrames(std::vector<FrameEntry>{entry("root"), bad, worse});
  REQUIRE_FALSE(built.has_value());
  CHECK(contains(built.error(), "$.frames[1] (\"bad\").position"));
  CHECK(failures == 0);
}

TEST_CASE("frame_entries_are_described_types_that_read_and_write_as_json_and_register_under_stable_names") {
  serialization::TypeRegistry registry;
  CHECK(registry.add<FrameEntry>());

  Document document;
  document.frames = solar();
  auto const text = serialization::dumpJson(document);
  REQUIRE(text.has_value());
  Document again;
  auto const report = serialization::loadJson(*text, again);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  REQUIRE(again.frames.size() == 5);
  auto const rebuilt = universe::buildFrames(again.frames);
  REQUIRE(rebuilt.has_value());
  CHECK(rebuilt->names == std::vector<std::string>{"sol", "earth", "earth.body", "earth.surface", "moon"});
  CHECK(again.frames[4].orbit.inclination == 5.145);
  CHECK(again.frames[2].spin.periodSeconds == 86'164.1);
  CHECK(again.frames[2].motion == FrameMotion::Spin);

  // What a person writes: only what differs from the defaults, with comments.
  Document written;
  auto const read = serialization::loadJson(R"({
    "frames": [
      {"name": "sol"},
      // the planet
      {"name": "earth", "parent": "sol", "motion": "Orbit", "orbit": {"semiMajorAxis": 1.5e11, "periodSeconds": 3.15576e7}}
    ]
  })",
                                            written);
  REQUIRE(read.has_value());
  CHECK(read->ok());
  auto const small = universe::buildFrames(written.frames);
  REQUIRE_MESSAGE(small.has_value(), small.error());
  CHECK(small->tree.desc(1).motion == universe::Motion::Orbit);
  CHECK(small->tree.desc(1).orbit.semiMajorAxis == 1.5e11);
}

// The frames of a file give the very poses the same tree gives when it is built by hand (above), so this pins the numbers for every machine and every
// compiler setting (`FmaTests` builds this file with fused multiply-add allowed): the demo tree at 40 moments, every pose hashed.
TEST_CASE("the_golden_pose_hash_of_a_tree_from_data_is_the_same_on_every_machine") {
  auto const built = universe::buildFrames(solar());
  REQUIRE(built.has_value());
  math::Hasher64 hasher;
  std::vector<Pose> locals(built->tree.size());
  std::vector<Pose> world(built->tree.size());
  for (std::int64_t moment = 0; moment < 40; ++moment) {
    Time const time{(moment * 7'919'123 + 17) * universe::ticksPerSecond / 13 + moment * 12'345};
    built->tree.evaluateLocal(time, locals);
    built->tree.evaluateWorld(locals, world);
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
  MESSAGE("golden hash: ", std::format("{:#018x}", hasher.digest()));
  CHECK(hasher.digest() == 0x0e3c5e4563095d71ull); // this code's own output on the machine it was written on (Windows, 2026-11-14)
}
