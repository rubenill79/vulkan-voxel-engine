#pragma once

namespace math {

/*
 * A number held as the unevaluated sum of two doubles, `hi + lo`, with |lo| at most half a unit in the last place of `hi`:
 * about 106 bits of mantissa made only of the operations IEEE 754 rounds correctly (`+ - * /`), so it is the same on every
 * machine (Docs/adr/002-determinism.md, ADR 008). The engine uses it where one double is not enough for a step of a
 * deterministic function (the argument reduction of `sin` and `cos`, the quotient inside `atan2`), and the tests use it as the
 * reference that the `double` functions are measured against.
 *
 * It needs the build's `-ffp-contract=off`: Dekker's product is exact only if the compiler does not fuse the multiply and
 * the subtraction that follows. It does not check for overflow or underflow: a product is exact only while neither operand
 * is above 2^996 (the split would overflow) and the error term does not fall below the smallest normal number.
 */
struct DoubleDouble {
  double hi;
  double lo;
};

namespace detail {

/** @brief 2^27 + 1: Veltkamp's constant, which splits a double into two halves of 26 and 27 bits. */
inline constexpr double splitConstant = 134217729.0;

} // namespace detail

/** @brief `a + b` as an exact pair (Knuth's two-sum: no condition on the sizes). */
inline DoubleDouble twoSum(double a, double b) noexcept {
  double const s = a + b;
  double const bb = s - a;
  return {s, (a - (s - bb)) + (b - bb)};
}

/** @brief `a + b` as an exact pair when |a| is at least |b| (or `a` is zero): three operations. */
inline DoubleDouble fastTwoSum(double a, double b) noexcept {
  double const s = a + b;
  return {s, b - (s - a)};
}

/** @brief `a * b` as an exact pair (Dekker's product, with Veltkamp's split: no fused multiply-add needed). */
inline DoubleDouble twoProduct(double a, double b) noexcept {
  double const p = a * b;
  double const ca = detail::splitConstant * a;
  double const aHi = ca - (ca - a);
  double const aLo = a - aHi;
  double const cb = detail::splitConstant * b;
  double const bHi = cb - (cb - b);
  double const bLo = b - bHi;
  return {p, ((aHi * bHi - p) + aHi * bLo + aLo * bHi) + aLo * bLo};
}

inline DoubleDouble operator-(DoubleDouble a) noexcept { return {-a.hi, -a.lo}; }

/** @brief The sum of two double-doubles, with a relative error of about 3 * 2^-106 (the accurate algorithm: no condition on the sizes). */
inline DoubleDouble operator+(DoubleDouble a, DoubleDouble b) noexcept {
  DoubleDouble const s = twoSum(a.hi, b.hi);
  DoubleDouble const t = twoSum(a.lo, b.lo);
  DoubleDouble const v = fastTwoSum(s.hi, s.lo + t.hi);
  return fastTwoSum(v.hi, t.lo + v.lo);
}

inline DoubleDouble operator-(DoubleDouble a, DoubleDouble b) noexcept { return a + (-b); }

inline DoubleDouble operator+(DoubleDouble a, double b) noexcept {
  DoubleDouble const s = twoSum(a.hi, b);
  return fastTwoSum(s.hi, s.lo + a.lo);
}

inline DoubleDouble operator-(DoubleDouble a, double b) noexcept { return a + (-b); }

/** @brief The product of two double-doubles, with a relative error of about 4 * 2^-106. */
inline DoubleDouble operator*(DoubleDouble a, DoubleDouble b) noexcept {
  DoubleDouble const p = twoProduct(a.hi, b.hi);
  return fastTwoSum(p.hi, p.lo + (a.hi * b.lo + a.lo * b.hi));
}

inline DoubleDouble operator*(DoubleDouble a, double b) noexcept {
  DoubleDouble const p = twoProduct(a.hi, b);
  return fastTwoSum(p.hi, p.lo + a.lo * b);
}

/** @brief The quotient, to about 2^-102: three correcting terms, each made from the remainder of the one before. */
inline DoubleDouble operator/(DoubleDouble a, DoubleDouble b) noexcept {
  double const q1 = a.hi / b.hi;
  DoubleDouble r = a - b * q1;
  double const q2 = r.hi / b.hi;
  r = r - b * q2;
  double const q3 = r.hi / b.hi;
  return fastTwoSum(q1, q2) + q3;
}

/** @brief `a / b` for two doubles, as a double-double: the quotient and the remainder it leaves, divided again. */
inline DoubleDouble divide(double a, double b) noexcept {
  double const q1 = a / b;
  DoubleDouble const p = twoProduct(q1, b);
  double const remainder = (a - p.hi) - p.lo;
  return fastTwoSum(q1, remainder / b);
}

} // namespace math
