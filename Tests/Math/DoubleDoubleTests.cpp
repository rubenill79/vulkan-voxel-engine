#include <cmath>
#include <cstdint>

#include <doctest/doctest.h>
#include "Math/DoubleDouble.hpp"
#include "Math/Random.hpp"
#include "Support/DoubleDoubleReference.hpp"
#include "Support/TrigVectors.hpp"

namespace {

__extension__ typedef __int128 Int128;

struct Decomposed {
  std::int64_t mantissa; // value = mantissa * 2^exponent, the mantissa odd (or zero, with exponent 0)
  int exponent;
};

// A double as an odd whole number times a power of two: the exponent is the place of its lowest set bit.
Decomposed decompose(double value) {
  if (value == 0.0) {
    return {0, 0};
  }
  int exponent = 0;
  double const fraction = std::frexp(value, &exponent);
  std::int64_t mantissa = static_cast<std::int64_t>(std::ldexp(fraction, 53));
  exponent -= 53;
  while ((mantissa & 1) == 0) {
    mantissa /= 2;
    ++exponent;
  }
  return {mantissa, exponent};
}

// `value` as a whole number of units of 2^unitExponent (it has to be a multiple of that unit and fit in 126 bits).
Int128 inUnits(double value, int unitExponent) {
  Decomposed const d = decompose(value);
  if (d.mantissa == 0) {
    return 0;
  }
  int const shift = d.exponent - unitExponent;
  REQUIRE(shift >= 0);
  REQUIRE(shift < 126 - 53);
  return static_cast<Int128>(d.mantissa) << shift;
}

// A double with a random 53-bit mantissa, a random sign and the given exponent of its last digit.
double randomDouble(math::Stream &stream, int lowestExponent, int highestExponent) {
  std::uint64_t const bits = stream.next();
  int const span = highestExponent - lowestExponent + 1;
  int const exponent = lowestExponent + static_cast<int>((bits >> 53) % static_cast<std::uint64_t>(span));
  double const magnitude = std::ldexp(static_cast<double>(stream.next() >> 11), exponent);
  return (bits & 1u) != 0 ? -magnitude : magnitude;
}

math::DoubleDouble fromInteger(Int128 value) {
  double const hi = static_cast<double>(value);
  return {hi, static_cast<double>(value - static_cast<Int128>(hi))};
}

Int128 toInteger(math::DoubleDouble value) { return static_cast<Int128>(value.hi) + static_cast<Int128>(value.lo); }

} // namespace

TEST_CASE("two_sum_is_exact_whatever_the_sizes") {
  math::Stream stream(31, 1);
  for (int i = 0; i < 100'000; ++i) {
    double const a = randomDouble(stream, -20, 20);
    double const b = randomDouble(stream, -20, 20);
    math::DoubleDouble const sum = math::twoSum(a, b);
    int const unit = std::min(decompose(a).exponent, decompose(b).exponent);
    CAPTURE(a);
    CAPTURE(b);
    CHECK(sum.hi == a + b);
    CHECK(inUnits(sum.hi, unit) + inUnits(sum.lo, unit) == inUnits(a, unit) + inUnits(b, unit));
  }
}

TEST_CASE("fast_two_sum_is_exact_when_the_first_is_the_larger") {
  math::Stream stream(31, 2);
  for (int i = 0; i < 100'000; ++i) {
    double a = randomDouble(stream, -20, 20);
    double b = randomDouble(stream, -20, 20);
    if (std::fabs(b) > std::fabs(a)) {
      std::swap(a, b);
    }
    math::DoubleDouble const sum = math::fastTwoSum(a, b);
    int const unit = std::min(decompose(a).exponent, decompose(b).exponent);
    CAPTURE(a);
    CAPTURE(b);
    CHECK(inUnits(sum.hi, unit) + inUnits(sum.lo, unit) == inUnits(a, unit) + inUnits(b, unit));
  }
}

TEST_CASE("two_product_is_exact_without_a_fused_multiply_add") {
  math::Stream stream(31, 3);
  for (int i = 0; i < 100'000; ++i) {
    double const a = randomDouble(stream, -200, 200);
    double const b = randomDouble(stream, -200, 200);
    math::DoubleDouble const product = math::twoProduct(a, b);
    int const unit = decompose(a).exponent + decompose(b).exponent;
    Int128 const exact = static_cast<Int128>(decompose(a).mantissa) * decompose(b).mantissa;
    CAPTURE(a);
    CAPTURE(b);
    CHECK(product.hi == a * b);
    CHECK(inUnits(product.hi, unit) + inUnits(product.lo, unit) == exact);
  }
}

TEST_CASE("double_double_sums_and_differences_of_whole_numbers_are_exact_to_the_last_bit_they_can_hold") {
  math::Stream stream(31, 4);
  Int128 const one = 1;
  for (int i = 0; i < 100'000; ++i) {
    // Whole numbers of 60 to 100 bits: held exactly by a double-double, and the sum fits in 106 bits.
    Int128 const a = static_cast<Int128>(stream.next() >> 4) << (stream.next() % 40);
    Int128 const b = static_cast<Int128>(stream.next() >> 4) << (stream.next() % 40);
    math::DoubleDouble const x = fromInteger(a + (one << 60));
    math::DoubleDouble const y = fromInteger(b);
    CHECK(toInteger(x) == a + (one << 60));
    CHECK(toInteger(x + y) == a + (one << 60) + b);
    CHECK(toInteger(x - y) == a + (one << 60) - b);
  }
}

TEST_CASE("a_double_double_sum_whose_high_parts_cancel_keeps_the_rounding_error_of_the_low_parts") {
  // (1 + 2^-54) + (-1 + 2^-107) is 2^-54 + 2^-107, which one double cannot hold (it is a tie at the 53rd bit): the pair has to
  // carry the 2^-107, and that is the error of adding the two low parts, not something the high parts know.
  math::DoubleDouble const a{1.0, 0x1p-54};
  math::DoubleDouble const b{-1.0, 0x1p-107};
  math::DoubleDouble const sum = a + b;
  CHECK(sum.hi == 0x1p-54);
  CHECK(sum.lo == 0x1p-107);
  math::DoubleDouble const difference = a - math::DoubleDouble{1.0, -0x1p-107};
  CHECK(difference.hi == 0x1p-54);
  CHECK(difference.lo == 0x1p-107);
  math::DoubleDouble const swapped = b + a;
  CHECK(swapped.hi == 0x1p-54);
  CHECK(swapped.lo == 0x1p-107);
}

TEST_CASE("double_double_products_of_two_doubles_are_exact") {
  math::Stream stream(31, 5);
  for (int i = 0; i < 100'000; ++i) {
    std::int64_t const a = static_cast<std::int64_t>(stream.next() >> 11);
    std::int64_t const b = static_cast<std::int64_t>(stream.next() >> 11);
    math::DoubleDouble const p = math::DoubleDouble{static_cast<double>(a), 0.0} * math::DoubleDouble{static_cast<double>(b), 0.0};
    CAPTURE(a);
    CAPTURE(b);
    CHECK(toInteger(p) == static_cast<Int128>(a) * b);
    math::DoubleDouble const q = math::DoubleDouble{static_cast<double>(a), 0.0} * static_cast<double>(b);
    CHECK(toInteger(q) == static_cast<Int128>(a) * b);
  }
}

TEST_CASE("double_double_division_leaves_a_remainder_under_two_to_the_minus_hundred") {
  math::Stream stream(31, 6);
  double worst = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    double const a = static_cast<double>((stream.next() >> 11) | 1u);
    double const b = static_cast<double>((stream.next() >> 12) | 1u);
    math::DoubleDouble const q = math::DoubleDouble{a, 0.0} / math::DoubleDouble{b, 0.0};
    math::DoubleDouble const r = q * math::DoubleDouble{b, 0.0} - math::DoubleDouble{a, 0.0};
    worst = std::fmax(worst, std::fabs(r.hi) / a);
    math::DoubleDouble const q2 = math::divide(a, b);
    math::DoubleDouble const r2 = q2 * math::DoubleDouble{b, 0.0} - math::DoubleDouble{a, 0.0};
    worst = std::fmax(worst, std::fabs(r2.hi) / a);
    CHECK(q.hi == a / b);
    CHECK(q2.hi == a / b);
  }
  CHECK(worst < 0x1p-100);
}

TEST_CASE("double_double_division_of_two_full_double_doubles_leaves_a_remainder_under_two_to_the_minus_104_and_a_half") {
  // With operands that have low parts too, the third correcting term is what takes the quotient from 2^-104 to 2^-105.
  math::Stream stream(31, 8);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    math::DoubleDouble operands[2];
    for (math::DoubleDouble &operand : operands) {
      double const hi = static_cast<double>((stream.next() >> 11) | (std::uint64_t{1} << 52)) * 0x1p-52; // from 1 to 2
      operand = math::fastTwoSum(hi, (stream.nextDouble() * 2.0 - 1.0) * 0x1p-54 * hi);
    }
    math::DoubleDouble const &a = operands[0];
    math::DoubleDouble const &b = operands[1];
    math::DoubleDouble const q = a / b;
    // The remainder a - b * q from exact products, so that its own error is relative to its own size.
    math::DoubleDouble const p11 = math::twoProduct(b.hi, q.hi);
    math::DoubleDouble const p12 = math::twoProduct(b.hi, q.lo);
    math::DoubleDouble const p21 = math::twoProduct(b.lo, q.hi);
    math::DoubleDouble const p22 = math::twoProduct(b.lo, q.lo);
    math::DoubleDouble r{a.hi - p11.hi, 0.0};
    r = r + a.lo;
    r = r - p11.lo;
    r = r - p12.hi;
    r = r - p21.hi;
    r = r - p12.lo;
    r = r - p21.lo;
    r = r - p22.hi;
    r = r - p22.lo;
    worst = std::fmax(worst, std::fabs(r.hi) / a.hi);
  }
  MESSAGE("worst remainder of a division of two double-doubles: 2^", std::log2(worst));
  CHECK(worst < 0x1.6a09e667f3bcdp-105); // 2^-104.5 (measured: 2^-105.3 with the third term, 2^-104.0 without)
}

TEST_CASE("a_double_double_keeps_its_low_part_below_half_a_unit_of_the_high_part") {
  math::Stream stream(31, 7);
  for (int i = 0; i < 100'000; ++i) {
    math::DoubleDouble const x{randomDouble(stream, -30, 30), randomDouble(stream, -90, -40)};
    math::DoubleDouble const y{randomDouble(stream, -30, 30), randomDouble(stream, -90, -40)};
    for (math::DoubleDouble const r : {x + y, x - y, x * y, x / y}) {
      CHECK(r.hi == r.hi + r.lo);
      CHECK(std::fabs(r.lo) <= std::ldexp(std::fabs(r.hi), -52));
    }
  }
}

TEST_CASE("the_reference_functions_agree_with_the_values_worked_out_in_arbitrary_precision") {
  int checked = 0;
  for (support::TrigVector const &row : support::trigVectors) {
    if (std::fabs(row.x) > 0x1p+30 || std::fabs(row.x) < 1e-300) {
      continue; // (the reference reduces up to 2^30; the denormals are the engine's own business)
    }
    reference::DoubleDouble s;
    reference::DoubleDouble c;
    reference::sinCos({row.x, 0.0}, s, c);
    CAPTURE(row.x);
    math::DoubleDouble const exactSin{row.sinHigh, row.sinLow};
    math::DoubleDouble const exactCos{row.cosHigh, row.cosLow};
    // Both are known to about 2^-105 relative: the difference is a tiny fraction of the last place of a double.
    CHECK(std::fabs(((s.hi - exactSin.hi) + (s.lo - exactSin.lo))) < 1e-12 * reference::ulp(exactSin));
    CHECK(std::fabs(((c.hi - exactCos.hi) + (c.lo - exactCos.lo))) < 1e-12 * reference::ulp(exactCos));
    ++checked;
  }
  CHECK(checked >= 18);
  for (support::AtanVector const &row : support::atanVectors) {
    if (row.y == 0.0 || row.x == 0.0 || std::fabs(row.y) < 1e-290 || std::fabs(row.x) < 1e-290 || std::fabs(row.y) > 1e290 ||
        std::fabs(row.x) > 1e290) {
      continue;
    }
    math::DoubleDouble const a = reference::atan2(row.y, row.x);
    CAPTURE(row.y);
    CAPTURE(row.x);
    CHECK(std::fabs((a.hi - row.high) + (a.lo - row.low)) < 1e-12 * reference::ulp({row.high, row.low}));
  }
}
