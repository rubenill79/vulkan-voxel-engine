#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

#include <doctest/doctest.h>
#include "Math/Random.hpp"
#include "Math/TrigDouble.hpp"
#include "Support/DoubleDoubleReference.hpp"
#include "Universe/Kepler.hpp"

namespace {

constexpr double pi = 0x1.921fb54442d18p+1;
constexpr double twoPi = 2.0 * pi;

// E for M, worked out in double-double by Newton's method from the engine's own answer (four steps: 2^-53 squared).
reference::DoubleDouble keplerReference(double meanAnomaly, double eccentricity) {
  reference::DoubleDouble anomaly{universe::solveKepler(meanAnomaly, eccentricity), 0.0};
  reference::DoubleDouble const e{eccentricity, 0.0};
  for (int i = 0; i < 4; ++i) {
    reference::DoubleDouble sine;
    reference::DoubleDouble cosine;
    reference::sinCos(anomaly, sine, cosine);
    anomaly = anomaly - (anomaly - e * sine - reference::DoubleDouble{meanAnomaly, 0.0}) / (reference::DoubleDouble{1.0, 0.0} - e * cosine);
  }
  return anomaly;
}

std::uint64_t bitsOf(double value) { return std::bit_cast<std::uint64_t>(value); }

} // namespace

TEST_CASE("kepler_solver_is_within_a_few_ulps_of_the_exact_root_for_eccentricities_up_to_0_99") {
  math::Stream stream(61, 1);
  double worst = 0.0;
  for (double const e : {0.0, 1e-6, 0.01, 0.0167, 0.1, 0.3, 0.5, 0.7, 0.9, 0.95, 0.99}) {
    for (int i = 0; i < 2'000; ++i) {
      double const m = i < 8 ? std::array<double, 8>{0.0, 3.1415, -3.1415, 1e-9, -1e-9, 1e-4, 3.14, -3.0}[static_cast<std::size_t>(i)]
                             : (stream.nextDouble() * 2.0 - 1.0) * pi;
      reference::DoubleDouble const exact = keplerReference(m, e);
      double const got = universe::solveKepler(m, e);
      double const error = std::fabs((got - exact.hi) - exact.lo);
      CAPTURE(m);
      CAPTURE(e);
      worst = std::fmax(worst, error);
      CHECK(error < 2e-15); // (an ULP of an angle near pi is 4.4e-16)
    }
  }
  MESSAGE("worst error of the Kepler solver: ", worst, " rad");
}

TEST_CASE("kepler_solver_satisfies_the_equation_it_solves") {
  math::Stream stream(61, 2);
  for (double const e : {0.0, 0.2, 0.6, 0.9}) {
    for (int i = 0; i < 2'000; ++i) {
      double const m = (stream.nextDouble() * 2.0 - 1.0) * pi;
      double const anomaly = universe::solveKepler(m, e);
      reference::DoubleDouble sine;
      reference::DoubleDouble cosine;
      reference::sinCos({anomaly, 0.0}, sine, cosine);
      reference::DoubleDouble const residual = reference::DoubleDouble{anomaly, 0.0} - reference::DoubleDouble{e, 0.0} * sine - reference::DoubleDouble{m, 0.0};
      CAPTURE(m);
      CAPTURE(e);
      CHECK(std::fabs(residual.hi) < 1e-15);
    }
  }
}

TEST_CASE("kepler_solver_reduces_the_mean_anomaly_to_one_turn_and_returns_the_anomaly_of_the_reduced_one") {
  // M and M + 2 pi k give the same position: the sine and cosine of E agree to a few ULPs.
  math::Stream stream(61, 3);
  for (int i = 0; i < 2'000; ++i) {
    double const m = (stream.nextDouble() * 2.0 - 1.0) * pi;
    double const e = stream.nextDouble() * 0.9;
    for (int const turns : {-3, -1, 1, 2, 10}) {
      double const shifted = m + twoPi * turns;
      double const a = universe::solveKepler(m, e);
      double const b = universe::solveKepler(shifted, e);
      CAPTURE(m);
      CAPTURE(e);
      CAPTURE(turns);
      // (The shifted M is rounded: an ULP of 63 is 7e-15, and the equation can multiply it by 1/(1 - e) = 10 at e = 0.9.)
      CHECK(std::fabs(math::sin(a) - math::sin(b)) < 5e-13);
      CHECK(std::fabs(math::cos(a) - math::cos(b)) < 5e-13);
    }
  }
  // At the turn: M = pi is the apoapsis of any orbit (E = pi; the reduction takes it to -pi, a turn away) and M = 0 the periapsis.
  CHECK(universe::solveKepler(0.0, 0.7) == 0.0);
  CHECK(std::fabs(std::fabs(universe::solveKepler(pi, 0.7)) - pi) < 1e-15);
  CHECK(std::fabs(universe::solveKepler(-pi, 0.7) + pi) < 1e-15);
}

TEST_CASE("an_orbit_with_the_default_angles_has_the_periapsis_on_the_x_axis_and_the_plane_of_x_and_y") {
  universe::OrbitElements elements;
  elements.semiMajorAxis = 1000.0;
  elements.eccentricity = 0.5;
  elements.period = universe::Duration{4096};
  universe::OrbitBasis const basis = universe::orbitBasis(elements);
  CHECK(basis.periapsis.x == 1.0);
  CHECK(basis.periapsis.y == 0.0);
  CHECK(basis.periapsis.z == 0.0);
  CHECK(basis.ahead.x == 0.0);
  CHECK(basis.ahead.y == 1.0);
  CHECK(basis.ahead.z == 0.0);
  // The periapsis at the start (M0 = 0): a (1 - e) along x; the apoapsis at half a period: a (1 + e) along minus x.
  glm::dvec3 const periapsis = universe::orbitPosition(elements, basis, universe::Time{0});
  CHECK(periapsis.x == doctest::Approx(500.0).epsilon(1e-15));
  CHECK(periapsis.y == 0.0);
  glm::dvec3 const apoapsis = universe::orbitPosition(elements, basis, universe::Time{2048});
  CHECK(apoapsis.x == doctest::Approx(-1500.0).epsilon(1e-14));
  CHECK(std::fabs(apoapsis.y) < 1e-10);
  CHECK(apoapsis.z == 0.0);
}

TEST_CASE("a_circular_orbit_is_a_circle_traversed_at_a_constant_angular_speed") {
  universe::OrbitElements elements;
  elements.semiMajorAxis = 6.0e6;
  elements.eccentricity = 0.0;
  elements.period = universe::Duration{1 << 20};
  universe::OrbitBasis const basis = universe::orbitBasis(elements);
  for (int i = 0; i < 64; ++i) {
    universe::Time const time{i * (1 << 14)}; // 64 equal steps of a period
    glm::dvec3 const p = universe::orbitPosition(elements, basis, time);
    CAPTURE(i);
    CHECK(std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z) == doctest::Approx(6.0e6).epsilon(1e-14));
    double const angle = twoPi * i / 64.0;
    CHECK(p.x == doctest::Approx(6.0e6 * std::cos(angle)).epsilon(1e-9).scale(6.0e6));
    CHECK(p.y == doctest::Approx(6.0e6 * std::sin(angle)).epsilon(1e-9).scale(6.0e6));
  }
}

TEST_CASE("an_eccentric_orbit_has_the_radius_and_the_true_anomaly_of_keplers_laws") {
  universe::OrbitElements elements;
  elements.semiMajorAxis = 1.5e11;
  elements.eccentricity = 0.6;
  elements.inclination = 0.3;
  elements.longitudeOfAscendingNode = 1.1;
  elements.argumentOfPeriapsis = 2.0;
  elements.meanAnomalyAtEpoch = 0.7;
  elements.period = universe::Duration{3'000'000'000'000};
  universe::OrbitBasis const basis = universe::orbitBasis(elements);
  math::Stream stream(61, 4);
  for (int i = 0; i < 500; ++i) {
    universe::Time const time{static_cast<std::int64_t>(stream.next() >> 20)};
    glm::dvec3 const p = universe::orbitPosition(elements, basis, time);
    double const radius = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    // The position in the orbit's own plane: along the periapsis and along the quarter turn ahead.
    double const along = p.x * basis.periapsis.x + p.y * basis.periapsis.y + p.z * basis.periapsis.z;
    double const ahead = p.x * basis.ahead.x + p.y * basis.ahead.y + p.z * basis.ahead.z;
    double const e = elements.eccentricity;
    double const trueAnomaly = math::atan2(ahead, along);
    // The conic: r = a (1 - e^2) / (1 + e cos nu).
    CAPTURE(i);
    CHECK(radius == doctest::Approx(elements.semiMajorAxis * (1.0 - e * e) / (1.0 + e * math::cos(trueAnomaly))).epsilon(1e-12));
    // Kepler's equation from the true anomaly: E = 2 atan(sqrt((1 - e)/(1 + e)) tan(nu/2)), M = E - e sin E.
    double const eccentricAnomaly = 2.0 * math::atan2(std::sqrt(1.0 - e) * math::sin(trueAnomaly / 2.0), std::sqrt(1.0 + e) * math::cos(trueAnomaly / 2.0));
    double const meanAnomaly = eccentricAnomaly - e * math::sin(eccentricAnomaly);
    double const expected = elements.meanAnomalyAtEpoch + twoPi * universe::phaseOf(time, elements.period);
    double const difference = std::remainder(meanAnomaly - expected, twoPi);
    CHECK(std::fabs(difference) < 1e-12);
  }
}

TEST_CASE("an_orbit_lies_in_the_plane_that_the_inclination_and_the_node_give") {
  universe::OrbitElements elements;
  elements.semiMajorAxis = 1.0e9;
  elements.eccentricity = 0.3;
  elements.inclination = 0.5;
  elements.longitudeOfAscendingNode = 0.9;
  elements.argumentOfPeriapsis = 1.7;
  elements.period = universe::Duration{1 << 24};
  universe::OrbitBasis const basis = universe::orbitBasis(elements);
  // The normal of the plane: (sin node sin i, -cos node sin i, cos i).
  glm::dvec3 const normal{std::sin(0.9) * std::sin(0.5), -std::cos(0.9) * std::sin(0.5), std::cos(0.5)};
  CHECK(glm::dot(basis.periapsis, normal) == doctest::Approx(0.0).scale(1.0).epsilon(1e-15));
  CHECK(glm::dot(basis.ahead, normal) == doctest::Approx(0.0).scale(1.0).epsilon(1e-15));
  CHECK(glm::dot(basis.periapsis, basis.periapsis) == doctest::Approx(1.0).epsilon(1e-15));
  CHECK(glm::dot(basis.ahead, basis.ahead) == doctest::Approx(1.0).epsilon(1e-15));
  CHECK(glm::dot(basis.periapsis, basis.ahead) == doctest::Approx(0.0).scale(1.0).epsilon(1e-15));
  for (int i = 0; i < 100; ++i) {
    glm::dvec3 const p = universe::orbitPosition(elements, basis, universe::Time{i * 100'000});
    CHECK(glm::dot(p, normal) == doctest::Approx(0.0).scale(1.0e9).epsilon(1e-14));
  }
}

TEST_CASE("an_orbit_gives_the_very_same_bits_a_whole_number_of_periods_later_however_many") {
  universe::OrbitElements elements;
  elements.semiMajorAxis = 1.495978707e11;
  elements.eccentricity = 0.0167;
  elements.inclination = 0.0001;
  elements.longitudeOfAscendingNode = 3.0;
  elements.argumentOfPeriapsis = 1.796;
  elements.meanAnomalyAtEpoch = 6.24;
  elements.period = universe::durationFromSeconds(31'558'149.8);
  universe::OrbitBasis const basis = universe::orbitBasis(elements);
  for (std::int64_t const t : {std::int64_t{0}, std::int64_t{12'345}, std::int64_t{1} << 40, std::int64_t{-777'777}}) {
    glm::dvec3 const here = universe::orbitPosition(elements, basis, universe::Time{t});
    for (std::int64_t const periods : {std::int64_t{1}, std::int64_t{1000}, std::int64_t{100'000}, std::int64_t{-3}}) {
      glm::dvec3 const later = universe::orbitPosition(elements, basis, universe::Time{t + periods * elements.period.ticks});
      CAPTURE(t);
      CAPTURE(periods);
      CHECK(bitsOf(here.x) == bitsOf(later.x));
      CHECK(bitsOf(here.y) == bitsOf(later.y));
      CHECK(bitsOf(here.z) == bitsOf(later.z));
    }
  }
}

TEST_CASE("the_orbit_basis_has_these_bits_on_every_machine") {
  universe::OrbitElements elements;
  elements.longitudeOfAscendingNode = 0.8;
  elements.argumentOfPeriapsis = 2.2;
  elements.inclination = 0.4;
  universe::OrbitBasis const basis = universe::orbitBasis(elements);
  reference::DoubleDouble sinNode;
  reference::DoubleDouble cosNode;
  reference::DoubleDouble sinPeri;
  reference::DoubleDouble cosPeri;
  reference::DoubleDouble sinInc;
  reference::DoubleDouble cosInc;
  reference::sinCos({0.8, 0.0}, sinNode, cosNode);
  reference::sinCos({2.2, 0.0}, sinPeri, cosPeri);
  reference::sinCos({0.4, 0.0}, sinInc, cosInc);
  reference::DoubleDouble const px = cosNode * cosPeri - sinNode * sinPeri * cosInc;
  reference::DoubleDouble const qz = cosPeri * sinInc;
  CHECK(reference::errorInUlps(basis.periapsis.x, px) < 8.0);
  CHECK(reference::errorInUlps(basis.ahead.z, qz) < 8.0);
}
