#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Support/PoseReference.hpp"
#include "Universe/Frames.hpp"

namespace {

using universe::Duration;
using universe::FrameDesc;
using universe::FrameId;
using universe::FrameTree;
using universe::Motion;
using universe::Pose;
using universe::Time;

constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double astronomicalUnit = 1.495978707e11;
constexpr double earthRadius = 6.371e6;

int failures = 0;
void countFailure(assertion::Failure const &) { ++failures; }

glm::dvec3 unit(glm::dvec3 const &v) { return v / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

double length(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

std::uint64_t bitsOf(double value) { return std::bit_cast<std::uint64_t>(value); }

bool sameBits(Pose const &a, Pose const &b) {
  return bitsOf(a.position.x) == bitsOf(b.position.x) && bitsOf(a.position.y) == bitsOf(b.position.y) &&
         bitsOf(a.position.z) == bitsOf(b.position.z) && bitsOf(a.orientation.w) == bitsOf(b.orientation.w) &&
         bitsOf(a.orientation.x) == bitsOf(b.orientation.x) && bitsOf(a.orientation.y) == bitsOf(b.orientation.y) &&
         bitsOf(a.orientation.z) == bitsOf(b.orientation.z);
}

// The Sun, the Earth system's orbit round it, the Earth's body (a spin, tilted), a place on its surface, a vehicle there (a
// frame the simulation moves), a part of the vehicle; and the Moon, an orbit round the Earth system, its body, a place on it.
struct Solar {
  FrameTree tree;
  FrameId sun = universe::noFrame;
  FrameId earthOrbit = universe::noFrame;
  FrameId earthBody = universe::noFrame;
  FrameId surface = universe::noFrame;
  FrameId vehicle = universe::noFrame;
  FrameId part = universe::noFrame;
  FrameId moonOrbit = universe::noFrame;
  FrameId moonBody = universe::noFrame;
  FrameId moonSurface = universe::noFrame;
};

Solar makeSolar() {
  Solar s;
  FrameDesc d;
  d.fixed.position = {10.0, -20.0, 30.0}; // (the root's own pose in the universe's axes: nothing else moves with it)
  d.fixed.orientation = universe::axisAngle(unit({1.0, 1.0, 1.0}), 0.3);
  s.sun = s.tree.add(d);

  d = {};
  d.parent = s.sun;
  d.motion = Motion::Orbit;
  d.orbit.semiMajorAxis = astronomicalUnit;
  d.orbit.eccentricity = 0.0167;
  d.orbit.inclination = 0.0001;
  d.orbit.longitudeOfAscendingNode = 3.0;
  d.orbit.argumentOfPeriapsis = 1.796;
  d.orbit.meanAnomalyAtEpoch = 6.24;
  d.orbit.period = universe::durationFromSeconds(31'558'149.8);
  s.earthOrbit = s.tree.add(d);

  d = {};
  d.parent = s.earthOrbit;
  d.motion = Motion::Spin;
  d.fixed.orientation = universe::axisAngle({1.0, 0.0, 0.0}, 0.40909);
  d.spin.axis = {0.0, 0.0, 1.0};
  d.spin.phaseAtEpoch = 1.0;
  d.spin.period = universe::durationFromSeconds(86'164.0905);
  s.earthBody = s.tree.add(d);

  d = {};
  d.parent = s.earthBody;
  d.fixed.position = {earthRadius, 0.0, 0.0};
  d.fixed.orientation = universe::axisAngle(unit({0.0, 1.0, 0.3}), 0.5);
  s.surface = s.tree.add(d);

  d = {};
  d.parent = s.surface;
  d.motion = Motion::Free;
  d.fixed.position = {12.5, -3.0, 40.0};
  d.fixed.orientation = universe::axisAngle(unit({1.0, 2.0, 3.0}), 0.7);
  s.vehicle = s.tree.add(d);

  d = {};
  d.parent = s.vehicle;
  d.fixed.position = {1.5, 0.0, 0.25};
  d.fixed.orientation = universe::axisAngle({0.0, 0.0, 1.0}, 1.0);
  s.part = s.tree.add(d);

  d = {};
  d.parent = s.earthOrbit;
  d.motion = Motion::Orbit;
  d.orbit.semiMajorAxis = 3.844e8;
  d.orbit.eccentricity = 0.0549;
  d.orbit.inclination = 0.0899;
  d.orbit.longitudeOfAscendingNode = 2.0;
  d.orbit.argumentOfPeriapsis = 1.5;
  d.orbit.meanAnomalyAtEpoch = 2.3;
  d.orbit.period = universe::durationFromSeconds(27.321661 * 86'400.0);
  s.moonOrbit = s.tree.add(d);

  d = {};
  d.parent = s.moonOrbit;
  d.motion = Motion::Spin;
  d.spin.axis = {0.0, 0.0, 1.0};
  d.spin.period = universe::durationFromSeconds(27.321661 * 86'400.0);
  s.moonBody = s.tree.add(d);

  d = {};
  d.parent = s.moonBody;
  d.fixed.position = {1.7374e6, 0.0, 0.0};
  s.moonSurface = s.tree.add(d);
  return s;
}

std::vector<Pose> localsAt(FrameTree const &tree, Time time) {
  std::vector<Pose> locals(tree.size());
  tree.evaluateLocal(time, locals);
  return locals;
}

Time randomTime(math::Stream &stream) {
  return Time{static_cast<std::int64_t>(stream.next() >> 12) - (std::int64_t{1} << 51)}; // within 68 years of the start
}

glm::dvec3 randomPoint(math::Stream &stream, double size) {
  return {(stream.nextDouble() * 2.0 - 1.0) * size, (stream.nextDouble() * 2.0 - 1.0) * size, (stream.nextDouble() * 2.0 - 1.0) * size};
}

} // namespace

TEST_CASE("a_frame_tree_has_one_root_and_every_parent_comes_before_its_children") {
  FrameTree tree;
  CHECK(tree.size() == 0);
  FrameDesc root;
  FrameId const a = tree.add(root);
  CHECK(a == 0);
  CHECK(tree.parent(a) == universe::noFrame);
  CHECK(tree.depth(a) == 0);
  FrameDesc child;
  child.parent = a;
  FrameId const b = tree.add(child);
  CHECK(b == 1);
  child.parent = b;
  FrameId const c = tree.add(child);
  CHECK(c == 2);
  CHECK(tree.parent(c) == b);
  CHECK(tree.depth(c) == 2);
  child.parent = a;
  FrameId const d = tree.add(child);
  CHECK(tree.depth(d) == 1);
  CHECK(tree.size() == 4);

  assertion::ScopedHandler const handler(&countFailure);
  failures = 0;
  CHECK(tree.add(root) == universe::noFrame); // a second root
  CHECK(failures == 1);
  child.parent = 4; // not added yet
  CHECK(tree.add(child) == universe::noFrame);
  CHECK(failures == 2);
  child.parent = universe::noFrame;
  CHECK(tree.add(child) == universe::noFrame);
  CHECK(failures == 3);
  CHECK(tree.size() == 4);
}

TEST_CASE("a_frame_tree_refuses_an_orbit_or_a_spin_it_cannot_evaluate") {
  FrameTree tree;
  FrameId const root = tree.add({});
  assertion::ScopedHandler const handler(&countFailure);

  struct Case {
    char const *name;
    FrameDesc desc;
    bool valid;
  };
  auto orbit = [&](auto change) {
    FrameDesc d;
    d.parent = root;
    d.motion = Motion::Orbit;
    change(d.orbit);
    return d;
  };
  auto spin = [&](auto change) {
    FrameDesc d;
    d.parent = root;
    d.motion = Motion::Spin;
    change(d.spin);
    return d;
  };
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  constexpr double infinity = std::numeric_limits<double>::infinity();
  std::vector<Case> const cases = {
      {"the default orbit", orbit([](auto &) {}), true},
      {"e = 0.99", orbit([](auto &o) { o.eccentricity = 0.99; }), true},
      {"e = 0.991", orbit([](auto &o) { o.eccentricity = 0.991; }), false},
      {"e = 1", orbit([](auto &o) { o.eccentricity = 1.0; }), false},
      {"e < 0", orbit([](auto &o) { o.eccentricity = -0.1; }), false},
      {"e is NaN", orbit([](auto &o) { o.eccentricity = nan; }), false},
      {"a = 0", orbit([](auto &o) { o.semiMajorAxis = 0.0; }), false},
      {"a < 0", orbit([](auto &o) { o.semiMajorAxis = -5.0; }), false},
      {"a is infinite", orbit([](auto &o) { o.semiMajorAxis = infinity; }), false},
      {"a is NaN", orbit([](auto &o) { o.semiMajorAxis = nan; }), false},
      {"a period of 1 tick", orbit([](auto &o) { o.period = Duration{1}; }), true},
      {"a period of 0", orbit([](auto &o) { o.period = Duration{0}; }), false},
      {"a period < 0", orbit([](auto &o) { o.period = Duration{-4}; }), false},
      {"an inclination that is NaN", orbit([](auto &o) { o.inclination = nan; }), false},
      {"a node that is infinite", orbit([](auto &o) { o.longitudeOfAscendingNode = infinity; }), false},
      {"an argument of periapsis that is NaN", orbit([](auto &o) { o.argumentOfPeriapsis = nan; }), false},
      {"a mean anomaly that is infinite", orbit([](auto &o) { o.meanAnomalyAtEpoch = -infinity; }), false},
      {"rates that are all finite", orbit([](auto &o) { o.rates = {1.0e3, 1.0e-4, -1.0e-3, -2.0e-2, 3.0e-2}; }), true},
      {"a rate of the axis that is NaN", orbit([](auto &o) { o.rates.semiMajorAxis = nan; }), false},
      {"a rate of the eccentricity that is infinite", orbit([](auto &o) { o.rates.eccentricity = infinity; }), false},
      {"a rate of the inclination that is NaN", orbit([](auto &o) { o.rates.inclination = nan; }), false},
      {"a rate of the node that is infinite", orbit([](auto &o) { o.rates.longitudeOfAscendingNode = -infinity; }), false},
      {"a rate of the argument of periapsis that is NaN", orbit([](auto &o) { o.rates.argumentOfPeriapsis = nan; }), false},
      {"the default spin", spin([](auto &) {}), true},
      {"a spin about a tilted unit axis", spin([](auto &s) { s.axis = unit({1.0, 1.0, 1.0}); }), true},
      {"an axis of length 2", spin([](auto &s) { s.axis = {0.0, 0.0, 2.0}; }), false},
      {"an axis of length 0", spin([](auto &s) { s.axis = {0.0, 0.0, 0.0}; }), false},
      {"an axis of length 0.99", spin([](auto &s) { s.axis = {0.0, 0.0, 0.99}; }), false},
      {"an axis of length 1.01", spin([](auto &s) { s.axis = {0.0, 0.0, 1.01}; }), false},
      {"an axis half a millionth short of unit length", spin([](auto &s) { s.axis = {0.0, 0.0, 1.0 - 5e-7}; }), true},
      {"an axis half a millionth over unit length", spin([](auto &s) { s.axis = {0.0, 0.0, 1.0 + 5e-7}; }), true},
      {"an axis that is NaN", spin([](auto &s) { s.axis = {nan, 0.0, 0.0}; }), false},
      {"a spin period of 0", spin([](auto &s) { s.period = Duration{0}; }), false},
      {"a spin period < 0", spin([](auto &s) { s.period = Duration{-3}; }), false},
      {"a spin phase that is NaN", spin([](auto &s) { s.phaseAtEpoch = nan; }), false},
  };
  for (Case const &c : cases) {
    CAPTURE(c.name);
    failures = 0;
    std::size_t const before = tree.size();
    FrameId const id = tree.add(c.desc);
    if (c.valid) {
      CHECK(id == before);
      CHECK(failures == 0);
      CHECK(tree.size() == before + 1);
    } else {
      CHECK(id == universe::noFrame);
      CHECK(failures == 1);
      CHECK(tree.size() == before);
    }
  }
}

TEST_CASE("a_chain_of_thirty_two_frames_is_the_deepest_a_tree_may_be") {
  FrameTree tree;
  FrameId last = tree.add({});
  for (std::size_t i = 1; i < FrameTree::maxDepth; ++i) {
    FrameDesc d;
    d.parent = last;
    d.fixed.position = {1.0, 0.0, 0.0};
    last = tree.add(d);
    CAPTURE(i);
    REQUIRE(last != universe::noFrame);
  }
  CHECK(tree.size() == FrameTree::maxDepth);
  CHECK(tree.depth(last) == FrameTree::maxDepth - 1);
  // Thirty-two frames in a line, each a meter from the one before: the last is 31 m from the root.
  std::vector<Pose> const locals = localsAt(tree, Time{0});
  CHECK(tree.transform(locals, {0.0, 0.0, 0.0}, last, 0).x == 31.0);
  CHECK(tree.transform(locals, {0.0, 0.0, 0.0}, 0, last).x == -31.0);
  assertion::ScopedHandler const handler(&countFailure);
  failures = 0;
  FrameDesc tooDeep;
  tooDeep.parent = last;
  CHECK(tree.add(tooDeep) == universe::noFrame);
  CHECK(failures == 1);
  CHECK(tree.size() == FrameTree::maxDepth);
}

TEST_CASE("fixed_and_free_frames_keep_their_pose_whatever_the_time_until_a_free_one_is_set") {
  Solar s = makeSolar();
  Pose const fixed = s.tree.desc(s.part).fixed;
  for (std::int64_t const ticks : {std::int64_t{0}, std::int64_t{12345}, std::int64_t{-9'999'999}, std::int64_t{1} << 60}) {
    CHECK(sameBits(s.tree.localPose(s.part, Time{ticks}), fixed));
  }
  Pose const free = s.tree.localPose(s.vehicle, Time{77});
  CHECK(sameBits(free, s.tree.desc(s.vehicle).fixed));
  Pose const moved{{100.0, 200.0, 300.0}, universe::axisAngle({0.0, 1.0, 0.0}, 0.3)};
  s.tree.setFree(s.vehicle, moved);
  CHECK(sameBits(s.tree.localPose(s.vehicle, Time{77}), moved));
  CHECK(sameBits(s.tree.localPose(s.vehicle, Time{-5}), moved));
  CHECK(sameBits(s.tree.desc(s.vehicle).fixed, moved));
}

TEST_CASE("a_spinning_frame_turns_by_its_phase_and_tilts_with_its_fixed_orientation") {
  FrameTree tree;
  FrameId const root = tree.add({});
  FrameDesc d;
  d.parent = root;
  d.motion = Motion::Spin;
  d.spin.axis = {0.0, 0.0, 1.0};
  d.spin.period = Duration{1000};
  FrameId const spinning = tree.add(d);

  auto where = [&](FrameTree const &t, FrameId f, std::int64_t ticks, glm::dvec3 const &p) {
    return universe::apply(t.localPose(f, Time{ticks}), p);
  };
  auto close = [](glm::dvec3 const &a, glm::dvec3 const &b) { return length(a - b) < 4e-16 * 4.0; };
  CHECK(close(where(tree, spinning, 0, {1, 0, 0}), {1, 0, 0}));
  CHECK(close(where(tree, spinning, 250, {1, 0, 0}), {0, 1, 0}));  // a quarter of the period: a quarter turn
  CHECK(close(where(tree, spinning, 500, {1, 0, 0}), {-1, 0, 0}));
  CHECK(close(where(tree, spinning, 750, {1, 0, 0}), {0, -1, 0}));
  CHECK(close(where(tree, spinning, 1000, {1, 0, 0}), {1, 0, 0})); // a whole period: where it was
  CHECK(close(where(tree, spinning, -250, {1, 0, 0}), {0, -1, 0})); // before the start: a floor, not a mirror
  CHECK(close(where(tree, spinning, 1000 * 1'000'000'007LL + 250, {1, 0, 0}), {0, 1, 0}));
  CHECK(close(where(tree, spinning, 250, {0, 0, 5}), {0, 0, 5}));  // the axis does not move

  // The phase at the epoch is added; the fixed orientation is applied after the spin, in the parent's axes.
  FrameDesc tilted;
  tilted.parent = root;
  tilted.motion = Motion::Spin;
  tilted.fixed.orientation = universe::axisAngle({1.0, 0.0, 0.0}, pi / 2.0);
  tilted.fixed.position = {10.0, 20.0, 30.0};
  tilted.spin.axis = {0.0, 0.0, 1.0};
  tilted.spin.phaseAtEpoch = pi / 2.0;
  tilted.spin.period = Duration{1000};
  FrameId const tilt = tree.add(tilted);
  // At 250 ticks: the spin is a half turn, so (1,0,0) goes to (-1,0,0); the tilt of a quarter turn about x leaves x alone.
  glm::dvec3 const p = where(tree, tilt, 250, {1, 0, 0});
  CHECK(close(p, {9.0, 20.0, 30.0}));
  // (0,1,0) after a half turn is (0,-1,0); the quarter turn about x takes y to z: (0,0,-1).
  CHECK(close(where(tree, tilt, 250, {0, 1, 0}), {10.0, 20.0, 29.0}));
  // The position is the fixed one, always.
  CHECK(close(where(tree, tilt, 123, {0, 0, 0}), {10.0, 20.0, 30.0}));
}

TEST_CASE("an_orbiting_frame_moves_on_its_orbit_and_keeps_the_fixed_orientation") {
  Solar const s = makeSolar();
  FrameDesc const &desc = s.tree.desc(s.earthOrbit);
  universe::OrbitBasis const basis = universe::orbitBasis(desc.orbit);
  math::Stream stream(81, 1);
  for (int i = 0; i < 200; ++i) {
    Time const time = randomTime(stream);
    Pose const pose = s.tree.localPose(s.earthOrbit, time);
    glm::dvec3 const expected = universe::orbitPosition(desc.orbit, basis, time);
    CHECK(bitsOf(pose.position.x) == bitsOf(expected.x));
    CHECK(bitsOf(pose.position.y) == bitsOf(expected.y));
    CHECK(bitsOf(pose.position.z) == bitsOf(expected.z));
    CHECK(sameBits({{0, 0, 0}, pose.orientation}, {{0, 0, 0}, desc.fixed.orientation}));
    double const radius = length(pose.position);
    CHECK(radius > astronomicalUnit * (1.0 - 0.0167) * (1.0 - 1e-12));
    CHECK(radius < astronomicalUnit * (1.0 + 0.0167) * (1.0 + 1e-12));
  }
}

TEST_CASE("the_pose_of_a_frame_in_the_root_is_the_same_bits_from_the_table_and_from_the_frame_alone") {
  Solar const s = makeSolar();
  math::Stream stream(81, 2);
  for (int i = 0; i < 300; ++i) {
    Time const time = randomTime(stream);
    std::vector<Pose> const locals = localsAt(s.tree, time);
    std::vector<Pose> world(s.tree.size());
    s.tree.evaluateWorld(locals, world);
    for (FrameId f = 0; f < s.tree.size(); ++f) {
      CAPTURE(f);
      CHECK(sameBits(world[f], s.tree.worldPose(f, time)));
    }
    CHECK(sameBits(world[s.sun], locals[s.sun]));
    // The pose of a child in the root is the parent's, composed with the child's own.
    CHECK(sameBits(world[s.surface], universe::compose(world[s.earthBody], locals[s.surface])));
  }
}

TEST_CASE("a_point_between_two_frames_goes_by_the_common_ancestor_and_is_exact_to_the_size_of_the_frames_between") {
  Solar const s = makeSolar();
  math::Stream stream(81, 3);
  struct Route {
    FrameId from;
    FrameId to;
    double limit; // meters: what a few ULPs of the largest coordinate on the way allow
  };
  std::array<Route, 8> const routes = {{
      {s.part, s.surface, 1e-11},           // two frames away, by the surface frame: coordinates of 100 m (2e-13 measured)
      {s.surface, s.part, 1e-11},
      {s.part, s.moonSurface, 1e-6},        // by the Earth system's orbit: coordinates of 4e8 m, an ULP of 6e-8 (2.8e-7 measured)
      {s.moonSurface, s.part, 1e-6},
      {s.moonSurface, s.surface, 1e-6},
      {s.vehicle, s.vehicle, 1e-15},        // the same frame
      {s.earthBody, s.earthOrbit, 1e-11},   // a parent
      {s.sun, s.part, 2.5e-4},              // from the Sun's frame: the Earth is 1.5e11 m away, an ULP is 3e-5 m (4 of them measured)
  }};
  for (Route const &route : routes) {
    double worst = 0.0;
    double naiveWorst = 0.0;
    for (int i = 0; i < 400; ++i) {
      Time const time = randomTime(stream);
      std::vector<Pose> const locals = localsAt(s.tree, time);
      std::vector<Pose> world(s.tree.size());
      s.tree.evaluateWorld(locals, world);
      glm::dvec3 const p = randomPoint(stream, 500.0);
      glm::dvec3 const got = s.tree.transform(locals, p, route.from, route.to);
      reference::Vec const exact = reference::fromRoot(s.tree, locals, reference::toRoot(s.tree, locals, reference::toVec(p), route.from), route.to);
      worst = std::fmax(worst, reference::distance(got, exact));
      // The way a tree without the shortcut would do it: into the root and out of it again.
      glm::dvec3 const naive = universe::applyInverse(world[route.to], universe::apply(world[route.from], p));
      naiveWorst = std::fmax(naiveWorst, reference::distance(naive, exact));
    }
    CAPTURE(route.from);
    CAPTURE(route.to);
    MESSAGE("route ", route.from, " to ", route.to, ": worst error ", worst, " m (through the root: ", naiveWorst, " m)");
    CHECK(worst < route.limit);
    if (route.from != route.to && route.limit < 1e-5) {
      CHECK(naiveWorst > 1e-6); // the control: the same points through the root are off by the ULP of 1.5e11 m
    }
  }
}

TEST_CASE("the_offset_from_the_camera_is_made_in_double_and_only_then_a_float") {
  Solar const s = makeSolar();
  math::Stream stream(81, 4);
  float worstRelative = 0.0f;
  double worstNaive = 0.0;
  for (int i = 0; i < 400; ++i) {
    Time const time = randomTime(stream);
    std::vector<Pose> const locals = localsAt(s.tree, time);
    std::vector<Pose> world(s.tree.size());
    s.tree.evaluateWorld(locals, world);
    glm::dvec3 const cameraLocal = randomPoint(stream, 2.0);
    glm::dvec3 const local = randomPoint(stream, 300.0);
    // A thing in the surface frame, seen from a camera in the part's frame: a hundred meters or so apart, 1.5e11 m from the Sun.
    glm::vec3 const got = s.tree.relative(locals, s.surface, local, s.part, cameraLocal);
    reference::Vec const exact =
        reference::fromRoot(s.tree, locals, reference::toRoot(s.tree, locals, reference::toVec(local), s.surface), s.part) - reference::toVec(cameraLocal);
    glm::dvec3 const offset{got.x, got.y, got.z};
    double const error = reference::distance(offset, exact);
    // The double offset is good to 1e-8 m; the float to half an ULP of the largest component (1.5e-5 m at 300 m).
    CHECK(error < 1.0e-4);
    worstRelative = std::fmax(worstRelative, static_cast<float>(error / length(offset)));

    // Control: the positions made floats in the root's frame, as an engine of one origin would, and subtracted.
    glm::dvec3 const thingInRoot = universe::apply(world[s.surface], local);
    glm::dvec3 const cameraInRoot = universe::apply(world[s.part], cameraLocal);
    glm::vec3 const a{static_cast<float>(thingInRoot.x), static_cast<float>(thingInRoot.y), static_cast<float>(thingInRoot.z)};
    glm::vec3 const b{static_cast<float>(cameraInRoot.x), static_cast<float>(cameraInRoot.y), static_cast<float>(cameraInRoot.z)};
    glm::dvec3 const naive{static_cast<double>(a.x - b.x), static_cast<double>(a.y - b.y), static_cast<double>(a.z - b.z)};
    // (The root-frame offset is in the root's axes and the camera's offset in the camera frame's: compare lengths.)
    worstNaive = std::fmax(worstNaive, std::fabs(length(naive) - length(offset)));
  }
  MESSAGE("worst error of the offset: ", worstRelative, " of its length; the same offset from floats in the root's frame: off by up to ", worstNaive, " m");
  CHECK(worstRelative < 1e-6f);
  CHECK(worstNaive > 1000.0); // (a float at 1.5e11 m has steps of 16 km)
}

TEST_CASE("the_offset_is_subtracted_in_double_when_the_point_and_the_camera_are_both_far_from_the_origin") {
  Solar const s = makeSolar();
  math::Stream stream(81, 6);
  double worst = 0.0;
  for (int i = 0; i < 300; ++i) {
    Time const time = randomTime(stream);
    std::vector<Pose> const locals = localsAt(s.tree, time);
    std::vector<Pose> world(s.tree.size());
    s.tree.evaluateWorld(locals, world);
    // The camera is in the Sun's frame, 1.5e11 m from its origin, a hundred meters or so from a point of the surface.
    glm::dvec3 const camera = universe::apply(locals[s.earthOrbit], universe::apply(locals[s.earthBody], universe::apply(locals[s.surface], randomPoint(stream, 100.0))));
    glm::dvec3 const local = randomPoint(stream, 100.0);
    glm::vec3 const got = s.tree.relative(locals, s.surface, local, s.sun, camera);
    reference::Vec const exact =
        reference::fromRoot(s.tree, locals, reference::toRoot(s.tree, locals, reference::toVec(local), s.surface), s.sun) - reference::toVec(camera);
    // (Both are in the Sun frame's axes. The camera, rounded to a double, is 3e-5 m coarse; the offset keeps that and the float's step.)
    double const error = reference::distance({got.x, got.y, got.z}, reference::Vec{exact.x, exact.y, exact.z});
    worst = std::fmax(worst, error);
    CHECK(error < 1.5e-3);
  }
  MESSAGE("worst error of an offset between two places 1.5e11 m from the origin: ", worst, " m");
}

TEST_CASE("a_relative_pose_is_the_same_transform_as_transform_and_the_identity_for_one_frame") {
  Solar const s = makeSolar();
  math::Stream stream(81, 5);
  std::array<FrameId, 9> const frames = {s.sun, s.earthOrbit, s.earthBody, s.surface, s.vehicle, s.part, s.moonOrbit, s.moonBody, s.moonSurface};
  for (int i = 0; i < 100; ++i) {
    std::vector<Pose> const locals = localsAt(s.tree, randomTime(stream));
    for (FrameId const from : frames) {
      for (FrameId const to : frames) {
        glm::dvec3 const p = randomPoint(stream, 100.0);
        Pose const pose = s.tree.relativePose(locals, from, to);
        glm::dvec3 const viaPose = universe::apply(pose, p);
        glm::dvec3 const direct = s.tree.transform(locals, p, from, to);
        CAPTURE(from);
        CAPTURE(to);
        // The poses are composed through the common ancestor, so their positions have the ULP of its largest coordinate: 3e-5 m
        // when it is the Sun's frame (the Earth is 1.5e11 m from it), 6e-8 m when it is the Earth system's.
        double const limit = (from == s.sun || to == s.sun) ? 4e-4 : 1e-6;
        CHECK(length(viaPose - direct) < limit);
        if (from == to) {
          CHECK(sameBits(pose, Pose{})); // (no frame is climbed and descended again: that would leave a rounding)
        }
      }
    }
  }
}

TEST_CASE("a_table_that_is_too_small_is_refused_and_left_alone") {
  Solar const s = makeSolar();
  std::vector<Pose> small(3, Pose{{-1.0, -2.0, -3.0}, {1.0, 0.0, 0.0, 0.0}});
  std::vector<Pose> big(s.tree.size());
  assertion::ScopedHandler const handler(&countFailure);
  failures = 0;
  s.tree.evaluateLocal(Time{0}, small);
  CHECK(failures == 1);
  CHECK(small[0].position == glm::dvec3{-1.0, -2.0, -3.0});
  s.tree.evaluateLocal(Time{0}, big);
  CHECK(failures == 1);
  s.tree.evaluateWorld(small, big);
  CHECK(failures == 2);
  s.tree.evaluateWorld(big, small);
  CHECK(failures == 3);
  CHECK(small[2].position == glm::dvec3{-1.0, -2.0, -3.0});
}

TEST_CASE("a_pose_given_to_a_frame_that_does_not_exist_is_refused_and_changes_nothing") {
  Solar s = makeSolar();
  Pose const before = s.tree.desc(s.vehicle).fixed;
  assertion::ScopedHandler const handler(&countFailure);
  failures = 0;
  s.tree.setFree(9999, Pose{{1.0, 2.0, 3.0}, {1.0, 0.0, 0.0, 0.0}});
  s.tree.setFree(static_cast<FrameId>(s.tree.size()), Pose{{1.0, 2.0, 3.0}, {1.0, 0.0, 0.0, 0.0}}); // the first that does not exist
  CHECK(sameBits(s.tree.desc(s.vehicle).fixed, before));
  CHECK(s.tree.size() == 9);
#ifndef NDEBUG
  CHECK(failures == 2);
#endif
}

TEST_CASE("a_first_frame_that_has_a_parent_is_refused_and_leaves_the_tree_empty") {
  FrameTree tree;
  assertion::ScopedHandler const handler(&countFailure);
  failures = 0;
  FrameDesc d;
  d.parent = 0; // there is no frame 0 yet
  CHECK(tree.add(d) == universe::noFrame);
  CHECK(tree.size() == 0);
  CHECK(failures == 1);
}

TEST_CASE("an_orbiting_frame_with_a_tilted_fixed_orientation_keeps_it_in_its_local_and_its_world_pose") {
  FrameTree tree;
  FrameId const root = tree.add({});
  FrameDesc d;
  d.parent = root;
  d.motion = Motion::Orbit;
  d.orbit.semiMajorAxis = 1.0e9;
  d.orbit.eccentricity = 0.3;
  d.orbit.period = universe::durationFromSeconds(1.0e6);
  d.fixed.orientation = universe::axisAngle(unit({1.0, 2.0, 3.0}), 0.7);
  FrameId const orbiting = tree.add(d);
  Time const time{123'456'789};
  Pose const local = tree.localPose(orbiting, time);
  CHECK(sameBits({{0.0, 0.0, 0.0}, local.orientation}, {{0.0, 0.0, 0.0}, d.fixed.orientation}));
  Pose const world = tree.worldPose(orbiting, time);
  CHECK(sameBits({{0.0, 0.0, 0.0}, world.orientation}, {{0.0, 0.0, 0.0}, d.fixed.orientation})); // (under a root with no turn)
}

namespace {

// The golden field: 100 rows, each 200 moments at random times, each hashing the pose of all nine frames in the root, a point
// carried between two random frames and the offset in floats. A row is one job's work and the rows are combined in order.
constexpr std::size_t goldenRows = 100;
constexpr std::size_t goldenMoments = 200;

std::uint64_t goldenRowHash(std::size_t row) {
  Solar const s = makeSolar();
  std::array<FrameId, 9> const frames = {s.sun, s.earthOrbit, s.earthBody, s.surface, s.vehicle, s.part, s.moonOrbit, s.moonBody, s.moonSurface};
  math::Stream stream(555, row);
  math::Hasher64 hasher;
  std::vector<Pose> locals(s.tree.size());
  std::vector<Pose> world(s.tree.size());
  for (std::size_t moment = 0; moment < goldenMoments; ++moment) {
    Time const time = randomTime(stream);
    s.tree.evaluateLocal(time, locals);
    s.tree.evaluateWorld(locals, world);
    for (Pose const &pose : world) {
      hasher.addFloat(pose.position.x);
      hasher.addFloat(pose.position.y);
      hasher.addFloat(pose.position.z);
      hasher.addFloat(pose.orientation.w);
      hasher.addFloat(pose.orientation.x);
      hasher.addFloat(pose.orientation.y);
      hasher.addFloat(pose.orientation.z);
    }
    FrameId const from = frames[stream.below(9u)];
    FrameId const to = frames[stream.below(9u)];
    glm::dvec3 const moved = s.tree.transform(locals, randomPoint(stream, 1e3), from, to);
    hasher.addFloat(moved.x);
    hasher.addFloat(moved.y);
    hasher.addFloat(moved.z);
    glm::vec3 const seen = s.tree.relative(locals, from, randomPoint(stream, 1e3), to, randomPoint(stream, 10.0));
    hasher.addFloat(static_cast<double>(seen.x));
    hasher.addFloat(static_cast<double>(seen.y));
    hasher.addFloat(static_cast<double>(seen.z));
  }
  return hasher.digest();
}

std::uint64_t goldenCombinedHash(std::vector<std::uint64_t> const &rows) {
  math::Hasher64 total;
  for (std::uint64_t const row : rows) {
    total.add(row);
  }
  return total.digest();
}

// This code's own output on the machine it was written on (every value behind it is checked against double-double above): it
// says that Windows, Linux, any compiler setting and any number of threads give the same bits. 100 x 200 x 9 poses.
constexpr std::uint64_t goldenFramesHash = 0x4912c9b3b71bd614ull;

} // namespace

TEST_CASE("the_golden_frame_field_has_the_same_hash_on_every_machine_and_any_number_of_threads") {
  std::vector<std::uint64_t> reference(goldenRows);
  for (std::size_t row = 0; row < goldenRows; ++row) {
    reference[row] = goldenRowHash(row);
  }
  MESSAGE("golden hash: ", std::format("{:#018x}", goldenCombinedHash(reference)));
  CHECK(goldenCombinedHash(reference) == goldenFramesHash);

  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    for (std::size_t const grain : {std::size_t{1}, std::size_t{7}}) {
      CAPTURE(workers);
      CAPTURE(grain);
      jobs::JobSystem pool(workers);
      std::vector<std::uint64_t> rows(goldenRows);
      pool.parallelFor(goldenRows, grain, [&rows](std::size_t first, std::size_t last) noexcept {
        for (std::size_t row = first; row < last; ++row) {
          rows[row] = goldenRowHash(row);
        }
      });
      CHECK(goldenCombinedHash(rows) == goldenFramesHash);
    }
  }
}
