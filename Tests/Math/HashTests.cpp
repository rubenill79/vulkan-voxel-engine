#include <algorithm>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Hash.hpp"

namespace {

using namespace std::string_view_literals;

// The bytes the xxHash64 vectors below were made from: byte i is (i * 31 + 7) & 0xff.
std::vector<unsigned char> patternBytes(std::size_t count) {
  std::vector<unsigned char> bytes(count);
  for (std::size_t i = 0; i < count; ++i) {
    bytes[i] = static_cast<unsigned char>((i * 31 + 7) & 0xff);
  }
  return bytes;
}

struct XxhVector {
  std::size_t length;
  std::uint64_t seed0;
  std::uint64_t seed1;
  std::uint64_t seedGolden;
};

// From the reference xxHash library (the `xxhash` package for Python, version 4.0.1), not from this code.
constexpr XxhVector xxhVectors[] = {
    {0, 0xef46db3751d8e999ull, 0xd5afba1336a3be4bull, 0xc4349fc93c010000ull},
    {1, 0xa96c7f0ce858bbb7ull, 0x0766883a0a47a96aull, 0x585882422a6165e7ull},
    {2, 0xac378c5993cd5f9aull, 0x49cbd4fc6c254bd5ull, 0x641d1a59667ae544ull},
    {3, 0x56e6957632a487f9ull, 0x598afe4fbb09d9f6ull, 0x5acb303e78133c22ull},
    {4, 0xc60d15b1e3ff8f04ull, 0x5e9f99aa13de2d02ull, 0x7d51d5e2461732b3ull},
    {5, 0x808815858624dd4eull, 0xb15c817d13965acfull, 0x7f8b72856a42bb63ull},
    {7, 0xafbefc3d6c6f9a8eull, 0xbd99f1fa0de7b9a4ull, 0x2ce9adec2b2c8104ull},
    {8, 0x3da5c7aa269683e0ull, 0x1b4e043a4021aa18ull, 0x758848f033fa76a2ull},
    {9, 0x4b17a9ba9e215c09ull, 0x2a77c6e783fb18b1ull, 0xd4576cf554b7d929ull},
    {15, 0xae2a37eb9357caa7ull, 0xc88bd84841af8ac9ull, 0xa18d5c90d722cee3ull},
    {16, 0xa19ad429b02bc413ull, 0x78b588afc3e5e956ull, 0xe3594f9058b426e7ull},
    {17, 0xfe9f0feb7eeedc09ull, 0x9c4d638a8d88a249ull, 0xa0c8a40ef8f3a9f7ull},
    {31, 0x4a74f3a1a39ad4a1ull, 0xd7ac4f4bea4e460aull, 0x8137041f5af88413ull},
    {32, 0x8d57d6a4671cc43dull, 0x8f666909cfd00cc8ull, 0x184ebcf3745cd46cull},
    {33, 0x62c9fd21ed857664ull, 0xb1575979b72c805aull, 0x52fac3c981f3cc2eull},
    {63, 0x5c320a0d2707057full, 0x61b9cb220da77a86ull, 0x64ef99a2e94cc7bdull},
    {64, 0x7bbabbc45729d17eull, 0xee10eee981202ce9ull, 0xf7f22435fe1ab128ull},
    {65, 0xf3980c34bae65dc1ull, 0xb99a8864d5005b72ull, 0x7a0b76a812617c73ull},
    {100, 0xefa0ad2d3e70c151ull, 0xcd8103aecd2ed5cfull, 0xbc7ab33be7528c18ull},
    {1000, 0x99594f4828043d35ull, 0x31db8080bc8eb541ull, 0xda717f741f399f3full},
};

constexpr std::uint64_t goldenSeed = 0x9e3779b97f4a7c15ull;

} // namespace

TEST_CASE("xxh64_matches_the_reference_library_for_every_length_that_matters") {
  for (XxhVector const &vector : xxhVectors) {
    CAPTURE(vector.length);
    std::vector<unsigned char> const bytes = patternBytes(vector.length);
    CHECK(math::hashBytes(bytes.data(), bytes.size(), 0) == vector.seed0);
    CHECK(math::hashBytes(bytes.data(), bytes.size(), 1) == vector.seed1);
    CHECK(math::hashBytes(bytes.data(), bytes.size(), goldenSeed) == vector.seedGolden);
  }
}

TEST_CASE("xxh64_matches_the_published_values_for_text") {
  auto const hashOf = [](std::string_view text) { return math::hashBytes(text.data(), text.size()); };
  CHECK(hashOf(""sv) == 0xef46db3751d8e999ull);
  CHECK(hashOf("a"sv) == 0xd24ec4f1a98c6e5bull);
  CHECK(hashOf("abc"sv) == 0x44bc2cf5ad770999ull);
  CHECK(hashOf("The quick brown fox jumps over the lazy dog"sv) == 0x0b242d361fda71bcull);
}

TEST_CASE("xxh64_fed_in_pieces_is_the_hash_of_the_whole") {
  std::vector<unsigned char> const bytes = patternBytes(1000);
  std::uint64_t const whole = math::hashBytes(bytes.data(), bytes.size(), 7);

  // One byte at a time, and pieces of sizes that straddle the 32-byte stripe in every way.
  for (std::size_t const piece : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{8},
                                  std::size_t{31}, std::size_t{32}, std::size_t{33}, std::size_t{64}, std::size_t{100},
                                  std::size_t{999}, std::size_t{1000}}) {
    CAPTURE(piece);
    math::Hasher64 hasher(7);
    for (std::size_t offset = 0; offset < bytes.size(); offset += piece) {
      hasher.update(bytes.data() + offset, std::min(piece, bytes.size() - offset));
    }
    CHECK(hasher.digest() == whole);
  }

  // Every length, split at every place.
  for (std::size_t length : {std::size_t{0}, std::size_t{5}, std::size_t{31}, std::size_t{32}, std::size_t{33}, std::size_t{70}}) {
    std::uint64_t const expected = math::hashBytes(bytes.data(), length, 3);
    for (std::size_t split = 0; split <= length; ++split) {
      CAPTURE(length);
      CAPTURE(split);
      math::Hasher64 hasher(3);
      hasher.update(bytes.data(), split);
      hasher.update(bytes.data() + split, length - split);
      CHECK(hasher.digest() == expected);
    }
  }
}

TEST_CASE("xxh64_empty_updates_change_nothing_and_a_digest_can_be_taken_midway") {
  std::vector<unsigned char> const bytes = patternBytes(100);
  math::Hasher64 hasher;
  hasher.update(nullptr, 0);
  hasher.update(bytes.data(), 40);
  std::uint64_t const midway = hasher.digest();
  CHECK(midway == math::hashBytes(bytes.data(), 40));
  CHECK(hasher.digest() == midway); // taking a digest does not use the hasher up
  hasher.update(nullptr, 0);
  hasher.update(bytes.data() + 40, 60);
  CHECK(hasher.digest() == math::hashBytes(bytes.data(), 100));
}

TEST_CASE("hasher_feeds_integers_as_little_endian_bytes_whatever_the_machine") {
  auto const hashOfBytes = [](std::initializer_list<unsigned char> bytes) {
    return math::hashBytes(bytes.begin(), bytes.size());
  };
  {
    math::Hasher64 hasher;
    hasher.add(std::uint32_t{0x04030201u});
    CHECK(hasher.digest() == hashOfBytes({1, 2, 3, 4}));
  }
  {
    math::Hasher64 hasher;
    hasher.add(std::int8_t{-1});
    CHECK(hasher.digest() == hashOfBytes({0xff}));
  }
  {
    math::Hasher64 hasher;
    hasher.add(std::int16_t{-2});
    CHECK(hasher.digest() == hashOfBytes({0xfe, 0xff}));
  }
  {
    math::Hasher64 hasher;
    hasher.add(std::uint64_t{0x0807060504030201ull});
    CHECK(hasher.digest() == hashOfBytes({1, 2, 3, 4, 5, 6, 7, 8}));
  }
  {
    math::Hasher64 hasher;
    hasher.add(std::int64_t{-1});
    CHECK(hasher.digest() == hashOfBytes({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}));
  }
  {
    math::Hasher64 hasher;
    hasher.add('A');
    CHECK(hasher.digest() == hashOfBytes({0x41}));
  }
}

TEST_CASE("hasher_floats_are_hashed_by_value_not_by_bit_pattern") {
  auto const hashOfFloat = [](float value) {
    math::Hasher64 hasher;
    hasher.addFloat(value);
    return hasher.digest();
  };
  auto const hashOfDouble = [](double value) {
    math::Hasher64 hasher;
    hasher.addFloat(value);
    return hasher.digest();
  };

  // Equal numbers hash equal even where their bits differ.
  CHECK(hashOfFloat(0.0f) == hashOfFloat(-0.0f));
  CHECK(hashOfDouble(0.0) == hashOfDouble(-0.0));
  float const nanA = std::bit_cast<float>(0x7fc00000u);
  float const nanB = std::bit_cast<float>(0xffc12345u); // a negative NaN with a payload
  float const nanC = std::bit_cast<float>(0x7f800001u); // a signalling NaN
  CHECK(hashOfFloat(nanA) == hashOfFloat(nanB));
  CHECK(hashOfFloat(nanA) == hashOfFloat(nanC));
  CHECK(hashOfDouble(std::bit_cast<double>(0x7ff8000000000000ull)) == hashOfDouble(std::bit_cast<double>(0xfff0000000000001ull)));

  // Different numbers hash different.
  CHECK(hashOfFloat(1.0f) != hashOfFloat(1.0000001f));
  CHECK(hashOfFloat(1.0f) != hashOfFloat(-1.0f));
  CHECK(hashOfFloat(std::numeric_limits<float>::denorm_min()) != hashOfFloat(0.0f));
  CHECK(hashOfFloat(std::numeric_limits<float>::infinity()) != hashOfFloat(-std::numeric_limits<float>::infinity()));
  CHECK(hashOfFloat(nanA) != hashOfFloat(0.0f));

  // A float is its 4 canonical bytes, a double its 8.
  math::Hasher64 floatHasher;
  floatHasher.addFloat(1.0f);
  math::Hasher64 bitsHasher;
  bitsHasher.add(std::uint32_t{0x3f800000u});
  CHECK(floatHasher.digest() == bitsHasher.digest());

  CHECK(math::canonicalBits(-0.0f) == 0u);
  CHECK(math::canonicalBits(0.0f) == 0u);
  CHECK(math::canonicalBits(nanB) == 0x7fc00000u);
  CHECK(math::canonicalBits(1.0f) == 0x3f800000u);
  CHECK(math::canonicalBits(-0.0) == 0ull);
  CHECK(math::canonicalBits(std::bit_cast<double>(0xfff0000000000001ull)) == 0x7ff8000000000000ull);
  CHECK(math::canonicalBits(1.0) == 0x3ff0000000000000ull);
}

TEST_CASE("scramble_is_murmur3s_finalizer") {
  CHECK(math::scramble(0u) == 0u);
  CHECK(math::scramble(1u) == 0x514e28b7u); // the published value of fmix32(1)
  CHECK(math::scramble(0xffffffffu) == 0x81f16f39u);
  CHECK(math::scramble(0xdeadbeefu) == 0x0de5c6a9u);
}

TEST_CASE("position_hashes_are_those_of_the_first_noise_code_for_every_int32_coordinate") {
  // Values from vibe-coded's Noise.hpp (hash(x, y, seed) and hash(x, y, z, seed)): the lattice a seed gives must not move.
  struct Row {
    std::int32_t x;
    std::int32_t y;
    std::int32_t z;
    std::uint32_t seed;
    std::uint32_t plane;
    std::uint32_t space;
  };
  constexpr Row rows[] = {
      {0, 0, 0, 0u, 0xaa3e5b61u, 0xaa3e5b61u},
      {1, 2, 3, 4u, 0xcb707a74u, 0x482130ceu},
      {-1, -1, -1, 7u, 0x0180fc87u, 0xc0e6a295u},
      {123456, -654321, 1000, 99999u, 0x7519d1eau, 0x6df7aec8u},
      {2147483647, -2147483647 - 1, 5, 3u, 0xb40083aeu, 0x038c6c93u},
      {-2147483647 - 1, 2147483647, -2147483647 - 1, 4294967295u, 0xec708d9cu, 0x5b7319dbu},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CAPTURE(row.y);
    CHECK(math::hash(row.x, row.y, row.seed) == row.plane);
    CHECK(math::hash(row.x, row.y, row.z, row.seed) == row.space);
  }
}

TEST_CASE("position_hashes_do_not_repeat_every_2_to_the_32_cells") {
  // A 32-bit hash of a 64-bit coordinate would see x and x + 2^32 as the same cell. These do not.
  struct Row {
    std::int64_t x;
    std::uint32_t plane;
    std::uint32_t space;
  };
  constexpr Row rows[] = {
      {4294967296ll, 0xf433dc9bu, 0xfe7042ecu},     {4294967301ll, 0x6bdfff76u, 0x55f3c00cu},
      {-4294967296ll, 0xfc1b1b4au, 0xcd7ac17cu},    {1099511627776ll, 0xa7ba5c77u, 0x0b871749u},
      {-8589934593ll, 0xefa72ae6u, 0xd81eeb67u},
  };
  for (Row const &row : rows) {
    CAPTURE(row.x);
    CHECK(math::hash(row.x, std::int64_t{7}, 11u) == row.plane);
    CHECK(math::hash(std::int64_t{7}, row.x, -row.x, 11u) == row.space);
  }

  constexpr std::int64_t period = std::int64_t{1} << 32;
  int sameAfterOnePeriod = 0;
  for (std::int64_t x = -500; x < 500; ++x) {
    sameAfterOnePeriod += math::hash(x, std::int64_t{5}, 3u) == math::hash(x + period, std::int64_t{5}, 3u);
    sameAfterOnePeriod += math::hash(std::int64_t{5}, x, std::int64_t{1}, 3u) == math::hash(std::int64_t{5}, x + period, std::int64_t{1}, 3u);
  }
  CHECK(sameAfterOnePeriod == 0);
}

TEST_CASE("mix64_changes_about_half_the_bits_for_any_one_bit_of_input") {
  CHECK(math::mix64(0ull) == 0ull);
  CHECK(math::mix64(1ull) == 0x5692161d100b05e5ull);
  CHECK(math::mix64(0x9e3779b97f4a7c15ull) == 0xe220a8397b1dcdafull);

  long totalFlipped = 0;
  long trials = 0;
  for (std::uint64_t base : {0x0123456789abcdefull, 0xfedcba9876543210ull, 0x8000000000000001ull, 0x5555555555555555ull}) {
    for (int bit = 0; bit < 64; ++bit) {
      std::uint64_t const flipped = base ^ (std::uint64_t{1} << bit);
      totalFlipped += std::popcount(math::mix64(base) ^ math::mix64(flipped));
      ++trials;
    }
  }
  double const average = static_cast<double>(totalFlipped) / static_cast<double>(trials);
  CHECK(average > 31.0);
  CHECK(average < 33.0);
}

TEST_CASE("combine_depends_on_the_order_and_has_the_published_shape") {
  CHECK(math::combine(0, 0) == 0xe220a8397b1dcdafull);
  CHECK(math::combine(1, 2) == 0x3706970b052f16b1ull);
  CHECK(math::combine(2, 1) == 0x3fadb6bde9285e98ull);
  CHECK(math::combine(1, 2) != math::combine(2, 1));
  CHECK(math::combine(0xdeadbeefull, 0xcafebabeull) == 0x36b7bf1aecb680c6ull);
}
