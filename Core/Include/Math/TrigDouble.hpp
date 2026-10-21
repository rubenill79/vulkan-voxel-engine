#pragma once

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>

#include "Assert/Assert.hpp"
#include "Math/DoubleDouble.hpp"
#include "Math/Exact.hpp"
#include "Math/Trig.hpp"

namespace math {

/*
 * `sin`, `cos`, `sincos` and `atan2` of a `double`: the same bits on every machine, within 1 ULP, **not correctly
 * rounded** (Docs/adr/008-numeric-model-frames-and-time.md, decision 5). The `float` functions of `Trig.hpp` are correctly
 * rounded because a `double` is there to compute them in; a `double` has nothing wider, so these keep the pieces that matter
 * in double-double (`DoubleDouble.hpp`) and round once at the end. The measured error against a reference made in
 * double-double is 0.76 ULP at worst for `sin` and `cos` and 0.54 for `atan2`, and the tests hold them to 1.
 *
 * Made like the rest of the math layer: only `+ - * /`, `sqrt` and integer arithmetic in a fixed order, no fused
 * multiply-add (the build passes -ffp-contract=off), none of the C library's functions.
 *
 * `sin` and `cos` take **every finite double**. An argument above pi/4 is reduced by Payne and Hanek's method as the
 * `float` ones are: the 53-bit mantissa times the digits of 2/pi that matter for its exponent (a table of 1,280 bits; the
 * largest double needs 1,163 of them), in integers, so nothing is rounded until the remainder is a double-double between
 * -pi/4 and pi/4, and a double that lies very near a multiple of pi/2 (the nearest of all, 6381956970095103 * 2^797, is
 * 4.7e-19 away) still gives a result with its digits right. An infinity or a NaN gives NaN.
 *
 * `atan2` follows the C rules for zeros, infinities and NaN, as the `float` one does.
 */

namespace detail {

inline constexpr double quietNanDouble = std::numeric_limits<double>::quiet_NaN();
inline constexpr double infinityDouble = std::numeric_limits<double>::infinity();

/** @brief pi/2 and pi as double-doubles: the low halves are what `halfPi` and `pi` leave out. */
inline constexpr double halfPiLow = 0x1.1a62633145c07p-54;
inline constexpr double piLow = 0x1.1a62633145c07p-53;

/** @brief atan(1/2) and atan(1) as double-doubles (the breakpoints of the arctangent's argument reduction). */
inline constexpr double atanHalfHigh = 0x1.dac670561bb4fp-2;
inline constexpr double atanHalfLow = 0x1.a2b7f222f65e2p-56;
inline constexpr double atanOneLow = 0x1.1a62633145c07p-55; // (atan(1) is quarterPi)

/** @brief 2/pi in binary, 1,280 bits: the digits after the point, 32 to a word. The first nine words are `twoOverPi`'s. */
inline constexpr std::uint32_t twoOverPiWide[40] = {
    0xA2F9836Eu, 0x4E441529u, 0xFC2757D1u, 0xF534DDC0u, 0xDB629599u, 0x3C439041u, 0xFE5163ABu, 0xDEBBC561u,
    0xB7246E3Au, 0x424DD2E0u, 0x06492EEAu, 0x09D1921Cu, 0xFE1DEB1Cu, 0xB129A73Eu, 0xE88235F5u, 0x2EBB4484u,
    0xE99C7026u, 0xB45F7E41u, 0x3991D639u, 0x835339F4u, 0x9C845F8Bu, 0xBDF9283Bu, 0x1FF897FFu, 0xDE05980Fu,
    0xEF2F118Bu, 0x5A0A6D1Fu, 0x6D367ECFu, 0x27CB09B7u, 0x4F463F66u, 0x9E5FEA2Du, 0x7527BAC7u, 0xEBE5F17Bu,
    0x3D0739F7u, 0x8A5292EAu, 0x6BFB5FB1u, 0x1F8D5D08u, 0x56033046u, 0xFC7B6BABu, 0xF0CFBC20u, 0x9AF4361Du,
};

/** @brief The 32 digits of 2/pi from digit `first` on (the first one after the point is digit 1); digits before it are 0. */
inline std::uint32_t twoOverPiWideDigits(int first) noexcept {
  if (first <= 0) {
    return first > -31 ? twoOverPiWide[0] >> (1 - first) : 0u;
  }
  std::size_t const word = static_cast<std::size_t>(first - 1) / 32;
  unsigned const shift = static_cast<unsigned>(first - 1) % 32;
  ENGINE_ASSERT(word + 1 < std::size(twoOverPiWide), "the digits of 2/pi run out");
  return shift == 0 ? twoOverPiWide[word] : (twoOverPiWide[word] << shift) | (twoOverPiWide[word + 1] >> (32 - shift));
}

/** @brief A double's argument cut into quarter turns: `value = (4n + quadrant) * pi/2 + (hi + lo)`, |hi| up to pi/4. */
struct ReducedDouble {
  unsigned quadrant;
  double hi;
  double lo;
};

// A 128-bit unsigned integer, for the one product of a 53-bit mantissa and a 32-bit word that the reduction needs a lot of.
__extension__ typedef unsigned __int128 UInt128;

/**
 * @brief The quarter turns of a double above pi/4, exactly.
 *
 * With the double as `m * 2^e` (m a whole number under 2^53), `m * 2^e * 2/pi` is wanted modulo 4: its whole part (the
 * quadrant, after rounding to the nearest) and its fraction. The digits of 2/pi that weigh 4 or more add multiples of 4
 * and are left out; the 192 that start at the weight 2 are multiplied by `m` in 32-bit pieces. The fraction is then known to
 * 2^-137 and is never smaller than 2^-61.5 (the worst double), so its first 64 significant bits are right; they are
 * multiplied by pi/2 in double-double.
 */
inline ReducedDouble reduceByQuarterTurns(double magnitude) noexcept {
  std::uint64_t const bits = std::bit_cast<std::uint64_t>(magnitude);
  std::uint32_t const exponentBits = static_cast<std::uint32_t>(bits >> 52);
  ENGINE_ASSERT(exponentBits != 0 && exponentBits != 2047, "the reduction takes a normal double");
  std::uint64_t const mantissa = (bits & 0xfffffffffffffull) | 0x10000000000000ull;
  int const exponent = static_cast<int>(exponentBits) - 1075;

  std::uint32_t product[6]; // the low 192 bits of mantissa * digits: x * 2/pi modulo 4, with 190 bits after the point
  UInt128 carry = 0;
  for (int i = 5; i >= 0; --i) {
    UInt128 const part = static_cast<UInt128>(mantissa) * twoOverPiWideDigits(exponent - 1 + 32 * i) + carry;
    product[i] = static_cast<std::uint32_t>(part);
    carry = part >> 32;
  }

  unsigned quadrant = product[0] >> 30;
  bool const roundUp = ((product[0] >> 29) & 1u) != 0; // the fraction is half or more: the next quarter turn is nearer
  product[0] &= 0x3fffffffu;
  if (roundUp) {
    quadrant = (quadrant + 1) & 3u;
    std::uint64_t add = 1; // 2^190 minus the fraction: the distance to the next quarter turn
    for (int i = 5; i >= 0; --i) {
      std::uint64_t const part = static_cast<std::uint64_t>(~product[i]) + add;
      product[i] = static_cast<std::uint32_t>(part);
      add = part >> 32;
    }
    product[0] &= 0x3fffffffu;
  }

  // The first set bit of the fraction: in the first two words for every double (the worst, 6381956970095103 * 2^797, has
  // 63 zero bits counting the two of the quadrant), so the 64 significant bits lie in the first four words.
  std::size_t word = 0;
  while (word < 4 && product[word] == 0) {
    ++word;
  }
  ENGINE_ASSERT(product[word] != 0, "a double is never within 2^-100 of a whole number of quarter turns");
  int const shift = std::countl_zero(product[word]);
  int const leadingZeros = static_cast<int>(32 * word) + shift;
  std::uint64_t const top = (static_cast<std::uint64_t>(product[word]) << 32) | product[word + 1];
  std::uint64_t const significant = shift == 0 ? top : (top << shift) | (product[word + 2] >> (32 - shift));

  // The fraction as two doubles (its top 53 bits and the 11 below them, both exact), times pi/2 in double-double.
  double const scale = powerOfTwo(-62 - leadingZeros);
  double const fractionHigh = static_cast<double>(significant & ~std::uint64_t{0x7ff}) * scale;
  double const fractionLow = static_cast<double>(significant & 0x7ff) * scale;
  DoubleDouble const exact = twoProduct(fractionHigh, halfPi);
  DoubleDouble const r = fastTwoSum(exact.hi, exact.lo + (fractionHigh * halfPiLow + fractionLow * halfPi));
  return roundUp ? ReducedDouble{quadrant, -r.hi, -r.lo} : ReducedDouble{quadrant, r.hi, r.lo};
}

/**
 * @brief sin(r + y) for |r| up to pi/4 and a correction y no larger than half a unit in the last place of r: the series
 * of `sinKernel`, with `y * cos r` (cos r to a few digits is enough, y being 2^-53 of r) added before the one rounding.
 */
inline double sinKernelCorrected(double r, double y) noexcept {
  double const z = r * r;
  return r + ((r * z) * sinSeries(z) + y * (1.0 - 0.5 * z));
}

/**
 * @brief cos(r + y), the same: `1 - z/2` is split into its rounded value and the exact error of that rounding (Sterbenz:
 * for z up to 0.62 the subtractions are exact), and everything small is added before the one rounding.
 */
inline double cosKernelCorrected(double r, double y) noexcept {
  double const z = r * r;
  double const w = 1.0 - 0.5 * z;
  double const wLow = (1.0 - w) - 0.5 * z;
  return w + (wLow + ((z * z) * cosSeries(z) - r * y));
}

/** @brief sin of an argument cut into quarter turns. */
inline double sinOfReduced(ReducedDouble const &reduced) noexcept {
  switch (reduced.quadrant) {
  case 0:
    return sinKernelCorrected(reduced.hi, reduced.lo);
  case 1:
    return cosKernelCorrected(reduced.hi, reduced.lo);
  case 2:
    return -sinKernelCorrected(reduced.hi, reduced.lo);
  default:
    return -cosKernelCorrected(reduced.hi, reduced.lo);
  }
}

/** @brief cos of the same. */
inline double cosOfReduced(ReducedDouble const &reduced) noexcept {
  switch (reduced.quadrant) {
  case 0:
    return cosKernelCorrected(reduced.hi, reduced.lo);
  case 1:
    return -sinKernelCorrected(reduced.hi, reduced.lo);
  case 2:
    return -cosKernelCorrected(reduced.hi, reduced.lo);
  default:
    return sinKernelCorrected(reduced.hi, reduced.lo);
  }
}

/**
 * @brief atan q for a ratio q between 0 and 1, as a double-double (about 2^-58 off).
 *
 * The argument is brought under 1/4 by a breakpoint, atan q = atan c + atan((q - c) / (1 + q c)) with c = 0, 1/2 or 1 (the
 * constants atan c are held in two doubles); the reduced argument is a double-double quotient, so its error is far below
 * what the rounding of the answer allows, and the Taylor series to the 31st power (the next term is 1e-21 of the answer)
 * is kept as a main term and a small correction, never rounded together with `atan c`.
 */
inline DoubleDouble atanOfRatio(DoubleDouble q) noexcept {
  double c = 0.0;
  DoubleDouble atanC{0.0, 0.0};
  if (q.hi >= 0.75) {
    c = 1.0;
    atanC = {quarterPi, atanOneLow};
  } else if (q.hi >= 0.25) {
    c = 0.5;
    atanC = {atanHalfHigh, atanHalfLow};
  }
  DoubleDouble const x = c == 0.0 ? q : (q - c) / ((q * c) + 1.0);
  double const z = x.hi * x.hi;
  double p = -0x1.0842108421084p-5; // -1/31
  p = p * z + 0x1.1a7b9611a7b96p-5; // +1/29
  p = p * z + -0x1.2f684bda12f68p-5; // -1/27
  p = p * z + 0x1.47ae147ae147bp-5; // +1/25
  p = p * z + -0x1.642c8590b2164p-5; // -1/23
  p = p * z + 0x1.8618618618618p-5; // +1/21
  p = p * z + -0x1.af286bca1af28p-5; // -1/19
  p = p * z + 0x1.e1e1e1e1e1e1ep-5; // +1/17
  p = p * z + -0x1.1111111111111p-4; // -1/15
  p = p * z + 0x1.3b13b13b13b14p-4; // +1/13
  p = p * z + -0x1.745d1745d1746p-4; // -1/11
  p = p * z + 0x1.c71c71c71c71cp-4; // +1/9
  p = p * z + -0x1.2492492492492p-3; // -1/7
  p = p * z + 0x1.999999999999ap-3; // +1/5
  p = p * z + -0x1.5555555555555p-2; // -1/3
  double const correction = x.lo + (x.hi * z) * p;
  DoubleDouble const sum = twoSum(atanC.hi, x.hi);
  return fastTwoSum(sum.hi, sum.lo + (atanC.lo + correction));
}

} // namespace detail

/** @brief The sine of an angle in radians: every finite double, within 1 ULP (0.76 measured). */
inline double sin(double x) noexcept {
  if (!std::isfinite(x)) {
    return detail::quietNanDouble;
  }
  if (x == 0.0) {
    return x; // (the sign of a zero stays: the series below would turn -0 into +0)
  }
  if (std::fabs(x) <= detail::quarterPi) {
    return detail::sinKernel(x);
  }
  double const value = detail::sinOfReduced(detail::reduceByQuarterTurns(std::fabs(x)));
  return x < 0.0 ? -value : value;
}

/** @brief The cosine of an angle in radians: every finite double, within 1 ULP (0.76 measured). */
inline double cos(double x) noexcept {
  if (!std::isfinite(x)) {
    return detail::quietNanDouble;
  }
  if (std::fabs(x) <= detail::quarterPi) {
    return detail::cosKernelCorrected(x, 0.0);
  }
  return detail::cosOfReduced(detail::reduceByQuarterTurns(std::fabs(x)));
}

/** @brief The sine and the cosine of the same angle, with the reduction made once: `sin(x)` and `cos(x)` to the last bit. */
inline void sincos(double x, double &sine, double &cosine) noexcept {
  if (!std::isfinite(x)) {
    sine = detail::quietNanDouble;
    cosine = detail::quietNanDouble;
    return;
  }
  if (x == 0.0) {
    sine = x;
    cosine = 1.0;
    return;
  }
  if (std::fabs(x) <= detail::quarterPi) {
    sine = detail::sinKernel(x);
    cosine = detail::cosKernelCorrected(x, 0.0);
    return;
  }
  detail::ReducedDouble const reduced = detail::reduceByQuarterTurns(std::fabs(x));
  double const s = detail::sinOfReduced(reduced);
  sine = x < 0.0 ? -s : s;
  cosine = detail::cosOfReduced(reduced);
}

/**
 * @brief The angle of the point (x, y) from the positive x axis, in radians, from -pi to pi, within 1 ULP (0.54 measured).
 *
 * The C rules: the sign of a zero counts (`atan2(+0, -0)` is pi, `atan2(-0, -0)` is -pi), an infinity is the limit of a
 * large coordinate (`atan2(inf, inf)` is pi/4), and a NaN gives NaN.
 */
inline double atan2(double y, double x) noexcept {
  if (x != x || y != y) {
    return detail::quietNanDouble;
  }
  bool const yNegative = (std::bit_cast<std::uint64_t>(y) >> 63) != 0;
  bool const xNegative = (std::bit_cast<std::uint64_t>(x) >> 63) != 0;
  double ay = std::fabs(y);
  double ax = std::fabs(x);
  double angle;
  if (ay == 0.0) {
    angle = xNegative ? detail::pi : 0.0;
  } else if (ax == 0.0) {
    angle = detail::halfPi;
  } else if (ay == detail::infinityDouble) {
    angle = ax == detail::infinityDouble ? (xNegative ? detail::threeQuarterPi : detail::quarterPi) : detail::halfPi;
  } else if (ax == detail::infinityDouble) {
    angle = xNegative ? detail::pi : 0.0;
  } else {
    // A common scale does not change the angle; the products of the double-double quotient need room.
    double const largest = ay > ax ? ay : ax;
    if (largest > 0x1p+900) {
      ay *= 0x1p-200;
      ax *= 0x1p-200;
    } else if (largest < 0x1p-900) {
      ay *= 0x1p+200;
      ax *= 0x1p+200;
    }
    bool const steep = ay > ax;
    DoubleDouble value = detail::atanOfRatio(steep ? divide(ax, ay) : divide(ay, ax));
    if (steep) {
      value = DoubleDouble{detail::halfPi, detail::halfPiLow} - value;
    }
    if (xNegative) {
      value = DoubleDouble{detail::pi, detail::piLow} - value;
    }
    angle = value.hi;
  }
  return yNegative ? -angle : angle;
}

} // namespace math
