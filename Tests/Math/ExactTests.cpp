#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <limits>

#include <doctest/doctest.h>
#include "Math/Exact.hpp"
#include "Math/Random.hpp"

namespace {

constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float notANumber = std::numeric_limits<float>::quiet_NaN();
constexpr float denormMin = std::numeric_limits<float>::denorm_min();

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }
float fromBits(std::uint32_t bits) { return std::bit_cast<float>(bits); }

// The error of `result` against the exact answer `reference`, in units of the gap between floats there. A correctly
// rounded result is at most 0.5. (The reference is a long double: 64 bits of mantissa, so it is far finer than a float.)
double errorInUlps(float result, long double reference) {
  if (std::isinf(result) && reference >= 3.4028235e38L) {
    return 0.0; // (an overflow that is infinity, as it should be)
  }
  float const nearest = static_cast<float>(reference);
  float const magnitude = std::fabs(nearest);
  float gap = std::nextafter(magnitude, inf) - magnitude;
  if (!(gap > 0.0f) || std::isinf(gap)) {
    gap = denormMin;
  }
  return static_cast<double>(std::fabs(static_cast<long double>(result) - reference) / static_cast<long double>(gap));
}

// The bound the functions are held to: correct rounding is 0.5, and an input that sits exactly on the middle between
// two floats may go either way.
constexpr double ulpBound = 0.5001;

} // namespace

TEST_CASE("the_floating_point_environment_is_the_default") {
  // Rule 8 of ADR 002: round to nearest, and subnormal numbers are not flushed to zero. A library that changes either
  // on a thread would change every result below.
  CHECK(std::fegetround() == FE_TONEAREST);
  volatile float tiny = denormMin;
  CHECK(tiny > 0.0f);
  volatile float half = 0.5f;
  CHECK(tiny * half == 0.0f); // (ties to even: half the smallest subnormal rounds to zero)
  volatile float quarter = 0.25f;
  volatile float threeTinies = denormMin * 3.0f;
  CHECK(threeTinies * quarter == denormMin); // (0.75 rounds to 1 tiny, and is not flushed)
}

TEST_CASE("exp_is_correctly_rounded_over_its_whole_range") {
  math::Stream stream(1, 1);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = static_cast<float>(stream.nextDouble() * 200.0 - 110.0);
    double const error = errorInUlps(math::exp(x), expl(static_cast<long double>(x)));
    worst = std::fmax(worst, error);
  }
  for (int i = 0; i < 100'000; ++i) {
    float const x = static_cast<float>(stream.nextDouble() * 2.0 - 1.0);
    worst = std::fmax(worst, errorInUlps(math::exp(x), expl(static_cast<long double>(x))));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("exp2_is_correctly_rounded_over_its_whole_range") {
  math::Stream stream(2, 1);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = static_cast<float>(stream.nextDouble() * 285.0 - 155.0);
    worst = std::fmax(worst, errorInUlps(math::exp2(x), exp2l(static_cast<long double>(x))));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("log2_is_correctly_rounded_for_every_kind_of_float") {
  math::Stream stream(3, 1);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = fromBits(static_cast<std::uint32_t>(stream.next()) & 0x7fffffffu);
    if (!std::isfinite(x) || x <= 0.0f) {
      continue; // (a NaN, an infinity or zero: the special cases have a test of their own)
    }
    worst = std::fmax(worst, errorInUlps(math::log2(x), log2l(static_cast<long double>(x))));
  }
  for (int i = 0; i < 100'000; ++i) {
    float const x = static_cast<float>(0.5 + stream.nextDouble() * 1.5); // around 1, where the logarithm is near 0
    worst = std::fmax(worst, errorInUlps(math::log2(x), log2l(static_cast<long double>(x))));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("pow_is_correctly_rounded_for_the_cases_the_generator_uses") {
  math::Stream stream(4, 1);
  double worst = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    float const base = static_cast<float>(0.0001 + stream.nextDouble() * 100.0);
    float const power = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
    worst = std::fmax(worst, errorInUlps(math::pow(base, power), powl(static_cast<long double>(base), static_cast<long double>(power))));
  }
  // A colour channel to the power 2.2 (the gamma of the first generator), and smoothstep results to a sharpness.
  for (int i = 0; i < 100'000; ++i) {
    float const unit = static_cast<float>(stream.nextDouble());
    worst = std::fmax(worst, errorInUlps(math::pow(unit, 2.2f), powl(static_cast<long double>(unit), static_cast<long double>(2.2f))));
  }
  // A negative base with a whole power.
  for (int i = 0; i < 100'000; ++i) {
    float const base = -static_cast<float>(0.01 + stream.nextDouble() * 20.0);
    float const power = static_cast<float>(static_cast<int>(stream.nextDouble() * 12.0) - 6);
    worst = std::fmax(worst, errorInUlps(math::pow(base, power), powl(static_cast<long double>(base), static_cast<long double>(power))));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("exp2_and_log2_are_exact_on_powers_of_two_including_subnormals") {
  for (int k = -149; k <= 127; ++k) {
    CAPTURE(k);
    float const power = std::ldexp(1.0f, k);
    CHECK(math::exp2(static_cast<float>(k)) == power);
    CHECK(math::log2(power) == static_cast<float>(k));
  }
  CHECK(bitsOf(math::log2(1.0f)) == 0u); // +0, not -0
  CHECK(math::exp(0.0f) == 1.0f);
  CHECK(math::exp(-0.0f) == 1.0f);
}

TEST_CASE("pow_gives_the_obvious_answers_exactly") {
  for (int k = -10; k <= 10; ++k) {
    CAPTURE(k);
    CHECK(math::pow(2.0f, static_cast<float>(k)) == std::ldexp(1.0f, k));
  }
  CHECK(math::pow(10.0f, 3.0f) == 1000.0f);
  CHECK(math::pow(10.0f, -3.0f) == 0.001f);
  CHECK(math::pow(-8.0f, 3.0f) == -512.0f);
  CHECK(math::pow(-2.0f, 2.0f) == 4.0f);
  CHECK(math::pow(-2.0f, -3.0f) == -0.125f);
  CHECK(math::pow(9.0f, 0.5f) == 3.0f);
  // The ends of the range: the largest float is the one that rounds closest to the overflow, the smallest subnormal the
  // one closest to underflow, and both have to come back as themselves.
  CHECK(math::pow(std::numeric_limits<float>::max(), 1.0f) == std::numeric_limits<float>::max());
  CHECK(math::pow(std::numeric_limits<float>::denorm_min(), 1.0f) == denormMin);
  CHECK(math::pow(std::numeric_limits<float>::min(), 1.0f) == std::numeric_limits<float>::min());
  // 50859008^5 is 0.475 * 2^103 above the largest float and still under the point where rounding gives infinity
  // (2^128 - 2^103, a half step above it): the answer is the largest float, and a threshold at the largest float itself
  // would make it infinity.
  CHECK(math::pow(50859008.0f, 5.0f) == std::numeric_limits<float>::max());
  math::Stream stream(5, 1);
  for (int i = 0; i < 10'000; ++i) {
    float const x = static_cast<float>(stream.nextDouble() * 1000.0 + 0.001);
    CHECK(math::pow(x, 1.0f) == x);
    CHECK(math::pow(x, 0.0f) == 1.0f);
    CHECK(math::pow(1.0f, x) == 1.0f);
  }
}

TEST_CASE("exp_exp2_log2_special_values") {
  CHECK(math::exp(-inf) == 0.0f);
  CHECK(math::exp(inf) == inf);
  CHECK(std::isnan(math::exp(notANumber)));
  CHECK(math::exp(89.0f) == inf);
  CHECK(math::exp(1000.0f) == inf);
  CHECK(math::exp(-104.5f) == 0.0f);
  CHECK(math::exp(-1000.0f) == 0.0f);

  CHECK(math::exp2(-inf) == 0.0f);
  CHECK(math::exp2(inf) == inf);
  CHECK(std::isnan(math::exp2(notANumber)));
  CHECK(math::exp2(128.0f) == inf);
  CHECK(math::exp2(127.99999f) < inf);
  CHECK(math::exp2(-149.0f) == denormMin);
  CHECK(math::exp2(-150.0f) == 0.0f);  // half the smallest subnormal: ties to even, which is zero
  CHECK(math::exp2(-149.5f) == denormMin); // 0.7 of it rounds up
  CHECK(math::exp2(-151.5f) == 0.0f);

  CHECK(math::log2(0.0f) == -inf);
  CHECK(math::log2(-0.0f) == -inf);
  CHECK(std::isnan(math::log2(-1.0f)));
  CHECK(std::isnan(math::log2(-inf)));
  CHECK(math::log2(inf) == inf);
  CHECK(std::isnan(math::log2(notANumber)));
}

TEST_CASE("pow_special_values_follow_the_c_rules_for_finite_arguments") {
  // Anything to the power 0 is 1, even NaN; 1 to anything is 1, even NaN.
  CHECK(math::pow(notANumber, 0.0f) == 1.0f);
  CHECK(math::pow(0.0f, 0.0f) == 1.0f);
  CHECK(math::pow(-3.0f, 0.0f) == 1.0f);
  CHECK(math::pow(1.0f, notANumber) == 1.0f);
  CHECK(math::pow(1.0f, 12345.0f) == 1.0f);
  CHECK(std::isnan(math::pow(notANumber, 2.0f)));
  CHECK(std::isnan(math::pow(2.0f, notANumber)));

  // Zero.
  CHECK(math::pow(0.0f, 2.0f) == 0.0f);
  CHECK(bitsOf(math::pow(0.0f, 3.0f)) == 0u);
  CHECK(bitsOf(math::pow(-0.0f, 3.0f)) == 0x80000000u); // -0 to an odd power keeps its sign
  CHECK(bitsOf(math::pow(-0.0f, 2.0f)) == 0u);
  CHECK(bitsOf(math::pow(-0.0f, 2.5f)) == 0u);
  CHECK(math::pow(0.0f, -1.0f) == inf);
  CHECK(math::pow(0.0f, -2.0f) == inf);
  CHECK(math::pow(-0.0f, -3.0f) == -inf);
  CHECK(math::pow(-0.0f, -2.0f) == inf);

  // A negative base: a whole power keeps the sign for an odd one, a fraction has no answer.
  CHECK(std::isnan(math::pow(-2.0f, 0.5f)));
  CHECK(std::isnan(math::pow(-2.0f, 2.5f)));
  CHECK(math::pow(-1.5f, 16777216.0f) > 0.0f); // (every float of 2^24 or more is even)
  CHECK(math::pow(-1.0001f, 100001.0f) < 0.0f);

  // Overflow and underflow.
  CHECK(math::pow(100.0f, 30.0f) == inf);
  CHECK(math::pow(10.0f, 39.0f) == inf);
  CHECK(math::pow(10.0f, -50.0f) == 0.0f);
  CHECK(math::pow(0.5f, 150.0f) == 0.0f);
  CHECK(math::pow(0.5f, 149.0f) == denormMin);

  // Infinite arguments are not supported (documented): NaN, except for the two rules at the top.
  CHECK(std::isnan(math::pow(inf, 2.0f)));
  CHECK(std::isnan(math::pow(2.0f, inf)));
  CHECK(std::isnan(math::pow(-inf, 3.0f)));
  CHECK(math::pow(inf, 0.0f) == 1.0f);
  CHECK(math::pow(1.0f, inf) == 1.0f);
}

TEST_CASE("exp_and_exp2_overflow_exactly_where_the_exact_answer_does") {
  // Around the largest float's logarithm, 88.72283905..., and the first power of two that does not fit, 128.
  float x = 88.7228f;
  for (int i = 0; i < 40; ++i) {
    long double const reference = expl(static_cast<long double>(x));
    bool const fits = reference < 340282356779733661637539395458142568448.0L; // 2^128 - 2^103
    CAPTURE(x);
    CHECK((math::exp(x) < inf) == fits);
    x = std::nextafter(x, inf);
  }
  float y = 127.99998f;
  for (int i = 0; i < 20; ++i) {
    CAPTURE(y);
    CHECK((math::exp2(y) < inf) == (y < 128.0f));
    y = std::nextafter(y, inf);
  }
}

TEST_CASE("exp_has_these_bits_on_every_machine") {
  // Each value is also the correctly rounded float of the exact answer (checked against a long double when it was made).
  struct Row {
    float x;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {-100.0f, 0x0000001bu}, {-87.5f, 0x006cb2bcu}, {-10.0f, 0x383e6bceu}, {-1.0f, 0x3ebc5ab2u},
      {-0.5f, 0x3f1b4598u},   {0.0f, 0x3f800000u},   {1e-8f, 0x3f800000u},  {0.1f, 0x3f8d763eu},
      {0.5f, 0x3fd3094cu},    {1.0f, 0x402df854u},   {2.0f, 0x40ec7326u},   {10.0f, 0x46ac14eeu},
      {50.0f, 0x638c881fu},   {88.0f, 0x7ef882b7u},  {88.7f, 0x7f7a37fcu},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::exp(row.x)) == row.bits);
  }
}

TEST_CASE("exp2_has_these_bits_on_every_machine") {
  struct Row {
    float x;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {-149.0f, 0x00000001u}, {-126.5f, 0x005a827au}, {-10.25f, 0x3a5744fdu}, {-1.0f, 0x3f000000u},
      {-0.3f, 0x3f4fefc6u},   {0.0f, 0x3f800000u},    {0.3f, 0x3f9d9624u},    {0.5f, 0x3fb504f3u},
      {1.0f, 0x40000000u},    {3.7f, 0x414fefc6u},    {10.0f, 0x44800000u},   {127.5f, 0x7f3504f3u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::exp2(row.x)) == row.bits);
  }
}

TEST_CASE("log2_has_these_bits_on_every_machine") {
  struct Row {
    float x;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {1.4e-45f, 0xc3150000u}, {1e-30f, 0xc2c750d1u}, {0.001f, 0xc11f73dau}, {0.1f, 0xc0549a78u},
      {0.5f, 0xbf800000u},     {0.75f, 0xbed47fccu},  {1.0f, 0x00000000u},   {1.0000001f, 0x3438aa3au},
      {1.5f, 0x3f15c01au},     {3.0f, 0x3fcae00du},   {10.0f, 0x40549a78u},  {1000.0f, 0x411f73dau},
      {1e30f, 0x42c750d1u},    {3.4e38f, 0x42ffff63u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::log2(row.x)) == row.bits);
  }
}

TEST_CASE("log_is_correctly_rounded_for_every_kind_of_float") {
  math::Stream stream(9, 1);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = fromBits(static_cast<std::uint32_t>(stream.next()) & 0x7fffffffu);
    if (!std::isfinite(x) || x <= 0.0f) {
      continue;
    }
    worst = std::fmax(worst, errorInUlps(math::log(x), logl(static_cast<long double>(x))));
  }
  for (int i = 0; i < 100'000; ++i) {
    float const x = static_cast<float>(0.5 + stream.nextDouble() * 1.5); // around 1, where the logarithm is near 0
    worst = std::fmax(worst, errorInUlps(math::log(x), logl(static_cast<long double>(x))));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("log_special_values") {
  CHECK(math::log(0.0f) == -inf);
  CHECK(math::log(-0.0f) == -inf);
  CHECK(std::isnan(math::log(-1.0f)));
  CHECK(std::isnan(math::log(-inf)));
  CHECK(std::isnan(math::log(-denormMin)));
  CHECK(math::log(inf) == inf);
  CHECK(std::isnan(math::log(notANumber)));
  CHECK(bitsOf(math::log(1.0f)) == 0u); // (+0, not -0)
}

TEST_CASE("log_has_these_bits_on_every_machine") {
  // Each value is also the correctly rounded float of the exact answer (checked against a long double, and against a
  // big-integer computation, when it was made).
  struct Row {
    std::uint32_t x;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {0x00000001u, 0xc2ce8ed0u}, {0x0da24260u, 0xc28a27b5u}, {0x3a83126fu, 0xc0dd0c55u}, {0x3dcccccdu, 0xc0135d8eu},
      {0x3f000000u, 0xbf317218u}, {0x3f400000u, 0xbe934b11u}, {0x3f800000u, 0x00000000u}, {0x3f800001u, 0x33ffffffu},
      {0x3fc00000u, 0x3ecf991fu}, {0x40000000u, 0x3f317218u}, {0x402df854u, 0x3f7fffffu}, {0x40400000u, 0x3f8c9f54u},
      {0x41200000u, 0x40135d8eu}, {0x447a0000u, 0x40dd0c55u}, {0x7149f2cau, 0x428a27b5u}, {0x7f7fffffu, 0x42b17218u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::log(fromBits(row.x))) == row.bits);
  }
}

TEST_CASE("log_has_these_bits_for_the_floats_that_depend_on_the_last_digit_of_ln2") {
  // A run over every positive float found six whose result changes when the double ln2 is one unit in its last place
  // lower: each lies within 3e-9 ULP of the middle between two floats (a float is 6e-8 of its value wide, a double's last
  // place 1e-16). Four are the correctly rounded float of the exact answer and two are its neighbour, by 6e-10 and 3e-10 ULP
  // over the half (0x3c413d3a and 0x41178feb): the near-tie case that the bound of 0.5001 ULP allows and the design states.
  // Without these rows the constant could lose its last digit and no test would notice.
  struct Row {
    std::uint32_t x;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {0x1a8446cbu, 0xc24d0a45u}, {0x38dcbe38u, 0xc1128ba4u}, {0x3c413d3au, 0xc08e1590u},
      {0x41178febu, 0x400fe5e8u}, {0x4d604ebeu, 0x419a352cu}, {0x66a8c860u, 0x42595e46u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::log(fromBits(row.x))) == row.bits);
  }
}

TEST_CASE("pow_has_these_bits_on_every_machine") {
  struct Row {
    float x;
    float y;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {0.5f, 2.2f, 0x3e5edc66u},        {0.9f, 2.2f, 0x3f4b0944u},  {0.01f, 2.2f, 0x3826fa6cu},  {2.0f, 10.0f, 0x44800000u},
      {10.0f, -3.0f, 0x3a83126fu},      {0.3f, 0.5f, 0x3f0c378cu},  {7.5f, 1.5f, 0x41a45118u},   {1.0001f, 10000.0f, 0x402dfd7eu},
      {-2.0f, 3.0f, 0xc1000000u},       {-1.5f, 2.0f, 0x40100000u}, {0.001f, 0.001f, 0x3f7e3cdau}, {100.0f, 30.0f, 0x7f800000u},
      {0.5f, 0.82f, 0x3f110257u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CAPTURE(row.y);
    CHECK(bitsOf(math::pow(row.x, row.y)) == row.bits);
  }
}

TEST_CASE("the_series_inside_exp_and_log2_are_accurate_to_double_precision") {
  // The float functions are held to 0.5001 ULP, and that cannot see a slip as small as a double's rounding: a series that
  // is 1e-12 off flips the rounding of one float in 100,000, and a flipped rounding still lands within 0.5001 ULP of the
  // true value. So the series themselves, which work in double, are held to double precision against a long double.
  math::Stream stream(8, 1);
  double worstExp = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    double const r = stream.nextDouble() * 0.7 - 0.35;
    long double const exact = expl(static_cast<long double>(r));
    worstExp = std::fmax(worstExp, static_cast<double>(fabsl((math::detail::expSmall(r) - exact) / exact)));
  }
  CHECK(worstExp < 1e-15); // (3 or 4 ulps at most are expected; the largest seen is 1e-16)

  double worstLog = 0.0;
  int tested = 0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = fromBits(static_cast<std::uint32_t>(stream.next()) & 0x7fffffffu);
    if (!std::isfinite(x) || x <= 0.0f || x == 1.0f) {
      continue;
    }
    long double const exact = log2l(static_cast<long double>(x));
    worstLog = std::fmax(worstLog, static_cast<double>(fabsl((math::detail::log2OfDouble(static_cast<double>(x)) - exact) / exact)));
    ++tested;
  }
  for (int i = 0; i < 20'000; ++i) {
    double const x = 0.6 + stream.nextDouble() * 1.8; // around 1, where the series is at its smallest
    long double const exact = log2l(static_cast<long double>(x));
    worstLog = std::fmax(worstLog, static_cast<double>(fabsl((math::detail::log2OfDouble(x) - exact) / exact)));
    ++tested;
  }
  CHECK(tested > 100'000);
  CHECK(worstLog < 1e-15);
}

TEST_CASE("the_series_inside_exp_and_log2_have_these_bits_on_every_machine") {
  // Any change to a coefficient moves these, even one too small for the checks above to see.
  struct Row {
    double x;
    std::uint64_t bits;
  };
  constexpr Row expRows[] = {
      {-0.35, 0x3fe68cce09671f71ull}, {-0.2, 0x3fea330ad6166159ull},  {-0.0625, 0x3fee0fabfbc702a4ull},
      {0.0, 0x3ff0000000000000ull},   {1e-9, 0x3ff000000044b830ull},  {0.1, 0x3ff1aec7b35a00d4ull},
      {0.2, 0x3ff38add9e58ac8dull},   {0.3, 0x3ff599058c8c1a96ull},   {0.35, 0x3ff6b4802c805decull},
  };
  for (Row const &row : expRows) {
    CAPTURE(row.x);
    CHECK(std::bit_cast<std::uint64_t>(math::detail::expSmall(row.x)) == row.bits);
  }
  constexpr Row logRows[] = {
      {0.7, 0xbfe0776228967d12ull},    {0.75, 0xbfda8ff971810a5dull},   {0.9, 0xbfc374d65d9e608dull},
      {1.0000001, 0x3e835d0fea5fccb7ull}, {1.3, 0x3fd83988d0c1f60eull}, {1.5, 0x3fe2b803473f7ad2ull},
      {2.5, 0x3ff5269e12f346e2ull},    {3.0, 0x3ff95c01a39fbd69ull},    {10.0, 0x400a934f0979a371ull},
      {1000.0, 0x4023ee7b471b3a95ull}, {1e30, 0x4058ea1a18e2093aull},   {1.401298464324817e-45, 0xc062a00000000000ull},
      {3.4028234663852886e38, 0x405fffffffa3aae2ull},
  };
  for (Row const &row : logRows) {
    CAPTURE(row.x);
    CHECK(std::bit_cast<std::uint64_t>(math::detail::log2OfDouble(row.x)) == row.bits);
  }
}
