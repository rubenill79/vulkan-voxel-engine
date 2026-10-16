#pragma once

#include <cmath>
#include <concepts>
#include <cstdint>
#include <limits>

#include "Assert/Assert.hpp"

namespace math {

/**
 * @brief Divide and round toward negative infinity: floor(a / b).
 *
 * `/` rounds toward zero, so for a negative `a` it is one too high: -1 / 16 is 0, and the chunk that holds voxel -1 is
 * chunk -1. Use this for any coordinate that can be negative.
 *
 * `b` must not be 0. The one quotient that does not fit, the smallest value divided by -1, saturates to the largest.
 *
 * @return The quotient, so that `floorDiv(a, b) * b + floorMod(a, b) == a`.
 */
template <std::signed_integral T> constexpr T floorDiv(T a, T b) noexcept {
  ENGINE_ASSERT(b != 0);
  if (b == T(-1)) {
    return a == std::numeric_limits<T>::min() ? std::numeric_limits<T>::max() : T(-a);
  }
  T quotient = static_cast<T>(a / b);
  T const remainder = static_cast<T>(a % b);
  if (remainder != 0 && ((remainder < 0) != (b < 0))) {
    --quotient;
  }
  return quotient;
}

/**
 * @brief The remainder that goes with floorDiv: it is 0, or has the sign of `b`, and is smaller than `b` in size.
 *
 * `b` must not be 0.
 */
template <std::signed_integral T> constexpr T floorMod(T a, T b) noexcept {
  ENGINE_ASSERT(b != 0);
  if (b == T(-1)) {
    return 0; // (and `a % -1` is undefined for the smallest `a`)
  }
  T remainder = static_cast<T>(a % b);
  if (remainder != 0 && ((remainder < 0) != (b < 0))) {
    remainder = static_cast<T>(remainder + b);
  }
  return remainder;
}

/**
 * @brief Round a `double` down to an integer, without the undefined behaviour of a bare cast.
 *
 * A cast of a number that does not fit is undefined; here the result saturates: anything below the range gives the
 * smallest `int64_t`, anything above gives the largest, and a NaN gives 0. A position that far out is already wrong, but
 * it is wrong the same way on every machine.
 */
inline std::int64_t floorToInt64(double value) noexcept {
  double const floored = std::floor(value);
  if (!(floored >= -9223372036854775808.0)) {
    return floored != floored ? 0 : std::numeric_limits<std::int64_t>::min();
  }
  if (floored >= 9223372036854775808.0) {
    return std::numeric_limits<std::int64_t>::max();
  }
  return static_cast<std::int64_t>(floored);
}

} // namespace math
