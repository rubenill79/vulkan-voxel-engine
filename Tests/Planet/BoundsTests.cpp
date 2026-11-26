#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include "Gen/Evaluate.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Bounds.hpp"
#include "Planet/Sampler.hpp"
#include "Support/PlanetFixtures.hpp"

// The tile's size, its bounding sphere, its widened relief and its skirt's drop (Docs/adr/015-far-terrain-on-a-sphere.md, sections D and E), each held to the dense
// sampling of the true terrain: a bound that is too tight culls a tile that is seen, which is the failure the selection cannot show on its own.

namespace {

planet::TileKey randomKey(math::Stream &stream, unsigned deepest) {
  planet::TileKey key;
  key.face = static_cast<std::uint8_t>(stream.below(6u));
  key.level = static_cast<std::uint8_t>(stream.below(deepest + 1u));
  key.i = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
  key.j = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
  return key;
}

} // namespace

TEST_CASE("planet_a_cell_is_the_size_the_adr_says_and_halves_with_each_level") {
  planet::Shape shape;
  shape.cells = 64;
  // Face 4, the middle of the face (level 1 has four tiles meeting there; take the tile whose corner is the middle): ADR 015 gives 156 km at level 0 on an Earth, 610 m at 8.
  double const level0 = planet::cellSize(shape, planet::TileKey{4, 0, 0, 0});
  CHECK(level0 > 100.0e3);
  CHECK(level0 < 170.0e3);
  double const level8 = planet::cellSize(shape, planet::TileKey{4, 8, 128, 128});
  CHECK(level8 > 480.0);
  CHECK(level8 < 650.0);
  // The cell of a level 18 tile at the middle of a face: 0.60 m.
  double const level18 = planet::cellSize(shape, planet::TileKey{4, 18, 131072, 131072});
  CHECK(level18 > 0.5);
  CHECK(level18 < 0.65);
  // A child's cells are about half the parent's from level 4 on. (Above that the cells of a whole face are not alike: a level 0 tile's longest edge has cells of 115 km on
  // average and its middle child's 76 km, 0.66 of them, which is the tangent mapping's spread and not a mistake.)
  math::Stream stream(41);
  for (int n = 0; n < 500; ++n) {
    planet::TileKey parent = randomKey(stream, 17);
    if (parent.level < 4) {
      continue;
    }
    double const parentSize = planet::cellSize(shape, parent);
    for (unsigned q = 0; q < 4; ++q) {
      double const ratio = planet::cellSize(shape, planet::childOf(parent, q)) / parentSize;
      CHECK(ratio > 0.46);
      CHECK(ratio < 0.54);
    }
  }
  // It scales with the radius and goes the other way with the cells.
  planet::Shape bigger = shape;
  bigger.radius *= 2.0;
  CHECK(planet::cellSize(bigger, planet::TileKey{1, 5, 3, 3}) == doctest::Approx(2.0 * planet::cellSize(shape, planet::TileKey{1, 5, 3, 3})).epsilon(1e-12));
  planet::Shape finer = shape;
  finer.cells = 128;
  CHECK(planet::cellSize(finer, planet::TileKey{1, 5, 3, 3}) == doctest::Approx(0.5 * planet::cellSize(shape, planet::TileKey{1, 5, 3, 3})).epsilon(1e-6));
}

TEST_CASE("planet_the_bounding_sphere_holds_every_point_of_the_tile_at_every_height_of_the_relief") {
  planet::Shape shape;
  shape.cells = 64;
  math::Stream stream(42);
  for (int n = 0; n < 2000; ++n) {
    planet::TileKey const key = randomKey(stream, 18);
    float const low = static_cast<float>(-3000.0 + stream.nextDouble() * 3000.0);
    float const high = low + static_cast<float>(stream.nextDouble() * 5000.0);
    planet::BoundingSphere const sphere = planet::tileBoundingSphere(shape, key, planet::Relief{low, high});
    // Points over the whole tile (not only the lattice) and at the ends of the relief, and in between.
    for (int p = 0; p < 40; ++p) {
      double const s = planet::faceCoordinate(key.i, 0, key.level, 64) + (planet::faceCoordinate(key.i, 64, key.level, 64) - planet::faceCoordinate(key.i, 0, key.level, 64)) * stream.nextDouble();
      double const t = planet::faceCoordinate(key.j, 0, key.level, 64) + (planet::faceCoordinate(key.j, 64, key.level, 64) - planet::faceCoordinate(key.j, 0, key.level, 64)) * stream.nextDouble();
      double const height = p % 3 == 0 ? static_cast<double>(low) : (p % 3 == 1 ? static_cast<double>(high) : static_cast<double>(low) + (static_cast<double>(high) - static_cast<double>(low)) * stream.nextDouble());
      glm::dvec3 const direction = planet::faceDirection(key.face, s, t);
      glm::dvec3 const point = direction * (shape.radius + height);
      CAPTURE(planet::describe(key));
      CHECK(glm::length(point - sphere.centre) <= sphere.radius);
    }
  }
}

TEST_CASE("planet_the_bounding_sphere_is_not_loose_by_more_than_a_small_factor") {
  // A sphere that holds everything and is a thousand times too big would pass the test above and make every tile visible: the radius is within a small factor of the
  // distance to the farthest corner, for a tile with no relief.
  planet::Shape shape;
  shape.cells = 64;
  math::Stream stream(43);
  for (int n = 0; n < 500; ++n) {
    planet::TileKey const key = randomKey(stream, 18);
    planet::BoundingSphere const sphere = planet::tileBoundingSphere(shape, key, planet::Relief{0.0f, 0.0f});
    double farthest = 0.0;
    for (std::int32_t b : {0, 64}) {
      for (std::int32_t a : {0, 64}) {
        glm::dvec3 const corner = planet::sampleDirection(key, a, b, 64) * shape.radius;
        farthest = std::max(farthest, glm::length(corner - sphere.centre));
      }
    }
    CHECK(sphere.radius >= farthest * 0.999);
    CHECK(sphere.radius <= farthest * 1.35);
  }
}

TEST_CASE("planet_the_widened_relief_holds_the_true_terrain_of_the_tile_by_dense_sampling") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(32);
  memory::Arena arena;
  math::Stream stream(44);
  for (int n = 0; n < 40; ++n) {
    planet::TileKey const key = randomKey(stream, 14);
    planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
    planet::Relief const widened = planet::widenedRelief(planet.shape, planet::cellSize(planet.shape, key), planet::Relief{samples.lowest, samples.highest});
    // 2,000 random places over the whole tile, evaluated by the graph: none is outside the bound, once shown.
    std::vector<double> xs(2000);
    std::vector<double> ys(2000);
    std::vector<double> zs(2000);
    for (std::size_t p = 0; p < xs.size(); ++p) {
      double const s = planet::faceCoordinate(key.i, 0, key.level, 32) + (planet::faceCoordinate(key.i, 32, key.level, 32) - planet::faceCoordinate(key.i, 0, key.level, 32)) * stream.nextDouble();
      double const t = planet::faceCoordinate(key.j, 0, key.level, 32) + (planet::faceCoordinate(key.j, 32, key.level, 32) - planet::faceCoordinate(key.j, 0, key.level, 32)) * stream.nextDouble();
      glm::dvec3 const d = planet::faceDirection(key.face, s, t);
      xs[p] = planet.shape.radius * d.x;
      ys[p] = planet.shape.radius * d.y;
      zs[p] = planet.shape.radius * d.z;
    }
    gen::Batch batch;
    batch.count = xs.size();
    batch.x = xs.data();
    batch.y = ys.data();
    batch.z = zs.data();
    batch.seed = planet.shape.seed;
    std::vector<float> heights(xs.size());
    gen::evaluate(planet.program, planet.height, batch, heights, arena);
    for (float const h : heights) {
      float const shown = planet::shownHeight(planet.shape, h);
      CAPTURE(planet::describe(key));
      CHECK(shown >= widened.lowest);
      CHECK(shown <= widened.highest);
    }
  }
}

TEST_CASE("planet_the_widened_relief_is_shown_and_never_wider_than_the_planets_range") {
  planet::Shape shape;
  shape.lowestHeight = -3000.0;
  shape.highestHeight = 4000.0;
  shape.seaLevel = 100.0;
  shape.steepestSlope = 0.5;
  planet::Relief const huge = planet::widenedRelief(shape, 1.0e6, planet::Relief{-50.0f, 200.0f});
  CHECK(huge.lowest == 100.0f); // the sea is above the range's floor, and shows instead
  CHECK(huge.highest == 4000.0f);
  planet::Relief const small = planet::widenedRelief(shape, 10.0, planet::Relief{500.0f, 600.0f});
  CHECK(small.lowest == 495.0f);
  CHECK(small.highest == 605.0f);
  planet::Relief const under = planet::widenedRelief(shape, 10.0, planet::Relief{-500.0f, -400.0f});
  CHECK(under.lowest == 100.0f);
  CHECK(under.highest == 100.0f);
  shape.hasSea = false;
  CHECK(planet::widenedRelief(shape, 10.0, planet::Relief{-500.0f, -400.0f}).lowest == -505.0f);
  planet::Relief const full = planet::fullRelief(shape);
  CHECK(full.lowest == -3000.0f);
  CHECK(full.highest == 4000.0f);
  shape.hasSea = true;
  CHECK(planet::fullRelief(shape).lowest == 100.0f);
}

TEST_CASE("planet_the_skirt_covers_the_difference_between_a_tiles_edge_and_its_parents") {
  // ADR 015, "what the coding has to show", 4: the drop covers the measured difference between a tile's border and the straight line of its parent's coarser border.
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(32);
  memory::Arena arena;
  math::Stream stream(45);
  double worst = 0.0;
  for (int n = 0; n < 30; ++n) {
    planet::TileKey const parentKey = randomKey(stream, 12);
    if (parentKey.level == 0) {
      continue;
    }
    planet::TileSamples const parent = planet::sampleTile(planet.program, planet.height, planet.shape, parentKey, arena);
    for (unsigned q = 0; q < 4; ++q) {
      planet::TileKey const childKey = planet::childOf(parentKey, q);
      planet::TileSamples const child = planet::sampleTile(planet.program, planet.height, planet.shape, childKey, arena);
      std::int32_t const offsetA = (q & 1u) != 0 ? 32 : 0;
      std::int32_t const offsetB = (q & 2u) != 0 ? 32 : 0;
      // The child's samples that lie between two samples of the parent (odd indices of the doubled lattice), along the child's four borders.
      double const drop = planet::skirtDrop(planet.shape, childKey);
      for (std::int32_t k = 1; k < 32; k += 2) {
        auto const deviation = [&](std::int32_t a, std::int32_t b) {
          // The child's sample (a, b) on a border and the average of the parent's two samples on each side of it along that border.
          std::int32_t const pa = (a + offsetA) / 2;
          std::int32_t const pb = (b + offsetB) / 2;
          float const mid = child.at(a, b);
          float low = 0.0f;
          float high = 0.0f;
          if (a % 2 != 0) {
            low = parent.at(pa, pb);
            high = parent.at(pa + 1, pb);
          } else {
            low = parent.at(pa, pb);
            high = parent.at(pa, pb + 1);
          }
          return std::fabs(static_cast<double>(mid) - 0.5 * (static_cast<double>(low) + static_cast<double>(high)));
        };
        worst = std::max({worst, deviation(k, 0), deviation(k, 32), deviation(0, k), deviation(32, k)});
        CHECK(deviation(k, 0) <= drop);
        CHECK(deviation(k, 32) <= drop);
        CHECK(deviation(0, k) <= drop);
        CHECK(deviation(32, k) <= drop);
      }
    }
  }
  CHECK(worst > 0.0);
}

TEST_CASE("planet_the_skirt_drop_is_twice_the_slope_times_the_cell_capped_by_the_range_and_never_zero") {
  planet::Shape shape;
  shape.cells = 64;
  shape.steepestSlope = 0.25;
  shape.lowestHeight = -1000.0;
  shape.highestHeight = 1000.0;
  planet::TileKey const fine{4, 16, 40000, 40000};
  CHECK(planet::skirtDrop(shape, fine) == doctest::Approx(2.0 * 0.25 * planet::cellSize(shape, fine)).epsilon(1e-12));
  CHECK(planet::skirtDrop(shape, planet::TileKey{4, 0, 0, 0}) == 2000.0);
  math::Stream stream(46);
  for (int n = 0; n < 200; ++n) {
    CHECK(planet::skirtDrop(shape, randomKey(stream, 18)) > 0.0);
  }
}

// The sphere is centred on the tile's middle sample: that is what keeps it within a small factor of the tile, and what the mesh (placed by the same direction) is drawn around.
// Found by the mutation pass: a middle taken at a third of the way held every point all the same, only looser.
TEST_CASE("planet_the_bounding_sphere_is_centred_on_the_middle_sample_of_the_tile") {
  for (std::uint32_t const cells : {16u, 64u}) {
    planet::Shape shape;
    shape.cells = cells;
    math::Stream stream(44);
    for (int n = 0; n < 300; ++n) {
      planet::TileKey const key = randomKey(stream, 18);
      planet::BoundingSphere const sphere = planet::tileBoundingSphere(shape, key, planet::Relief{-100.0f, 400.0f});
      glm::dvec3 const direction = sphere.centre / glm::length(sphere.centre);
      CAPTURE(planet::describe(key));
      CHECK(glm::length(direction - planet::tileCentreDirection(key, cells)) < 1.0e-12);
    }
  }
}

// A planet whose relief is most of its radius: the radius of the sphere has to be the planet's radius plus the highest height times the angle, and not minus it (the earth's 4 km on
// 6,371 km hides the difference in the fourth digit, and the test above has a margin of that size).
TEST_CASE("planet_the_bounding_sphere_holds_the_tile_of_a_small_planet_whose_relief_is_most_of_its_radius") {
  planet::Shape shape;
  shape.radius = 1000.0;
  shape.lowestHeight = -800.0;
  shape.highestHeight = 800.0;
  shape.hasSea = false;
  shape.cells = 16;
  planet::Relief const relief{-800.0f, 800.0f};
  std::size_t checked = 0;
  for (unsigned face = 0; face < 6; ++face) {
    for (unsigned level = 0; level <= 3; ++level) {
      for (std::uint32_t i = 0; i < (std::uint32_t{1} << level); ++i) {
        for (std::uint32_t j = 0; j < (std::uint32_t{1} << level); ++j) {
          planet::TileKey const key{static_cast<std::uint8_t>(face), static_cast<std::uint8_t>(level), i, j};
          planet::BoundingSphere const sphere = planet::tileBoundingSphere(shape, key, relief);
          for (std::int32_t b : {0, 4, 8, 12, 16}) {
            for (std::int32_t a : {0, 4, 8, 12, 16}) {
              glm::dvec3 const direction = planet::sampleDirection(key, a, b, 16);
              for (double const height : {-800.0, 0.0, 800.0}) {
                CAPTURE(planet::describe(key));
                CHECK(glm::length(direction * (shape.radius + height) - sphere.centre) <= sphere.radius);
                ++checked;
              }
            }
          }
        }
      }
    }
  }
  CHECK(checked == 6u * 85u * 25u * 3u);
}
