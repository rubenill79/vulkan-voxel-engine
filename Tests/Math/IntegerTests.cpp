#include <cmath>
#include <cstdint>
#include <limits>

#include <doctest/doctest.h>
#include "Math/Integer.hpp"

namespace {

using math::floorDiv;
using math::floorMod;
using math::floorToInt64;

constexpr std::int64_t int64Min = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t int64Max = std::numeric_limits<std::int64_t>::max();

} // namespace

TEST_CASE("floor_div_and_floor_mod_follow_the_mathematical_definition") {
  for (std::int64_t a = -60; a <= 60; ++a) {
    for (std::int64_t b = -9; b <= 9; ++b) {
      if (b == 0) {
        continue;
      }
      CAPTURE(a);
      CAPTURE(b);
      std::int64_t const quotient = floorDiv(a, b);
      std::int64_t const remainder = floorMod(a, b);
      CHECK(quotient * b + remainder == a);
      CHECK((remainder == 0 || (remainder < 0) == (b < 0)));
      CHECK(std::abs(remainder) < std::abs(b));
      // The quotient is the floor of the exact quotient (long double holds these small numbers exactly).
      CHECK(quotient == static_cast<std::int64_t>(std::floor(static_cast<long double>(a) / static_cast<long double>(b))));
    }
  }
}

TEST_CASE("floor_div_puts_a_negative_voxel_in_the_chunk_before_zero") {
  // The reason these exist: `/` rounds toward zero, which puts voxel -1 in chunk 0 beside voxel 0.
  CHECK((-1) / 16 == 0);
  CHECK(floorDiv(-1, 16) == -1);
  CHECK(floorMod(-1, 16) == 15);
  CHECK(floorDiv(-16, 16) == -1);
  CHECK(floorMod(-16, 16) == 0);
  CHECK(floorDiv(-17, 16) == -2);
  CHECK(floorMod(-17, 16) == 15);
  CHECK(floorDiv(15, 16) == 0);
  CHECK(floorDiv(16, 16) == 1);
  CHECK(floorMod(16, 16) == 0);
  // A negative divisor: the remainder has the divisor's sign.
  CHECK(floorDiv(7, -2) == -4);
  CHECK(floorMod(7, -2) == -1);
  CHECK(floorDiv(-7, -2) == 3);
  CHECK(floorMod(-7, -2) == -1);
}

TEST_CASE("floor_div_and_floor_mod_at_the_ends_of_the_range") {
  CHECK(floorDiv(int64Min, std::int64_t{1}) == int64Min);
  CHECK(floorMod(int64Min, std::int64_t{1}) == 0);
  CHECK(floorDiv(int64Max, std::int64_t{1}) == int64Max);
  CHECK(floorDiv(int64Min, std::int64_t{16}) == -(std::int64_t{1} << 59));
  CHECK(floorMod(int64Min, std::int64_t{16}) == 0);
  CHECK(floorDiv(int64Min + 1, std::int64_t{16}) == -(std::int64_t{1} << 59));
  CHECK(floorMod(int64Min + 1, std::int64_t{16}) == 1);
  CHECK(floorDiv(int64Max, std::int64_t{16}) == (std::int64_t{1} << 59) - 1);
  CHECK(floorMod(int64Max, std::int64_t{16}) == 15);
  CHECK(floorDiv(int64Min, int64Max) == -2);
  CHECK(floorMod(int64Min, int64Max) == int64Max - 1);
  // Division by -1 is where the machine instruction traps for the smallest number: here it is defined.
  CHECK(floorDiv(int64Max, std::int64_t{-1}) == -int64Max);
  CHECK(floorDiv(int64Min, std::int64_t{-1}) == int64Max); // (it does not fit; it saturates)
  CHECK(floorMod(int64Min, std::int64_t{-1}) == 0);
  CHECK(floorMod(std::int64_t{5}, std::int64_t{-1}) == 0);
}

TEST_CASE("floor_div_works_for_the_other_signed_widths") {
  CHECK(floorDiv<std::int32_t>(-1, 16) == -1);
  CHECK(floorMod<std::int32_t>(-1, 16) == 15);
  CHECK(floorDiv<std::int8_t>(-128, 3) == -43);
  CHECK(floorMod<std::int8_t>(-128, 3) == 1);
  CHECK(floorDiv<std::int8_t>(-128, -1) == 127);
  CHECK(floorMod<std::int8_t>(-128, -1) == 0);
  static_assert(floorDiv(-1, 16) == -1, "usable in a constant expression");
  static_assert(floorMod(-1, 16) == 15, "usable in a constant expression");
}

TEST_CASE("floor_to_int64_rounds_toward_negative_infinity") {
  CHECK(floorToInt64(0.0) == 0);
  CHECK(floorToInt64(-0.0) == 0);
  CHECK(floorToInt64(0.5) == 0);
  CHECK(floorToInt64(-0.5) == -1);
  CHECK(floorToInt64(-0.0000001) == -1);
  CHECK(floorToInt64(1.0) == 1);
  CHECK(floorToInt64(-1.0) == -1);
  CHECK(floorToInt64(2.999999999) == 2);
  CHECK(floorToInt64(-2.000000001) == -3);
  CHECK(floorToInt64(9007199254740992.0) == 9007199254740992ll); // 2^53
  CHECK(floorToInt64(-9007199254740992.0) == -9007199254740992ll);
  CHECK(floorToInt64(1.0e12 + 0.75) == 1'000'000'000'000ll);
}

TEST_CASE("floor_to_int64_saturates_instead_of_being_undefined") {
  CHECK(floorToInt64(9223372036854774784.0) == 9223372036854774784ll); // the largest double below 2^63
  CHECK(floorToInt64(9223372036854775808.0) == int64Max);              // 2^63 does not fit
  CHECK(floorToInt64(1.0e30) == int64Max);
  CHECK(floorToInt64(std::numeric_limits<double>::infinity()) == int64Max);
  CHECK(floorToInt64(-9223372036854775808.0) == int64Min); // -2^63 is exactly the smallest
  CHECK(floorToInt64(-9223372036854777856.0) == int64Min); // the next double below it
  CHECK(floorToInt64(-1.0e30) == int64Min);
  CHECK(floorToInt64(-std::numeric_limits<double>::infinity()) == int64Min);
  CHECK(floorToInt64(std::numeric_limits<double>::quiet_NaN()) == 0);
}
