#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

/**
 * @file
 * The numbers that follow from a body's numbers (Docs/adr/022-bodies-as-data.md, section D): a surface gravity, an escape speed, a period by Kepler's third law, the light a body
 * receives from its star and the temperature it settles at, and the radius inside which a moon can keep its orbit. Exact operations only (`sqrt` is correctly rounded), so they are
 * the same bits everywhere; none of them feeds anything that is saved, but a test pins them. SI units: metres, seconds, kilograms are never needed because a body is given by its
 * gravitational parameter `gm` in m^3/s^2 (known better than a mass, and what an orbit uses).
 */
namespace universe {

namespace detail {
inline constexpr double bodyPi = 3.14159265358979323846;
} // namespace detail
/** @brief The Stefan-Boltzmann constant, W / (m^2 K^4). */
inline constexpr double stefanBoltzmann = 5.670374419e-8;
/** @brief The astronomical unit, metres (IAU 2012, exact). */
inline constexpr double astronomicalUnit = 1.495978707e11;

/** @brief The acceleration at the surface of a sphere, `gm / r^2`, m/s^2. */
inline double surfaceGravity(double gm, double radius) noexcept { return gm / (radius * radius); }

/** @brief The speed that leaves a sphere's surface for good, `sqrt(2 gm / r)`, m/s. */
inline double escapeSpeed(double gm, double radius) noexcept { return std::sqrt(2.0 * gm / radius); }

/** @brief The period of an orbit of semi-major axis `a` about a mass whose gravitational parameter (the parent's and the body's together) is `gmTotal`: `2 pi sqrt(a^3 / gm)`, seconds. */
inline double orbitalPeriod(double semiMajorAxis, double gmTotal) noexcept { return 2.0 * detail::bodyPi * std::sqrt(semiMajorAxis * semiMajorAxis * semiMajorAxis / gmTotal); }

/** @brief The power a star of `luminosity` watts puts through a square metre at `distance` metres, `L / (4 pi d^2)`, W/m^2 (the Sun's at 1 AU is 1,361). */
inline double solarFlux(double luminosity, double distance) noexcept { return luminosity / (4.0 * detail::bodyPi * distance * distance); }

/** @brief The temperature of a sphere that absorbs `flux` W/m^2 on its cross section less its Bond `albedo` and radiates from the whole of its surface: `(F (1 - A) / (4 sigma))^(1/4)`, kelvin. */
inline double equilibriumTemperature(double flux, double albedo) noexcept { return std::sqrt(std::sqrt(flux * (1.0 - albedo) / (4.0 * stefanBoltzmann))); }

/**
 * @brief The cube root of a finite `x` (zero for zero; a negative `x` is the negative of the root of `-x`), by a start made of integers (the exponent's third, the bits divided by three
 * with the bias put back: within a factor of 1.3 of the root for every normal number) and **200 Newton steps with no test of convergence** (the way Kepler's solver in ADR 008 takes a
 * fixed number: eight steps are enough from that start, and a subnormal one's start is 2^17 off and takes thirty), so the same bits everywhere.
 */
inline double cubeRoot(double x) noexcept {
  if (x == 0.0) {
    return 0.0;
  }
  double const magnitude = x < 0.0 ? -x : x;
  double y = std::bit_cast<double>(std::bit_cast<std::uint64_t>(magnitude) / 3u + std::uint64_t{0x2AA0000000000000});
  for (int step = 0; step < 200; ++step) {
    y = (2.0 * y + magnitude / (y * y)) * (1.0 / 3.0);
  }
  return x < 0.0 ? -y : y;
}

/**
 * @brief The radius of the Hill sphere of a body of gravitational parameter `gm` on an orbit of semi-major axis `a` and eccentricity `e` about a mass `parentGm`: `a (1 - e) cbrt(gm / (3 parentGm))`,
 * metres. A moon that keeps its orbit stays well inside it (a third to a half is the usual bound for a stable one).
 */
inline double hillRadius(double semiMajorAxis, double eccentricity, double gm, double parentGm) noexcept {
  return semiMajorAxis * (1.0 - eccentricity) * cubeRoot(gm / (3.0 * parentGm));
}

} // namespace universe
