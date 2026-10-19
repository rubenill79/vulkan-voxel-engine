#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Random.hpp"

namespace {

// The 128-bit product, for checking Stream::below. (A compiler extension: fine in a test, not in the engine.)
__extension__ typedef unsigned __int128 UInt128;

} // namespace

TEST_CASE("draw_is_splitmix64_so_its_first_outputs_are_the_published_ones") {
  // SplitMix64 started from state 0 (Vigna's reference): the key 0 is that state.
  CHECK(math::draw(std::uint64_t{0}, std::uint64_t{0}) == 0xe220a8397b1dcdafull);
  CHECK(math::draw(std::uint64_t{0}, std::uint64_t{1}) == 0x6e789e6aa1b965f4ull);
  CHECK(math::draw(std::uint64_t{0}, std::uint64_t{2}) == 0x06c45d188009454full);
}

TEST_CASE("a_stream_of_a_seed_has_these_numbers_on_every_machine") {
  // Values from a second implementation of the same definition (Python), not from this code.
  CHECK(math::streamKey(12345, 7) == 0x891ab65f9738cd72ull);
  CHECK(math::draw(12345, 7, 0) == 0x77cc4f93d5d28bb2ull);
  CHECK(math::draw(12345, 7, 1) == 0x8f037042292f3ec2ull);
  CHECK(math::draw(12345, 7, 2) == 0x0bbbcd5f611c27d6ull);
  CHECK(math::draw(12345, 7, 3) == 0xfc19bff734a54cf9ull);
  CHECK(math::draw(12345, 7, 4) == 0x7c0e6fba8efe2ddbull);
}

TEST_CASE("streams_and_seeds_are_unrelated_to_each_other") {
  // Neighbouring seeds and neighbouring streams must not give neighbouring numbers.
  std::vector<std::uint64_t> firsts;
  for (std::uint64_t seed = 0; seed < 8; ++seed) {
    for (std::uint64_t stream = 0; stream < 8; ++stream) {
      firsts.push_back(math::draw(seed, stream, 0));
    }
  }
  for (std::size_t i = 0; i < firsts.size(); ++i) {
    for (std::size_t j = i + 1; j < firsts.size(); ++j) {
      CHECK(firsts[i] != firsts[j]);
      int const differing = std::popcount(firsts[i] ^ firsts[j]);
      CHECK(differing > 12); // (64 bits, about 32 expected: anything under 12 would be a pattern)
      CHECK(differing < 52);
    }
  }
  CHECK(math::draw(1, 2, 3) != math::draw(2, 1, 3));
  CHECK(math::draw(1, 2, 3) != math::draw(1, 3, 2));
}

TEST_CASE("a_number_depends_only_on_its_place_not_on_what_was_asked_before") {
  std::uint64_t const key = math::streamKey(99, 5);
  std::vector<std::uint64_t> forwards;
  for (std::uint64_t i = 0; i < 100; ++i) {
    forwards.push_back(math::draw(key, i));
  }
  for (std::uint64_t i = 100; i-- > 0;) {
    CHECK(math::draw(key, i) == forwards[i]);
  }
  CHECK(math::draw(99, 5, 42) == forwards[42]);
}

TEST_CASE("stream_gives_the_numbers_of_draw_in_order_and_can_seek") {
  math::Stream stream(12345, 7);
  CHECK(stream.position() == 0);
  for (std::uint64_t i = 0; i < 50; ++i) {
    CHECK(stream.next() == math::draw(12345, 7, i));
  }
  CHECK(stream.position() == 50);
  stream.seek(3);
  CHECK(stream.next() == 0xfc19bff734a54cf9ull);
  math::Stream copy = stream; // a copy continues from the same place
  CHECK(copy.next() == stream.next());
  CHECK(copy.position() == stream.position());
}

TEST_CASE("unit_conversions_stay_below_one_and_have_these_values") {
  CHECK(math::toUnitFloat(0ull) == 0.0f);
  CHECK(math::toUnitFloat(~0ull) == 0x1.fffffep-1f); // 1 - 2^-24
  CHECK(math::toUnitFloat(~0ull) < 1.0f);
  CHECK(math::toUnitDouble(0ull) == 0.0);
  CHECK(math::toUnitDouble(~0ull) == 0x1.fffffffffffffp-1); // 1 - 2^-53
  CHECK(math::toUnitDouble(~0ull) < 1.0);
  CHECK(math::toUnit(0u) == 0.0f);
  CHECK(math::toUnit(~0u) == 0x1.fffffep-1f);
  CHECK(math::toUnit(~0u) < 1.0f);

  std::uint64_t const bits = math::draw(12345, 7, 0);
  CHECK(std::bit_cast<std::uint32_t>(math::toUnitFloat(bits)) == 0x3eef989eu);
  CHECK(math::toUnitDouble(bits) == 0.4679612861562622);
}

TEST_CASE("unit_numbers_are_spread_evenly") {
  math::Stream stream(2026, 1);
  double sum = 0.0;
  int buckets[10] = {};
  constexpr int count = 1'000'000;
  for (int i = 0; i < count; ++i) {
    double const value = stream.nextDouble();
    sum += value;
    ++buckets[static_cast<int>(value * 10.0)];
  }
  CHECK(sum / count > 0.499);
  CHECK(sum / count < 0.501);
  for (int const bucket : buckets) {
    CHECK(bucket > count / 10 - 1500); // (a tenth is 100,000; one standard deviation is about 300)
    CHECK(bucket < count / 10 + 1500);
  }
}

TEST_CASE("every_bit_of_a_draw_is_set_about_half_the_time") {
  math::Stream stream(7, 3);
  int ones[64] = {};
  constexpr int count = 100'000;
  for (int i = 0; i < count; ++i) {
    std::uint64_t const value = stream.next();
    for (int bit = 0; bit < 64; ++bit) {
      ones[bit] += static_cast<int>((value >> bit) & 1u);
    }
  }
  for (int bit = 0; bit < 64; ++bit) {
    CAPTURE(bit);
    CHECK(ones[bit] > count / 2 - 1000); // (one standard deviation is about 160)
    CHECK(ones[bit] < count / 2 + 1000);
  }
}

TEST_CASE("below_32_has_these_values_and_stays_in_range") {
  math::Stream stream(12345, 7);
  constexpr std::uint32_t expected[8] = {2, 3, 0, 5, 2, 5, 2, 1}; // from a second implementation (Python)
  for (std::uint32_t const value : expected) {
    CHECK(stream.below(6u) == value);
  }
  math::Stream one(1);
  for (int i = 0; i < 100; ++i) {
    CHECK(one.below(1u) == 0u);
  }
  math::Stream wide(2);
  for (int i = 0; i < 1000; ++i) {
    CHECK(wide.below(0xffffffffu) < 0xffffffffu);
    CHECK(wide.below(2u) < 2u);
  }
}

TEST_CASE("below_64_has_these_values_and_stays_in_range") {
  math::Stream stream(12345, 7);
  for (int i = 0; i < 8; ++i) {
    stream.next(); // (the 32-bit test took 8 numbers; this one continues where Python did: 8 numbers used)
  }
  constexpr std::uint64_t expected[3] = {934256798ull, 162024794ull, 832128895ull};
  for (std::uint64_t const value : expected) {
    CHECK(stream.below(std::uint64_t{1000000007}) == value);
  }
  math::Stream one(1);
  CHECK(one.below(std::uint64_t{1}) == 0ull);
  math::Stream wide(2);
  for (int i = 0; i < 1000; ++i) {
    // Not ~0ull: on Linux that is another type than uint64_t, and the call is ambiguous.
    CHECK(wide.below(~std::uint64_t{0}) < ~std::uint64_t{0});
  }
}

TEST_CASE("below_is_unbiased_even_where_a_modulo_would_not_be") {
  // A bound of 3 * 2^30 is the worst case for both ways to get it wrong, and a quarter of the draws are rejected, which
  // exercises the retry. With `random % bound` the first third of the range comes up twice as often as the others, which
  // counting thirds shows. With a multiply and a shift and no rejection the answer is floor(3x/4), every third answer
  // has two inputs where the others have one, and the thirds stay even: only the residue mod 3 shows it (50%, 25%, 25%).
  {
    math::Stream stream(11);
    int thirds[3] = {};
    int residues[3] = {};
    constexpr std::uint32_t bound = 0xC0000000u;
    constexpr int count = 300'000;
    for (int i = 0; i < count; ++i) {
      std::uint32_t const value = stream.below(bound);
      REQUIRE(value < bound);
      ++thirds[value / 0x40000000u];
      ++residues[value % 3u];
    }
    for (int const third : thirds) {
      CHECK(third > count / 3 - 1500);
      CHECK(third < count / 3 + 1500);
    }
    for (int const residue : residues) {
      CHECK(residue > count / 3 - 1500);
      CHECK(residue < count / 3 + 1500);
    }
  }
  {
    math::Stream stream(12);
    int thirds[3] = {};
    int residues[3] = {};
    constexpr std::uint64_t bound = 0xC000000000000000ull;
    constexpr int count = 300'000;
    for (int i = 0; i < count; ++i) {
      std::uint64_t const value = stream.below(bound);
      REQUIRE(value < bound);
      ++thirds[value / 0x4000000000000000ull];
      ++residues[value % 3u];
    }
    for (int const third : thirds) {
      CHECK(third > count / 3 - 1500);
      CHECK(third < count / 3 + 1500);
    }
    for (int const residue : residues) {
      CHECK(residue > count / 3 - 1500);
      CHECK(residue < count / 3 + 1500);
    }
  }
  {
    math::Stream stream(13);
    int faces[6] = {};
    constexpr int count = 600'000;
    for (int i = 0; i < count; ++i) {
      ++faces[stream.below(6u)];
    }
    for (int const face : faces) {
      CHECK(face > count / 6 - 1500);
      CHECK(face < count / 6 + 1500);
    }
  }
}

TEST_CASE("below_64_agrees_with_a_128_bit_product") {
  // Lemire's method with the product worked out by the compiler's 128-bit type, as an independent check of the
  // four-piece multiplication and of the rejection rule.
  math::Stream bounds(77);
  for (int i = 0; i < 100'000; ++i) {
    std::uint64_t bound = bounds.next() >> (bounds.next() % 64);
    if (bound == 0) {
      bound = 1;
    }
    math::Stream stream(i, 9);
    math::Stream mirror = stream;
    std::uint64_t expected;
    for (;;) {
      UInt128 const product = static_cast<UInt128>(mirror.next()) * bound;
      std::uint64_t const low = static_cast<std::uint64_t>(product);
      if (low >= bound || low >= (0ull - bound) % bound) {
        expected = static_cast<std::uint64_t>(product >> 64);
        break;
      }
    }
    CAPTURE(bound);
    CHECK(stream.below(bound) == expected);
    CHECK(stream.position() == mirror.position());
  }
}

TEST_CASE("normal_numbers_have_these_bits_on_every_machine") {
  // Each double agrees with Box and Muller's formula worked in exact arithmetic (Python integers) to 4e-16, and each float
  // is the correctly rounded float of that exact value; the bits are this code's, pinned.
  struct Row {
    std::uint64_t index;
    std::uint64_t double_;
    std::uint32_t float_;
  };
  constexpr Row rows[] = {
      {0, 0x3fe90843687ad915ull, 0x3f48421bu},      {1, 0xbfc68064b2768f18ull, 0xbe340326u},
      {2, 0x3ff1c4bce8f6b35cull, 0x3f8e25e7u},      {3, 0xbfb42706fc486e1cull, 0xbda13838u},
      {4, 0xbfe553fa6e4f23f8ull, 0xbf2a9fd3u},      {5, 0xbfe57fc1885e67d6ull, 0xbf2bfe0cu},
      {6, 0x3fe31ff66c779c33ull, 0x3f18ffb3u},      {7, 0xbfe52e1f5395c7b9ull, 0xbf2970fbu},
      {8, 0x3ffa5723c05333d4ull, 0x3fd2b91eu},      {9, 0x3f9b3d18b4504a4dull, 0x3cd9e8c6u},
      {1000, 0xbfd49bcd44b4a2ecull, 0xbea4de6au},   {123456, 0xbfdca076edb375d1ull, 0xbee503b7u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.index);
    CHECK(std::bit_cast<std::uint64_t>(math::normalDouble(7, 3, row.index)) == row.double_);
    CHECK(std::bit_cast<std::uint32_t>(math::normalFloat(7, 3, row.index)) == row.float_);
  }
}

TEST_CASE("a_normal_number_is_made_of_two_draws_and_the_edges_of_the_range_are_exact") {
  constexpr std::uint64_t quarter = 1ull << 62;
  constexpr std::uint64_t half = 1ull << 63;
  // The first draw is the radius, the second the angle. A radius draw of 0 is the unit 0, whose logarithm is 0.
  CHECK(math::toNormalDouble(0ull, 0ull) == 0.0);
  CHECK(math::toNormalDouble(0ull, half) == 0.0);
  // The largest radius, sqrt(2 ln 2^53) = 8.5716743...: the bits of the same formula in Python's libm.
  CHECK(std::bit_cast<std::uint64_t>(math::toNormalDouble(~0ull, 0ull)) == 0x402124b2800eda48ull);
  CHECK(std::bit_cast<std::uint64_t>(math::toNormalDouble(~0ull, half)) == 0xc02124b2800eda48ull);
  // Turns of the angle: cos is 1 at 0, -1 at a half, and 0 at a quarter and three quarters.
  CHECK(std::bit_cast<std::uint64_t>(math::toNormalDouble(half, 0ull)) == 0x3ff2d6abe44afc43ull); // sqrt(2 ln 2)
  CHECK(std::bit_cast<std::uint64_t>(math::toNormalDouble(half, half)) == 0xbff2d6abe44afc43ull);
  CHECK(math::toNormalDouble(half, quarter) == 0.0);
  CHECK(math::toNormalDouble(half, 3 * quarter) == 0.0);
  // An eighth of a turn: the cosine is sqrt(1/2).
  CHECK(std::bit_cast<std::uint64_t>(math::toNormalDouble(~0ull, quarter / 2)) == 0x40183e8e2149f688ull);

  // The float is the double, rounded.
  CHECK(math::toNormalFloat(~0ull, 0ull) == static_cast<float>(math::toNormalDouble(~0ull, 0ull)));
  CHECK(math::normalFloat(7, 3, 5) == static_cast<float>(math::normalDouble(7, 3, 5)));
}

TEST_CASE("a_stream_gives_the_normal_numbers_of_normal_double_in_order_two_draws_each") {
  math::Stream stream(7, 3);
  for (std::uint64_t i = 0; i < 100; ++i) {
    CAPTURE(i);
    CHECK(stream.nextNormalDouble() == math::normalDouble(7, 3, i));
    CHECK(stream.position() == 2 * (i + 1));
  }
  // After other draws it goes on from where the stream is: the numbers 1 and 2 are the radius and the angle.
  math::Stream mixed(7, 3);
  mixed.next();
  std::uint64_t const key = math::streamKey(7, 3);
  CHECK(mixed.nextNormalDouble() == math::toNormalDouble(math::draw(key, 1), math::draw(key, 2)));
  CHECK(mixed.position() == 3);
  math::Stream floats(7, 3);
  math::Stream doubles(7, 3);
  for (int i = 0; i < 20; ++i) {
    CHECK(floats.nextNormalFloat() == static_cast<float>(doubles.nextNormalDouble()));
  }
}

TEST_CASE("normal_numbers_have_mean_0_and_variance_1_and_the_tails_of_a_bell") {
  math::Stream stream(2026, 4);
  constexpr int count = 1'000'000;
  double sum = 0.0;
  double sumSquares = 0.0;
  double sumCubes = 0.0;
  double sumFourth = 0.0;
  double largest = 0.0;
  int positive = 0;
  int withinOne = 0;
  int beyondThree = 0;
  int belowFirstQuartile = 0;
  for (int i = 0; i < count; ++i) {
    double const z = stream.nextNormalDouble();
    sum += z;
    sumSquares += z * z;
    sumCubes += z * z * z;
    sumFourth += z * z * z * z;
    largest = std::fmax(largest, std::fabs(z));
    positive += z > 0.0 ? 1 : 0;
    withinOne += std::fabs(z) < 1.0 ? 1 : 0;
    beyondThree += std::fabs(z) > 3.0 ? 1 : 0;
    belowFirstQuartile += z < -0.6744897501960817 ? 1 : 0;
  }
  // The standard deviation of each estimate is under a fifth of the bound it is held to.
  CHECK(std::fabs(sum / count) < 0.005);
  CHECK(std::fabs(sumSquares / count - 1.0) < 0.01);
  CHECK(std::fabs(sumCubes / count) < 0.02);        // skewness 0
  CHECK(std::fabs(sumFourth / count - 3.0) < 0.05); // kurtosis 3
  CHECK(largest > 4.0);  // (five standard deviations are reached about once in 2 million)
  CHECK(largest < 8.5717);
  CHECK(std::fabs(positive / static_cast<double>(count) - 0.5) < 0.004);
  CHECK(std::fabs(withinOne / static_cast<double>(count) - 0.6826894921) < 0.003);
  CHECK(std::fabs(beyondThree / static_cast<double>(count) - 0.0026997961) < 0.0004);
  CHECK(std::fabs(belowFirstQuartile / static_cast<double>(count) - 0.25) < 0.003);
}
