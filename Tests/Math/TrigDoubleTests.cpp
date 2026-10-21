#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <vector>

#include <doctest/doctest.h>
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Math/TrigDouble.hpp"
#include "Support/DoubleDoubleReference.hpp"
#include "Support/TrigVectors.hpp"

namespace {

constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double denormMin = std::numeric_limits<double>::denorm_min();
constexpr double maxDouble = std::numeric_limits<double>::max();

std::uint64_t bitsOf(double value) { return std::bit_cast<std::uint64_t>(value); }
double fromBits(std::uint64_t bits) { return std::bit_cast<double>(bits); }

// What the functions are held to. The measured worst is 0.77 for sine and cosine and 0.54 for atan2; the promise (ADR 008) is 1.
constexpr double ulpBound = 1.0;

double finiteOr(double value, double fallback) { return std::isfinite(value) ? value : fallback; }

} // namespace

TEST_CASE("double_sin_and_cos_stay_within_one_ulp_of_the_reference_up_to_a_billion") {
  struct Range {
    double low;
    double high;
  };
  math::Stream stream(41, 1);
  double worst = 0.0;
  for (Range const range : {Range{-0.7853981633974483, 0.7853981633974483}, Range{-4.0, 4.0}, Range{-1000.0, 1000.0},
                            Range{-1e6, 1e6}, Range{-1e9, 1e9}}) {
    for (int i = 0; i < 40'000; ++i) {
      double const x = range.low + stream.nextDouble() * (range.high - range.low);
      reference::DoubleDouble sine;
      reference::DoubleDouble cosine;
      reference::sinCos({x, 0.0}, sine, cosine);
      CAPTURE(x);
      double const errorSin = reference::errorInUlps(math::sin(x), sine);
      double const errorCos = reference::errorInUlps(math::cos(x), cosine);
      worst = std::fmax(worst, std::fmax(errorSin, errorCos));
      CHECK(errorSin <= ulpBound);
      CHECK(errorCos <= ulpBound);
    }
  }
  MESSAGE("worst error of sin and cos: ", worst, " ulp");
}

TEST_CASE("double_sin_and_cos_stay_within_one_ulp_in_every_binade") {
  math::Stream stream(41, 2);
  for (int exponent = -1022; exponent <= 29; exponent += 7) {
    for (int i = 0; i < 2'000; ++i) {
      double const x = std::ldexp(1.0 + stream.nextDouble(), exponent);
      reference::DoubleDouble sine;
      reference::DoubleDouble cosine;
      reference::sinCos({x, 0.0}, sine, cosine);
      CAPTURE(x);
      CHECK(reference::errorInUlps(math::sin(x), sine) <= ulpBound);
      CHECK(reference::errorInUlps(math::cos(x), cosine) <= ulpBound);
    }
  }
}

TEST_CASE("double_sin_and_cos_stay_within_one_ulp_beside_a_multiple_of_pi_over_two") {
  // The remainder of such an argument is small, so the first set bit of its fraction lies far down the 192 bits that the
  // reduction keeps: a distance of 2^-40 to 2^-20 puts it at every place of the first two words, among them the first and the
  // second bit of a word, which are the cases of the 64-bit window that a shift by a whole word would break.
  math::Stream stream(41, 10);
  double worst = 0.0;
  for (int i = 0; i < 20'000; ++i) {
    double const quarterTurns = 1.0 + static_cast<double>(stream.next() % 200);
    int const exponent = -40 + static_cast<int>(stream.next() % 21);
    double const side = (stream.next() & 1u) != 0 ? -1.0 : 1.0;
    double const x = (reference::halfPi() * quarterTurns + side * std::ldexp(1.0 + stream.nextDouble(), exponent)).hi;
    reference::DoubleDouble sine;
    reference::DoubleDouble cosine;
    reference::sinCos({x, 0.0}, sine, cosine);
    double const errorSin = reference::errorInUlps(math::sin(x), sine);
    double const errorCos = reference::errorInUlps(math::cos(x), cosine);
    CAPTURE(x);
    worst = std::fmax(worst, std::fmax(errorSin, errorCos));
    CHECK(errorSin <= ulpBound);
    CHECK(errorCos <= ulpBound);
  }
  MESSAGE("worst error of sin and cos beside a multiple of pi/2: ", worst, " ulp");
}

TEST_CASE("double_sin_and_cos_agree_with_the_arbitrary_precision_values_including_the_worst_doubles") {
  for (support::TrigVector const &row : support::trigVectors) {
    CAPTURE(row.x);
    reference::DoubleDouble const exactSin{row.sinHigh, row.sinLow};
    reference::DoubleDouble const exactCos{row.cosHigh, row.cosLow};
    CHECK(reference::errorInUlps(math::sin(row.x), exactSin) <= ulpBound);
    CHECK(reference::errorInUlps(math::cos(row.x), exactCos) <= ulpBound);
    CHECK(reference::errorInUlps(math::sin(-row.x), -exactSin) <= ulpBound);
    CHECK(reference::errorInUlps(math::cos(-row.x), exactCos) <= ulpBound);
  }
}

TEST_CASE("the_double_reduction_by_quarter_turns_has_the_digits_of_the_arbitrary_precision_remainder") {
  int checked = 0;
  for (support::TrigVector const &row : support::trigVectors) {
    if (row.x < math::detail::quarterPi) {
      continue; // (the reduction is for arguments above pi/4)
    }
    CAPTURE(row.x);
    math::detail::ReducedDouble const reduced = math::detail::reduceByQuarterTurns(row.x);
    CHECK(reduced.quadrant == row.quadrant);
    // hi + lo against the exact remainder, relative to the remainder: the reduction keeps the first 64 significant bits of
    // the fraction (the table of 2/pi is good to 2^-75 of the worst double), so it is right to 2^-63, which is 0.001 of a
    // unit in the last place of the sine of it.
    double const difference = (reduced.hi - row.rHigh) + (reduced.lo - row.rLow);
    CHECK(std::fabs(difference) <= std::ldexp(std::fabs(row.rHigh), -63));
    CHECK(std::fabs(reduced.hi) <= 0x1.921fb54442d19p-1);
    ++checked;
  }
  CHECK(checked >= 20);
}

TEST_CASE("the_worst_double_for_the_reduction_is_reduced_to_its_digits") {
  // 6381956970095103 * 2^797 lies 4.687165924254628e-19 from the nearest multiple of pi/2: its cosine is -r and its sine is 1.
  double const worst = 6381956970095103.0 * std::ldexp(1.0, 797);
  math::detail::ReducedDouble const reduced = math::detail::reduceByQuarterTurns(worst);
  CHECK(reduced.quadrant == 1u);
  CHECK(reduced.hi == 0x1.14ae72e6ba22fp-61);
  CHECK(math::sin(worst) == 1.0);
  CHECK(math::cos(worst) == -0x1.14ae72e6ba22fp-61);
}

TEST_CASE("double_sin_and_cos_special_values") {
  for (double const x : {inf, -inf, notANumber}) {
    CHECK(std::isnan(math::sin(x)));
    CHECK(std::isnan(math::cos(x)));
    double sine = 0.0;
    double cosine = 0.0;
    math::sincos(x, sine, cosine);
    CHECK(std::isnan(sine));
    CHECK(std::isnan(cosine));
  }
  CHECK(bitsOf(math::sin(0.0)) == 0u);
  CHECK(bitsOf(math::sin(-0.0)) == 0x8000000000000000ull); // (the sign of a zero stays)
  CHECK(math::cos(0.0) == 1.0);
  CHECK(math::cos(-0.0) == 1.0);
  CHECK(math::sin(denormMin) == denormMin);
  CHECK(math::sin(-denormMin) == -denormMin);
  CHECK(math::cos(denormMin) == 1.0);
  CHECK(std::fabs(math::sin(maxDouble)) < 1.0); // (the largest double is an ordinary argument)
  CHECK(std::fabs(math::cos(-maxDouble)) < 1.0);
  CHECK(math::sin(0x1.921fb54442d18p-1) == 0x1.6a09e667f3bccp-1); // sin(pi/4), the edge of the direct series
  CHECK(math::cos(0x1.921fb54442d18p-1) == 0x1.6a09e667f3bcdp-1);
  // Every quarter turn that a double holds: the sine and cosine of the double nearest to k * pi/2.
  CHECK(std::fabs(math::sin(0x1.921fb54442d18p+0) - 1.0) == 0.0);
  CHECK(math::cos(0x1.921fb54442d18p+0) == 0x1.1a62633145c07p-54);
  CHECK(math::sin(0x1.921fb54442d18p+1) == 0x1.1a62633145c07p-53);
  CHECK(math::cos(0x1.921fb54442d18p+1) == -1.0);
}

TEST_CASE("double_sin_is_odd_and_cos_is_even_to_the_last_bit_for_every_kind_of_double") {
  math::Stream stream(41, 3);
  for (int i = 0; i < 50'000; ++i) {
    double const x = finiteOr(fromBits(stream.next() & 0x7fffffffffffffffull), 0.5);
    CHECK(bitsOf(math::sin(-x)) == (bitsOf(math::sin(x)) ^ 0x8000000000000000ull));
    CHECK(bitsOf(math::cos(-x)) == bitsOf(math::cos(x)));
  }
}

TEST_CASE("double_sincos_gives_the_same_bits_as_sin_and_cos") {
  math::Stream stream(41, 4);
  for (int i = 0; i < 50'000; ++i) {
    double const x = i % 3 == 0 ? finiteOr(fromBits(stream.next()), 0.25) : (stream.nextDouble() * 2.0 - 1.0) * std::ldexp(1.0, static_cast<int>(stream.next() % 40));
    double sine = 0.0;
    double cosine = 0.0;
    math::sincos(x, sine, cosine);
    CAPTURE(x);
    CHECK(bitsOf(sine) == bitsOf(math::sin(x)));
    CHECK(bitsOf(cosine) == bitsOf(math::cos(x)));
  }
}

TEST_CASE("double_sine_squared_plus_cosine_squared_is_one_to_the_precision_of_a_double") {
  math::Stream stream(41, 5);
  double worst = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    double const x = (stream.nextDouble() * 2.0 - 1.0) * std::ldexp(1.0, static_cast<int>(stream.next() % 60));
    double const s = math::sin(x);
    double const c = math::cos(x);
    worst = std::fmax(worst, std::fabs(s * s + c * c - 1.0));
  }
  CHECK(worst < 4e-16);
}

TEST_CASE("the_table_of_two_over_pi_has_a_thousand_two_hundred_and_eighty_bits_that_start_like_the_float_one") {
  static_assert(std::size(math::detail::twoOverPiWide) == 40);
  for (std::size_t i = 0; i < std::size(math::detail::twoOverPi); ++i) {
    CHECK(math::detail::twoOverPiWide[i] == math::detail::twoOverPi[i]);
  }
  // A few words from further in, as an arbitrary-precision program gave them (2/pi = 0.A2F9836E4E441529FC2757D1F534DDC0...).
  CHECK(math::detail::twoOverPiWide[9] == 0x424DD2E0u);
  CHECK(math::detail::twoOverPiWide[19] == 0x835339F4u);
  CHECK(math::detail::twoOverPiWide[29] == 0x9E5FEA2Du);
  CHECK(math::detail::twoOverPiWide[39] == 0x9AF4361Du);
}

TEST_CASE("the_digits_of_two_over_pi_can_be_read_from_any_position_of_the_wide_table") {
  // Reading digits `first` to `first + 31` must agree with the table taken a bit at a time.
  auto digit = [](int index) -> std::uint32_t {
    if (index < 1) {
      return 0;
    }
    std::size_t const word = static_cast<std::size_t>(index - 1) / 32;
    unsigned const bit = static_cast<unsigned>(index - 1) % 32;
    return (math::detail::twoOverPiWide[word] >> (31 - bit)) & 1u;
  };
  for (int first = -40; first <= 1280 - 33; first += (first < 100 ? 1 : 13)) {
    std::uint32_t expected = 0;
    for (int k = 0; k < 32; ++k) {
      expected = (expected << 1) | digit(first + k);
    }
    CAPTURE(first);
    CHECK(math::detail::twoOverPiWideDigits(first) == expected);
  }
}

TEST_CASE("the_series_inside_the_double_functions_are_accurate_to_double_precision") {
  math::Stream stream(41, 6);
  for (int i = 0; i < 20'000; ++i) {
    double const r = (stream.nextDouble() * 2.0 - 1.0) * math::detail::quarterPi;
    reference::DoubleDouble sine;
    reference::DoubleDouble cosine;
    reference::sinCosSmall({r, 0.0}, sine, cosine);
    CAPTURE(r);
    CHECK(reference::errorInUlps(math::detail::sinKernelCorrected(r, 0.0), sine) <= ulpBound);
    CHECK(reference::errorInUlps(math::detail::cosKernelCorrected(r, 0.0), cosine) <= ulpBound);
  }
}

TEST_CASE("the_corrected_kernels_use_the_low_part_of_the_remainder") {
  // sin(r + y) and cos(r + y) for a y up to half a unit in the last place of r, which is what a reduction leaves.
  math::Stream stream(41, 10);
  for (int i = 0; i < 20'000; ++i) {
    double const r = (stream.nextDouble() * 2.0 - 1.0) * math::detail::quarterPi;
    double const y = r * std::ldexp((stream.nextDouble() * 2.0 - 1.0), -53);
    reference::DoubleDouble sine;
    reference::DoubleDouble cosine;
    reference::sinCosSmall(math::DoubleDouble{r, y}, sine, cosine);
    CAPTURE(r);
    CAPTURE(y);
    CHECK(reference::errorInUlps(math::detail::sinKernelCorrected(r, y), sine) <= ulpBound);
    CHECK(reference::errorInUlps(math::detail::cosKernelCorrected(r, y), cosine) <= ulpBound);
  }
  // The correction has to move the result by about y cos r and y sin r (to within the rounding of the result).
  double const r = 0.5;
  double const y = 0x1p-54;
  double const moved = math::detail::sinKernelCorrected(r, y) - math::detail::sinKernelCorrected(r, 0.0);
  CHECK(moved > 0.0);
  CHECK(moved <= 0x1p-53);
  double const movedCos = math::detail::cosKernelCorrected(r, y) - math::detail::cosKernelCorrected(r, 0.0);
  CHECK(movedCos < 0.0);
  CHECK(movedCos >= -0x1p-53);
}

TEST_CASE("double_atan2_stays_within_one_ulp_of_the_reference") {
  math::Stream stream(41, 7);
  double worst = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    double const y = (stream.nextDouble() * 2.0 - 1.0) * std::pow(10.0, (stream.nextDouble() * 2.0 - 1.0) * 20.0);
    double const x = (stream.nextDouble() * 2.0 - 1.0) * std::pow(10.0, (stream.nextDouble() * 2.0 - 1.0) * 20.0);
    reference::DoubleDouble const exact = reference::atan2(y, x);
    double const error = reference::errorInUlps(math::atan2(y, x), exact);
    CAPTURE(y);
    CAPTURE(x);
    worst = std::fmax(worst, error);
    CHECK(error <= ulpBound);
  }
  MESSAGE("worst error of atan2: ", worst, " ulp");
}

TEST_CASE("double_atan2_is_within_one_ulp_for_arguments_near_the_bottom_of_the_range") {
  math::Stream stream(41, 9);
  double worst = 0.0;
  for (int i = 0; i < 20'000; ++i) {
    // Both arguments between 2^-1019 and 2^-990: the error term of the division would fall below the normal numbers unless the
    // arguments are scaled up first. atan2 does not change when both are multiplied by 2^300 (exactly), so the reference is
    // taken there, where it is safe.
    double const y = std::ldexp(stream.nextDouble() * 2.0 - 1.0, -1019 + static_cast<int>(stream.next() % 30));
    double const x = std::ldexp(stream.nextDouble() * 2.0 - 1.0, -1019 + static_cast<int>(stream.next() % 30));
    if (std::fabs(y) < 0x1p-1021 && std::fabs(x) < 0x1p-1021) {
      continue; // (a draw that fell into the subnormal numbers)
    }
    double const error = reference::errorInUlps(math::atan2(y, x), reference::atan2(std::ldexp(y, 300), std::ldexp(x, 300)));
    CAPTURE(y);
    CAPTURE(x);
    worst = std::fmax(worst, error);
    CHECK(error <= ulpBound);
  }
  MESSAGE("worst error of atan2 near the bottom of the range: ", worst, " ulp");
}

TEST_CASE("double_atan2_rounds_correctly_where_the_last_terms_of_the_series_decide_the_last_bit") {
  // Ratios just under 1/4 (the largest argument of the series: no breakpoint is subtracted) were searched, 6 million of them, for
  // the inputs where dropping the term x^31/31 or changing the last bit of the coefficient 1/9 gives the neighbouring double.
  // The engine's result there is the correct rounding of the reference's, which the changed series misses.
  struct Input {
    double y;
    double x;
  };
  constexpr Input inputs[] = {
      {0x1.52571f9063a47p-1, 0x1.5d94afb684baep+1}, {0x1.d033f82d955eep+2, 0x1.d45b01afda278p+4},
      {0x1.e88e7c4b3266cp+6, 0x1.f47497437addp+8},  {0x1.c3c207d659ef6p+0, 0x1.c44900eb788e1p+2},
      {0x1.d6c8a4959ba9ap+7, 0x1.dd7ef84a8f806p+9}, {0x1.c3a106818ef92p-12, 0x1.d7d8bfe0af932p-10},
      {0x1.a373ff2af3039p-12, 0x1.dcb7f9ce542e1p-10}, {0x1.9b448a2f3e283p-9, 0x1.ff69e1ed5d5abp-7},
  };
  for (Input const &input : inputs) {
    CAPTURE(input.y);
    CAPTURE(input.x);
    CHECK(bitsOf(math::atan2(input.y, input.x)) == bitsOf(reference::atan2(input.y, input.x).hi));
  }
}

TEST_CASE("double_atan2_is_within_one_ulp_across_the_breakpoints_and_the_octants") {
  math::Stream stream(41, 8);
  // Ratios on both sides of 1/4, 3/4 and 1, and of the swap at 1, in each quadrant: where the argument reduction changes.
  for (double const edge : {0.25, 0.75, 1.0, 0.5, 2.0, 4.0 / 3.0}) {
    for (int i = 0; i < 400; ++i) {
      double ratio = edge;
      for (int k = static_cast<int>(stream.next() % 200); k > 0; --k) {
        ratio = std::nextafter(ratio, stream.next() % 2 == 0 ? 0.0 : inf);
      }
      for (double const sy : {1.0, -1.0}) {
        for (double const sx : {1.0, -1.0}) {
          double const y = sy * ratio;
          double const x = sx;
          CAPTURE(y);
          CAPTURE(x);
          CHECK(reference::errorInUlps(math::atan2(y, x), reference::atan2(y, x)) <= ulpBound);
        }
      }
    }
  }
}

TEST_CASE("double_atan2_agrees_with_the_arbitrary_precision_values") {
  for (support::AtanVector const &row : support::atanVectors) {
    CAPTURE(row.y);
    CAPTURE(row.x);
    double const result = math::atan2(row.y, row.x);
    if (row.high == 0.0) {
      CHECK(result == 0.0);
    } else if (std::fabs(row.high) < 0x1p-1022) {
      CHECK(std::fabs(result - row.high) <= denormMin); // (a denormal answer: one unit is the whole precision there)
    } else {
      CHECK(reference::errorInUlps(result, {row.high, row.low}) <= ulpBound);
    }
  }
}

TEST_CASE("double_atan2_follows_the_c_rules_for_zeros_infinities_and_nans") {
  constexpr std::uint64_t sign = 0x8000000000000000ull;
  double const pi = 0x1.921fb54442d18p+1;
  double const halfPi = 0x1.921fb54442d18p+0;
  double const quarterPi = 0x1.921fb54442d18p-1;
  double const threeQuarterPi = 0x1.2d97c7f3321d2p+1;
  CHECK(bitsOf(math::atan2(0.0, 0.0)) == 0u);
  CHECK(bitsOf(math::atan2(-0.0, 0.0)) == sign);
  CHECK(math::atan2(0.0, -0.0) == pi);
  CHECK(math::atan2(-0.0, -0.0) == -pi);
  CHECK(math::atan2(0.0, -3.0) == pi);
  CHECK(math::atan2(-0.0, -3.0) == -pi);
  CHECK(bitsOf(math::atan2(0.0, 3.0)) == 0u);
  CHECK(bitsOf(math::atan2(-0.0, 3.0)) == sign);
  CHECK(math::atan2(2.0, 0.0) == halfPi);
  CHECK(math::atan2(-2.0, 0.0) == -halfPi);
  CHECK(math::atan2(2.0, -0.0) == halfPi);
  CHECK(math::atan2(inf, inf) == quarterPi);
  CHECK(math::atan2(inf, -inf) == threeQuarterPi);
  CHECK(math::atan2(-inf, inf) == -quarterPi);
  CHECK(math::atan2(-inf, -inf) == -threeQuarterPi);
  CHECK(math::atan2(inf, 5.0) == halfPi);
  CHECK(math::atan2(-inf, 5.0) == -halfPi);
  CHECK(bitsOf(math::atan2(5.0, inf)) == 0u);
  CHECK(math::atan2(5.0, -inf) == pi);
  CHECK(math::atan2(-5.0, -inf) == -pi);
  for (double const v : {0.0, 1.0, -1.0, inf, -inf, notANumber}) {
    CHECK(std::isnan(math::atan2(notANumber, v)));
    CHECK(std::isnan(math::atan2(v, notANumber)));
  }
}

TEST_CASE("double_atan2_of_the_opposite_y_is_the_opposite_angle_and_a_common_scale_changes_nothing") {
  math::Stream stream(41, 9);
  int tested = 0;
  for (int i = 0; i < 50'000; ++i) {
    double const y = fromBits(stream.next());
    double const x = fromBits(stream.next());
    if (!std::isfinite(y) || !std::isfinite(x) || y == 0.0 || x == 0.0) {
      continue;
    }
    CHECK(bitsOf(math::atan2(-y, x)) == (bitsOf(math::atan2(y, x)) ^ 0x8000000000000000ull));
    ++tested;
  }
  CHECK(tested > 40'000);
  // Both coordinates times a power of two that stays in range: the same ratio, so the same bits (this also drives the
  // rescaling of huge and tiny coordinates).
  for (int i = 0; i < 20'000; ++i) {
    double const y = (stream.nextDouble() * 2.0 - 1.0) * 4.0;
    double const x = (stream.nextDouble() * 2.0 - 1.0) * 4.0;
    if (y == 0.0 || x == 0.0) {
      continue;
    }
    for (int const k : {-1000, -950, -200, 200, 950, 1000}) {
      double const sy = std::ldexp(y, k);
      double const sx = std::ldexp(x, k);
      if (!std::isfinite(sy) || !std::isfinite(sx) || std::fabs(sy) < 0x1p-1000 || std::fabs(sx) < 0x1p-1000) {
        continue;
      }
      CAPTURE(y);
      CAPTURE(x);
      CAPTURE(k);
      CHECK(bitsOf(math::atan2(sy, sx)) == bitsOf(math::atan2(y, x)));
    }
  }
}

TEST_CASE("the_breakpoint_constants_of_the_arctangent_are_the_arbitrary_precision_ones") {
  // atan(1/2) and atan(1) as a double and the double nearest to what it leaves out.
  CHECK(math::detail::atanHalfHigh == 0x1.dac670561bb4fp-2);
  CHECK(math::detail::atanHalfLow == 0x1.a2b7f222f65e2p-56);
  CHECK(math::detail::quarterPi == 0x1.921fb54442d18p-1);
  CHECK(math::detail::atanOneLow == 0x1.1a62633145c07p-55);
  CHECK(math::detail::halfPiLow == 0x1.1a62633145c07p-54);
  CHECK(math::detail::piLow == 0x1.1a62633145c07p-53);
  // The pairs are what the arbitrary-precision program gave for atan(1/2) and atan(1), through the vectors.
  math::DoubleDouble const half = math::detail::atanOfRatio({0.5, 0.0});
  CHECK(half.hi == 0x1.dac670561bb4fp-2);
  CHECK(half.lo == doctest::Approx(0x1.a2b7f222f65e2p-56).epsilon(1e-6));
  math::DoubleDouble const one = math::detail::atanOfRatio({1.0, 0.0});
  CHECK(one.hi == 0x1.921fb54442d18p-1);
  CHECK(one.lo == doctest::Approx(0x1.1a62633145c07p-55).epsilon(1e-6));
}

namespace {

// The field of the golden test: 64 rows of 256 samples, each the sine, cosine, angle and the pieces inside, from every kind
// of argument. Each row is hashed on its own and the hash of the row hashes is the answer, so the rows can be made by any
// number of threads and still be combined in the same order.
constexpr std::size_t goldenRows = 64;
constexpr std::size_t goldenColumns = 256;

std::uint64_t goldenRowHash(std::size_t row) {
  math::Stream stream(123, row);
  math::Hasher64 hasher;
  for (std::size_t column = 0; column < goldenColumns; ++column) {
    double const x = finiteOr(fromBits(stream.next()), 0.5);
    double const y = finiteOr(fromBits(stream.next()), -2.0);
    double const moderate = (stream.nextDouble() * 2.0 - 1.0) * std::ldexp(1.0, static_cast<int>(stream.next() % 50));
    hasher.addFloat(math::sin(x));
    hasher.addFloat(math::cos(x));
    hasher.addFloat(math::sin(moderate));
    hasher.addFloat(math::cos(moderate));
    hasher.addFloat(math::atan2(y, x));
    hasher.addFloat(math::atan2(moderate, x));
    double const r = (stream.nextDouble() * 2.0 - 1.0) * math::detail::quarterPi;
    hasher.addFloat(math::detail::sinKernelCorrected(r, 0x1p-60));
    hasher.addFloat(math::detail::cosKernelCorrected(r, 0x1p-60));
    hasher.addFloat(math::detail::atanOfRatio({stream.nextDouble(), 0x1p-60}).hi);
  }
  return hasher.digest();
}

std::uint64_t goldenCombinedHash(std::vector<std::uint64_t> const &rows) {
  math::Hasher64 total;
  for (std::uint64_t const row : rows) {
    total.add(row);
  }
  return total.digest();
}

// This code's own output on the machine it was written on, not a second implementation's (the values behind it are checked
// one by one against the reference above): it says that Windows, Linux, any compiler setting and any number of threads give
// the same bits.
constexpr std::uint64_t goldenTrigDoubleHash = 0xc2beec3999f051c6ull;

} // namespace

TEST_CASE("the_golden_double_trig_field_has_the_same_hash_on_every_machine_and_any_number_of_threads") {
  std::vector<std::uint64_t> reference(goldenRows);
  for (std::size_t row = 0; row < goldenRows; ++row) {
    reference[row] = goldenRowHash(row);
  }
  MESSAGE("golden hash: ", std::hex, goldenCombinedHash(reference));
  CHECK(goldenCombinedHash(reference) == goldenTrigDoubleHash);

  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    for (std::size_t const grain : {std::size_t{1}, std::size_t{5}}) {
      CAPTURE(workers);
      CAPTURE(grain);
      jobs::JobSystem pool(workers);
      std::vector<std::uint64_t> rows(goldenRows);
      pool.parallelFor(goldenRows, grain, [&rows](std::size_t first, std::size_t last) noexcept {
        for (std::size_t row = first; row < last; ++row) {
          rows[row] = goldenRowHash(row);
        }
      });
      CHECK(goldenCombinedHash(rows) == goldenTrigDoubleHash);
    }
  }
}
