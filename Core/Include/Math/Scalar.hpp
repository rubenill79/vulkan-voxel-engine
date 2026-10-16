#pragma once

#include <concepts>

namespace math {

/*
 * The small functions that deterministic code uses all the time, written out here so that the formula is in one place
 * and under test, and does not depend on a library's version. They are glm's own formulas (checked bit for bit against
 * glm in the tests), so code ported from code written with glm keeps its numbers. Everything is `+ - * /` and
 * comparisons, which are exact (Docs/adr/002-determinism.md).
 *
 * The names in parentheses are on purpose: `<windows.h>` defines `min` and `max` as macros unless NOMINMAX is set, and
 * a parenthesised name is not expanded.
 */

/** @brief The smaller of two numbers; `y` if `y < x`, else `x`, so a NaN `y` gives `x`. (Not `std::fmin`.) */
template <std::floating_point T> constexpr T(min)(T x, T y) noexcept { return (y < x) ? y : x; }

/** @brief The larger of two numbers; `y` if `x < y`, else `x`, so a NaN `y` gives `x`. (Not `std::fmax`.) */
template <std::floating_point T> constexpr T(max)(T x, T y) noexcept { return (x < y) ? y : x; }

/** @brief Keep `x` between `low` and `high`: `min(max(x, low), high)`. */
template <std::floating_point T> constexpr T clamp(T x, T low, T high) noexcept { return (min)((max)(x, low), high); }

/** @brief Blend from `x` (at `a` = 0) to `y` (at `a` = 1): `x * (1 - a) + y * a`. Exact at both ends. */
template <std::floating_point T> constexpr T mix(T x, T y, T a) noexcept { return x * (T(1) - a) + y * a; }

/** @brief 0 below `edge0`, 1 above `edge1`, and the smooth cubic `3t^2 - 2t^3` between. */
template <std::floating_point T> constexpr T smoothstep(T edge0, T edge1, T x) noexcept {
  T const t = clamp((x - edge0) / (edge1 - edge0), T(0), T(1));
  return t * t * (T(3) - T(2) * t);
}

/** @brief Perlin's smoother curve `6t^5 - 15t^4 + 10t^3`, for `t` from 0 to 1: its slope and curvature are 0 at both ends. */
template <std::floating_point T> constexpr T smootherStep(T t) noexcept {
  return t * t * t * (t * (t * T(6) - T(15)) + T(10));
}

} // namespace math
