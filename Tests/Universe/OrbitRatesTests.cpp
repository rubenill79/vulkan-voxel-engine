// The slow change of an orbit's elements (Docs/adr/023-sol-against-the-ephemeris.md): `OrbitRates`, `elementsAt`, the frame tree that evaluates an orbit with rates, their
// conversion from the units of a file and their carriage through a system document. The reference for the positions is written apart from the engine: a circular orbit has a
// closed form in `std::cos` and `std::sin`, an orbit at its periapsis has a distance of `a (1 - e)`, and a frame with rates is held against the same orbit made fixed at the
// elements it has at that time. Tests may use the C library's functions; the engine's code does not.

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include <doctest/doctest.h>

#include "Universe/Bodies.hpp"
#include "Universe/Clock.hpp"
#include "Universe/FrameData.hpp"
#include "Universe/Frames.hpp"
#include "Universe/Kepler.hpp"

namespace {

using universe::OrbitElements;
using universe::OrbitRates;
using universe::Time;

constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double degrees = pi / 180.0;
constexpr double century = 36'525.0 * 86'400.0; // seconds

std::uint64_t bitsOf(double value) { return std::bit_cast<std::uint64_t>(value); }

Time timeAtSeconds(double seconds) { return Time{universe::durationFromSeconds(seconds).ticks}; }

/** A circular orbit in the x-y plane with a period of a thousand seconds: the simplest one with a closed form. */
OrbitElements circle() {
  OrbitElements e;
  e.semiMajorAxis = 1.0e9;
  e.eccentricity = 0.0;
  e.inclination = 0.0;
  e.longitudeOfAscendingNode = 0.0;
  e.argumentOfPeriapsis = 0.0;
  e.meanAnomalyAtEpoch = 0.0;
  e.period = universe::durationFromSeconds(1000.0);
  return e;
}

OrbitElements eccentric() {
  OrbitElements e;
  e.semiMajorAxis = 1.496e11;
  e.eccentricity = 0.0167;
  e.inclination = 0.4;
  e.longitudeOfAscendingNode = 1.1;
  e.argumentOfPeriapsis = 2.2;
  e.meanAnomalyAtEpoch = 3.3;
  e.period = universe::durationFromSeconds(3.15576e7);
  return e;
}

bool sameBits(OrbitElements const &a, OrbitElements const &b) {
  return bitsOf(a.semiMajorAxis) == bitsOf(b.semiMajorAxis) && bitsOf(a.eccentricity) == bitsOf(b.eccentricity) && bitsOf(a.inclination) == bitsOf(b.inclination) &&
         bitsOf(a.longitudeOfAscendingNode) == bitsOf(b.longitudeOfAscendingNode) && bitsOf(a.argumentOfPeriapsis) == bitsOf(b.argumentOfPeriapsis) &&
         bitsOf(a.meanAnomalyAtEpoch) == bitsOf(b.meanAnomalyAtEpoch) && a.period.ticks == b.period.ticks;
}

/** A tree of a root and one orbiting frame, and the position of that frame at `time`. */
glm::dvec3 positionOnTree(OrbitElements const &elements, Time time) {
  universe::FrameTree tree;
  universe::FrameId const root = tree.add({});
  universe::FrameDesc desc;
  desc.parent = root;
  desc.motion = universe::Motion::Orbit;
  desc.orbit = elements;
  universe::FrameId const id = tree.add(desc);
  REQUIRE(id != universe::noFrame);
  return tree.worldPose(id, time).position;
}

double lengthOf(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/** The orbit's phase from the integer ticks, the way the engine takes it but written here (a floor modulus), so that the tick that `durationFromSeconds` rounds to is the same on both sides. */
double phaseOfTicks(std::int64_t ticks, std::int64_t period) {
  std::int64_t remainder = ticks % period;
  if (remainder < 0) {
    remainder += period;
  }
  return static_cast<double>(remainder) / static_cast<double>(period);
}

double centuriesOfTicks(std::int64_t ticks) { return static_cast<double>(ticks) / universe::ticksPerJulianCentury; }

} // namespace

TEST_CASE("an_orbit_with_no_rates_has_the_very_elements_it_was_given_at_any_time") {
  OrbitElements const given = eccentric();
  CHECK_FALSE(universe::hasRates(given.rates));
  for (std::int64_t const ticks : {std::int64_t{0}, std::int64_t{1}, std::int64_t{-1}, std::int64_t{1} << 50, -(std::int64_t{1} << 50), std::numeric_limits<std::int64_t>::max()}) {
    CAPTURE(ticks);
    CHECK(sameBits(universe::elementsAt(given, Time{ticks}), given));
  }
  // A negative zero is no rate, and it must not make the tree build a basis at each evaluation (the stored one gives the same bits).
  OrbitElements negativeZero = given;
  negativeZero.rates = {-0.0, -0.0, -0.0, -0.0, -0.0};
  CHECK_FALSE(universe::hasRates(negativeZero.rates));
  CHECK(sameBits(universe::elementsAt(negativeZero, Time{123'456'789}), negativeZero));
}

TEST_CASE("each_rate_alone_is_a_rate_and_moves_only_its_own_element") {
  OrbitElements base = eccentric();
  double const rate = 0.01;
  Time const t = timeAtSeconds(2.0 * century);
  auto moved = [&](auto setRate) {
    OrbitElements e = base;
    setRate(e.rates);
    CHECK(universe::hasRates(e.rates));
    return universe::elementsAt(e, t);
  };
  OrbitElements const a = moved([&](OrbitRates &r) { r.semiMajorAxis = rate * base.semiMajorAxis; });
  CHECK(a.semiMajorAxis == doctest::Approx(base.semiMajorAxis * 1.02).epsilon(1e-12));
  CHECK(a.eccentricity == base.eccentricity);
  CHECK(a.inclination == base.inclination);
  CHECK(a.longitudeOfAscendingNode == base.longitudeOfAscendingNode);
  CHECK(a.argumentOfPeriapsis == base.argumentOfPeriapsis);

  OrbitElements const e = moved([&](OrbitRates &r) { r.eccentricity = 0.001; });
  CHECK(e.eccentricity == doctest::Approx(base.eccentricity + 0.002).epsilon(1e-12));
  CHECK(e.semiMajorAxis == base.semiMajorAxis);

  OrbitElements const i = moved([&](OrbitRates &r) { r.inclination = rate; });
  CHECK(i.inclination == doctest::Approx(base.inclination + 0.02).epsilon(1e-12));
  CHECK(i.eccentricity == base.eccentricity);

  OrbitElements const node = moved([&](OrbitRates &r) { r.longitudeOfAscendingNode = -rate; });
  CHECK(node.longitudeOfAscendingNode == doctest::Approx(base.longitudeOfAscendingNode - 0.02).epsilon(1e-12));
  CHECK(node.argumentOfPeriapsis == base.argumentOfPeriapsis);

  OrbitElements const peri = moved([&](OrbitRates &r) { r.argumentOfPeriapsis = 2.0 * rate; });
  CHECK(peri.argumentOfPeriapsis == doctest::Approx(base.argumentOfPeriapsis + 0.04).epsilon(1e-12));
  CHECK(peri.longitudeOfAscendingNode == base.longitudeOfAscendingNode);

  // The mean anomaly at the epoch and the period are not moved by anything: the period is the mean anomaly's own rate.
  for (OrbitElements const &m : {a, e, i, node, peri}) {
    CHECK(m.meanAnomalyAtEpoch == base.meanAnomalyAtEpoch);
    CHECK(m.period.ticks == base.period.ticks);
  }
}

TEST_CASE("the_elements_are_linear_in_the_clock_and_a_century_is_36525_days_of_the_clock") {
  OrbitElements given = eccentric();
  given.rates = {2.0e3, 1.0e-4, 3.0e-3, -5.0e-3, 7.0e-3};
  CHECK(universe::ticksPerJulianCentury == doctest::Approx(36'525.0 * 86'400.0 * 1048576.0).epsilon(1e-15));
  for (double const centuries : {-1.0, -0.25, 0.0, 0.5, 1.0, 3.0}) {
    CAPTURE(centuries);
    OrbitElements const at = universe::elementsAt(given, timeAtSeconds(centuries * century));
    CHECK(at.semiMajorAxis == doctest::Approx(given.semiMajorAxis + given.rates.semiMajorAxis * centuries).epsilon(1e-13));
    CHECK(at.eccentricity == doctest::Approx(given.eccentricity + given.rates.eccentricity * centuries).epsilon(1e-12));
    CHECK(at.inclination == doctest::Approx(given.inclination + given.rates.inclination * centuries).epsilon(1e-12));
    CHECK(at.longitudeOfAscendingNode == doctest::Approx(given.longitudeOfAscendingNode + given.rates.longitudeOfAscendingNode * centuries).epsilon(1e-12));
    CHECK(at.argumentOfPeriapsis == doctest::Approx(given.argumentOfPeriapsis + given.rates.argumentOfPeriapsis * centuries).epsilon(1e-12));
  }
  // At the clock's zero the elements are the given ones, whatever the rates.
  CHECK(sameBits(universe::elementsAt(given, Time{0}), given));
}

TEST_CASE("a_clock_far_from_the_fit_gives_an_orbit_that_can_be_evaluated_not_a_refusal") {
  OrbitElements given = eccentric();
  given.rates = {-1.0e11, 0.5, 0.0, 0.0, 0.0}; // the axis would reach zero in 1.5 centuries and the eccentricity 1 in 2
  for (double const centuries : {10.0, 1.0e3, 1.0e6, -1.0e6}) {
    CAPTURE(centuries);
    OrbitElements const at = universe::elementsAt(given, timeAtSeconds(centuries * century));
    CHECK(at.semiMajorAxis >= given.semiMajorAxis * 1.0e-3);
    CHECK(at.semiMajorAxis > 0.0);
    CHECK(at.eccentricity >= 0.0);
    CHECK(at.eccentricity <= 0.99);
    glm::dvec3 const p = positionOnTree(given, timeAtSeconds(centuries * century));
    CHECK(std::isfinite(p.x));
    CHECK(std::isfinite(p.y));
    CHECK(std::isfinite(p.z));
  }
  // The clamps' edges: an eccentricity that goes negative stops at 0, one that passes 0.99 stops there, and the axis stops at a thousandth of the one at the zero.
  OrbitElements down = eccentric();
  down.rates.eccentricity = -1.0;
  CHECK(universe::elementsAt(down, timeAtSeconds(century)).eccentricity == 0.0);
  OrbitElements up = eccentric();
  up.rates.eccentricity = 1.0;
  CHECK(universe::elementsAt(up, timeAtSeconds(century)).eccentricity == 0.99);
  OrbitElements shrinking = eccentric();
  shrinking.rates.semiMajorAxis = -shrinking.semiMajorAxis;
  CHECK(universe::elementsAt(shrinking, timeAtSeconds(century)).semiMajorAxis == doctest::Approx(shrinking.semiMajorAxis * 1.0e-3).epsilon(1e-12));
  // Just inside the clamps nothing is held.
  up.rates.eccentricity = 0.9;
  CHECK(universe::elementsAt(up, timeAtSeconds(century)).eccentricity == doctest::Approx(0.0167 + 0.9).epsilon(1e-12));
}

TEST_CASE("a_rate_of_the_node_or_of_the_periapsis_turns_a_circular_orbit_about_its_normal_as_the_closed_form_says") {
  for (int which = 0; which < 2; ++which) {
    CAPTURE(which);
    OrbitElements given = circle();
    given.meanAnomalyAtEpoch = 0.7;
    double const rate = 0.3; // radians a century
    (which == 0 ? given.rates.longitudeOfAscendingNode : given.rates.argumentOfPeriapsis) = rate;
    for (double const seconds : {0.0, 123.0, 0.4 * century, -0.9 * century, 2.0 * century + 345.0}) {
      CAPTURE(seconds);
      Time const t = timeAtSeconds(seconds);
      glm::dvec3 const p = positionOnTree(given, t);
      double const mean = 0.7 + 2.0 * pi * phaseOfTicks(t.ticks, given.period.ticks);
      double const angle = rate * centuriesOfTicks(t.ticks) + mean; // node and periapsis lie in the plane when the inclination is 0
      CHECK(p.x == doctest::Approx(given.semiMajorAxis * std::cos(angle)).epsilon(1e-9).scale(given.semiMajorAxis));
      CHECK(p.y == doctest::Approx(given.semiMajorAxis * std::sin(angle)).epsilon(1e-9).scale(given.semiMajorAxis));
      CHECK(std::fabs(p.z) < 1.0e-6);
    }
  }
}

TEST_CASE("a_rate_of_the_inclination_tilts_a_circular_orbit_about_its_node_line") {
  OrbitElements given = circle();
  given.rates.inclination = 0.2; // radians a century
  Time const t = timeAtSeconds(1.5 * century + 250.0); // about a quarter of the period past a whole number of them
  glm::dvec3 const p = positionOnTree(given, t);
  double const inclination = 0.2 * centuriesOfTicks(t.ticks);
  double const mean = 2.0 * pi * phaseOfTicks(t.ticks, given.period.ticks);
  CHECK(p.x == doctest::Approx(given.semiMajorAxis * std::cos(mean)).epsilon(1e-9).scale(given.semiMajorAxis));
  CHECK(p.y == doctest::Approx(given.semiMajorAxis * std::sin(mean) * std::cos(inclination)).epsilon(1e-9).scale(given.semiMajorAxis));
  CHECK(p.z == doctest::Approx(given.semiMajorAxis * std::sin(mean) * std::sin(inclination)).epsilon(1e-9).scale(given.semiMajorAxis));
  CHECK(lengthOf(p) == doctest::Approx(given.semiMajorAxis).epsilon(1e-12));
}

TEST_CASE("rates_of_the_axis_and_of_the_eccentricity_set_the_distance_at_the_periapsis_a_whole_number_of_periods_in") {
  OrbitElements given = circle();
  given.eccentricity = 0.1;
  given.rates.semiMajorAxis = 2.0e8;
  given.rates.eccentricity = 0.02;
  for (std::int64_t const periods : {std::int64_t{0}, std::int64_t{1}, std::int64_t{3'000'000}, std::int64_t{-40'000}}) {
    CAPTURE(periods);
    Time const t{periods * given.period.ticks};
    double const centuries = static_cast<double>(t.ticks) / universe::ticksPerJulianCentury;
    double const a = given.semiMajorAxis + given.rates.semiMajorAxis * centuries;
    double const e = given.eccentricity + given.rates.eccentricity * centuries;
    glm::dvec3 const p = positionOnTree(given, t);
    CHECK(lengthOf(p) == doctest::Approx(a * (1.0 - e)).epsilon(1e-12));
  }
}

TEST_CASE("a_frame_with_rates_is_the_fixed_orbit_made_of_the_elements_it_has_at_that_time_to_the_bit") {
  OrbitElements given = eccentric();
  given.rates = {3.0e3, -2.0e-4, 1.0e-3, -4.0e-2, 6.0e-2};
  for (double const seconds : {0.0, 17.5, 0.1 * century, -0.6 * century, 1.3 * century, 1.0e3 * century}) {
    CAPTURE(seconds);
    Time const t = timeAtSeconds(seconds);
    OrbitElements fixed = universe::elementsAt(given, t);
    fixed.rates = {};
    glm::dvec3 const moving = positionOnTree(given, t);
    glm::dvec3 const held = positionOnTree(fixed, t);
    CHECK(bitsOf(moving.x) == bitsOf(held.x));
    CHECK(bitsOf(moving.y) == bitsOf(held.y));
    CHECK(bitsOf(moving.z) == bitsOf(held.z));
  }
}

TEST_CASE("an_orbit_with_no_rates_gives_the_bits_of_the_orbit_functions_the_tree_always_used") {
  OrbitElements const given = eccentric();
  universe::OrbitBasis const basis = universe::orbitBasis(given);
  for (double const seconds : {0.0, 99.0, 0.5 * century, -3.0 * century}) {
    Time const t = timeAtSeconds(seconds);
    glm::dvec3 const direct = universe::orbitPosition(given, basis, t);
    glm::dvec3 const onTree = positionOnTree(given, t);
    CHECK(bitsOf(direct.x) == bitsOf(onTree.x));
    CHECK(bitsOf(direct.y) == bitsOf(onTree.y));
    CHECK(bitsOf(direct.z) == bitsOf(onTree.z));
  }
}

TEST_CASE("a_file_gives_rates_in_degrees_and_metres_a_century_and_the_tree_has_them_in_radians") {
  universe::FrameEntry root;
  root.name = "root";
  universe::FrameEntry body;
  body.name = "body";
  body.parent = "root";
  body.motion = universe::FrameMotion::Orbit;
  body.orbit.semiMajorAxis = 1.0e10;
  body.orbit.periodSeconds = 5.0e6;
  body.orbit.rates = {1234.5, 0.00025, -0.006, 0.4, -1.5};
  auto const built = universe::buildFrames(std::vector<universe::FrameEntry>{root, body});
  REQUIRE_MESSAGE(built.has_value(), built.error());
  OrbitRates const &r = built->tree.desc(1).orbit.rates;
  CHECK(r.semiMajorAxis == 1234.5);
  CHECK(r.eccentricity == 0.00025);
  CHECK(r.inclination == doctest::Approx(-0.006 * degrees).epsilon(1e-15));
  CHECK(r.longitudeOfAscendingNode == doctest::Approx(0.4 * degrees).epsilon(1e-15));
  CHECK(r.argumentOfPeriapsis == doctest::Approx(-1.5 * degrees).epsilon(1e-15));
  CHECK(universe::hasRates(r));

  // A file with no `rates` has none, and says so in the type's own words.
  universe::FrameEntry plain = body;
  plain.orbit.rates = {};
  auto const fixed = universe::buildFrames(std::vector<universe::FrameEntry>{root, plain});
  REQUIRE(fixed.has_value());
  CHECK_FALSE(universe::hasRates(fixed->tree.desc(1).orbit.rates));
}

// ---- Rates in a system document ----

namespace {

universe::SystemFile twoBodies() {
  universe::SystemFile file;
  universe::BodyEntry sun;
  sun.name = "sun";
  sun.kind = universe::BodyKind::Star;
  sun.radius = 7.0e8;
  sun.gm = 1.3e20;
  sun.luminosity = 3.8e26;
  sun.colour = {10.0f, 8.0f, 4.0f};
  file.bodies.push_back(sun);
  universe::BodyEntry planet;
  planet.name = "p";
  planet.parent = "sun";
  planet.kind = universe::BodyKind::Planet;
  planet.radius = 6.0e6;
  planet.gm = 4.0e14;
  planet.orbit = universe::BodyOrbit{};
  planet.orbit->semiMajorAxis = 1.5e11;
  planet.orbit->eccentricity = 0.1;
  planet.orbit->periodSeconds = 3.2e7;
  file.bodies.push_back(planet);
  return file;
}

std::string refusalOf(universe::SystemFile const &file) {
  auto built = universe::buildSystem(file);
  REQUIRE_MESSAGE(!built.has_value(), "the system is refused");
  return built.error();
}

bool has(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

} // namespace

TEST_CASE("a_bodys_rates_reach_its_frame_unchanged_and_none_is_none") {
  universe::SystemFile file = twoBodies();
  file.bodies[1].orbit->rates = {100.0, 1.0e-5, 0.002, -0.3, 0.45};
  auto const built = universe::buildSystem(file);
  REQUIRE_MESSAGE(built.has_value(), built.error());
  universe::FrameEntry const *frame = nullptr;
  for (universe::FrameEntry const &entry : built->frames) {
    if (entry.name == "p") {
      frame = &entry;
    }
  }
  REQUIRE(frame != nullptr);
  CHECK(frame->orbit.rates.semiMajorAxis == 100.0);
  CHECK(frame->orbit.rates.eccentricity == 1.0e-5);
  CHECK(frame->orbit.rates.inclination == 0.002);
  CHECK(frame->orbit.rates.longitudeOfAscendingNode == -0.3);
  CHECK(frame->orbit.rates.argumentOfPeriapsis == 0.45);
  CHECK(built->warnings.empty()); // the period is given

  universe::SystemFile plain = twoBodies();
  auto const unmoved = universe::buildSystem(plain);
  REQUIRE(unmoved.has_value());
  for (universe::FrameEntry const &entry : unmoved->frames) {
    if (entry.name == "p") {
      CHECK(entry.orbit.rates.semiMajorAxis == 0.0);
      CHECK(entry.orbit.rates.argumentOfPeriapsis == 0.0);
    }
  }
}

TEST_CASE("a_rate_that_is_not_finite_is_refused_with_the_body_and_the_field") {
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  constexpr double infinity = std::numeric_limits<double>::infinity();
  auto refusedWith = [](auto set) {
    universe::SystemFile file = twoBodies();
    set(file.bodies[1].orbit->rates);
    return refusalOf(file);
  };
  CHECK(has(refusedWith([&](universe::OrbitRatesData &r) { r.semiMajorAxis = nan; }), "$.bodies[1] (\"p\").orbit.rates.semiMajorAxis is not finite"));
  CHECK(has(refusedWith([&](universe::OrbitRatesData &r) { r.eccentricity = infinity; }), "orbit.rates.eccentricity is not finite"));
  CHECK(has(refusedWith([&](universe::OrbitRatesData &r) { r.inclination = -infinity; }), "orbit.rates.inclination is not finite"));
  CHECK(has(refusedWith([&](universe::OrbitRatesData &r) { r.longitudeOfAscendingNode = nan; }), "orbit.rates.longitudeOfAscendingNode is not finite"));
  CHECK(has(refusedWith([&](universe::OrbitRatesData &r) { r.argumentOfPeriapsis = infinity; }), "orbit.rates.argumentOfPeriapsis is not finite"));
}

TEST_CASE("a_derived_period_with_a_rate_of_the_periapsis_is_a_warning_and_nothing_else_is") {
  // Kepler's third law gives the sidereal period, and a periapsis that advances makes the period of the mean anomaly another one.
  universe::SystemFile derived = twoBodies();
  derived.bodies[1].orbit->periodSeconds = 0.0;
  derived.bodies[1].orbit->rates.argumentOfPeriapsis = 0.3;
  auto const withRate = universe::buildSystem(derived);
  REQUIRE(withRate.has_value());
  REQUIRE(withRate->warnings.size() == 1);
  CHECK(has(withRate->warnings[0], "$.bodies[1] (\"p\").orbit.periodSeconds"));
  CHECK(has(withRate->warnings[0], "anomalistic"));

  // The period given: no warning. Derived with rates on the other elements only: none either.
  universe::SystemFile given = derived;
  given.bodies[1].orbit->periodSeconds = 3.2e7;
  auto const noWarning = universe::buildSystem(given);
  REQUIRE(noWarning.has_value());
  CHECK(noWarning->warnings.empty());

  universe::SystemFile others = derived;
  others.bodies[1].orbit->rates = {10.0, 1.0e-5, 0.001, 0.2, 0.0};
  auto const quiet = universe::buildSystem(others);
  REQUIRE(quiet.has_value());
  CHECK(quiet->warnings.empty());
}
