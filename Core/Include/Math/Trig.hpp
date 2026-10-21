#pragma once

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>

#include "Assert/Assert.hpp"
#include "Math/Exact.hpp"

namespace math {

/*
 * `sin`, `cos` and `atan2` that give the same bits on every machine, made like `Exact.hpp`'s functions: only `+ - * /`,
 * `sqrt`, `floor` and integer arithmetic, in a fixed order, no fused multiply-add (the build passes -ffp-contract=off),
 * and none of the C library's versions, which two libraries disagree on (Docs/adr/002-determinism.md).
 *
 * Each works in `double` and rounds once to `float` at the end, so the result is the correctly rounded `float` of the exact
 * answer, except for the rare input whose exact answer is within about 1e-14 (relative) of the middle between two floats:
 * there it may be the neighbour. The error is therefore under 0.5001 ULP, which is what the tests hold it to.
 *
 * `sin` and `cos` take **every finite float**. A float above pi/4 is reduced by pi/2 exactly, whatever its size (1e30 is
 * fine): the reduction multiplies the float's mantissa by the digits of 2/pi that matter for its exponent, in integers
 * (Payne and Hanek's method; the table is 2/pi to 288 bits, and a float needs 262 of them at most), so nothing is rounded
 * until the remainder is a `double` between -pi/4 and pi/4, and a float that lies very near a multiple of pi/2 (the nearest
 * of all is 2^-29.9 of a quarter turn away) still gives a result with its digits right. An infinity or a NaN gives NaN.
 *
 * `atan2` follows the C rules for zeros and infinities (`atan2(+-0, -0)` is `+-pi`, `atan2(+-inf, -inf)` is `+-3 pi/4`...).
 */

namespace detail {

inline constexpr double pi = 0x1.921fb54442d18p+1;
inline constexpr double halfPi = 0x1.921fb54442d18p+0;
inline constexpr double quarterPi = 0x1.921fb54442d18p-1;
inline constexpr double threeQuarterPi = 0x1.2d97c7f3321d2p+1;

/** @brief 2/pi in binary: the digits after the point, 32 to a word, the first digits first (0.A2F9836E4E441529...). */
inline constexpr std::uint32_t twoOverPi[9] = {
    0xA2F9836Eu, 0x4E441529u, 0xFC2757D1u, 0xF534DDC0u, 0xDB629599u, 0x3C439041u, 0xFE5163ABu, 0xDEBBC561u, 0xB7246E3Au,
};

/** @brief The 32 digits of 2/pi from digit `first` on (the first one after the point is digit 1); digits before it are 0. */
inline std::uint32_t twoOverPiDigits(int first) noexcept {
  if (first <= 0) {
    return first > -31 ? twoOverPi[0] >> (1 - first) : 0u;
  }
  std::size_t const word = static_cast<std::size_t>(first - 1) / 32;
  unsigned const shift = static_cast<unsigned>(first - 1) % 32;
  ENGINE_ASSERT(word + 1 < std::size(twoOverPi), "the digits of 2/pi run out");
  return shift == 0 ? twoOverPi[word] : (twoOverPi[word] << shift) | (twoOverPi[word + 1] >> (32 - shift));
}

/** @brief A float's argument cut into quarter turns: `value = (4n + quadrant) * pi/2 + r`, with r between -pi/4 and pi/4. */
struct Reduced {
  unsigned quadrant;
  double r;
};

/**
 * @brief The quarter turns of a float above pi/4, exactly.
 *
 * With the float as `m * 2^e` (m a whole number under 2^24), `m * 2^e * 2/pi` is wanted modulo 4: its whole part (the
 * quadrant, after rounding to the nearest) and its fraction. The digits of 2/pi that weigh 4 or more add multiples of 4
 * and are left out; the 160 that start two places above the unit's are multiplied by `m` in 32-bit pieces. The fraction
 * is then known to 2^-134, and `r` is it, taken from the first 64 of its significant bits, times pi/2.
 */
inline Reduced reduceByQuarterTurns(float magnitude) noexcept {
  std::uint32_t const bits = std::bit_cast<std::uint32_t>(magnitude);
  std::uint32_t const exponentBits = bits >> 23;
  ENGINE_ASSERT(exponentBits != 0 && exponentBits != 255, "the reduction takes a normal float");
  std::uint64_t const mantissa = (bits & 0x7fffffu) | 0x800000u;
  int const exponent = static_cast<int>(exponentBits) - 150;

  std::uint32_t digits[5];
  for (int i = 0; i < 5; ++i) {
    digits[i] = twoOverPiDigits(exponent - 1 + 32 * i);
  }
  std::uint32_t product[5]; // the low 160 bits of mantissa * digits: x * 2/pi modulo 4, with 158 bits after the point
  std::uint64_t carry = 0;
  for (int i = 4; i >= 0; --i) {
    std::uint64_t const part = mantissa * digits[i] + carry;
    product[i] = static_cast<std::uint32_t>(part);
    carry = part >> 32;
  }

  unsigned quadrant = product[0] >> 30;
  bool const roundUp = ((product[0] >> 29) & 1u) != 0; // the fraction is half or more: the next quarter turn is nearer
  product[0] &= 0x3fffffffu;
  if (roundUp) {
    quadrant = (quadrant + 1) & 3u;
    std::uint64_t add = 1; // 2^158 minus the fraction: the distance to the next quarter turn
    for (int i = 4; i >= 0; --i) {
      std::uint64_t const part = static_cast<std::uint64_t>(~product[i]) + add;
      product[i] = static_cast<std::uint32_t>(part);
      add = part >> 32;
    }
    product[0] &= 0x3fffffffu;
  }

  // The fraction's first set bit is in the first word, for every float: of the 1,077,342,245 finite floats above pi/4 the
  // nearest to a multiple of pi/2 is 0x6f79be45, 2^-29.9 of a quarter turn away, so the word has at least one bit set (31
  // leading zeros at most, the two of the quadrant counted) and the 64 significant bits lie in the first three words.
  ENGINE_ASSERT(product[0] != 0, "a float is never within 2^-30 of a whole number of quarter turns");
  int const leadingZeros = std::countl_zero(product[0]);
  std::uint64_t const top = (static_cast<std::uint64_t>(product[0]) << 32) | product[1];
  std::uint64_t const significant = (top << leadingZeros) | (product[2] >> (32 - leadingZeros));
  double const fraction = static_cast<double>(significant) * powerOfTwo(-62 - leadingZeros);
  return {quadrant, (roundUp ? -fraction : fraction) * halfPi};
}

/**
 * @brief The polynomial inside `sinKernel`: `sin r = r + r * z * sinSeries(z)` with z = r^2, the Taylor terms from -1/3!
 * to 1/17! in Horner's form, in this order. The `double` functions (`TrigDouble.hpp`) use it with a correction.
 */
inline double sinSeries(double z) noexcept {
  double p = 0x1.952c77030ad4ap-49; // +1/17!
  p = p * z + -0x1.ae7f3e733b81fp-41; // -1/15!
  p = p * z + 0x1.6124613a86d09p-33; // +1/13!
  p = p * z + -0x1.ae64567f544e4p-26; // -1/11!
  p = p * z + 0x1.71de3a556c734p-19; // +1/9!
  p = p * z + -0x1.a01a01a01a01ap-13; // -1/7!
  p = p * z + 0x1.1111111111111p-7; // +1/5!
  p = p * z + -0x1.5555555555555p-3; // -1/3!
  return p;
}

/** @brief The polynomial inside `cosKernel`: `cos r = (1 - z/2) + z^2 * cosSeries(z)`, the terms from 1/4! to 1/16!. */
inline double cosSeries(double z) noexcept {
  double q = 0x1.ae7f3e733b81fp-45; // +1/16!
  q = q * z + -0x1.93974a8c07c9dp-37; // -1/14!
  q = q * z + 0x1.1eed8eff8d898p-29; // +1/12!
  q = q * z + -0x1.27e4fb7789f5cp-22; // -1/10!
  q = q * z + 0x1.a01a01a01a01ap-16; // +1/8!
  q = q * z + -0x1.6c16c16c16c17p-10; // -1/6!
  q = q * z + 0x1.5555555555555p-5; // +1/4!
  return q;
}

/**
 * @brief sin r for |r| up to pi/4: the Taylor series to r^17. The next term is 1e-19 of the answer at pi/4, a thousandth
 * of a double's last digit.
 */
inline double sinKernel(double r) noexcept {
  double const z = r * r;
  return r + (r * z) * sinSeries(z);
}

/**
 * @brief cos r for |r| up to pi/4: the Taylor series to r^16. The next term is 3e-18 of the answer at pi/4, a fortieth
 * of a double's last digit.
 */
inline double cosKernel(double r) noexcept {
  double const z = r * r;
  return (1.0 - 0.5 * z) + (z * z) * cosSeries(z);
}

/** @brief sin of a float's magnitude and the quadrant it falls in: the value `quadrant` quarter turns on from `r`. */
inline double sinOfQuadrant(unsigned quadrant, double r) noexcept {
  switch (quadrant) {
  case 0:
    return sinKernel(r);
  case 1:
    return cosKernel(r);
  case 2:
    return -sinKernel(r);
  default:
    return -cosKernel(r);
  }
}

/** @brief cos of the same. */
inline double cosOfQuadrant(unsigned quadrant, double r) noexcept {
  switch (quadrant) {
  case 0:
    return cosKernel(r);
  case 1:
    return -sinKernel(r);
  case 2:
    return -cosKernel(r);
  default:
    return sinKernel(r);
  }
}

/**
 * @brief atan z for z between 0 and 1, to about 5e-16 relative.
 *
 * Two halvings, atan z = 2 atan(z / (1 + sqrt(1 + z^2))), which leave an argument under tan(pi/16) = 0.199, then the Taylor
 * series to the 23rd power (the next term is 1e-18 of the answer there). The square roots are correctly rounded operations.
 */
inline double atanUnit(double z) noexcept {
  double const u = z / (1.0 + std::sqrt(1.0 + z * z));
  double const v = u / (1.0 + std::sqrt(1.0 + u * u));
  double const a = v * v;
  double p = -0x1.642c8590b2164p-5; // -1/23
  p = p * a + 0x1.8618618618618p-5; // +1/21
  p = p * a + -0x1.af286bca1af28p-5; // -1/19
  p = p * a + 0x1.e1e1e1e1e1e1ep-5; // +1/17
  p = p * a + -0x1.1111111111111p-4; // -1/15
  p = p * a + 0x1.3b13b13b13b14p-4; // +1/13
  p = p * a + -0x1.745d1745d1746p-4; // -1/11
  p = p * a + 0x1.c71c71c71c71cp-4; // +1/9
  p = p * a + -0x1.2492492492492p-3; // -1/7
  p = p * a + 0x1.999999999999ap-3; // +1/5
  p = p * a + -0x1.5555555555555p-2; // -1/3
  return 4.0 * (v + (v * a) * p);
}

} // namespace detail

/** @brief The sine of an angle in radians: every finite float, correctly rounded but for the rare near-tie. */
inline float sin(float x) noexcept {
  if (!std::isfinite(x)) {
    return detail::quietNan;
  }
  if (x == 0.0f) {
    return x; // (the sign of a zero stays: the series below would turn -0 into +0)
  }
  double const xd = x;
  if (std::fabs(xd) <= detail::quarterPi) {
    return static_cast<float>(detail::sinKernel(xd));
  }
  detail::Reduced const reduced = detail::reduceByQuarterTurns(std::fabs(x));
  double const value = detail::sinOfQuadrant(reduced.quadrant, reduced.r);
  return static_cast<float>(x < 0.0f ? -value : value);
}

/** @brief The cosine of an angle in radians: every finite float, correctly rounded but for the rare near-tie. */
inline float cos(float x) noexcept {
  if (!std::isfinite(x)) {
    return detail::quietNan;
  }
  double const xd = x;
  if (std::fabs(xd) <= detail::quarterPi) {
    return static_cast<float>(detail::cosKernel(xd));
  }
  detail::Reduced const reduced = detail::reduceByQuarterTurns(std::fabs(x));
  return static_cast<float>(detail::cosOfQuadrant(reduced.quadrant, reduced.r));
}

/**
 * @brief The angle of the point (x, y) from the positive x axis, in radians, from -pi to pi.
 *
 * The C rules: the sign of a zero counts (`atan2(+0, -0)` is pi, `atan2(-0, -0)` is -pi), an infinity is the limit of a
 * large coordinate (`atan2(inf, inf)` is pi/4), and a NaN gives NaN.
 */
inline float atan2(float y, float x) noexcept {
  if (x != x || y != y) {
    return detail::quietNan;
  }
  bool const yNegative = (std::bit_cast<std::uint32_t>(y) >> 31) != 0;
  bool const xNegative = (std::bit_cast<std::uint32_t>(x) >> 31) != 0;
  double const ay = std::fabs(static_cast<double>(y));
  double const ax = std::fabs(static_cast<double>(x));
  constexpr double infinite = std::numeric_limits<double>::infinity();
  double angle;
  if (ay == 0.0) {
    angle = xNegative ? detail::pi : 0.0;
  } else if (ax == 0.0) {
    angle = detail::halfPi;
  } else if (ay == infinite) {
    angle = ax == infinite ? (xNegative ? detail::threeQuarterPi : detail::quarterPi) : detail::halfPi;
  } else if (ax == infinite) {
    angle = xNegative ? detail::pi : 0.0;
  } else {
    angle = ay > ax ? detail::halfPi - detail::atanUnit(ax / ay) : detail::atanUnit(ay / ax);
    if (xNegative) {
      angle = detail::pi - angle;
    }
  }
  return static_cast<float>(yNegative ? -angle : angle);
}

} // namespace math
