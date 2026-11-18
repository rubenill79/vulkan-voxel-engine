#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Hash.hpp"
#include "Math/Noise.hpp"
#include "Math/Random.hpp"

// The 3D noise in two parts (`gradient3Plane` from x and y, `gradient3At` from z) and the 3D hash in two parts (`detail::hashPlane`, `detail::hashWithHeight`):
// a second spelling of formulas that `gradient` and `hash` keep as they were, so these hold the two against each other, bit for bit, where the bits are the
// easiest to get wrong: far from the origin (the high words of the coordinates), negative, whole numbers, signed zeros, NaN and infinity, and every seed's edge.

namespace {

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

/**
 * The same value: the same bits, or both NaN. Docs/adr/002-determinism.md says a NaN has many bit patterns and is hashed as one (`canonicalBits`): which NaN an
 * operation gives when two are in it (the input's, or the default one that `inf - inf` makes) depends on the order the compiler gave a commutative add or multiply
 * its operands in, so it is not part of what is promised. A -0.0 is not a NaN: it stays different from 0.0 here.
 */
bool sameValue(float a, float b) { return (a != a && b != b) || bitsOf(a) == bitsOf(b); }

/** A position from the interesting ones and from a draw: the same stream always gives the same list. */
double position(math::Stream &stream) {
  static constexpr double special[] = {0.0,
                                       -0.0,
                                       1.0,
                                       -1.0,
                                       0.5,
                                       -0.5,
                                       0.999999999999,
                                       -0.999999999999,
                                       255.999999,
                                       1.0e9,
                                       -1.0e9,
                                       4.0e15,
                                       -4.0e15,
                                       2147483647.5,
                                       2147483648.5,
                                       -2147483648.5,
                                       -2147483649.5,
                                       4294967296.25,
                                       -4294967296.25,
                                       1.0e300,
                                       -1.0e300,
                                       std::numeric_limits<double>::infinity(),
                                       -std::numeric_limits<double>::infinity(),
                                       std::numeric_limits<double>::quiet_NaN(),
                                       std::numeric_limits<double>::denorm_min(),
                                       9.3e18,
                                       -9.3e18};
  std::uint64_t const pick = stream.next();
  switch (pick % 4u) {
  case 0:
    return special[(pick >> 8) % (sizeof(special) / sizeof(special[0]))];
  case 1:
    return (stream.nextDouble() - 0.5) * 100.0;
  case 2:
    return (stream.nextDouble() - 0.5) * 1.0e6;
  default:
    return std::ldexp(stream.nextDouble() - 0.5, static_cast<int>(stream.below(80u)));
  }
}

constexpr std::uint32_t seeds[] = {0u, 1u, 99u, 1436u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFF0u, 0xFFFFFFFFu};

} // namespace

TEST_CASE("the_two_part_3d_noise_is_the_one_piece_3d_noise_to_the_bit") {
  math::Stream stream(0x6e6f697365ull, 1);
  std::size_t checked = 0;
  for (std::uint32_t const seed : seeds) {
    for (int i = 0; i < 20000; ++i) {
      double const x = position(stream);
      double const y = position(stream);
      double const z = position(stream);
      auto const plane = math::noise::gradient3Plane(x, y, seed);
      float const split = math::noise::gradient3At(plane, z);
      float const whole = math::noise::gradient(x, y, z, seed);
      if (!sameValue(split, whole)) {
        // A failed check names the place; a million passes would not.
        CAPTURE(x);
        CAPTURE(y);
        CAPTURE(z);
        CAPTURE(seed);
        CHECK(sameValue(split, whole));
        return;
      }
      ++checked;
    }
  }
  CHECK(checked == 8u * 20000u);
}

TEST_CASE("one_plane_serves_every_height_of_its_column_and_gives_the_same_bits_as_asking_afresh") {
  // The reason for the split: one (x, y), many z. Heights that cross cell edges, the origin and the far corners of the range, in both directions.
  math::Stream stream(0x636f6c756d6eull, 2);
  for (std::uint32_t const seed : seeds) {
    for (int column = 0; column < 200; ++column) {
      double const x = position(stream);
      double const y = position(stream);
      auto const plane = math::noise::gradient3Plane(x, y, seed);
      for (int k = 0; k < 130; ++k) {
        double const z = k < 128 ? static_cast<double>(k - 3) * 0.06 : position(stream);
        CAPTURE(x);
        CAPTURE(y);
        CAPTURE(z);
        CAPTURE(seed);
        CHECK(sameValue(math::noise::gradient3At(plane, z), math::noise::gradient(x, y, z, seed)));
      }
    }
  }
}

TEST_CASE("the_plane_has_what_it_is_documented_to_have") {
  // Pinned on a position with known cells: (2.25, -0.75) is in cell (2, -1) with the fractions 0.25 and 0.25.
  auto const plane = math::noise::gradient3Plane(2.25, -0.75, 7u);
  CHECK(plane.fx0 == 0.25f);
  CHECK(plane.fx1 == -0.75f);
  CHECK(plane.fy0 == 0.25f);
  CHECK(plane.fy1 == -0.75f);
  CHECK(plane.u == math::smootherStep(0.25f));
  CHECK(plane.v == math::smootherStep(0.25f));
  CHECK(plane.corners[0] == math::detail::hashPlane(2, -1, 7u));
  CHECK(plane.corners[1] == math::detail::hashPlane(3, -1, 7u));
  CHECK(plane.corners[2] == math::detail::hashPlane(2, 0, 7u));
  CHECK(plane.corners[3] == math::detail::hashPlane(3, 0, 7u));
  // The seed is in the hash and nowhere else.
  auto const other = math::noise::gradient3Plane(2.25, -0.75, 8u);
  CHECK(other.fx0 == plane.fx0);
  CHECK(other.u == plane.u);
  CHECK(other.corners != plane.corners);
}

TEST_CASE("the_two_part_3d_hash_is_the_3d_hash") {
  math::Stream stream(0x68617368ull, 3);
  static constexpr std::int64_t coordinates[] = {0,
                                                 1,
                                                 -1,
                                                 255,
                                                 -256,
                                                 2147483647,
                                                 2147483648ll,
                                                 -2147483648ll,
                                                 -2147483649ll,
                                                 4294967295ll,
                                                 4294967296ll,
                                                 -4294967296ll,
                                                 (1ll << 40) + 12345,
                                                 -(1ll << 40) - 12345,
                                                 std::numeric_limits<std::int64_t>::max(),
                                                 std::numeric_limits<std::int64_t>::min()};
  constexpr std::size_t count = sizeof(coordinates) / sizeof(coordinates[0]);
  // Every combination of the special coordinates, then random ones.
  for (std::uint32_t const seed : seeds) {
    for (std::size_t a = 0; a < count; ++a) {
      for (std::size_t b = 0; b < count; ++b) {
        for (std::size_t c = 0; c < count; ++c) {
          std::uint32_t const whole = math::hash(coordinates[a], coordinates[b], coordinates[c], seed);
          std::uint32_t const split = math::detail::hashWithHeight(math::detail::hashPlane(coordinates[a], coordinates[b], seed), coordinates[c]);
          CHECK(whole == split);
        }
      }
    }
    for (int i = 0; i < 5000; ++i) {
      auto const x = static_cast<std::int64_t>(stream.next());
      auto const y = static_cast<std::int64_t>(stream.next());
      auto const z = static_cast<std::int64_t>(stream.next());
      CHECK(math::hash(x, y, z, seed) == math::detail::hashWithHeight(math::detail::hashPlane(x, y, seed), z));
    }
  }
}

TEST_CASE("the_plane_hash_is_the_2d_hash_before_its_last_scramble") {
  // The 2D hash is the plane part and one scramble: the two share the terms of x, y and the seed, so a change to one cannot leave the other behind.
  math::Stream stream(0x706c616e65ull, 4);
  for (std::uint32_t const seed : seeds) {
    for (int i = 0; i < 5000; ++i) {
      auto const x = static_cast<std::int64_t>(stream.next());
      auto const y = static_cast<std::int64_t>(stream.next());
      CHECK(math::hash(x, y, seed) == math::scramble(math::detail::hashPlane(x, y, seed)));
    }
  }
}
