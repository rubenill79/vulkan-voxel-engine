#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Noise.hpp"
#include "Math/Random.hpp"

// The 3D `fractal` and `ridged` (Docs/adr/015-far-terrain-on-a-sphere.md): written for a planet, whose surface is sampled at its 3D point. They are the 2D code's octave
// loop over `gradient(x, y, z, seed)`, so these tests hold them to that loop written out by hand, to their ranges, to a dependence on z, and to goldens, **at the
// coordinates of a planet** (6.4e6 m), which is where they are used.

namespace {

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

// Four octaves written out, with none of the implementation's loop: the frequency doubles, the amplitude halves, the seed steps by 101 (131 for ridges).
float fractal3Written(double x, double y, double z, std::uint32_t seed) {
  float const a = math::noise::gradient(x, y, z, seed);
  float const b = math::noise::gradient(x * 2.0, y * 2.0, z * 2.0, seed + 101u);
  float const c = math::noise::gradient(x * 4.0, y * 4.0, z * 4.0, seed + 202u);
  float const d = math::noise::gradient(x * 8.0, y * 8.0, z * 8.0, seed + 303u);
  float sum = 0.0f;
  sum += 1.0f * a;
  sum += 0.5f * b;
  sum += 0.25f * c;
  sum += 0.125f * d;
  float total = 0.0f;
  total += 1.0f;
  total += 0.5f;
  total += 0.25f;
  total += 0.125f;
  return sum / total;
}

float ridged3Written(double x, double y, double z, std::uint32_t seed) {
  float const a = 1.0f - std::fabs(math::noise::gradient(x, y, z, seed));
  float const b = 1.0f - std::fabs(math::noise::gradient(x * 2.0, y * 2.0, z * 2.0, seed + 131u));
  float const c = 1.0f - std::fabs(math::noise::gradient(x * 4.0, y * 4.0, z * 4.0, seed + 262u));
  float const d = 1.0f - std::fabs(math::noise::gradient(x * 8.0, y * 8.0, z * 8.0, seed + 393u));
  float sum = 0.0f;
  sum += 1.0f * a * a;
  sum += 0.5f * b * b;
  sum += 0.25f * c * c;
  sum += 0.125f * d * d;
  float total = 0.0f;
  total += 1.0f;
  total += 0.5f;
  total += 0.25f;
  total += 0.125f;
  return sum / total;
}

struct Place {
  double x;
  double y;
  double z;
};

// Places from the origin to the far side of a planet, on both sides of zero, off the lattice.
std::vector<Place> places(std::size_t count, std::uint64_t seed) {
  math::Stream stream(seed);
  std::vector<Place> result;
  for (std::size_t i = 0; i < count; ++i) {
    double const scale = i % 3 == 0 ? 1.0e3 : (i % 3 == 1 ? 1.0e5 : 6.5e6);
    result.push_back({(stream.nextDouble() * 2.0 - 1.0) * scale, (stream.nextDouble() * 2.0 - 1.0) * scale, (stream.nextDouble() * 2.0 - 1.0) * scale});
  }
  return result;
}

// The field of the golden test: 24 x 24 x 24 places a few tenths of a unit apart, at a corner of a planet's cube (the radius of the Earth along x), a slice for each
// z, hashed on its own so that the slices can be made by any number of threads and combined in the same order.
std::uint64_t sliceHash(std::size_t iz) {
  math::Hasher64 slice;
  for (std::size_t iy = 0; iy < 24; ++iy) {
    for (std::size_t ix = 0; ix < 24; ++ix) {
      double const x = 6371000.25 + static_cast<double>(ix) * 0.37;
      double const y = -2500000.5 + static_cast<double>(iy) * 0.41;
      double const z = 4200000.125 + static_cast<double>(iz) * 0.43;
      slice.addFloat(math::noise::fractal(x, y, z, 5, 12345u));
      slice.addFloat(math::noise::ridged(x, y, z, 4, 777u));
    }
  }
  return slice.digest();
}

std::uint64_t combined(std::vector<std::uint64_t> const &slices) {
  math::Hasher64 total;
  for (std::uint64_t const slice : slices) {
    total.add(slice);
  }
  return total.digest();
}

// This implementation's own output, pinned: no other program computes the 3D octave sums (the 2D field's golden was checked against one).
constexpr std::uint64_t golden3dFieldHash = 0x5a2a1f99f3ccd532ull;

} // namespace

TEST_CASE("noise3_one_octave_is_exactly_the_3d_gradient") {
  for (Place const &p : places(500, 11)) {
    std::uint32_t const seed = 4242u;
    CHECK(bitsOf(math::noise::fractal(p.x, p.y, p.z, 1, seed)) == bitsOf(math::noise::gradient(p.x, p.y, p.z, seed)));
    // One octave of ridges is the ridge squared, divided by a total of one.
    float const ridge = 1.0f - std::fabs(math::noise::gradient(p.x, p.y, p.z, seed));
    CHECK(bitsOf(math::noise::ridged(p.x, p.y, p.z, 1, seed)) == bitsOf(1.0f * ridge * ridge / 1.0f));
  }
}

TEST_CASE("noise3_octaves_are_added_in_the_order_the_2d_code_adds_them") {
  for (Place const &p : places(600, 12)) {
    for (std::uint32_t const seed : {0u, 1337u, 0xFFFFFF00u}) {
      CAPTURE(p.x);
      CAPTURE(p.y);
      CAPTURE(p.z);
      CHECK(bitsOf(math::noise::fractal(p.x, p.y, p.z, 4, seed)) == bitsOf(fractal3Written(p.x, p.y, p.z, seed)));
      CHECK(bitsOf(math::noise::ridged(p.x, p.y, p.z, 4, seed)) == bitsOf(ridged3Written(p.x, p.y, p.z, seed)));
    }
  }
}

TEST_CASE("noise3_the_ridged_seed_steps_differ_from_the_fractal_ones") {
  // A ridged field with a fractal's step (101 instead of 131) is another field: the two steps are told apart.
  std::size_t different = 0;
  for (Place const &p : places(200, 13)) {
    float const ridge = 1.0f - std::fabs(math::noise::gradient(p.x * 2.0, p.y * 2.0, p.z * 2.0, 5u + 101u));
    float const other = 1.0f - std::fabs(math::noise::gradient(p.x * 2.0, p.y * 2.0, p.z * 2.0, 5u + 131u));
    different += bitsOf(ridge) != bitsOf(other) ? 1 : 0;
  }
  CHECK(different > 150);
}

TEST_CASE("noise3_stays_within_its_documented_range_at_planet_scale") {
  float lowest = 1.0f;
  float highest = -1.0f;
  float ridgeLow = 1.0f;
  float ridgeHigh = 0.0f;
  for (Place const &p : places(60'000, 14)) {
    float const folded = math::noise::fractal(p.x, p.y, p.z, 4, 31u);
    float const ridge = math::noise::ridged(p.x, p.y, p.z, 4, 31u);
    // The 3D gradient reaches a hair over 1 (see noise_stays_within_its_documented_range): a normalised sum of it stays within that hair.
    CHECK(folded > -1.05f);
    CHECK(folded < 1.05f);
    CHECK(ridge >= 0.0f);
    CHECK(ridge <= 1.0f);
    lowest = std::fmin(lowest, folded);
    highest = std::fmax(highest, folded);
    ridgeLow = std::fmin(ridgeLow, ridge);
    ridgeHigh = std::fmax(ridgeHigh, ridge);
  }
  // It reaches into the range: a field that was nearly flat would pass the checks above.
  CHECK(lowest < -0.4f);
  CHECK(highest > 0.4f);
  CHECK(ridgeLow < 0.3f);
  CHECK(ridgeHigh > 0.7f);
}

TEST_CASE("noise3_depends_on_z_and_is_not_the_2d_field") {
  std::size_t movedWithZ = 0;
  std::size_t differsFrom2d = 0;
  std::size_t ridgeMovedWithZ = 0;
  for (Place const &p : places(300, 15)) {
    float const here = math::noise::fractal(p.x, p.y, p.z, 4, 9u);
    movedWithZ += bitsOf(here) != bitsOf(math::noise::fractal(p.x, p.y, p.z + 0.37, 4, 9u)) ? 1 : 0;
    differsFrom2d += bitsOf(here) != bitsOf(math::noise::fractal(p.x, p.y, 4, 9u)) ? 1 : 0;
    ridgeMovedWithZ += bitsOf(math::noise::ridged(p.x, p.y, p.z, 4, 9u)) != bitsOf(math::noise::ridged(p.x, p.y, p.z + 0.37, 4, 9u)) ? 1 : 0;
  }
  CHECK(movedWithZ > 280);
  CHECK(differsFrom2d > 280);
  CHECK(ridgeMovedWithZ > 280);
}

TEST_CASE("noise3_is_continuous_across_a_cell_edge_at_planet_scale") {
  // The 3D noise is built on a lattice cell of an int64 and a float fraction: at 6.4e6 m a step of a millimetre must still move the value by under 1e-2 (a fault
  // in the cell or the fraction would jump at an edge). The steepest slope is about 3 a unit; four octaves reach 8 times the frequency of the first.
  math::Stream stream(16);
  for (int i = 0; i < 4000; ++i) {
    double x = 6371000.0 + std::floor(stream.nextDouble() * 50.0) + (i % 2 == 0 ? 1e-9 : 0.5);
    double y = -4000000.0 + std::floor(stream.nextDouble() * 50.0) - (i % 2 == 0 ? 1e-9 : 0.0);
    double z = 123456.0 + std::floor(stream.nextDouble() * 50.0) + 1e-9;
    double const step = 1e-3;
    float const base = math::noise::fractal(x, y, z, 4, 3u);
    CHECK(std::fabs(math::noise::fractal(x + step, y, z, 4, 3u) - base) < 1e-2);
    CHECK(std::fabs(math::noise::fractal(x, y + step, z, 4, 3u) - base) < 1e-2);
    CHECK(std::fabs(math::noise::fractal(x, y, z + step, 4, 3u) - base) < 1e-2);
  }
}

TEST_CASE("noise3_pinned_values_at_the_coordinates_of_a_planet") {
  // The bits at three places on the Earth's surface (a cube's corner, a pole, the far side): this implementation's own output.
  struct Pinned {
    Place at;
    int octaves;
    std::uint32_t seed;
    std::uint32_t fractalBits;
    std::uint32_t ridgedBits;
  };
  Pinned const pinned[] = {
      {{3678000.5, 3678000.25, 3678000.125}, 5, 17u, 0xbda5890fu, 0x3f1f9e1fu},
      {{0.5, 0.25, 6371000.75}, 4, 18u, 0xbe945e91u, 0x3ec17a1bu},
      {{-6000000.125, 1000000.5, -2000000.375}, 6, 19u, 0x3d1132a7u, 0x3f54a481u},
  };
  for (Pinned const &p : pinned) {
    CHECK(bitsOf(math::noise::fractal(p.at.x, p.at.y, p.at.z, p.octaves, p.seed)) == p.fractalBits);
    CHECK(bitsOf(math::noise::ridged(p.at.x, p.at.y, p.at.z, p.octaves, p.seed)) == p.ridgedBits);
  }
}

TEST_CASE("noise3_the_golden_field_is_the_same_at_any_number_of_threads") {
  std::vector<std::uint64_t> reference(24);
  for (std::size_t iz = 0; iz < 24; ++iz) {
    reference[iz] = sliceHash(iz);
  }
  CHECK(combined(reference) == golden3dFieldHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    for (std::size_t const grain : {std::size_t{1}, std::size_t{5}}) {
      CAPTURE(workers);
      CAPTURE(grain);
      jobs::JobSystem pool(workers);
      std::vector<std::uint64_t> slices(24);
      pool.parallelFor(24, grain, [&slices](std::size_t first, std::size_t last) noexcept {
        for (std::size_t iz = first; iz < last; ++iz) {
          slices[iz] = sliceHash(iz);
        }
      });
      CHECK(combined(slices) == golden3dFieldHash);
    }
  }
}
