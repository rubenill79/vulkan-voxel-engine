#pragma once

#include <cmath>

#include <glm/glm.hpp>

#include "Math/TrigDouble.hpp"
#include "Universe/Clock.hpp"

namespace universe {

/*
 * A body on a Kepler orbit: its place is a function of the clock and of six numbers, so jumping a century costs the same as
 * a frame and a save holds the clock and not the bodies (Docs/adr/008-numeric-model-frames-and-time.md, decisions 2 and 4).
 * The solution of Kepler's equation uses a fixed number of Newton steps and `math::sincos`, so it is the same on every
 * machine and takes the same time for every orbit.
 */

/** @brief The elements of an elliptic orbit (the angles in radians, the lengths in meters). */
struct OrbitElements {
  double semiMajorAxis = 1.0e9;         // a > 0
  double eccentricity = 0.0;            // 0 <= e <= 0.99 (above that 8 Newton steps are not enough: 2e-3 rad at 0.999)
  double inclination = 0.0;             // of the orbit's plane to the parent's x-y plane
  double longitudeOfAscendingNode = 0.0;
  double argumentOfPeriapsis = 0.0;
  double meanAnomalyAtEpoch = 0.0;      // at the start of the clock
  Duration period{86'400 * ticksPerSecond}; // of one revolution, in ticks: the phase is `ticks mod period`, in integers
};

/** @brief The unit vectors toward the periapsis and a quarter turn ahead of it in the orbit's plane, in the parent's axes. */
struct OrbitBasis {
  glm::dvec3 periapsis{1.0, 0.0, 0.0};
  glm::dvec3 ahead{0.0, 1.0, 0.0};
};

/**
 * @brief The number of Newton steps of `solveKepler`. Measured against a double-double solution over 4,000 values of M at each
 * e: with Danby's starting guess 8 steps leave 4e-16 rad (an ULP of an angle near pi) up to e = 0.95 and 7e-16 at 0.99;
 * 7 leave 3e-8 at 0.99 and 6 leave 2e-4.
 */
inline constexpr int keplerIterations = 8;

/** @brief The basis of an orbit's plane: the rotation by the argument of periapsis, the inclination and the node, in turn. */
inline OrbitBasis orbitBasis(OrbitElements const &elements) noexcept {
  double sinNode = 0.0;
  double cosNode = 0.0;
  double sinPeriapsis = 0.0;
  double cosPeriapsis = 0.0;
  double sinInclination = 0.0;
  double cosInclination = 0.0;
  math::sincos(elements.longitudeOfAscendingNode, sinNode, cosNode);
  math::sincos(elements.argumentOfPeriapsis, sinPeriapsis, cosPeriapsis);
  math::sincos(elements.inclination, sinInclination, cosInclination);
  OrbitBasis basis;
  basis.periapsis = {cosNode * cosPeriapsis - sinNode * sinPeriapsis * cosInclination,
                     sinNode * cosPeriapsis + cosNode * sinPeriapsis * cosInclination, sinPeriapsis * sinInclination};
  basis.ahead = {-cosNode * sinPeriapsis - sinNode * cosPeriapsis * cosInclination,
                 -sinNode * sinPeriapsis + cosNode * cosPeriapsis * cosInclination, cosPeriapsis * sinInclination};
  return basis;
}

/**
 * @brief The eccentric anomaly E of Kepler's equation `E - e sin E = M`, for the mean anomaly M reduced to -pi..pi.
 *
 * Newton's method from Danby's starting guess `M + 0.85 e sign(sin M)`, a fixed `keplerIterations` of steps and no test of
 * convergence. The returned E belongs to the reduced M (E for M plus a whole number of turns is E plus the same turns),
 * which is all that its sine and cosine need. The equation is ill-conditioned near the periapsis of a very eccentric orbit:
 * the error of E is about the rounding error of a double over `1 - e cos E`.
 */
inline double solveKepler(double meanAnomaly, double eccentricity) noexcept {
  constexpr double twoPi = 2.0 * math::detail::pi;
  double const m = meanAnomaly - twoPi * std::floor(meanAnomaly * (1.0 / twoPi) + 0.5);
  double anomaly = m + 0.85 * eccentricity * (math::sin(m) < 0.0 ? -1.0 : 1.0);
  for (int i = 0; i < keplerIterations; ++i) {
    double sine = 0.0;
    double cosine = 0.0;
    math::sincos(anomaly, sine, cosine);
    anomaly -= (anomaly - eccentricity * sine - m) / (1.0 - eccentricity * cosine);
  }
  return anomaly;
}

/** @brief Where the body is in its orbit's parent at `time`, in meters from the focus (the parent's origin). */
inline glm::dvec3 orbitPosition(OrbitElements const &elements, OrbitBasis const &basis, Time time) noexcept {
  constexpr double twoPi = 2.0 * math::detail::pi;
  double const meanAnomaly = elements.meanAnomalyAtEpoch + twoPi * phaseOf(time, elements.period);
  double const anomaly = solveKepler(meanAnomaly, elements.eccentricity);
  double sine = 0.0;
  double cosine = 0.0;
  math::sincos(anomaly, sine, cosine);
  double const e = elements.eccentricity;
  double const x = elements.semiMajorAxis * (cosine - e);
  double const y = elements.semiMajorAxis * std::sqrt((1.0 - e) * (1.0 + e)) * sine;
  return basis.periapsis * x + basis.ahead * y;
}

} // namespace universe
