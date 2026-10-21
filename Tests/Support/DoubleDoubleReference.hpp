#pragma once

#include <cmath>
#include <cstdint>

#include "Math/DoubleDouble.hpp"

/*
 * The reference that the tests measure the engine's `double` functions against (ADR 008): `sin`, `cos`, `atan2` and the
 * solution of Kepler's equation worked out in double-double, about 105 bits, from series that are summed until the next term
 * is under 1e-40. It is made by other means than the engine's functions (a reduction by four parts of pi/2 in place of
 * Payne and Hanek's, Taylor series summed term by term in place of Horner's polynomials, a Newton iteration on the
 * defining equation in place of a breakpoint table), so that a mistake in one is not repeated in the other. What it shares
 * with the engine is the arithmetic of `DoubleDouble.hpp`, which has tests of its own (`DoubleDoubleTests.cpp`: exactness
 * against 128-bit integers).
 *
 * The reduction takes |x| up to 2^30 (a quarter turn is found by a double times four parts of pi/2, each product exact);
 * beyond that the tests use the values that `Tests/Math/TrigDoubleTests.cpp` pins from an arbitrary-precision program.
 */
namespace reference {

using math::DoubleDouble;

/** @brief pi/2 to 2^-212: four doubles, each the nearest to what the ones before leave over. */
inline constexpr double halfPiParts[4] = {0x1.921fb54442d18p+0, 0x1.1a62633145c07p-54, -0x1.f1976b7ed8fbcp-110, 0x1.4cf98e804177dp-164};

inline DoubleDouble halfPi() { return {halfPiParts[0], halfPiParts[1]}; }
inline DoubleDouble pi() { return {2.0 * halfPiParts[0], 2.0 * halfPiParts[1]}; }

/** @brief sin and cos of |r| up to 0.8, both as double-doubles, by their Taylor series. */
inline void sinCosSmall(DoubleDouble r, DoubleDouble &sine, DoubleDouble &cosine) {
  DoubleDouble const r2 = r * r;
  DoubleDouble term = r; // r^(2k+1) / (2k+1)!
  sine = r;
  for (int k = 1; k < 40; ++k) {
    term = (term * r2) / DoubleDouble{static_cast<double>((2 * k) * (2 * k + 1)), 0.0};
    sine = (k % 2 == 1) ? sine - term : sine + term;
    if (std::fabs(term.hi) < 1e-40) {
      break;
    }
  }
  term = {1.0, 0.0}; // r^(2k) / (2k)!
  cosine = term;
  for (int k = 1; k < 40; ++k) {
    term = (term * r2) / DoubleDouble{static_cast<double>((2 * k - 1) * (2 * k)), 0.0};
    cosine = (k % 2 == 1) ? cosine - term : cosine + term;
    if (std::fabs(term.hi) < 1e-40) {
      break;
    }
  }
}

/** @brief The quarter turn nearest to x and what is left: `x = n * pi/2 + r`, for |x| up to 2^30. */
inline DoubleDouble reduce(double x, std::int64_t &quarterTurns) {
  double const n = std::floor(x * 0.6366197723675814 + 0.5);
  quarterTurns = static_cast<std::int64_t>(n);
  DoubleDouble r{x, 0.0};
  for (double part : halfPiParts) {
    r = r - math::twoProduct(n, part);
  }
  return r;
}

/** @brief sin and cos of any double-double angle whose reduction `reduce` can take (|x| up to 2^30). */
inline void sinCos(DoubleDouble x, DoubleDouble &sine, DoubleDouble &cosine) {
  // x = hi + lo: reduce hi, then fold lo into the remainder.
  std::int64_t n = 0;
  DoubleDouble const r = reduce(x.hi, n) + x.lo;
  DoubleDouble s;
  DoubleDouble c;
  sinCosSmall(r, s, c);
  switch (((n % 4) + 4) % 4) {
  case 0:
    sine = s;
    cosine = c;
    break;
  case 1:
    sine = c;
    cosine = -s;
    break;
  case 2:
    sine = -s;
    cosine = -c;
    break;
  default:
    sine = -c;
    cosine = s;
    break;
  }
}

inline DoubleDouble sin(double x) {
  DoubleDouble s;
  DoubleDouble c;
  sinCos({x, 0.0}, s, c);
  return s;
}

inline DoubleDouble cos(double x) {
  DoubleDouble s;
  DoubleDouble c;
  sinCos({x, 0.0}, s, c);
  return c;
}

/** @brief atan2 of two finite doubles, not both zero: Newton's method on `|x| sin a - |y| cos a = 0`, then the quadrant. */
inline DoubleDouble atan2(double y, double x) {
  double const ay = std::fabs(y);
  double const ax = std::fabs(x);
  // (A scale does not change the angle; it keeps the products of the series in range.)
  double const scale = std::ldexp(1.0, -std::ilogb(ay > ax ? ay : ax));
  double const sy = ay * scale;
  double const sx = ax * scale;
  DoubleDouble a{std::atan2(sy, sx), 0.0}; // (only the starting point: Newton's steps below give the digits)
  for (int i = 0; i < 4; ++i) {
    DoubleDouble s;
    DoubleDouble c;
    sinCos(a, s, c);
    DoubleDouble const f = s * sx - c * sy;
    DoubleDouble const df = c * sx + s * sy;
    a = a - f / df;
  }
  if (std::signbit(x)) {
    a = pi() - a;
  }
  return std::signbit(y) ? -a : a;
}

/** @brief The square root of a non-negative double-double: the double's, corrected by one Newton step in double-double. */
inline DoubleDouble sqrt(DoubleDouble a) {
  if (!(a.hi > 0.0)) {
    return {0.0, 0.0};
  }
  double const s = std::sqrt(a.hi);
  DoubleDouble const remainder = a - DoubleDouble{s, 0.0} * DoubleDouble{s, 0.0};
  return DoubleDouble{s, 0.0} + remainder.hi / (2.0 * s);
}

/** @brief The size of the unit in the last place at a double-double's value (the gap between the doubles around it). */
inline double ulp(DoubleDouble value) {
  double const magnitude = std::fabs(value.hi);
  return std::nextafter(magnitude, HUGE_VAL) - magnitude;
}

/** @brief The distance of `result` from the exact value `value`, in units in the last place of the exact value. */
inline double errorInUlps(double result, DoubleDouble value) {
  return std::fabs((result - value.hi) - value.lo) / ulp(value);
}

} // namespace reference
