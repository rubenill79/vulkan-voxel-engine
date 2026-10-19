#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace math {

/*
 * `exp`, `exp2`, `log2`, `log` and `pow` that give the same bits on every machine, because they are made only of the operations
 * that IEEE 754 requires to be correctly rounded (`+ - * /` and `floor`) in a fixed order, with no fused multiply-add
 * (the build passes -ffp-contract=off). The C library's versions are not that: the standard does not ask for correctly
 * rounded results, and two libraries disagree on some inputs (Docs/adr/002-determinism.md has the measurements).
 *
 * Each works in `double` and rounds once to `float` at the end, so the result is the correctly rounded `float` of the
 * exact answer, except for the rare input whose exact answer is within about 1e-13 (relative) of the middle between two
 * floats: there it may be the neighbour. The error is therefore under 0.5001 ULP, which is what the tests hold it to.
 *
 * Subnormal results are rounded correctly. Infinities, NaN and the usual special cases follow the C functions, with one
 * exception: `pow` gives NaN for an infinite argument (finite arguments only).
 */

namespace detail {

// ln 2 in two pieces, `ln2Hi + ln2Lo`, the first with its low 32 bits zero so that `k * ln2Hi` is exact for any k we use.
inline constexpr double ln2Hi = 0x1.62e4200000000p-1;
inline constexpr double ln2Lo = 0x1.fdf473de6af28p-22;
inline constexpr double ln2 = 0x1.62e42fefa39efp-1;
inline constexpr double log2e = 0x1.71547652b82fep+0;
inline constexpr double twoLog2e = 0x1.71547652b82fep+1;
inline constexpr double sqrt2 = 0x1.6a09e667f3bcdp+0;

// 2^128 - 2^103: a double at or above this rounds to infinity as a float (the largest float is 2^128 - 2^104).
inline constexpr double floatOverflow = 340282356779733661637539395458142568448.0;

inline constexpr float quietNan = std::numeric_limits<float>::quiet_NaN();
inline constexpr float infinity = std::numeric_limits<float>::infinity();

/** @brief 2^k as a double, for k from -1022 to 1023, built from its bits. */
inline double powerOfTwo(int k) noexcept {
  return std::bit_cast<double>(static_cast<std::uint64_t>(k + 1023) << 52);
}

/** @brief A double as a float: rounded once, with an overflow that is infinity and not undefined. */
inline float toFloat(double value) noexcept {
  return value >= floatOverflow ? infinity : static_cast<float>(value);
}

/** @brief e^r for |r| up to 0.35: the Taylor series to r^13, which is under 2e-16 off. Horner's form, in this order. */
inline double expSmall(double r) noexcept {
  double p = 0x1.6124613a86d09p-33; // 1/13!
  p = p * r + 0x1.1eed8eff8d898p-29; // 1/12!
  p = p * r + 0x1.ae64567f544e4p-26; // 1/11!
  p = p * r + 0x1.27e4fb7789f5cp-22; // 1/10!
  p = p * r + 0x1.71de3a556c734p-19; // 1/9!
  p = p * r + 0x1.a01a01a01a01ap-16; // 1/8!
  p = p * r + 0x1.a01a01a01a01ap-13; // 1/7!
  p = p * r + 0x1.6c16c16c16c17p-10; // 1/6!
  p = p * r + 0x1.1111111111111p-7;  // 1/5!
  p = p * r + 0x1.5555555555555p-5;  // 1/4!
  p = p * r + 0x1.5555555555555p-3;  // 1/3!
  p = p * r + 0x1.0000000000000p-1;  // 1/2!
  p = p * r + 1.0;
  return p * r + 1.0;
}

/** @brief 2^t as a float, for any finite or infinite `t`. */
inline float exp2OfDouble(double t) noexcept {
  if (t >= 128.0) {
    return infinity;
  }
  if (t < -151.0) {
    return 0.0f; // under half the smallest subnormal
  }
  double const k = std::floor(t + 0.5);
  double const r = t - k; // exact, between -1/2 and 1/2
  return toFloat(expSmall(r * ln2) * powerOfTwo(static_cast<int>(k)));
}

/**
 * @brief log2 of a positive, normal double, to about 1e-15 relative.
 *
 * Writes x as m * 2^e with m between 1/sqrt(2) and sqrt(2), then log(m) = 2 atanh((m - 1) / (m + 1)), a series in a
 * number under 0.172 whose terms past s^23 are under 1e-19.
 */
inline double log2OfDouble(double x) noexcept {
  std::uint64_t const bits = std::bit_cast<std::uint64_t>(x);
  int exponent = static_cast<int>((bits >> 52) & 0x7ff) - 1023;
  double m = std::bit_cast<double>((bits & 0x000fffffffffffffull) | 0x3ff0000000000000ull);
  if (m > sqrt2) {
    m *= 0.5;
    ++exponent;
  }
  double const s = (m - 1.0) / (m + 1.0);
  double const s2 = s * s;
  double p = 0x1.642c8590b2164p-5; // 1/23
  p = p * s2 + 0x1.8618618618618p-5; // 1/21
  p = p * s2 + 0x1.af286bca1af28p-5; // 1/19
  p = p * s2 + 0x1.e1e1e1e1e1e1ep-5; // 1/17
  p = p * s2 + 0x1.1111111111111p-4; // 1/15
  p = p * s2 + 0x1.3b13b13b13b14p-4; // 1/13
  p = p * s2 + 0x1.745d1745d1746p-4; // 1/11
  p = p * s2 + 0x1.c71c71c71c71cp-4; // 1/9
  p = p * s2 + 0x1.2492492492492p-3; // 1/7
  p = p * s2 + 0x1.999999999999ap-3; // 1/5
  p = p * s2 + 0x1.5555555555555p-2; // 1/3
  p = p * s2 + 1.0;
  return static_cast<double>(exponent) + twoLog2e * (s * p);
}

/** @brief Whether a finite double is an odd whole number. (Every float of 2^24 or more is an even whole number.) */
inline bool isOddInteger(double value) noexcept {
  return std::fabs(value) < 16777216.0 && std::floor(value) == value && std::floor(value * 0.5) * 2.0 != value;
}

} // namespace detail

/** @brief e^x. */
inline float exp(float x) noexcept {
  if (x != x) {
    return detail::quietNan;
  }
  if (x >= 89.0f) {
    return detail::infinity; // (e^88.7228 is the largest float)
  }
  if (x < -104.0f) {
    return 0.0f; // (under half the smallest subnormal)
  }
  double const xd = x;
  double const k = std::floor(xd * detail::log2e + 0.5);
  double const r = (xd - k * detail::ln2Hi) - k * detail::ln2Lo;
  return detail::toFloat(detail::expSmall(r) * detail::powerOfTwo(static_cast<int>(k)));
}

/** @brief 2^x. Exact for a whole x in the range of floats. */
inline float exp2(float x) noexcept {
  if (x != x) {
    return detail::quietNan;
  }
  return detail::exp2OfDouble(x);
}

/** @brief The base-2 logarithm. 0 gives -infinity, a negative number gives NaN. Exact for a power of two. */
inline float log2(float x) noexcept {
  if (x != x || x < 0.0f) {
    return detail::quietNan;
  }
  if (x == 0.0f) {
    return -detail::infinity;
  }
  if (x == detail::infinity) {
    return detail::infinity;
  }
  return static_cast<float>(detail::log2OfDouble(x));
}

/** @brief The natural logarithm. The special values are `log2`'s: 0 gives -infinity, a negative number gives NaN. */
inline float log(float x) noexcept {
  if (x != x || x < 0.0f) {
    return detail::quietNan;
  }
  if (x == 0.0f) {
    return -detail::infinity;
  }
  if (x == detail::infinity) {
    return detail::infinity;
  }
  return static_cast<float>(detail::log2OfDouble(x) * detail::ln2);
}

/**
 * @brief x to the power y, for finite arguments.
 *
 * The usual rules: anything to the power 0 is 1 (even NaN), 1 to any power is 1, a negative `x` needs a whole `y`
 * (otherwise NaN) and keeps its sign for an odd one, 0 to a positive power is 0 and to a negative power is infinity. An
 * infinite argument gives NaN.
 */
inline float pow(float x, float y) noexcept {
  if (y == 0.0f || x == 1.0f) {
    return 1.0f;
  }
  if (x != x || y != y || x == detail::infinity || x == -detail::infinity || y == detail::infinity ||
      y == -detail::infinity) {
    return detail::quietNan;
  }
  double const yd = y;
  bool const negative = (std::bit_cast<std::uint32_t>(x) >> 31) != 0;
  bool const oddPower = detail::isOddInteger(yd);
  if (x == 0.0f) {
    float const zeroOrInfinity = y > 0.0f ? 0.0f : detail::infinity;
    return (negative && oddPower) ? -zeroOrInfinity : zeroOrInfinity;
  }
  if (negative) {
    if (std::floor(yd) != yd) {
      return detail::quietNan;
    }
    float const magnitude = detail::exp2OfDouble(yd * detail::log2OfDouble(-static_cast<double>(x)));
    return oddPower ? -magnitude : magnitude;
  }
  return detail::exp2OfDouble(yd * detail::log2OfDouble(x));
}

} // namespace math
