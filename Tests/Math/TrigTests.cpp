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
#include "Math/Trig.hpp"

namespace {

constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float notANumber = std::numeric_limits<float>::quiet_NaN();
constexpr float denormMin = std::numeric_limits<float>::denorm_min();
constexpr float maxFloat = std::numeric_limits<float>::max();

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }
float fromBits(std::uint32_t bits) { return std::bit_cast<float>(bits); }
std::uint64_t bitsOf(double value) { return std::bit_cast<std::uint64_t>(value); }

// The error of `result` against the exact answer `reference`, in units of the gap between floats there. A correctly
// rounded result is at most 0.5. (The reference is a long double: 64 bits of mantissa, so it is far finer than a float.)
double errorInUlps(float result, long double reference) {
  float const nearest = static_cast<float>(reference);
  float const magnitude = std::fabs(nearest);
  float gap = std::nextafter(magnitude, inf) - magnitude;
  if (!(gap > 0.0f) || std::isinf(gap)) {
    gap = denormMin;
  }
  return static_cast<double>(std::fabs(static_cast<long double>(result) - reference) / static_cast<long double>(gap));
}

// The bound the functions are held to: correct rounding is 0.5, and an input that sits within 1e-14 of the middle between
// two floats may go either way.
constexpr double ulpBound = 0.5001;

constexpr long double halfPiLong = 1.57079632679489661923132169163975144L;
constexpr long double twoOverPiLong = 0.636619772367581343075535053490057448L;

// A float of any size up to 2^`topExponent` (so a subnormal is possible), any sign, made from random bits.
float randomSmallFloat(math::Stream &stream, std::uint32_t topExponent) {
  std::uint64_t const bits = stream.next();
  std::uint32_t const exponent = static_cast<std::uint32_t>((bits >> 40) % (127 + topExponent));
  return fromBits((static_cast<std::uint32_t>(bits >> 63) << 31) | (exponent << 23) | (static_cast<std::uint32_t>(bits) & 0x7fffffu));
}

} // namespace

TEST_CASE("sin_is_correctly_rounded_for_arguments_up_to_a_thousand") {
  math::Stream stream(21, 1);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = static_cast<float>(stream.nextDouble() * 2000.0 - 1000.0);
    long double const reference = sinl(static_cast<long double>(x));
    if (std::fabs(x) > 1.0f && std::fabs(reference) < 1e-3L) {
      continue; // (the x87 sine loses digits to its own 66-bit pi when the answer is near zero; larger answers are safe)
    }
    worst = std::fmax(worst, errorInUlps(math::sin(x), reference));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("cos_is_correctly_rounded_for_arguments_up_to_a_thousand") {
  math::Stream stream(22, 1);
  double worst = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = static_cast<float>(stream.nextDouble() * 2000.0 - 1000.0);
    long double const reference = cosl(static_cast<long double>(x));
    if (std::fabs(reference) < 1e-3L) {
      continue;
    }
    worst = std::fmax(worst, errorInUlps(math::cos(x), reference));
  }
  CHECK(worst <= ulpBound);
}

TEST_CASE("sin_and_cos_are_correctly_rounded_in_every_binade_from_subnormal_to_eight") {
  math::Stream stream(23, 1);
  double worstSin = 0.0;
  double worstCos = 0.0;
  for (int i = 0; i < 200'000; ++i) {
    float const x = randomSmallFloat(stream, 3);
    worstSin = std::fmax(worstSin, errorInUlps(math::sin(x), sinl(static_cast<long double>(x))));
    worstCos = std::fmax(worstCos, errorInUlps(math::cos(x), cosl(static_cast<long double>(x))));
  }
  CHECK(worstSin <= ulpBound);
  CHECK(worstCos <= ulpBound);
}

TEST_CASE("sin_and_cos_have_these_bits_on_every_machine") {
  // Each value is the correctly rounded float of the exact answer, from a big-integer computation made when the rows were
  // written (so not this code's own output). They cover the whole range of floats, 3.4e38 and subnormals included, and
  // the six floats nearest to a multiple of pi/2 that the search found (0x6f79be45, 0x50a3e87f, 0x437ce5f1, 0x4c2332e9,
  // 0x5c07bcd0 and 0x7ebdcda0: each is within 2^-26 of a quarter turn, the worst 2^-29.9), where the reduction has to
  // keep its digits for the result to come out right.
  struct Row {
    std::uint32_t x;
    std::uint32_t sin;
    std::uint32_t cos;
  };
  constexpr Row rows[] = {
      {0x00000000u, 0x00000000u, 0x3f800000u}, {0x80000000u, 0x80000000u, 0x3f800000u},
      {0x00000001u, 0x00000001u, 0x3f800000u}, {0x1e3ce508u, 0x1e3ce508u, 0x3f800000u},
      {0x38d1b717u, 0x38d1b717u, 0x3f800000u}, {0x3dcccccdu, 0x3dcc7577u, 0x3f7eb898u},
      {0x3f000000u, 0x3ef57744u, 0x3f60a940u}, {0x3f490fdbu, 0x3f3504f3u, 0x3f3504f3u},
      {0x3f800000u, 0x3f576aa4u, 0x3f0a5140u}, {0x3fc90fdbu, 0x3f800000u, 0xb33bbd2eu},
      {0x40000000u, 0x3f68c7b7u, 0xbed51133u}, {0x40490fdbu, 0xb3bbbd2eu, 0xbf800000u},
      {0x4096cbe4u, 0xbf800000u, 0x324cde2eu}, {0x40c90fdbu, 0x343bbd2eu, 0x3f800000u},
      {0x41200000u, 0xbf0b44f8u, 0xbf56cd64u}, {0x42c80000u, 0xbf01a12eu, 0x3f5cc0eeu},
      {0x447a0000u, 0x3f53ae61u, 0x3f0ff813u}, {0x4640e6b6u, 0xbf344b08u, 0x3f35be20u},
      {0x49742400u, 0xbeb33259u, 0x3f6fcefdu}, {0x4b000000u, 0x3edd4fa3u, 0xbf66d965u},
      {0x501502f9u, 0xbef99a64u, 0x3f5f84c5u}, {0x60ad78ecu, 0x3f281569u, 0x3f411723u},
      {0x7149f2cau, 0xbf4a89b0u, 0xbf1c9222u}, {0x7f7fffffu, 0xbf0599b3u, 0x3f5a5f96u},
      {0xc0200000u, 0xbf193578u, 0xbf4d17bfu}, {0xc2c80000u, 0x3f01a12eu, 0x3f5cc0eeu},
      {0xf149f2cau, 0x3f4a89b0u, 0xbf1c9222u}, {0x6f79be45u, 0x3f800000u, 0xb0ddeea9u},
      {0x50a3e87fu, 0x3f800000u, 0xb10a4ed8u}, {0x437ce5f1u, 0x3f800000u, 0xb18fd1deu},
      {0x4c2332e9u, 0xbf800000u, 0x32493de6u}, {0x5c07bcd0u, 0xbf800000u, 0x32642cfeu},
      {0x7ebdcda0u, 0xbf800000u, 0xb2c6a3ddu}, {0x7f000000u, 0x3f1f9631u, 0x3f482b8fu},
      {0x7e800000u, 0x3ea91216u, 0x3f71a3c8u}, {0x7d800000u, 0x3dac19f9u, 0x3f7f1831u},
      {0x00800000u, 0x00800000u, 0x3f800000u}, {0x007fffffu, 0x007fffffu, 0x3f800000u},
      // On both sides of pi/4, pi/2, pi and 2 pi, where the direct series and the reduction meet and where a cosine or a
      // sine is as small as 7e-8, so that its digits are all that is left.
      {0x3f490fdau, 0x3f3504f3u, 0x3f3504f4u}, {0x3f490fdcu, 0x3f3504f4u, 0x3f3504f2u},
      {0x3fc90fdau, 0x3f800000u, 0x33a22169u}, {0x3fc90fdcu, 0x3f800000u, 0xb42eef4cu},
      {0x40490fdau, 0x34222169u, 0xbf800000u}, {0x40490fdcu, 0xb4aeef4cu, 0xbf800000u},
      {0x40c90fdau, 0xb4a22169u, 0x3f800000u}, {0x40c90fdcu, 0x352eef4cu, 0x3f800000u},
      {0xbfc90fdau, 0xbf800000u, 0x33a22169u}, {0xbf490fdau, 0xbf3504f3u, 0x3f3504f4u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::sin(fromBits(row.x))) == row.sin);
    CHECK(bitsOf(math::cos(fromBits(row.x))) == row.cos);
  }
}

TEST_CASE("sin_and_cos_special_values") {
  for (float const x : {inf, -inf, notANumber, -notANumber}) {
    CHECK(std::isnan(math::sin(x)));
    CHECK(std::isnan(math::cos(x)));
  }
  CHECK(bitsOf(math::sin(0.0f)) == 0u);
  CHECK(bitsOf(math::sin(-0.0f)) == 0x80000000u); // (the sign of a zero stays)
  CHECK(math::cos(0.0f) == 1.0f);
  CHECK(math::cos(-0.0f) == 1.0f);
  CHECK(math::sin(denormMin) == denormMin);
  CHECK(math::sin(-denormMin) == -denormMin);
  CHECK(math::cos(denormMin) == 1.0f);
  CHECK(std::fabs(math::sin(maxFloat)) < 1.0f); // (the largest float is an ordinary argument)
  CHECK(std::fabs(math::cos(-maxFloat)) < 1.0f);
}

TEST_CASE("sin_is_odd_and_cos_is_even_to_the_last_bit_for_every_kind_of_float") {
  math::Stream stream(24, 1);
  int tested = 0;
  for (int i = 0; i < 100'000; ++i) {
    float const x = fromBits(static_cast<std::uint32_t>(stream.next()) & 0x7fffffffu);
    if (!std::isfinite(x)) {
      continue;
    }
    CAPTURE(x);
    CHECK(bitsOf(math::sin(-x)) == (bitsOf(math::sin(x)) ^ 0x80000000u));
    CHECK(bitsOf(math::cos(-x)) == bitsOf(math::cos(x)));
    ++tested;
  }
  CHECK(tested > 90'000);
}

TEST_CASE("the_reduction_by_quarter_turns_matches_a_long_double_for_moderate_arguments") {
  math::Stream stream(25, 1);
  int tested = 0;
  for (int i = 0; i < 100'000; ++i) {
    float const x = static_cast<float>(0.78 + stream.nextDouble() * 100'000.0);
    long double const turns = static_cast<long double>(x) * twoOverPiLong;
    long double const nearest = roundl(turns);
    if (std::fabs(static_cast<double>(turns - nearest)) > 0.49) {
      continue; // (almost halfway between two quarter turns: the long double could pick the other one)
    }
    math::detail::Reduced const reduced = math::detail::reduceByQuarterTurns(x);
    CAPTURE(x);
    CHECK(reduced.quadrant == static_cast<unsigned>(static_cast<long long>(nearest) & 3));
    CHECK(std::fabs(static_cast<long double>(reduced.r) - (static_cast<long double>(x) - nearest * halfPiLong)) < 1e-13L);
    CHECK(std::fabs(reduced.r) <= math::detail::quarterPi * (1.0 + 1e-15));
    ++tested;
  }
  CHECK(tested > 90'000);
}

TEST_CASE("the_reduction_by_quarter_turns_has_these_values_for_hard_arguments") {
  // From a big-integer computation: the quadrant, and r to 1e-15 (the bits are this code's, pinned so that a change to
  // the last digits of r shows). The six floats nearest to a multiple of pi/2 are in it, and the largest float.
  struct Row {
    std::uint32_t x;
    unsigned quadrant;
    std::uint64_t r;
  };
  constexpr Row rows[] = {
      {0x6f79be45u, 1, 0x3e1bbdd52a58eafbull}, {0x50a3e87fu, 1, 0x3e2149dafd6b8986ull}, {0x437ce5f1u, 1, 0x3e31fa3bb9a07e78ull},
      {0x4c2332e9u, 3, 0x3e4927bcc77af478ull}, {0x5c07bcd0u, 3, 0x3e4c859fbdb38236ull}, {0x7ebdcda0u, 3, 0xbe58d47b9995cab9ull},
      {0x4096cbe4u, 3, 0x3e499bc5b961b1adull}, {0x3f490fdcu, 1, 0xbfe921fb28885a31ull}, {0x3f800000u, 1, 0xbfe243f6a8885a31ull},
      {0x40490fdbu, 2, 0x3e7777a5cf72ceceull}, {0x4b000000u, 2, 0xbfdc9b6498c1137full}, {0x7f7fffffu, 0, 0xbfe191cfe681daf6ull},
      {0x5f000000u, 1, 0xbf882ac8377ff216ull}, {0x7e800000u, 0, 0x3fd589bfb31f1687ull}, {0x3f4a0000u, 1, 0xbfe903f6a8885a30ull},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    math::detail::Reduced const reduced = math::detail::reduceByQuarterTurns(fromBits(row.x));
    CHECK(reduced.quadrant == row.quadrant);
    CHECK(bitsOf(reduced.r) == row.r);
  }
}

TEST_CASE("no_float_above_pi_over_four_is_within_a_billionth_of_a_radian_of_a_multiple_of_pi_over_two") {
  // The reduction reads the fraction's 64 significant bits from the first three words of the product, which holds because
  // the fraction always has a bit set in the first word, with 31 leading zeros at most. A run over all 1,077,342,245
  // floats above pi/4 (a program of its own, a second on 16 threads) found the nearest to be 0x6f79be45 at 1.61e-9 radians
  // (the next, 0x50a3e87f, at 2.01e-9; both are pinned above) and compared this reduction with a plainer one on every
  // float, bit for bit. Here every 997th float is held to the same bound, so a table or a window that slips shows at once.
  std::uint32_t const first = bitsOf(static_cast<float>(math::detail::quarterPi));
  double nearest = 1.0;
  for (std::uint32_t bits = first; bits < 0x7f7fffffu - 997u; bits += 997u) {
    float const x = fromBits(bits);
    if (std::fabs(static_cast<double>(x)) <= math::detail::quarterPi) {
      continue;
    }
    nearest = std::fmin(nearest, std::fabs(math::detail::reduceByQuarterTurns(x).r));
  }
  CHECK(nearest > 1.5e-9);
}

TEST_CASE("the_digits_of_two_over_pi_can_be_read_from_any_position") {
  // Digit i (the first after the point is 1) of the table, by bits. Positions before 1 are zeros: they are the places of
  // 4 and up, which are left out because they only add whole turns.
  auto const digit = [](int position) -> std::uint32_t {
    if (position < 1) {
      return 0;
    }
    return (math::detail::twoOverPi[(position - 1) / 32] >> (31 - (position - 1) % 32)) & 1u;
  };
  constexpr int tableDigits = static_cast<int>(std::size(math::detail::twoOverPi)) * 32;
  for (int first = -40; first + 31 < tableDigits; ++first) {
    std::uint32_t expected = 0;
    for (int j = 0; j < 32; ++j) {
      expected = (expected << 1) | digit(first + j);
    }
    CAPTURE(first);
    CHECK(math::detail::twoOverPiDigits(first) == expected);
  }
  // The table is 2/pi: its first 96 digits are the first 96 of 0.6366197723675813430755350534900574...
  long double sum = 0.0L;
  long double weight = 1.0L / 4294967296.0L;
  for (int word = 0; word < 3; ++word) {
    sum += static_cast<long double>(math::detail::twoOverPi[word]) * weight;
    weight /= 4294967296.0L;
  }
  CHECK(std::fabs(static_cast<double>(sum - twoOverPiLong)) < 1e-27);
}

TEST_CASE("the_table_of_two_over_pi_has_these_nine_words") {
  // floor(2^288 * 2/pi) in nine 32-bit words, worked out apart from the engine with Python's integers (pi by Machin's
  // formula at 1000 bits). The last words only move bits no result can show (the largest floats read them, and what they
  // add is far below a double's last digit), so no other test can tell a wrong digit there: this one pins the data.
  constexpr std::uint32_t expected[9] = {0xA2F9836Eu, 0x4E441529u, 0xFC2757D1u, 0xF534DDC0u, 0xDB629599u,
                                         0x3C439041u, 0xFE5163ABu, 0xDEBBC561u, 0xB7246E3Au};
  static_assert(std::size(math::detail::twoOverPi) == std::size(expected));
  for (std::size_t word = 0; word < std::size(expected); ++word) {
    CAPTURE(word);
    CHECK(math::detail::twoOverPi[word] == expected[word]);
  }
}

TEST_CASE("the_series_inside_sin_and_cos_are_accurate_to_double_precision") {
  // As for exp and log2: the float functions are held to 0.5001 ULP, which cannot see a slip as small as a double's
  // rounding, so the series themselves are held to double precision against a long double.
  math::Stream stream(26, 1);
  double worstSin = 0.0;
  double worstCos = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    double const r = (stream.nextDouble() * 2.0 - 1.0) * math::detail::quarterPi;
    if (r == 0.0) {
      continue;
    }
    long double const sine = sinl(static_cast<long double>(r));
    long double const cosine = cosl(static_cast<long double>(r));
    worstSin = std::fmax(worstSin, static_cast<double>(fabsl((math::detail::sinKernel(r) - sine) / sine)));
    worstCos = std::fmax(worstCos, static_cast<double>(fabsl((math::detail::cosKernel(r) - cosine) / cosine)));
  }
  CHECK(worstSin < 1e-15); // (a few ulps at most are expected; the largest seen is 2e-16)
  CHECK(worstCos < 1e-15);
}

TEST_CASE("the_series_inside_sin_cos_and_atan_have_these_bits_on_every_machine") {
  // Any change to a coefficient moves these, even one too small for the checks above to see. The sine and cosine series are
  // only meant for |r| up to pi/4, so no row goes past it.
  struct Row {
    double x;
    std::uint64_t sin;
    std::uint64_t cos;
    std::uint64_t atan;
  };
  constexpr Row rows[] = {
      {0.0, 0x0000000000000000ull, 0x3ff0000000000000ull, 0x0000000000000000ull},
      {1e-9, 0x3e112e0be826d695ull, 0x3ff0000000000000ull, 0x3e112e0be826d695ull},
      {0.01, 0x3f847acae915e807ull, 0x3fefff9724ad97aaull, 0x3f847ab48b1efb5eull},
      {0.1, 0x3fb98eaecb8bcb2cull, 0x3fefd712f9a817c0ull, 0x3fb983e282e2cc4cull},
      {0.25, 0x3fcfaaeed4f31577ull, 0x3fef01549f7deea1ull, 0x3fcf5b75f92c80ddull},
      {0.3, 0x3fd2e9cd95baba33ull, 0x3fee921dd42f09baull, 0x3fd2a73a661eaf06ull},
      {0.4, 0x3fd8ec3ae92b676bull, 0x3fed7954e7dba2f7ull, 0x3fd85a376b677dc1ull},
      {0.5, 0x3fdeaee8744b05f0ull, 0x3fec1528065b7d50ull, 0x3fddac670561bb4eull},
      {0.6, 0x3fe2118d17a54159ull, 0x3fea69263c485b15ull, 0x3fe14b1dd5f90ce1ull},
      {0.7, 0x3fe49d6e694619b8ull, 0x3fe87996529f9d92ull, 0x3fe38b112d7bd4adull},
      {0.75, 0x3fe5cffc16bf8f0eull, 0x3fe769fec655211full, 0x3fe4978fa3269ee1ull},
      {0.7853981633974483, 0x3fe6a09e667f3bccull, 0x3fe6a09e667f3bcdull, 0x3fe54e04c05d069full},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(bitsOf(math::detail::sinKernel(row.x)) == row.sin);
    CHECK(bitsOf(math::detail::cosKernel(row.x)) == row.cos);
    CHECK(bitsOf(math::detail::atanUnit(row.x)) == row.atan);
  }
  CHECK(bitsOf(math::detail::atanUnit(1.0)) == 0x3fe921fb54442d19ull); // (the end of its range; the sine's and cosine's end at pi/4)
}

TEST_CASE("atan_of_a_ratio_up_to_one_is_accurate_to_double_precision") {
  math::Stream stream(27, 1);
  double worst = 0.0;
  for (int i = 0; i < 100'000; ++i) {
    double const z = stream.nextDouble();
    if (z == 0.0) {
      continue;
    }
    long double const exact = atanl(static_cast<long double>(z));
    worst = std::fmax(worst, static_cast<double>(fabsl((math::detail::atanUnit(z) - exact) / exact)));
  }
  CHECK(worst < 1e-15);
  CHECK(math::detail::atanUnit(0.0) == 0.0);
}

TEST_CASE("atan2_is_correctly_rounded_for_every_kind_of_pair") {
  math::Stream stream(28, 1);
  double worst = 0.0;
  int tested = 0;
  for (int i = 0; i < 300'000; ++i) {
    float y;
    float x;
    switch (i % 3) {
    case 0: // a plain neighbourhood of the origin
      y = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
      x = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
      break;
    case 1: // ratios of every size up to 2^20, so that both halves of the quadrant are used
      y = randomSmallFloat(stream, 12);
      x = randomSmallFloat(stream, 12);
      break;
    default: // any float at all
      y = fromBits(static_cast<std::uint32_t>(stream.next()));
      x = fromBits(static_cast<std::uint32_t>(stream.next()));
      break;
    }
    if (!std::isfinite(x) || !std::isfinite(y) || (x == 0.0f && y == 0.0f)) {
      continue;
    }
    CAPTURE(y);
    CAPTURE(x);
    worst = std::fmax(worst, errorInUlps(math::atan2(y, x), atan2l(static_cast<long double>(y), static_cast<long double>(x))));
    ++tested;
  }
  CHECK(tested > 250'000);
  CHECK(worst <= ulpBound);
}

TEST_CASE("atan2_has_these_bits_on_every_machine") {
  // From a big-integer computation, each the correctly rounded float of the exact angle.
  struct Row {
    std::uint32_t y;
    std::uint32_t x;
    std::uint32_t bits;
  };
  constexpr Row rows[] = {
      {0x3f800000u, 0x3f800000u, 0x3f490fdbu}, {0x3f800000u, 0x40000000u, 0x3eed6338u},
      {0x40000000u, 0x3f800000u, 0x3f8db70du}, {0xbf800000u, 0x3f800000u, 0xbf490fdbu},
      {0x3f800000u, 0xbf800000u, 0x4016cbe4u}, {0xbf800000u, 0xbf800000u, 0xc016cbe4u},
      {0x3f000000u, 0xc0400000u, 0x403e7e0fu}, {0x40400000u, 0xbf000000u, 0x3fde3372u},
      {0x0da24260u, 0x3f800000u, 0x0da24260u}, {0x3f800000u, 0x0da24260u, 0x3fc90fdbu},
      {0x7149f2cau, 0x0da24260u, 0x3fc90fdbu}, {0x00000001u, 0x7149f2cau, 0x00000000u},
      {0x00000001u, 0x3f800000u, 0x00000001u}, {0x7f7fffffu, 0x0da24260u, 0x3fc90fdbu},
      {0x7f7fffffu, 0x7f7fffffu, 0x3f490fdbu}, {0x40a00000u, 0x40a00000u, 0x3f490fdbu},
      {0x3f800000u, 0x3fd9999au, 0x3f081f11u}, {0x3a83126fu, 0x447a0000u, 0x358637bdu},
      {0xc0e00000u, 0x40200000u, 0xbf9d27a5u}, {0x3e99999au, 0x3ecccccdu, 0x3f24bc7du},
      {0x42f6e979u, 0xbf49fbe7u, 0x3fc9e145u}, {0x006ce3eeu, 0x006ce3eeu, 0x3f490fdbu},
      {0xba83126fu, 0xc47a0000u, 0xc0490fd6u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.y);
    CAPTURE(row.x);
    CHECK(bitsOf(math::atan2(fromBits(row.y), fromBits(row.x))) == row.bits);
  }
}

TEST_CASE("atan2_follows_the_c_rules_for_zeros_infinities_and_nans") {
  constexpr std::uint32_t pi = 0x40490fdbu;
  constexpr std::uint32_t halfPi = 0x3fc90fdbu;
  constexpr std::uint32_t quarterPi = 0x3f490fdbu;
  constexpr std::uint32_t threeQuarterPi = 0x4016cbe4u;
  constexpr std::uint32_t sign = 0x80000000u;
  // A zero's sign counts.
  CHECK(bitsOf(math::atan2(0.0f, 0.0f)) == 0u);
  CHECK(bitsOf(math::atan2(-0.0f, 0.0f)) == sign);
  CHECK(bitsOf(math::atan2(0.0f, -0.0f)) == pi);
  CHECK(bitsOf(math::atan2(-0.0f, -0.0f)) == (pi | sign));
  CHECK(bitsOf(math::atan2(0.0f, -3.0f)) == pi);
  CHECK(bitsOf(math::atan2(-0.0f, -3.0f)) == (pi | sign));
  CHECK(bitsOf(math::atan2(0.0f, 3.0f)) == 0u);
  CHECK(bitsOf(math::atan2(-0.0f, 3.0f)) == sign);
  // On the y axis.
  CHECK(bitsOf(math::atan2(2.0f, 0.0f)) == halfPi);
  CHECK(bitsOf(math::atan2(2.0f, -0.0f)) == halfPi);
  CHECK(bitsOf(math::atan2(-2.0f, 0.0f)) == (halfPi | sign));
  CHECK(bitsOf(math::atan2(-2.0f, -0.0f)) == (halfPi | sign));
  // Infinities.
  CHECK(bitsOf(math::atan2(5.0f, inf)) == 0u);
  CHECK(bitsOf(math::atan2(-5.0f, inf)) == sign);
  CHECK(bitsOf(math::atan2(5.0f, -inf)) == pi);
  CHECK(bitsOf(math::atan2(-5.0f, -inf)) == (pi | sign));
  CHECK(bitsOf(math::atan2(inf, 5.0f)) == halfPi);
  CHECK(bitsOf(math::atan2(-inf, 5.0f)) == (halfPi | sign));
  CHECK(bitsOf(math::atan2(inf, -5.0f)) == halfPi);
  CHECK(bitsOf(math::atan2(inf, 0.0f)) == halfPi);
  CHECK(bitsOf(math::atan2(inf, inf)) == quarterPi);
  CHECK(bitsOf(math::atan2(-inf, inf)) == (quarterPi | sign));
  CHECK(bitsOf(math::atan2(inf, -inf)) == threeQuarterPi);
  CHECK(bitsOf(math::atan2(-inf, -inf)) == (threeQuarterPi | sign));
  // A NaN in either place, with anything in the other.
  for (float const other : {0.0f, 1.0f, -1.0f, inf, -inf, notANumber}) {
    CHECK(std::isnan(math::atan2(notANumber, other)));
    CHECK(std::isnan(math::atan2(other, notANumber)));
  }
  // An angle too small for a float is a zero that keeps the sign.
  CHECK(bitsOf(math::atan2(denormMin, 1e30f)) == 0u);
  CHECK(bitsOf(math::atan2(-denormMin, 1e30f)) == sign);
}

TEST_CASE("atan2_of_the_opposite_y_is_the_opposite_angle_to_the_last_bit") {
  math::Stream stream(29, 1);
  int tested = 0;
  for (int i = 0; i < 100'000; ++i) {
    float const y = randomSmallFloat(stream, 12);
    float const x = randomSmallFloat(stream, 12);
    if (std::isnan(y) || std::isnan(x)) {
      continue;
    }
    CAPTURE(y);
    CAPTURE(x);
    CHECK(bitsOf(math::atan2(-y, x)) == (bitsOf(math::atan2(y, x)) ^ 0x80000000u));
    ++tested;
  }
  CHECK(tested > 90'000);
}

namespace {

// The field of the golden test: 64 rows of 256 samples, each made of the sine and cosine of a float from anywhere in the
// range, the angle of two other floats, a normal number, a logarithm and the series inside. Each row is hashed on its own
// and the hash of the row hashes is the answer, so the rows can be made by any number of threads and still be combined in
// the same order.
constexpr std::size_t goldenRows = 64;
constexpr std::size_t goldenColumns = 256;

float finiteOr(float value, float fallback) { return std::isfinite(value) ? value : fallback; }

std::uint64_t goldenRowHash(std::size_t row) {
  math::Stream stream(99, row);
  math::Hasher64 hasher;
  for (std::size_t column = 0; column < goldenColumns; ++column) {
    float const x = finiteOr(fromBits(static_cast<std::uint32_t>(stream.next())), 0.5f);
    float const y = finiteOr(fromBits(static_cast<std::uint32_t>(stream.next())), -2.0f);
    hasher.addFloat(math::sin(x));
    hasher.addFloat(math::cos(x));
    hasher.addFloat(math::atan2(y, x));
    hasher.addFloat(math::normalFloat(99, row, column));
    hasher.addFloat(math::log(std::fabs(x) + 1e-30f));
    // The doubles inside: a float result hides a change in the last digits of a double (a fused multiply-add moves about
    // one double in 25 and one float in a million), so these are what makes a build that fuses show.
    double const unit = math::toUnitDouble(stream.next());
    double const r = (unit * 2.0 - 1.0) * math::detail::quarterPi;
    hasher.addFloat(math::detail::sinKernel(r));
    hasher.addFloat(math::detail::cosKernel(r));
    hasher.addFloat(math::detail::atanUnit(unit));
    hasher.addFloat(math::normalDouble(99, row, column));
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

// This code's own output on the machine it was written on, not a second implementation's (the values behind it are
// checked one by one against exact arithmetic in the tests above): it says that Windows, Linux, any compiler setting and
// any number of threads give the same bits.
constexpr std::uint64_t goldenTrigHash = 0x54487fb28e8107c1ull;

} // namespace

TEST_CASE("the_golden_trig_normal_and_log_field_has_the_same_hash_on_every_machine_and_any_number_of_threads") {
  std::vector<std::uint64_t> reference(goldenRows);
  for (std::size_t row = 0; row < goldenRows; ++row) {
    reference[row] = goldenRowHash(row);
  }
  CHECK(goldenCombinedHash(reference) == goldenTrigHash);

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
      CHECK(goldenCombinedHash(rows) == goldenTrigHash);
    }
  }
}
