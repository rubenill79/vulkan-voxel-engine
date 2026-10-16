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

namespace {

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

// The field of the golden test: 256 x 256 samples of 5-octave noise, an eighth of a unit apart, offset so that no sample
// sits on the lattice. Each row is hashed on its own and the hash of the row hashes is the answer, so the rows can be
// made by any number of threads and still be combined in the same order.
constexpr std::size_t fieldSize = 256;

std::uint64_t rowHash(std::size_t iy) {
  math::Hasher64 row;
  for (std::size_t ix = 0; ix < fieldSize; ++ix) {
    row.addFloat(math::noise::fractal(static_cast<double>(ix) * 0.125 - 7.0, static_cast<double>(iy) * 0.125 + 3.0, 5, 12345u));
  }
  return row.digest();
}

std::uint64_t combinedHash(std::vector<std::uint64_t> const &rows) {
  math::Hasher64 total;
  for (std::uint64_t const row : rows) {
    total.add(row);
  }
  return total.digest();
}

// Checked once, on this value, by an independent program: the original noise code's field (the same numbers, as floats)
// hashed with the reference xxHash library in Python gives this too.
constexpr std::uint64_t goldenFieldHash = 0xf5ef946c1d7a6018ull;

} // namespace

TEST_CASE("noise_is_zero_at_every_whole_number_position") {
  math::Stream stream(1, 1);
  for (int i = 0; i < 2000; ++i) {
    double const x = static_cast<double>(static_cast<std::int64_t>(stream.below(2000000u)) - 1000000);
    double const y = static_cast<double>(static_cast<std::int64_t>(stream.below(2000000u)) - 1000000);
    double const z = static_cast<double>(static_cast<std::int64_t>(stream.below(2000000u)) - 1000000);
    std::uint32_t const seed = static_cast<std::uint32_t>(stream.next());
    CHECK(math::noise::gradient(x, y, seed) == 0.0f);
    CHECK(math::noise::gradient(x, y, z, seed) == 0.0f);
  }
}

TEST_CASE("noise_stays_within_its_documented_range") {
  math::Stream stream(5);
  float biggest2 = 0.0f;
  float biggest3 = 0.0f;
  for (int i = 0; i < 200'000; ++i) {
    double const x = stream.nextDouble() * 400.0 - 200.0;
    double const y = stream.nextDouble() * 400.0 - 200.0;
    double const z = stream.nextDouble() * 400.0 - 200.0;
    std::uint32_t const seed = static_cast<std::uint32_t>(stream.next());
    biggest2 = std::fmax(biggest2, std::fabs(math::noise::gradient(x, y, seed)));
    biggest3 = std::fmax(biggest3, std::fabs(math::noise::gradient(x, y, z, seed)));
    float const folded = math::noise::fractal(x, y, 4, seed);
    float const ridge = math::noise::ridged(x, y, 4, seed);
    CHECK(folded > -1.0f);
    CHECK(folded < 1.0f);
    CHECK(ridge >= 0.0f);
    CHECK(ridge <= 1.0f);
  }
  CHECK(biggest2 <= 1.0f);
  // The 3D gradients are not unit length (they are the twelve edge directions, of length sqrt 2), so a lucky arrangement of
  // the eight corners reaches a hair over 1 (1.005 was seen over some seeds; most seeds peak at 0.999).
  CHECK(biggest3 <= 1.05f);
  // And it does reach well into the range: a noise that is nearly flat would pass the checks above.
  CHECK(biggest2 > 0.8f);
  CHECK(biggest3 > 0.8f);
}

TEST_CASE("noise_is_continuous_so_no_cell_edge_jumps") {
  // The steepest slope of this noise is about 3 per unit (measured over millions of samples); a step of 1e-4 therefore
  // moves it by less than 1e-3. A lattice or interpolation fault would show as a jump at a cell edge.
  math::Stream stream(9);
  for (int i = 0; i < 20'000; ++i) {
    // Cell edges are where it could break, so half of the samples are within a hair of one.
    double x = stream.nextDouble() * 40.0 - 20.0;
    double y = stream.nextDouble() * 40.0 - 20.0;
    double z = stream.nextDouble() * 40.0 - 20.0;
    if (i % 2 == 0) {
      x = std::floor(x) + 1e-9;
      y = std::floor(y) - 1e-9;
      z = std::floor(z) + 1e-9;
    }
    std::uint32_t const seed = static_cast<std::uint32_t>(stream.next());
    double const step = 1e-4;
    CHECK(std::fabs(math::noise::gradient(x + step, y, seed) - math::noise::gradient(x, y, seed)) < 1e-3);
    CHECK(std::fabs(math::noise::gradient(x, y + step, seed) - math::noise::gradient(x, y, seed)) < 1e-3);
    CHECK(std::fabs(math::noise::gradient(x, y, z + step, seed) - math::noise::gradient(x, y, z, seed)) < 1e-3);
    CHECK(std::fabs(math::noise::gradient(x + step, y, z, seed) - math::noise::gradient(x, y, z, seed)) < 1e-3);
  }
}

TEST_CASE("noise_depends_on_the_seed_and_on_the_position") {
  int differentSeed = 0;
  int differentPlace = 0;
  math::Stream stream(3);
  for (int i = 0; i < 1000; ++i) {
    double const x = stream.nextDouble() * 50.0 + 0.1;
    double const y = stream.nextDouble() * 50.0 + 0.1;
    differentSeed += math::noise::gradient(x, y, 1u) != math::noise::gradient(x, y, 2u);
    differentPlace += math::noise::gradient(x, y, 1u) != math::noise::gradient(x + 0.37, y, 1u);
  }
  CHECK(differentSeed > 990);
  CHECK(differentPlace > 990);
  // The same input is the same output, every time.
  CHECK(bitsOf(math::noise::gradient(1.5, 2.5, 3u)) == bitsOf(math::noise::gradient(1.5, 2.5, 3u)));
}

TEST_CASE("noise_matches_the_first_noise_code_bit_for_bit_at_positions_a_float_can_hold") {
  // Each row was made by vibe-coded's Noise.hpp, with float arguments. The new code takes the same numbers as doubles,
  // and has to give the same bits: that is what "ported, not changed" means.
  struct Sample {
    float x;
    float y;
    float z;
    std::uint32_t seed;
    int octaves;
    std::uint32_t gradient2;
    std::uint32_t gradient3;
    std::uint32_t fractal;
    std::uint32_t ridged;
  };
  constexpr Sample samples[] = {
      {0.5f, 0.5f, 0.5f, 1u, 1, 0x3e6c82c8u, 0x3f200000u, 0x3e6c82c8u, 0x3f1766b2u},
      {1.25f, -3.75f, 2.5f, 42u, 3, 0xbe6bead4u, 0x3dcbc540u, 0xbe383918u, 0x3f186bd7u},
      {-100.300003f, 250.699997f, -17.8999996f, 7u, 4, 0x3dd1c051u, 0xbf09007du, 0x3d96eea5u, 0x3f4a67b9u},
      {12345.6777f, -98765.4297f, 555.5f, 2026u, 5, 0x3dfa89fdu, 0x3f13aacdu, 0x3e4d0778u, 0x3f2b3128u},
      {0.00100000005f, 0.00200000009f, 0.00300000003f, 9u, 6, 0xbab95c59u, 0x3ba3d41cu, 0xbac51044u, 0x3f7d609du},
      {-0.5f, -0.25f, -0.125f, 0xdeadbeefu, 2, 0x3efb0ca6u, 0x3e748068u, 0x3ea75dc4u, 0x3eb8aa90u},
      {1234567.25f, -765432.125f, 99999.5f, 31337u, 4, 0x3dd012cbu, 0x3e756382u, 0xbcc282bau, 0x3f241d6du},
      {3.14159274f, 2.71828175f, 1.41421354f, 8u, 3, 0xbe645797u, 0xbeb267b1u, 0xbd4dbfe2u, 0x3f4166eeu},
  };
  for (Sample const &sample : samples) {
    CAPTURE(sample.x);
    CAPTURE(sample.y);
    CAPTURE(sample.seed);
    double const x = sample.x;
    double const y = sample.y;
    double const z = sample.z;
    CHECK(bitsOf(math::noise::gradient(x, y, sample.seed)) == sample.gradient2);
    CHECK(bitsOf(math::noise::gradient(x, y, z, sample.seed)) == sample.gradient3);
    CHECK(bitsOf(math::noise::fractal(x, y, sample.octaves, sample.seed)) == sample.fractal);
    CHECK(bitsOf(math::noise::ridged(x, y, sample.octaves, sample.seed)) == sample.ridged);
  }
}

TEST_CASE("noise_far_from_the_origin_has_detail_and_is_not_periodic_in_2_to_the_32_cells") {
  // This is why the cell is an int64: at 2^32 cells away a 32-bit cell would wrap onto cell 0 and repeat the world.
  constexpr double period = 4294967296.0;
  int same2 = 0;
  int same3 = 0;
  int zero = 0;
  math::Stream stream(21);
  for (int i = 0; i < 2000; ++i) {
    double const x = stream.nextDouble() * 100.0 + 0.1;
    double const y = stream.nextDouble() * 100.0 + 0.1;
    double const z = stream.nextDouble() * 100.0 + 0.1;
    same2 += math::noise::gradient(x, y, 5u) == math::noise::gradient(x + period, y, 5u);
    same2 += math::noise::gradient(x, y, 5u) == math::noise::gradient(x, y - period, 5u);
    same3 += math::noise::gradient(x, y, z, 5u) == math::noise::gradient(x, y + period, z, 5u);
    same3 += math::noise::gradient(x, y, z, 5u) == math::noise::gradient(x, y, z - 2.0 * period, 5u);
  }
  CHECK(same2 < 10);
  CHECK(same3 < 10);

  // Far away it is still noise with fine detail: nearby samples differ by a little, and the spread is that of near the
  // origin. (A position that lost its fraction to rounding would give a staircase, zero change between neighbours.)
  constexpr double far = 3.0e12; // 3 trillion cells; a double still has a quarter of a millimetre of fraction here
  int moved = 0;
  double sum = 0.0;
  double sumOfSquares = 0.0;
  for (int i = 0; i < 2000; ++i) {
    double const x = far + stream.nextDouble() * 100.0;
    double const y = -far + stream.nextDouble() * 100.0;
    float const here = math::noise::gradient(x, y, 7u);
    float const nearby = math::noise::gradient(x + 0.01, y, 7u);
    moved += here != nearby;
    zero += here == 0.0f;
    sum += here;
    sumOfSquares += static_cast<double>(here) * here;
  }
  CHECK(moved > 1900);
  CHECK(zero < 20);
  double const mean = sum / 2000.0;
  double const deviation = std::sqrt(sumOfSquares / 2000.0 - mean * mean);
  CHECK(std::fabs(mean) < 0.05);
  CHECK(deviation > 0.15); // (near the origin it is about 0.3)
  CHECK(deviation < 0.45);
}

TEST_CASE("noise_with_a_huge_position_is_defined_not_undefined") {
  // Beyond what a cell can hold the answer is not noise, but it is the same everywhere and it does not trap.
  // (Nothing here asserts a value: it may be infinity or NaN. What matters is that the cell arithmetic does not overflow,
  // which the sanitizer job would stop on, and that the bits repeat.)
  for (double const huge : {9.3e18, 1.0e30, -9.3e18, -1.0e30, 9.223372036854775807e18}) {
    CAPTURE(huge);
    CHECK(bitsOf(math::noise::gradient(huge, -huge, 1u)) == bitsOf(math::noise::gradient(huge, -huge, 1u)));
    CHECK(bitsOf(math::noise::gradient(huge, huge, -huge, 1u)) == bitsOf(math::noise::gradient(huge, huge, -huge, 1u)));
    CHECK(bitsOf(math::noise::fractal(huge, 0.0, 3, 1u)) == bitsOf(math::noise::fractal(huge, 0.0, 3, 1u)));
  }
  double const nan = std::nan("");
  CHECK(bitsOf(math::noise::gradient(nan, 0.0, 1u)) == bitsOf(math::noise::gradient(nan, 0.0, 1u)));
  CHECK(bitsOf(math::noise::gradient(0.0, nan, 0.0, 1u)) == bitsOf(math::noise::gradient(0.0, nan, 0.0, 1u)));
}

TEST_CASE("the_golden_noise_field_has_the_same_hash_on_every_machine_and_any_number_of_threads") {
  // One thread, in a plain loop: the reference.
  std::vector<std::uint64_t> reference(fieldSize);
  for (std::size_t iy = 0; iy < fieldSize; ++iy) {
    reference[iy] = rowHash(iy);
  }
  CHECK(combinedHash(reference) == goldenFieldHash);

  // Through the job system at 0 (the reference single-thread run), 1, 4 and 16 workers, with pieces of different size.
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    for (std::size_t const grain : {std::size_t{1}, std::size_t{7}, std::size_t{64}}) {
      CAPTURE(workers);
      CAPTURE(grain);
      jobs::JobSystem pool(workers);
      std::vector<std::uint64_t> rows(fieldSize);
      pool.parallelFor(fieldSize, grain, [&rows](std::size_t first, std::size_t last) noexcept {
        for (std::size_t iy = first; iy < last; ++iy) {
          rows[iy] = rowHash(iy);
        }
      });
      CHECK(combinedHash(rows) == goldenFieldHash);
    }
  }
}

TEST_CASE("the_golden_3d_noise_and_ridged_fields_are_the_same_at_any_number_of_threads") {
  // The hashes are of this implementation (the 2D fractal field above is the one checked against another program).
  // What this fixes is that nothing in the 3D path or in ridged() depends on the thread, the order or the run.
  auto const sliceHash = [](std::size_t iz) {
    math::Hasher64 slice;
    for (std::size_t iy = 0; iy < 32; ++iy) {
      for (std::size_t ix = 0; ix < 32; ++ix) {
        double const x = static_cast<double>(ix) * 0.37 - 5.0;
        double const y = static_cast<double>(iy) * 0.41 + 2.0;
        double const z = static_cast<double>(iz) * 0.43 - 3.0;
        slice.addFloat(math::noise::gradient(x, y, z, 77u));
        slice.addFloat(math::noise::ridged(x, y, 4, 77u));
      }
    }
    return slice.digest();
  };
  std::vector<std::uint64_t> reference(32);
  for (std::size_t iz = 0; iz < 32; ++iz) {
    reference[iz] = sliceHash(iz);
  }
  std::uint64_t const expected = combinedHash(reference);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    jobs::JobSystem pool(workers);
    std::vector<std::uint64_t> slices(32);
    pool.parallelFor(32, 3, [&slices, &sliceHash](std::size_t first, std::size_t last) noexcept {
      for (std::size_t iz = first; iz < last; ++iz) {
        slices[iz] = sliceHash(iz);
      }
    });
    CHECK(combinedHash(slices) == expected);
  }
}
