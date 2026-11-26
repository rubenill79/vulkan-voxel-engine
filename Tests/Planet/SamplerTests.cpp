#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include "Gen/Evaluate.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Sampler.hpp"
#include "Support/PlanetFixtures.hpp"

// The sampler of Docs/adr/015-far-terrain-on-a-sphere.md, section B: the graph evaluated at `radius * direction`, an apron around the tile, and the same bits for the
// same point from any tile, any piece of rows and any number of workers.

namespace {

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

planet::TileKey randomKey(math::Stream &stream, unsigned deepest = 18) {
  planet::TileKey key;
  key.face = static_cast<std::uint8_t>(stream.below(6u));
  key.level = static_cast<std::uint8_t>(stream.below(deepest + 1u));
  key.i = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
  key.j = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
  return key;
}

} // namespace

TEST_CASE("planet_the_sampler_asks_for_the_radius_times_the_direction_of_every_sample_apron_included") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(31);
  for (int n = 0; n < 40; ++n) {
    planet::TileKey const key = randomKey(stream);
    planet::TileSamples const x = planet::sampleTile(planet.program, planet.px, planet.shape, key, arena);
    planet::TileSamples const y = planet::sampleTile(planet.program, planet.py, planet.shape, key, arena);
    planet::TileSamples const z = planet::sampleTile(planet.program, planet.pz, planet.shape, key, arena);
    REQUIRE(x.side == 19);
    REQUIRE(x.heights.size() == 19u * 19u);
    for (std::int32_t b = -1; b <= 17; ++b) {
      for (std::int32_t a = -1; a <= 17; ++a) {
        glm::dvec3 const direction = planet::sampleDirection(key, a, b, planet.shape.cells);
        CAPTURE(planet::describe(key));
        CAPTURE(a);
        CAPTURE(b);
        CHECK(bitsOf(x.at(a, b)) == bitsOf(static_cast<float>(planet.shape.radius * direction.x)));
        CHECK(bitsOf(y.at(a, b)) == bitsOf(static_cast<float>(planet.shape.radius * direction.y)));
        CHECK(bitsOf(z.at(a, b)) == bitsOf(static_cast<float>(planet.shape.radius * direction.z)));
      }
    }
  }
}

TEST_CASE("planet_a_tiles_range_is_its_own_samples_without_the_apron") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(32);
  for (int n = 0; n < 30; ++n) {
    planet::TileKey const key = randomKey(stream, 10);
    planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
    float lowest = samples.at(0, 0);
    float highest = samples.at(0, 0);
    for (std::int32_t b = 0; b <= 16; ++b) {
      for (std::int32_t a = 0; a <= 16; ++a) {
        lowest = std::fmin(lowest, samples.at(a, b));
        highest = std::fmax(highest, samples.at(a, b));
      }
    }
    CHECK(samples.lowest == lowest);
    CHECK(samples.highest == highest);
    // The apron is not in the range: a tile whose apron holds the extremes still reports its own.
    CHECK(samples.lowest >= -2100.0f);
    CHECK(samples.highest <= 3700.0f);
  }
  // A tile of NaNs has no range to report, and a NaN among numbers is left out.
  planet::TileSamples nans;
  nans.cells = 4;
  nans.side = 7;
  nans.heights.assign(49, std::nanf(""));
  planet::finishRange(nans);
  CHECK(nans.lowest == 0.0f);
  CHECK(nans.highest == 0.0f);
  nans.heights[static_cast<std::size_t>(3) * 7 + 2] = 5.0f;
  nans.heights[static_cast<std::size_t>(2) * 7 + 2] = -7.0f;
  nans.heights[0] = 1000.0f; // the apron: not counted
  planet::finishRange(nans);
  CHECK(nans.lowest == -7.0f);
  CHECK(nans.highest == 5.0f);
}

TEST_CASE("planet_neighbours_of_one_level_hold_the_same_heights_on_their_shared_edge_and_apron") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(33);
  for (int n = 0; n < 40; ++n) {
    planet::TileKey a = randomKey(stream, 12);
    if (a.level == 0) {
      continue;
    }
    if (a.i + 1 >= (std::uint32_t{1} << a.level)) {
      a.i -= 1;
    }
    planet::TileKey const next{a.face, a.level, a.i + 1, a.j};
    planet::TileKey const above{a.face, a.level, a.i, a.j + 1 < (std::uint32_t{1} << a.level) ? a.j + 1 : a.j - 1};
    planet::TileSamples const first = planet::sampleTile(planet.program, planet.height, planet.shape, a, arena);
    planet::TileSamples const right = planet::sampleTile(planet.program, planet.height, planet.shape, next, arena);
    CAPTURE(planet::describe(a));
    for (std::int32_t b = -1; b <= 17; ++b) {
      for (std::int32_t k = -1; k <= 1; ++k) {
        // The tile after holds, `k` samples in from its own first, what this one holds `k` past its last.
        CHECK(bitsOf(first.at(16 + k, b)) == bitsOf(right.at(k, b)));
      }
    }
    // And the same along the other axis.
    planet::TileSamples const other = planet::sampleTile(planet.program, planet.height, planet.shape, above, arena);
    bool const forward = above.j > a.j;
    for (std::int32_t col = -1; col <= 17; ++col) {
      for (std::int32_t k = -1; k <= 1; ++k) {
        float const mine = forward ? first.at(col, 16 + k) : first.at(col, k);
        float const theirs = forward ? other.at(col, k) : other.at(col, 16 + k);
        CHECK(bitsOf(mine) == bitsOf(theirs));
      }
    }
  }
}

TEST_CASE("planet_a_parents_sample_is_the_same_bits_in_each_child_that_holds_it") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(34);
  for (int n = 0; n < 12; ++n) {
    planet::TileKey const parent = randomKey(stream, 10);
    planet::TileSamples const parentSamples = planet::sampleTile(planet.program, planet.height, planet.shape, parent, arena);
    for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
      planet::TileKey const child = planet::childOf(parent, quadrant);
      planet::TileSamples const childSamples = planet::sampleTile(planet.program, planet.height, planet.shape, child, arena);
      std::int32_t const offsetA = (quadrant & 1u) != 0 ? 16 : 0;
      std::int32_t const offsetB = (quadrant & 2u) != 0 ? 16 : 0;
      std::size_t compared = 0;
      for (std::int32_t b = -1; b <= 17; ++b) {
        for (std::int32_t a = -1; a <= 17; ++a) {
          std::int32_t const ca = 2 * a - offsetA;
          std::int32_t const cb = 2 * b - offsetB;
          if (ca < -1 || ca > 17 || cb < -1 || cb > 17) {
            continue;
          }
          ++compared;
          CAPTURE(planet::describe(parent));
          CAPTURE(quadrant);
          CHECK(bitsOf(parentSamples.at(a, b)) == bitsOf(childSamples.at(ca, cb)));
        }
      }
      CHECK(compared > 50);
    }
  }
}

TEST_CASE("planet_a_point_of_a_cubes_edge_has_the_same_height_from_every_face") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  for (unsigned level : {0u, 1u}) {
    // For each point (the bits of its direction): the faces that hold it, and the bits of the height each tile that holds it computed.
    std::map<std::array<std::uint64_t, 3>, std::pair<std::uint32_t, std::vector<std::uint32_t>>> heightsOfPoint;
    std::uint32_t const tiles = std::uint32_t{1} << level;
    for (unsigned face = 0; face < planet::faceCount; ++face) {
      for (std::uint32_t i = 0; i < tiles; ++i) {
        for (std::uint32_t j = 0; j < tiles; ++j) {
          planet::TileKey const key{static_cast<std::uint8_t>(face), static_cast<std::uint8_t>(level), i, j};
          planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
          for (std::int32_t b = 0; b <= 16; ++b) {
            for (std::int32_t a = 0; a <= 16; ++a) {
              glm::dvec3 const d = planet::sampleDirection(key, a, b, 16);
              auto &entry = heightsOfPoint[{std::bit_cast<std::uint64_t>(d.x), std::bit_cast<std::uint64_t>(d.y), std::bit_cast<std::uint64_t>(d.z)}];
              entry.first |= 1u << face;
              entry.second.push_back(bitsOf(samples.at(a, b)));
            }
          }
        }
      }
    }
    std::size_t shared = 0;
    for (auto const &[point, entry] : heightsOfPoint) {
      if (std::popcount(entry.first) > 1) {
        ++shared;
      }
      // Whatever tile of whatever face computed it: the same bits (a tile's own border, a neighbour's and another face's alike).
      for (std::uint32_t const height : entry.second) {
        CHECK(height == entry.second.front());
      }
    }
    // The points that more than one face holds are exactly those on the cube's edges: twelve edges of `16 tiles - 1` points between the corners, and the eight corners.
    CHECK(shared == 12 * (16 * tiles - 1) + 8);
  }
}

TEST_CASE("planet_pieces_of_rows_make_the_whole_tile_whatever_the_cut") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(35);
  for (int n = 0; n < 10; ++n) {
    planet::TileKey const key = randomKey(stream);
    planet::TileSamples const whole = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
    for (std::size_t const piece : {1u, 4u, 7u, 19u}) {
      std::vector<float> rows(whole.heights.size());
      for (std::size_t first = 0; first < 19; first += piece) {
        std::size_t const last = std::min<std::size_t>(first + piece, 19);
        planet::sampleRows(planet.program, planet.height, planet.shape, key, first, last, std::span<float>(rows).subspan(first * 19, (last - first) * 19), arena);
      }
      CAPTURE(piece);
      bool same = true;
      for (std::size_t k = 0; k < rows.size(); ++k) {
        same = same && bitsOf(rows[k]) == bitsOf(whole.heights[k]);
      }
      CHECK(same);
    }
  }
}

namespace {

std::uint64_t tileHash(planet_test::TestPlanet const &planet, planet::TileKey key, memory::Arena &arena) {
  planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
  math::Hasher64 hasher;
  for (float const value : samples.heights) {
    hasher.addFloat(value);
  }
  hasher.addFloat(samples.lowest);
  hasher.addFloat(samples.highest);
  return hasher.digest();
}

std::vector<planet::TileKey> goldenTiles() {
  std::vector<planet::TileKey> tiles;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (unsigned level = 0; level <= 2; ++level) {
      std::uint32_t const count = std::uint32_t{1} << level;
      for (std::uint32_t i = 0; i < count; ++i) {
        for (std::uint32_t j = 0; j < count; ++j) {
          tiles.push_back({static_cast<std::uint8_t>(face), static_cast<std::uint8_t>(level), i, j});
        }
      }
    }
    tiles.push_back({static_cast<std::uint8_t>(face), 12, 1500, 2600});
    tiles.push_back({static_cast<std::uint8_t>(face), 18, 131071, 131072});
  }
  return tiles;
}

// This implementation's own output, pinned: the heights of a set of tiles of the fixture planet, which every machine and every number of workers must give.
constexpr std::uint64_t goldenSamplerHash = 0x1bf79135a2c37dd5ull;

} // namespace

TEST_CASE("planet_the_samples_of_a_set_of_tiles_are_pinned_at_any_number_of_workers_and_in_any_order") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  std::vector<planet::TileKey> const tiles = goldenTiles();
  auto const combine = [](std::vector<std::uint64_t> const &parts) {
    math::Hasher64 total;
    for (std::uint64_t const part : parts) {
      total.add(part);
    }
    return total.digest();
  };
  memory::Arena arena;
  std::vector<std::uint64_t> reference(tiles.size());
  for (std::size_t n = 0; n < tiles.size(); ++n) {
    reference[n] = tileHash(planet, tiles[n], arena);
  }
  CHECK(combine(reference) == goldenSamplerHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    std::vector<std::uint64_t> parts(tiles.size());
    // The tiles are taken in the reverse of their order, to show that the order does not matter, each made on whichever thread comes to it.
    pool.parallelFor(tiles.size(), 2, [&](std::size_t first, std::size_t last) noexcept {
      memory::Arena local;
      for (std::size_t n = first; n < last; ++n) {
        std::size_t const at = tiles.size() - 1 - n;
        parts[at] = tileHash(planet, tiles[at], local);
      }
    });
    CAPTURE(workers);
    CHECK(combine(parts) == goldenSamplerHash);
  }
}

TEST_CASE("planet_the_fixture_planet_is_no_steeper_than_the_slope_its_shape_says") {
  // The relief bound and the skirt rest on `steepestSlope`: the heights of neighbouring samples, at every level that matters, differ by less than the slope times the
  // ground between them.
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(32);
  memory::Arena arena;
  math::Stream stream(36);
  double steepest = 0.0;
  for (int n = 0; n < 24; ++n) {
    planet::TileKey const key = randomKey(stream, 16);
    planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
    for (std::int32_t b = 0; b <= 32; ++b) {
      for (std::int32_t a = 0; a < 32; ++a) {
        glm::dvec3 const p = planet::sampleDirection(key, a, b, 32);
        glm::dvec3 const q = planet::sampleDirection(key, a + 1, b, 32);
        double const ground = planet.shape.radius * glm::length(q - p);
        double const slope = std::fabs(static_cast<double>(samples.at(a + 1, b)) - static_cast<double>(samples.at(a, b))) / ground;
        steepest = std::fmax(steepest, slope);
      }
    }
  }
  CHECK(steepest < planet.shape.steepestSlope);
  // And it is not nothing: a graph with no relief would pass.
  CHECK(steepest > 0.0005);
}

TEST_CASE("planet_a_request_is_refused_in_a_sentence_that_says_why") {
  planet_test::TestPlanet planet = planet_test::makeTestPlanet(16);
  CHECK(!planet::checkTileRequest(planet.shape, planet::TileKey{2, 5, 3, 7}).has_value());
  auto const mentions = [](std::optional<std::string> const &message, char const *word) { return message.has_value() && message->find(word) != std::string::npos; };
  CHECK(mentions(planet::checkTileRequest(planet.shape, planet::TileKey{6, 0, 0, 0}), "not a tile"));
  CHECK(mentions(planet::checkTileRequest(planet.shape, planet::TileKey{0, 3, 8, 0}), "not a tile"));
  CHECK(mentions(planet::checkTileRequest(planet.shape, planet::TileKey{0, 19, 0, 0}), "finest level (18)"));
  planet.shape.cells = 48;
  CHECK(mentions(planet::checkTileRequest(planet.shape, planet::TileKey{0, 0, 0, 0}), "48 cells"));
  planet.shape.cells = 16;
  planet.shape.radius = -1.0;
  CHECK(mentions(planet::checkTileRequest(planet.shape, planet::TileKey{0, 0, 0, 0}), "radius"));
}
