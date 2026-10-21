/**
 * @file
 * @brief Spike S1, the headless half (Docs/ENGINE_PLAN.md section 8.1, Docs/adr/008-numeric-model-frames-and-time.md): do
 * `double` frames, camera-relative offsets and an integer clock hold up from 1 AU down to 1 m, and what do they cost? Throwaway
 * apart from `--check`, which CTest runs.
 *
 * What it measures, each in its own section of the report (the report is the tool's product, so it goes to standard output
 * and not to the log; the exit code is 1 if a `--check` condition fails):
 *  1. The round trip of a point through a chain of six frames, up to the root and down again, at the radius of a planet and at
 *     1 AU, and (at 1 AU) by the common ancestor of two frames near the planet: the error in meters over a million random points.
 *  2. A flight from 1 AU to 1 m: at a thousand log-spaced distances the angular error, in pixels at 3840 x 2160 and 60 degrees
 *     of vertical field of view, of the offset between a camera and a point on a planet's surface, made three ways: the
 *     engine's (transform and subtract in `double` through the common ancestor, then a `float`), `double` positions in the
 *     root frame, and `float` positions in the root frame (the naive way, which has to fail for the check to mean anything).
 *  3. The clock: a `double` of seconds and an integer of ticks, each advanced by 60 Hz steps for a billion steps, and for an
 *     hour of steps from 10^9, 10^11 and 10^12 seconds; the error in seconds, and in meters of the Earth's place on its orbit.
 *  4. `position += velocity * dt` in `double` over a billion steps at a planet's radius, against the same sum compensated,
 *     computed in one product, and kept in an integer of 2^-32 m: the question of whether a position needs a fixed-point type.
 *  5. What the frame tree and the `double` functions cost (Release only; not in `--check`).
 *
 * Run it (the defaults are what the plan's numbers come from; a full report takes about a minute in Release):
 *   cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DENGINE_BUILD_SPIKES=ON
 *   cmake --build build --target spike_s1 && build/Spikes/S1/spike_s1
 * Options: --check (smaller sizes, the conditions asserted, no timings), --points N (round trip, per level), --distances N
 * (flight), --moments N (flight: times of the year), --steps N (clock and position drift), --no-timing.
 */
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "Math/DoubleDouble.hpp"
#include "Math/Random.hpp"
#include "Math/TrigDouble.hpp"
#include "Support/PoseReference.hpp"
#include "Universe/Clock.hpp"
#include "Universe/Frames.hpp"
#include "Universe/Kepler.hpp"

namespace {

using universe::Duration;
using universe::FrameDesc;
using universe::FrameId;
using universe::FrameTree;
using universe::Motion;
using universe::Pose;
using universe::Time;

using Clock = std::chrono::steady_clock;
__extension__ typedef __int128 Int128;

constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double astronomicalUnit = 1.495978707e11;
constexpr double earthRadius = 6.371e6;
constexpr double earthYearSeconds = 31'558'149.8;
constexpr double earthOrbitSpeed = 29'780.0;   // m/s, the mean
constexpr double earthSurfaceSpeed = 465.0;    // m/s at the equator
constexpr double pixelsPerRadian = 1080.0 / 0.5773502691896257; // 3840 x 2160, 60 degrees of vertical field of view: f = (h/2) / tan(30)

void say(std::string const &text) { std::cout << text << '\n'; }

bool failed = false;
bool checking = false;

void expect(bool condition, std::string const &what) {
  if (!checking) {
    return;
  }
  say(std::format("  {}: {}", condition ? "pass" : "FAIL", what));
  failed = failed || !condition;
}

double secondsSince(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

glm::dvec3 unit(glm::dvec3 const &v) { return v / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double length(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

glm::dvec3 randomUnitVector(math::Stream &stream) {
  return unit({stream.nextNormalDouble(), stream.nextNormalDouble(), stream.nextNormalDouble()});
}

glm::dvec3 randomPoint(math::Stream &stream, double size) {
  return {(stream.nextDouble() * 2.0 - 1.0) * size, (stream.nextDouble() * 2.0 - 1.0) * size, (stream.nextDouble() * 2.0 - 1.0) * size};
}

Time randomTime(math::Stream &stream) {
  return Time{static_cast<std::int64_t>(stream.next() >> 12) - (std::int64_t{1} << 51)};
}

FrameDesc earthOrbit(FrameId parent) {
  FrameDesc d;
  d.parent = parent;
  d.motion = Motion::Orbit;
  d.orbit.semiMajorAxis = astronomicalUnit;
  d.orbit.eccentricity = 0.0167;
  d.orbit.inclination = 0.0001;
  d.orbit.longitudeOfAscendingNode = 3.0;
  d.orbit.argumentOfPeriapsis = 1.796;
  d.orbit.meanAnomalyAtEpoch = 6.24;
  d.orbit.period = universe::durationFromSeconds(earthYearSeconds);
  return d;
}

FrameDesc earthBody(FrameId parent) {
  FrameDesc d;
  d.parent = parent;
  d.motion = Motion::Spin;
  d.fixed.orientation = universe::axisAngle({1.0, 0.0, 0.0}, 0.40909);
  d.spin.axis = {0.0, 0.0, 1.0};
  d.spin.phaseAtEpoch = 1.0;
  d.spin.period = universe::durationFromSeconds(86'164.0905);
  return d;
}

FrameDesc fixedFrame(FrameId parent, glm::dvec3 const &position, glm::dvec3 const &axis, double angle) {
  FrameDesc d;
  d.parent = parent;
  d.fixed.position = position;
  d.fixed.orientation = universe::axisAngle(unit(axis), angle);
  return d;
}

std::vector<Pose> localsAt(FrameTree const &tree, Time time) {
  std::vector<Pose> locals(tree.size());
  tree.evaluateLocal(time, locals);
  return locals;
}

// ---- 1. The round trip --------------------------------------------------------------------------------------------------

struct Stats {
  double maximum = 0.0;
  double sum = 0.0;
  std::size_t count = 0;
  void add(double value) {
    maximum = std::max(maximum, value);
    sum += value;
    ++count;
  }
  double mean() const { return count == 0 ? 0.0 : sum / static_cast<double>(count); }
};

// Six frames. `atAu` puts the root at a star and the second frame on a planet's orbit at 1 AU; otherwise the root is the planet's
// centre. The rest are the planet's body (a tilted spin), a place on its surface, a vehicle there and a part of the vehicle.
struct Chain {
  FrameTree tree;
  std::array<FrameId, 6> frames{};
};

Chain makeChain(bool atAu) {
  Chain c;
  c.frames[0] = c.tree.add({});
  std::size_t next = 1;
  if (atAu) {
    c.frames[next++] = c.tree.add(earthOrbit(c.frames[0]));
  }
  c.frames[next] = c.tree.add(earthBody(c.frames[next - 1]));
  ++next;
  c.frames[next] = c.tree.add(fixedFrame(c.frames[next - 1], {earthRadius, 0.0, 0.0}, {0.0, 1.0, 0.3}, 0.5));
  ++next;
  c.frames[next] = c.tree.add(fixedFrame(c.frames[next - 1], {1200.0, -300.0, 40.0}, {1.0, 2.0, 3.0}, 0.7));
  ++next;
  c.frames[next] = c.tree.add(fixedFrame(c.frames[next - 1], {20.0, 1.5, 0.25}, {0.0, 0.0, 1.0}, 1.0));
  ++next;
  if (!atAu) {
    c.frames[next] = c.tree.add(fixedFrame(c.frames[next - 1], {1.5, 0.0, 0.1}, {1.0, 0.0, 0.0}, 0.3));
  }
  return c;
}

void roundTrip(std::size_t points) {
  say(std::format("\n== 1. Round trip through a chain of six frames, {} random points in a cube of 2 km at each level ==", points));
  say("   (up to the root and down again; the error is the distance between the point and what comes back, in meters)");
  struct Result {
    double maxAtPlanet = 0.0;
    double maxAtAu = 0.0;
    double maxLocalAtAu = 0.0;
  } result;
  for (bool const atAu : {false, true}) {
    Chain const c = makeChain(atAu);
    math::Stream stream(11, atAu ? 1 : 0);
    say(std::format("  {}:", atAu ? "root = the Sun, the planet at 1 AU (frames: Sun, orbit, body, surface, vehicle, part)"
                                   : "root = the planet's centre (frames: centre, body, surface, vehicle, part, tool)"));
    say("    level  frame depth  max error    mean error");
    for (std::size_t level = 1; level < c.frames.size(); ++level) {
      Stats stats;
      std::vector<Pose> locals;
      for (std::size_t i = 0; i < points; ++i) {
        if (i % 100 == 0) { // (a new time every hundred points: the Kepler solution is most of the cost)
          locals = localsAt(c.tree, randomTime(stream));
        }
        glm::dvec3 const p = randomPoint(stream, 1000.0);
        glm::dvec3 const up = c.tree.transform(locals, p, c.frames[level], c.frames[0]);
        glm::dvec3 const back = c.tree.transform(locals, up, c.frames[0], c.frames[level]);
        stats.add(length(back - p));
      }
      say(std::format("    {:>5}  {:>11}  {:>10.3e}  {:>10.3e}", level, c.tree.depth(c.frames[level]), stats.maximum, stats.mean()));
      (atAu ? result.maxAtAu : result.maxAtPlanet) = std::max(atAu ? result.maxAtAu : result.maxAtPlanet, stats.maximum);
    }
    if (atAu) {
      // Between two frames near the planet the common ancestor is the orbit's or the body's: the Sun is never touched.
      Stats local;
      FrameId const deep = c.frames[5];
      FrameId const shallow = c.frames[3];
      std::vector<Pose> locals;
      for (std::size_t i = 0; i < points; ++i) {
        if (i % 100 == 0) {
          locals = localsAt(c.tree, randomTime(stream));
        }
        glm::dvec3 const p = randomPoint(stream, 1000.0);
        glm::dvec3 const there = c.tree.transform(locals, p, deep, shallow);
        glm::dvec3 const back = c.tree.transform(locals, there, shallow, deep);
        local.add(length(back - p));
      }
      say(std::format("    by the common ancestor, part to surface and back (1 AU from the root): max {:.3e}, mean {:.3e}", local.maximum,
                      local.mean()));
      result.maxLocalAtAu = local.maximum;
    }
  }
  expect(result.maxAtPlanet < 1e-7, std::format("round trip at the radius of a planet under 1e-7 m ({:.2e})", result.maxAtPlanet));
  expect(result.maxAtAu < 1e-3, std::format("round trip through the root at 1 AU under 1e-3 m ({:.2e})", result.maxAtAu));
  expect(result.maxLocalAtAu < 1e-9, std::format("round trip by the common ancestor at 1 AU under 1e-9 m ({:.2e})", result.maxLocalAtAu));
}

// ---- 2. A flight from 1 AU to 1 m ----------------------------------------------------------------------------------------

void flight(std::size_t distances, std::size_t moments) {
  say(std::format("\n== 2. A flight from 1 AU to 1 m: {} log-spaced distances at {} times of the year, camera offset error in pixels ==", distances,
                  moments));
  say("   (3840 x 2160, 60 degrees of vertical field of view: 1870.6 pixels per radian. The error is the angle between the offset"
      " the method gives and the exact one, in pixels, worst case, i.e. |error| / |offset| * 1870.6)");

  FrameTree tree;
  FrameId const sun = tree.add({});
  FrameId const orbit = tree.add(earthOrbit(sun));
  FrameId const body = tree.add(earthBody(orbit));
  FrameId const surface = tree.add(fixedFrame(body, {earthRadius, 0.0, 0.0}, {0.0, 1.0, 0.3}, 0.5));
  // Three places for the camera's frame, chosen by the distance as a game would (the ship changes parent as it flies in): a
  // frame of its own in the Sun's, in the planet's orbit's (origin at the planet's centre) and in the surface's.
  auto ship = [&](FrameId parent) {
    FrameDesc d;
    d.parent = parent;
    d.motion = Motion::Free;
    return tree.add(d);
  };
  FrameId const shipInSun = ship(sun);
  FrameId const shipInPlanet = ship(orbit);
  FrameId const shipInSurface = ship(surface);

  constexpr int decades = 12;
  struct Worst {
    double engine = 0.0;
    double doubleInRoot = 0.0;
    double floatInRoot = 0.0;
  };
  std::array<Worst, decades> byDecade{};
  Worst overall;

  math::Stream stream(22, 0);
  for (std::size_t moment = 0; moment < moments; ++moment) {
    Time const time = randomTime(stream);
    std::vector<Pose> locals = localsAt(tree, time);
    glm::dvec3 const target = randomPoint(stream, 30.0); // a point in the surface frame
    reference::Vec const targetWorld = reference::toRoot(tree, locals, reference::toVec(target), surface);
    for (std::size_t j = 0; j < distances; ++j) {
      double const exponent = std::log10(astronomicalUnit) * static_cast<double>(j) / static_cast<double>(distances - 1);
      double const distance = std::pow(10.0, exponent);
      glm::dvec3 const direction = randomUnitVector(stream);
      FrameId const frame = distance < 1.0e7 ? shipInSurface : (distance < 1.0e10 ? shipInPlanet : shipInSun);
      FrameId const parent = tree.parent(frame);

      // The ship is `distance` from the target along `direction` (in the root's axes), stored as a double in its frame.
      reference::Vec const shipWorld = targetWorld + reference::toVec(direction) * math::DoubleDouble{distance, 0.0};
      reference::Vec const inParent = reference::fromRoot(tree, locals, shipWorld, parent);
      // (The parent's own pose is in `locals`; the ship's is the identity turn at the position just found, rounded.)
      Pose stored;
      stored.position = {inParent.x.hi + inParent.x.lo, inParent.y.hi + inParent.y.lo, inParent.z.hi + inParent.z.lo};
      tree.setFree(frame, stored);
      tree.evaluateLocal(time, locals);

      // What is exact, for the configuration as stored.
      reference::Vec const exactInShip =
          reference::fromRoot(tree, locals, reference::toRoot(tree, locals, reference::toVec(target), surface), frame);
      reference::Vec const shipOrigin = reference::toRoot(tree, locals, {{0.0, 0.0}, {0.0, 0.0}, {0.0, 0.0}}, frame);
      reference::Vec const exactInRoot = reference::toRoot(tree, locals, reference::toVec(target), surface) - shipOrigin;
      double const sizeInShip = length({exactInShip.x.hi, exactInShip.y.hi, exactInShip.z.hi});
      double const sizeInRoot = length({exactInRoot.x.hi, exactInRoot.y.hi, exactInRoot.z.hi});

      // (C) the engine's.
      glm::vec3 const got = tree.relative(locals, surface, target, frame, {0.0, 0.0, 0.0});
      double const engine = reference::distance({got.x, got.y, got.z}, exactInShip) / sizeInShip * pixelsPerRadian;

      // (B) double positions in the root frame, subtracted in double, then a float.
      std::vector<Pose> world(tree.size());
      tree.evaluateWorld(locals, world);
      glm::dvec3 const targetD = universe::apply(world[surface], target);
      glm::dvec3 const shipD = universe::apply(world[frame], {0.0, 0.0, 0.0});
      glm::dvec3 const offsetD = targetD - shipD;
      glm::vec3 const offsetB{static_cast<float>(offsetD.x), static_cast<float>(offsetD.y), static_cast<float>(offsetD.z)};
      double const doubleInRoot = reference::distance({offsetB.x, offsetB.y, offsetB.z}, exactInRoot) / sizeInRoot * pixelsPerRadian;

      // (A) float positions in the root frame, subtracted as floats: what a renderer of one origin and 32-bit positions does.
      glm::vec3 const targetF{static_cast<float>(targetD.x), static_cast<float>(targetD.y), static_cast<float>(targetD.z)};
      glm::vec3 const shipF{static_cast<float>(shipD.x), static_cast<float>(shipD.y), static_cast<float>(shipD.z)};
      glm::vec3 const offsetA = targetF - shipF;
      double const floatInRoot = reference::distance({offsetA.x, offsetA.y, offsetA.z}, exactInRoot) / sizeInRoot * pixelsPerRadian;

      int const decade = std::min(decades - 1, static_cast<int>(std::floor(exponent)));
      Worst &w = byDecade[static_cast<std::size_t>(decade)];
      w.engine = std::max(w.engine, engine);
      w.doubleInRoot = std::max(w.doubleInRoot, doubleInRoot);
      w.floatInRoot = std::max(w.floatInRoot, floatInRoot);
      overall.engine = std::max(overall.engine, engine);
      overall.doubleInRoot = std::max(overall.doubleInRoot, doubleInRoot);
      overall.floatInRoot = std::max(overall.floatInRoot, floatInRoot);
    }
  }
  say("   distance (m)       engine (relative)   double in the root   float in the root");
  for (int decade = 0; decade < decades; ++decade) {
    Worst const &w = byDecade[static_cast<std::size_t>(decade)];
    if (w.engine == 0.0 && w.floatInRoot == 0.0) {
      continue;
    }
    say(std::format("   1e{:<2} .. 1e{:<2}      {:>12.3e} px     {:>12.3e} px    {:>12.3e} px", decade, decade + 1, w.engine, w.doubleInRoot,
                    w.floatInRoot));
  }
  say(std::format("   worst of all       {:>12.3e} px     {:>12.3e} px    {:>12.3e} px", overall.engine, overall.doubleInRoot, overall.floatInRoot));
  expect(overall.engine < 0.1, std::format("the engine's offsets are under 0.1 pixel at every distance ({:.2e} px)", overall.engine));
  // (At 1 to 10 m the offset is lost altogether, a relative error of 1: 1,870 pixels; at 100 m to 1 km a float step of 16 km is 160 times the offset.)
  expect(byDecade[0].floatInRoot > 1.0e3, std::format("floats in the root frame lose the offset at 1 to 10 m, over 1,000 pixels ({:.2e} px)", byDecade[0].floatInRoot));
  bool floatFailsNear = true;
  for (int decade = 0; decade < 6; ++decade) {
    floatFailsNear = floatFailsNear && byDecade[static_cast<std::size_t>(decade)].floatInRoot > 0.1;
  }
  expect(floatFailsNear, "floats in the root frame are over 0.1 pixel in every decade from 1 m to 1,000 km (the check can fail)");
  expect(overall.engine * 100.0 < overall.floatInRoot, "the engine is over 100 times better than floats in the root frame");
}

// ---- 3. The clock ---------------------------------------------------------------------------------------------------------

struct Earth {
  universe::OrbitElements elements;
  universe::OrbitBasis basis;
  Earth() {
    elements = earthOrbit(0).orbit;
    basis = universe::orbitBasis(elements);
  }
  glm::dvec3 at(Time time) const { return universe::orbitPosition(elements, basis, time); }
};

void clockDrift(std::int64_t steps) {
  say(std::format("\n== 3. The clock: 60 Hz steps, a double of seconds against an integer of 2^-20 s ticks =="));
  Earth const earth;

  // 3a. From the start, for `steps` steps. The exact time of step n is n / 60 seconds.
  {
    std::int64_t const tickStep = universe::ofSteps(1, 60).ticks; // 17,476 ticks: 17,476.27 truncated
    double t = 0.0;
    std::int64_t ticks = 0;
    double const dt = 1.0 / 60.0;
    say(std::format("   from the start, {} steps of 1/60 s (the exact time of step n is n/60 s): error in seconds, and the Earth's place in meters", steps));
    say("     steps               double of seconds         ticks added one step at a time        ticks by ofSteps(n)");
    std::int64_t nextReport = 1000;
    double worstOfSteps = 0.0;
    double finalDouble = 0.0;
    double finalAdded = 0.0;
    for (std::int64_t n = 1; n <= steps; ++n) {
      t += dt;
      ticks += tickStep;
      if (n == nextReport || n == steps) {
        math::DoubleDouble const exact = math::divide(static_cast<double>(n), 60.0);
        double const errorDouble = (t - exact.hi) - exact.lo;
        Int128 const numerator = static_cast<Int128>(ticks) * 60 - static_cast<Int128>(n) * universe::ticksPerSecond;
        double const errorAdded = static_cast<double>(numerator) / (60.0 * static_cast<double>(universe::ticksPerSecond));
        std::int64_t const exactTicks = universe::ofSteps(n, 60).ticks;
        Int128 const remainder = static_cast<Int128>(n) * universe::ticksPerSecond - static_cast<Int128>(exactTicks) * 60;
        worstOfSteps = std::max(worstOfSteps, static_cast<double>(remainder) / 60.0); // in ticks, 0 <= remainder/60 < 1 if exact
        double const metersDouble = length(earth.at(universe::Time{universe::durationFromSeconds(t).ticks}) - earth.at(Time{exactTicks}));
        double const metersAdded = length(earth.at(Time{ticks}) - earth.at(Time{exactTicks}));
        say(std::format("     {:>14}   {:>10.3e} s {:>10.3e} m   {:>10.3e} s {:>10.3e} m           < 1 tick ({:.2f})", n, errorDouble, metersDouble, errorAdded,
                        metersAdded, static_cast<double>(remainder) / 60.0));
        finalDouble = errorDouble;
        finalAdded = errorAdded;
        if (n == nextReport) {
          nextReport *= 10;
        }
      }
    }
    expect(worstOfSteps < 1.0, std::format("ofSteps is within one tick of n/60 s at every step looked at ({:.3f} ticks)", worstOfSteps));
    expect(std::fabs(finalAdded) > 100.0 * std::fabs(finalDouble) || std::fabs(finalAdded) > 1.0,
           std::format("adding a rounded tick step drifts ({:.2e} s after {} steps): that is why the clock counts steps", finalAdded, steps));
  }

  // 3b. A time warp that is not a whole number: a third, with the carry, over `steps` steps of 1/60 s. Exact: the floor of the product.
  {
    std::int64_t const warpSteps = std::min<std::int64_t>(steps, 20'000'000);
    universe::Warp warp(1, 3);
    std::int64_t total = 0;
    std::int64_t const tickStep = universe::ofSteps(1, 60).ticks;
    for (std::int64_t n = 0; n < warpSteps; ++n) {
      total += warp.advance(Duration{tickStep}).ticks;
    }
    Int128 const exact = static_cast<Int128>(warpSteps) * tickStep;
    bool const same = static_cast<Int128>(total) == exact / 3;
    say(std::format("   a warp of 1/3 for {} steps: {} ticks, exactly the floor of a third of {} ({})", warpSteps, total, static_cast<std::int64_t>(exact), same ? "equal" : "DIFFERENT"));
    expect(same, "a warp of 1/3 ends on the exact tick");
  }

  // 3c. From a late epoch, for an hour of steps: the double clock's rounding is a bias, not noise.
  say("   an hour (216,000 steps of 1/60 s) from 10^9, 10^11 and 10^12 seconds, error at the end:");
  say("     epoch           ulp of the double   double: seconds      Earth's place     the equator          integer: seconds   Earth's place");
  double errorAtLate = 0.0;
  for (double const epoch : {1.0e9, 1.0e11, 1.0e12}) {
    constexpr std::int64_t hour = 216'000;
    double t = epoch;
    for (std::int64_t n = 0; n < hour; ++n) {
      t += 1.0 / 60.0;
    }
    math::DoubleDouble const exact = math::DoubleDouble{epoch, 0.0} + math::divide(static_cast<double>(hour), 60.0);
    double const errorDouble = (t - exact.hi) - exact.lo;
    std::int64_t const epochTicks = static_cast<std::int64_t>(epoch) * universe::ticksPerSecond;
    Time const integer{epochTicks + universe::ofSteps(hour, 60).ticks};
    Int128 const remainder = static_cast<Int128>(universe::ofSteps(hour, 60).ticks) * 60 - static_cast<Int128>(hour) * universe::ticksPerSecond;
    double const errorInteger = static_cast<double>(remainder) / (60.0 * universe::ticksPerSecond);
    double const ulp = std::nextafter(epoch, HUGE_VAL) - epoch;
    double const metersDouble = length(earth.at(Time{universe::durationFromSeconds(t).ticks}) - earth.at(integer));
    double const metersInteger = std::fabs(errorInteger) * earthOrbitSpeed;
    say(std::format("     {:>9.0e} s      {:>10.3e} s     {:>+10.3e} s    {:>10.3e} m    {:>10.3e} m           {:>+10.3e} s     {:>10.3e} m", epoch, ulp, errorDouble,
                    metersDouble, std::fabs(errorDouble) * earthSurfaceSpeed, errorInteger, metersInteger));
    if (epoch == 1.0e12) {
      errorAtLate = errorDouble;
    }
  }
  expect(std::fabs(errorAtLate) > 1.0, std::format("a double clock at 10^12 s is more than a second off after an hour of 60 Hz steps ({:.2f} s)", errorAtLate));
}

// ---- 4. position += velocity * dt ------------------------------------------------------------------------------------------

void positionDrift(std::int64_t steps) {
  say(std::format("\n== 4. position += velocity * dt, {} steps, starting at the radius of a planet (6,371 km) ==", steps));
  constexpr double velocity = 1.3; // m/s along one axis
  constexpr double dt = 1.0 / 60.0;
  double const step = velocity * dt;
  double const start = earthRadius;
  say(std::format("   step = {:.17g} m (not a multiple of the ULP of the position); error against start + n * step in double-double, in meters:", step));
  say("     steps           travelled (m)   naive sum       compensated (Kahan)   one product      int64 of 2^-32 m");
  double naive = start;
  double sum = start;
  double compensation = 0.0;
  std::int64_t const stepFixed = std::llround(step * 4294967296.0);
  std::int64_t fixed = std::llround(start * 4294967296.0);
  double finalNaive = 0.0;
  double finalOne = 0.0;
  double finalFixed = 0.0;
  std::int64_t nextReport = 1000;
  for (std::int64_t n = 1; n <= steps; ++n) {
    naive += step;
    // Kahan's compensated sum.
    double const y = step - compensation;
    double const t = sum + y;
    compensation = (t - sum) - y;
    sum = t;
    fixed += stepFixed;
    if (n == nextReport || n == steps) {
      math::DoubleDouble const exact = math::DoubleDouble{start, 0.0} + math::twoProduct(static_cast<double>(n), step);
      auto error = [&](double v) { return std::fabs((v - exact.hi) - exact.lo); };
      double const product = start + static_cast<double>(n) * step;
      double const fixedMeters = std::ldexp(static_cast<double>(fixed), -32);
      say(std::format("     {:>14}  {:>13.4e}   {:>11.3e}   {:>19.3e}   {:>11.3e}      {:>11.3e}", n, static_cast<double>(n) * step, error(naive), error(sum), error(product),
                      error(fixedMeters)));
      finalNaive = error(naive);
      finalOne = error(product);
      finalFixed = error(fixedMeters);
      if (n == nextReport) {
        nextReport *= 10;
      }
    }
  }
  expect(finalNaive > 100.0 * finalOne, std::format("a naive sum drifts far more than one product ({:.2e} m against {:.2e} m)", finalNaive, finalOne));
  expect(finalOne < 4e-9, std::format("the position as one product is within a few ULPs ({:.2e} m)", finalOne));
  (void)finalFixed;
}

// ---- 5. Cost ----------------------------------------------------------------------------------------------------------------

template <class F> double nanosecondsPer(std::size_t calls, F &&body) {
  double best = 1.0e30;
  for (int repeat = 0; repeat < 5; ++repeat) {
    auto const start = Clock::now();
    body();
    best = std::min(best, secondsSince(start));
  }
  return best * 1.0e9 / static_cast<double>(calls);
}

void costs() {
  say("\n== 5. Cost (best of 5; only a Release build means anything) ==");
  // The tree of 64 frames: parent of i is i/2 (a binary tree, depth 6), the motions in turn.
  FrameTree tree;
  tree.add({});
  math::Stream stream(33, 0);
  for (FrameId i = 1; i < 64; ++i) {
    FrameDesc d;
    d.parent = i / 2;
    switch (i % 3) {
    case 0:
      d = earthOrbit(i / 2);
      d.orbit.semiMajorAxis = 1.0e6 * static_cast<double>(i);
      d.orbit.meanAnomalyAtEpoch = static_cast<double>(i);
      break;
    case 1:
      d = earthBody(i / 2);
      break;
    default:
      d = fixedFrame(i / 2, randomPoint(stream, 1.0e3), randomUnitVector(stream), 0.3 * static_cast<double>(i));
      break;
    }
    tree.add(d);
  }
  std::vector<Pose> locals(tree.size());
  std::vector<Pose> world(tree.size());
  double sink = 0.0;
  constexpr std::size_t rounds = 20'000;
  double const local = nanosecondsPer(rounds * 64, [&] {
    for (std::size_t r = 0; r < rounds; ++r) {
      tree.evaluateLocal(Time{static_cast<std::int64_t>(r) * 1000}, locals);
      sink += locals[17].position.x;
    }
  });
  tree.evaluateLocal(Time{12345}, locals);
  double const worldNs = nanosecondsPer(rounds * 64, [&] {
    for (std::size_t r = 0; r < rounds; ++r) {
      tree.evaluateWorld(locals, world);
      sink += world[63].position.x;
    }
  });
  double const single = nanosecondsPer(rounds, [&] {
    for (std::size_t r = 0; r < rounds; ++r) {
      sink += tree.worldPose(63, Time{static_cast<std::int64_t>(r) * 1000}).position.x;
    }
  });
  constexpr std::size_t pairs = 1'000'000;
  std::vector<std::pair<FrameId, FrameId>> pick(1024);
  for (auto &p : pick) {
    p = {static_cast<FrameId>(stream.below(64u)), static_cast<FrameId>(stream.below(64u))};
  }
  double const transformNs = nanosecondsPer(pairs, [&] {
    glm::dvec3 p{1.0, 2.0, 3.0};
    for (std::size_t i = 0; i < pairs; ++i) {
      auto const &pr = pick[i & 1023];
      p = tree.transform(locals, p * 1e-3 + glm::dvec3{1.0, 2.0, 3.0}, pr.first, pr.second);
      sink += p.x;
    }
  });
  double const relativeNs = nanosecondsPer(pairs, [&] {
    for (std::size_t i = 0; i < pairs; ++i) {
      auto const &pr = pick[i & 1023];
      glm::vec3 const v = tree.relative(locals, pr.first, {1.0, 2.0, 3.0}, pr.second, {0.5, 0.5, 0.5});
      sink += static_cast<double>(v.x);
    }
  });
  say(std::format("   64 frames, depth up to 6: evaluateLocal {:.1f} ns a frame ({:.2f} us a tree), evaluateWorld {:.1f} ns a frame ({:.2f} us a tree)", local, local * 64 / 1000.0,
                  worldNs, worldNs * 64 / 1000.0));
  say(std::format("   worldPose of one frame at depth 6 (its chain of locals included): {:.1f} ns", single));
  say(std::format("   transform of a point between two random frames (from the table): {:.1f} ns; relative (transform, subtract, float): {:.1f} ns", transformNs, relativeNs));

  // The functions.
  constexpr std::size_t count = 4096;
  struct Range {
    char const *name;
    double scale;
  };
  say("   sin / cos / atan2 (ns a call; the C library's in brackets):");
  for (Range const range : {Range{"|x| < pi/4       ", 0.78}, Range{"|x| < 1,000      ", 1000.0}, Range{"|x| < 1e6        ", 1.0e6}, Range{"|x| up to 1e300  ", -1.0}}) {
    std::vector<double> xs(count);
    for (double &x : xs) {
      x = range.scale < 0 ? std::ldexp(stream.nextDouble() * 2.0 - 1.0, static_cast<int>(stream.below(1000u))) : (stream.nextDouble() * 2.0 - 1.0) * range.scale;
    }
    auto run = [&](auto f) {
      return nanosecondsPer(count * 200, [&] {
        for (int r = 0; r < 200; ++r) {
          for (double const x : xs) {
            sink += f(x);
          }
        }
      });
    };
    double const ours = run([](double x) { return math::sin(x); });
    double const theirs = run([](double x) { return std::sin(x); });
    double const oursCos = run([](double x) { return math::cos(x); });
    double const theirsCos = run([](double x) { return std::cos(x); });
    double const oursAtan = run([](double x) { return math::atan2(x, 1.0 + std::fabs(x) * 0.5); });
    double const theirsAtan = run([](double x) { return std::atan2(x, 1.0 + std::fabs(x) * 0.5); });
    say(std::format("     {}  sin {:>5.1f} ({:>5.1f})   cos {:>5.1f} ({:>5.1f})   atan2 {:>5.1f} ({:>5.1f})", range.name, ours, theirs, oursCos, theirsCos, oursAtan, theirsAtan));
  }
  // Kepler.
  for (double const e : {0.0167, 0.2, 0.6, 0.9}) {
    std::vector<double> ms(count);
    for (double &m : ms) {
      m = (stream.nextDouble() * 2.0 - 1.0) * pi;
    }
    double const ns = nanosecondsPer(count * 100, [&] {
      for (int r = 0; r < 100; ++r) {
        for (double const m : ms) {
          sink += universe::solveKepler(m, e);
        }
      }
    });
    say(std::format("   solveKepler, e = {:<6} {:>6.1f} ns ({} Newton steps)", e, ns, universe::keplerIterations));
  }
  if (sink == 12345.678) {
    say("");
  }
}

// ---- Main ---------------------------------------------------------------------------------------------------------------------

std::optional<std::int64_t> parseNumber(std::string_view text) {
  std::int64_t value = 0;
  double asDouble = 0.0;
  auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error == std::errc() && end == text.data() + text.size()) {
    return value;
  }
  auto [end2, error2] = std::from_chars(text.data(), text.data() + text.size(), asDouble);
  if (error2 == std::errc() && end2 == text.data() + text.size() && asDouble >= 0.0 && asDouble < 9.0e18) {
    return static_cast<std::int64_t>(asDouble);
  }
  return std::nullopt;
}

} // namespace

int main(int argc, char **argv) {
  std::size_t points = 1'000'000;
  std::size_t distances = 1000;
  std::size_t moments = 8;
  std::int64_t steps = 1'000'000'000;
  bool timing = true;
  bool sizesGiven = false;
  for (int i = 1; i < argc; ++i) {
    std::string_view const arg = argv[i];
    auto value = [&]() -> std::optional<std::int64_t> {
      if (i + 1 >= argc) {
        return std::nullopt;
      }
      return parseNumber(argv[++i]);
    };
    if (arg == "--check") {
      checking = true;
      timing = false;
    } else if (arg == "--no-timing") {
      timing = false;
    } else if (arg == "--points" || arg == "--distances" || arg == "--moments" || arg == "--steps") {
      auto const v = value();
      if (!v || *v <= 0) {
        std::cerr << "error: " << arg << " needs a positive number\n";
        return 2;
      }
      sizesGiven = true;
      if (arg == "--points") {
        points = static_cast<std::size_t>(*v);
      } else if (arg == "--distances") {
        distances = static_cast<std::size_t>(std::max<std::int64_t>(2, *v));
      } else if (arg == "--moments") {
        moments = static_cast<std::size_t>(*v);
      } else {
        steps = *v;
      }
    } else {
      std::cerr << "error: unknown option " << arg << "\n";
      return 2;
    }
  }
  if (checking && !sizesGiven) {
    points = 20'000;
    distances = 400;
    moments = 3;
    steps = 20'000'000;
  }

  auto const start = Clock::now();
  roundTrip(points);
  flight(distances, moments);
  clockDrift(steps);
  positionDrift(steps);
  if (timing) {
    costs();
  }
  say(std::format("\n(done in {:.1f} s{})", secondsSince(start), checking ? (failed ? "; a condition FAILED" : "; every condition holds") : ""));
  return failed ? 1 : 0;
}
