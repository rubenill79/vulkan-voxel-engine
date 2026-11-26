#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Planet/Mapping.hpp"

// The mapping of Docs/adr/015-far-terrain-on-a-sphere.md, section A, held to what it promises: a lattice made of integers, the same bits for a point of a cube's
// edge or corner from every face that holds it (with the controls that show the test can fail), triangles that face outwards on all six faces, cells of the
// size the ADR says, and an inverse that finds the tile again.

namespace {

using Bits = std::array<std::uint64_t, 3>;

Bits bitsOf(glm::dvec3 const &v) { return {std::bit_cast<std::uint64_t>(v.x), std::bit_cast<std::uint64_t>(v.y), std::bit_cast<std::uint64_t>(v.z)}; }

constexpr double quarterPi = 0x1.921fb54442d18p-1;

/** The control that is the plain way: the C library's tangent, no snap at 1, and glm's normalize. */
glm::dvec3 plainDirection(unsigned face, double s, double t) {
  glm::dvec3 const cube = planet::cubePoint(face, std::tan(quarterPi * s), std::tan(quarterPi * t));
  return glm::normalize(cube);
}

/** The control with our tangent and its snap but the length summed in each face's own order (the fixed axis first, then a, then b). */
glm::dvec3 ownOrderDirection(unsigned face, double s, double t) {
  double const a = planet::tangentCoordinate(s);
  double const b = planet::tangentCoordinate(t);
  glm::dvec3 const cube = planet::cubePoint(face, a, b);
  planet::FaceAxes const axes = planet::faceAxes(face);
  double const n = cube[static_cast<int>(axes.normalAxis)];
  double const length = std::sqrt(n * n + a * a + b * b);
  return glm::dvec3(cube.x / length, cube.y / length, cube.z / length);
}

/** How many faces hold a point of the cube: the components of the point that are exactly +-1. */
unsigned facesHolding(glm::dvec3 const &cube) {
  return (std::fabs(cube.x) == 1.0 ? 1u : 0u) + (std::fabs(cube.y) == 1.0 ? 1u : 0u) + (std::fabs(cube.z) == 1.0 ? 1u : 0u);
}

struct Lattice {
  unsigned level;
  std::uint32_t cells;
};

/** Every sample of every tile of every face, the bits of its direction against the faces whose lattices have it. Returns the groups whose faces are not those that hold the point. */
template <typename DirectionOf>
std::size_t splitGroups(Lattice lattice, DirectionOf directionOf, std::size_t &groups) {
  std::map<Bits, std::uint32_t> facesOfPoint;
  std::map<Bits, unsigned> expected;
  std::uint32_t const tiles = std::uint32_t{1} << lattice.level;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::uint32_t i = 0; i < tiles; ++i) {
      for (std::uint32_t j = 0; j < tiles; ++j) {
        for (std::int32_t b = 0; b <= static_cast<std::int32_t>(lattice.cells); ++b) {
          for (std::int32_t a = 0; a <= static_cast<std::int32_t>(lattice.cells); ++a) {
            double const s = planet::faceCoordinate(i, a, lattice.level, lattice.cells);
            double const t = planet::faceCoordinate(j, b, lattice.level, lattice.cells);
            Bits const key = bitsOf(directionOf(face, s, t));
            facesOfPoint[key] |= 1u << face;
            // What the point is, from the exact cube coordinates and not from the bits of the direction: the faces that must hold it.
            expected[key] = facesHolding(planet::cubePoint(face, planet::tangentCoordinate(s), planet::tangentCoordinate(t)));
          }
        }
      }
    }
  }
  groups = facesOfPoint.size();
  std::size_t wrong = 0;
  for (auto const &[key, mask] : facesOfPoint) {
    if (static_cast<unsigned>(std::popcount(mask)) != expected[key]) {
      ++wrong;
    }
  }
  return wrong;
}

} // namespace

TEST_CASE("planet_the_six_faces_have_axes_whose_cross_product_points_outwards") {
  std::array<bool, 6> seen{};
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    planet::FaceAxes const axes = planet::faceAxes(face);
    CHECK((axes.normalAxis != axes.aAxis && axes.normalAxis != axes.bAxis && axes.aAxis != axes.bAxis));
    glm::dvec3 normal(0.0);
    glm::dvec3 u(0.0);
    glm::dvec3 v(0.0);
    normal[static_cast<int>(axes.normalAxis)] = axes.normalSign;
    u[static_cast<int>(axes.aAxis)] = 1.0;
    v[static_cast<int>(axes.bAxis)] = 1.0;
    glm::dvec3 const cross = glm::cross(u, v);
    CAPTURE(face);
    CHECK(cross == normal);
    // The six normals are the six different signed axes.
    unsigned const index = axes.normalAxis * 2u + (axes.normalSign > 0 ? 0u : 1u);
    CHECK(index < 6);
    CHECK(!seen[index]);
    seen[index] = true;
  }
}

TEST_CASE("planet_a_key_is_valid_packs_and_has_parents_and_children") {
  planet::TileKey const key{3, 5, 31, 7};
  CHECK(planet::isValid(key));
  CHECK(!planet::isValid(planet::TileKey{6, 0, 0, 0}));
  CHECK(!planet::isValid(planet::TileKey{0, 29, 0, 0}));
  CHECK(!planet::isValid(planet::TileKey{0, 3, 8, 0}));
  CHECK(!planet::isValid(planet::TileKey{0, 3, 0, 8}));
  CHECK(planet::isValid(planet::TileKey{5, 28, (1u << 28) - 1, (1u << 28) - 1}));
  CHECK(planet::describe(key) == "face 3 level 5 (31, 7)");

  math::Stream stream(21);
  for (int n = 0; n < 2000; ++n) {
    planet::TileKey random;
    random.face = static_cast<std::uint8_t>(stream.below(6u));
    random.level = static_cast<std::uint8_t>(stream.below(29u));
    random.i = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << random.level));
    random.j = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << random.level));
    REQUIRE(planet::isValid(random));
    CHECK(planet::unpack(planet::pack(random)) == random);
    if (random.level < planet::maxLevel) {
      for (unsigned q = 0; q < 4; ++q) {
        planet::TileKey const child = planet::childOf(random, q);
        CHECK(planet::isValid(child));
        CHECK(child.level == random.level + 1);
        CHECK(planet::parentOf(child) == random);
      }
      // The four children are four different keys, in the order the header says.
      CHECK(planet::childOf(random, 0) == planet::TileKey{random.face, static_cast<std::uint8_t>(random.level + 1), random.i * 2, random.j * 2});
      CHECK(planet::childOf(random, 1) == planet::TileKey{random.face, static_cast<std::uint8_t>(random.level + 1), random.i * 2 + 1, random.j * 2});
      CHECK(planet::childOf(random, 2) == planet::TileKey{random.face, static_cast<std::uint8_t>(random.level + 1), random.i * 2, random.j * 2 + 1});
      CHECK(planet::childOf(random, 3) == planet::TileKey{random.face, static_cast<std::uint8_t>(random.level + 1), random.i * 2 + 1, random.j * 2 + 1});
    }
  }
  // Packed keys sort as the keys do (face, then level, then i, then j).
  CHECK(planet::pack(planet::TileKey{1, 0, 0, 0}) > planet::pack(planet::TileKey{0, 28, 5, 5}));
  CHECK(planet::pack(planet::TileKey{0, 2, 0, 0}) > planet::pack(planet::TileKey{0, 1, 1, 1}));
  CHECK(planet::pack(planet::TileKey{0, 2, 2, 0}) > planet::pack(planet::TileKey{0, 2, 1, 3}));
  CHECK(planet::pack(planet::TileKey{0, 2, 1, 2}) > planet::pack(planet::TileKey{0, 2, 1, 1}));
  CHECK(planet::TileKey{0, 2, 1, 3} < planet::TileKey{0, 2, 2, 0});
  CHECK(planet::parentOf(planet::TileKey{2, 0, 0, 0}) == planet::TileKey{2, 0, 0, 0});
}

TEST_CASE("planet_cells_must_be_a_power_of_two_in_range") {
  for (std::uint32_t cells : {2u, 4u, 8u, 16u, 32u, 64u, 128u, 256u, 512u, 1024u}) {
    CHECK(planet::validCells(cells));
  }
  for (std::uint32_t cells : {0u, 1u, 3u, 6u, 48u, 65u, 100u, 2048u, 4096u}) {
    CHECK(!planet::validCells(cells));
  }
}

TEST_CASE("planet_the_face_coordinate_is_an_exact_ratio_of_integers") {
  math::Stream stream(22);
  for (int n = 0; n < 5000; ++n) {
    unsigned const level = static_cast<unsigned>(stream.below(29u));
    std::uint32_t const cells = std::uint32_t{1} << (1 + stream.below(10u));
    std::uint32_t const tile = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << level));
    auto const sample = static_cast<std::int32_t>(stream.below(static_cast<std::uint64_t>(cells) + 3u)) - 1;
    double const s = planet::faceCoordinate(tile, sample, level, cells);
    // Multiplying back by the power of two is exact, and must give the integers.
    double const denominator = static_cast<double>(std::int64_t{cells} << level);
    CAPTURE(level);
    CAPTURE(cells);
    CAPTURE(tile);
    CAPTURE(sample);
    CHECK(s * denominator == static_cast<double>(2 * (std::int64_t{tile} * cells + sample) - (std::int64_t{cells} << level)));
    // The first sample of the first tile is -1 and the last of the last is +1.
  }
  for (unsigned level = 0; level <= planet::maxLevel; ++level) {
    CHECK(planet::faceCoordinate(0, 0, level, 64) == -1.0);
    CHECK(planet::faceCoordinate((std::uint32_t{1} << level) - 1, 64, level, 64) == 1.0);
  }
  CHECK(planet::faceCoordinate(0, -1, 3, 64) < -1.0);
  CHECK(planet::faceCoordinate(7, 65, 3, 64) > 1.0);
  CHECK(planet::faceCoordinate(0, 32, 0, 64) == 0.0);
}

TEST_CASE("planet_neighbours_and_children_share_the_same_coordinates_to_the_bit") {
  math::Stream stream(23);
  for (int n = 0; n < 3000; ++n) {
    unsigned const level = static_cast<unsigned>(stream.below(27u));
    std::uint32_t const cells = std::uint32_t{1} << (1 + stream.below(10u));
    std::uint32_t const tile = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << level));
    if (tile + 1 < (std::uint32_t{1} << level)) {
      // The last sample of a tile is the first of the next.
      CHECK(std::bit_cast<std::uint64_t>(planet::faceCoordinate(tile, static_cast<std::int32_t>(cells), level, cells)) ==
            std::bit_cast<std::uint64_t>(planet::faceCoordinate(tile + 1, 0, level, cells)));
      // And the apron of one is the inside of the other.
      CHECK(planet::faceCoordinate(tile, static_cast<std::int32_t>(cells) + 1, level, cells) == planet::faceCoordinate(tile + 1, 1, level, cells));
    }
    // A parent's sample `a` is a child's sample `2a` (or `2a - cells` in the second child): the numerators double, and so do the denominators.
    auto const a = static_cast<std::int32_t>(stream.below(cells + 1u));
    double const parent = planet::faceCoordinate(tile, a, level, cells);
    std::uint32_t const childTile = 2 * tile + (2 * a >= static_cast<std::int32_t>(cells) ? 1u : 0u);
    std::int32_t const childSample = 2 * a - static_cast<std::int32_t>((childTile - 2 * tile) * cells);
    CHECK(planet::faceCoordinate(childTile, childSample, level + 1, cells) == parent);
  }
}

TEST_CASE("planet_the_tangent_is_odd_exact_at_one_monotone_and_accurate") {
  CHECK(planet::tangentCoordinate(0.0) == 0.0);
  CHECK(planet::tangentCoordinate(1.0) == 1.0);
  CHECK(planet::tangentCoordinate(-1.0) == -1.0);
  double previous = planet::tangentCoordinate(-1.0);
  for (int n = 1; n <= 20000; ++n) {
    double const s = -1.0 + 2.0 * static_cast<double>(n) / 20000.0;
    double const value = planet::tangentCoordinate(s);
    CHECK(value >= previous);
    previous = value;
    CHECK(std::fabs(value) <= 1.0);
    CHECK(std::bit_cast<std::uint64_t>(planet::tangentCoordinate(-s)) == std::bit_cast<std::uint64_t>(-value));
    // Accurate to a few units in the last place against the C library (the test may use it).
    CHECK(std::fabs(value - std::tan(quarterPi * s)) <= 4e-16);
  }
  // Past the face's edge the tangent goes on growing (the apron of a face's last tile).
  CHECK(planet::tangentCoordinate(1.000001) > 1.0);
  CHECK(planet::tangentCoordinate(-1.000001) < -1.0);
}

TEST_CASE("planet_a_point_of_a_cubes_edge_or_corner_is_the_same_bits_from_every_face") {
  for (Lattice const lattice : {Lattice{0, 64}, Lattice{0, 8}, Lattice{1, 16}, Lattice{2, 8}, Lattice{3, 4}, Lattice{4, 2}}) {
    CAPTURE(lattice.level);
    CAPTURE(lattice.cells);
    std::size_t groups = 0;
    CHECK(splitGroups(lattice, [](unsigned face, double s, double t) { return planet::faceDirection(face, s, t); }, groups) == 0);
    CHECK(groups > 0);
  }
}

TEST_CASE("planet_the_plain_normalize_or_another_order_of_summation_does_not_pass_that_test") {
  // The controls: if either of these passed, the test above would show nothing. The C library's tangent is not exactly 1 at pi/4, and a length summed in another
  // order rounds differently for some points.
  Lattice const lattice{2, 8};
  std::size_t groups = 0;
  std::size_t const plain = splitGroups(lattice, [](unsigned face, double s, double t) { return plainDirection(face, s, t); }, groups);
  CHECK(plain > 0);
  std::size_t const ownOrder = splitGroups(lattice, [](unsigned face, double s, double t) { return ownOrderDirection(face, s, t); }, groups);
  CHECK(ownOrder > 0);
}

TEST_CASE("planet_every_triangle_of_every_face_is_counter_clockwise_seen_from_outside") {
  for (Lattice const lattice : {Lattice{0, 8}, Lattice{2, 4}}) {
    std::uint32_t const tiles = std::uint32_t{1} << lattice.level;
    for (unsigned face = 0; face < planet::faceCount; ++face) {
      for (std::uint32_t i = 0; i < tiles; ++i) {
        for (std::uint32_t j = 0; j < tiles; ++j) {
          planet::TileKey const key{static_cast<std::uint8_t>(face), static_cast<std::uint8_t>(lattice.level), i, j};
          for (std::int32_t b = 0; b < static_cast<std::int32_t>(lattice.cells); ++b) {
            for (std::int32_t a = 0; a < static_cast<std::int32_t>(lattice.cells); ++a) {
              glm::dvec3 const p00 = planet::sampleDirection(key, a, b, lattice.cells);
              glm::dvec3 const p10 = planet::sampleDirection(key, a + 1, b, lattice.cells);
              glm::dvec3 const p01 = planet::sampleDirection(key, a, b + 1, lattice.cells);
              glm::dvec3 const p11 = planet::sampleDirection(key, a + 1, b + 1, lattice.cells);
              // The mesh's two triangles of a cell, in the order its indices have them. The origin is inside the planet, so a triple product above 0 faces outwards.
              CHECK(glm::dot(glm::cross(p10 - p00, p01 - p00), p00) > 0.0);
              CHECK(glm::dot(glm::cross(p11 - p10, p01 - p10), p10) > 0.0);
            }
          }
        }
      }
    }
  }
}

TEST_CASE("planet_the_largest_cell_is_1_414_times_the_smallest_and_the_plain_cube_5_196") {
  // Cell areas on the unit sphere, from the cross product of a cell's two edges, over one face at level 4 with 8 cells (128 across).
  unsigned const level = 4;
  std::uint32_t const cells = 8;
  auto const area = [](glm::dvec3 const &p00, glm::dvec3 const &p10, glm::dvec3 const &p01, glm::dvec3 const &p11) {
    return 0.5 * (glm::length(glm::cross(p10 - p00, p01 - p00)) + glm::length(glm::cross(p11 - p10, p01 - p10)));
  };
  double tangentMin = 1e9;
  double tangentMax = 0.0;
  double plainMin = 1e9;
  double plainMax = 0.0;
  std::uint32_t const tiles = std::uint32_t{1} << level;
  for (std::uint32_t i = 0; i < tiles; ++i) {
    for (std::uint32_t j = 0; j < tiles; ++j) {
      planet::TileKey const key{4, static_cast<std::uint8_t>(level), i, j};
      for (std::int32_t b = 0; b < static_cast<std::int32_t>(cells); b += 3) {
        for (std::int32_t a = 0; a < static_cast<std::int32_t>(cells); a += 3) {
          auto const at = [&](std::int32_t da, std::int32_t db) { return planet::sampleDirection(key, a + da, b + db, cells); };
          double const tangent = area(at(0, 0), at(1, 0), at(0, 1), at(1, 1));
          tangentMin = std::fmin(tangentMin, tangent);
          tangentMax = std::fmax(tangentMax, tangent);
          // The plain cube: the face coordinate itself is the cube's coordinate.
          auto const plainAt = [&](std::int32_t da, std::int32_t db) {
            return glm::normalize(planet::cubePoint(4, planet::faceCoordinate(i, a + da, level, cells), planet::faceCoordinate(j, b + db, level, cells)));
          };
          double const plain = area(plainAt(0, 0), plainAt(1, 0), plainAt(0, 1), plainAt(1, 1));
          plainMin = std::fmin(plainMin, plain);
          plainMax = std::fmax(plainMax, plain);
        }
      }
    }
  }
  CHECK(tangentMax / tangentMin > 1.40);
  CHECK(tangentMax / tangentMin < 1.43);
  CHECK(plainMax / plainMin > 5.0);
  CHECK(plainMax / plainMin < 5.4);
}

TEST_CASE("planet_the_inverse_finds_the_face_the_coordinates_and_the_tile_again") {
  math::Stream stream(25);
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (int n = 0; n < 400; ++n) {
      double const s = stream.nextDouble() * 1.98 - 0.99;
      double const t = stream.nextDouble() * 1.98 - 0.99;
      planet::FacePoint const found = planet::facePointOf(planet::faceDirection(face, s, t));
      CAPTURE(face);
      CAPTURE(s);
      CAPTURE(t);
      CHECK(found.face == face);
      CHECK(std::fabs(found.s - s) < 1e-12);
      CHECK(std::fabs(found.t - t) < 1e-12);
    }
  }
  // The middle sample of a tile is inside the tile, at any level, on any face.
  for (int n = 0; n < 3000; ++n) {
    planet::TileKey key;
    key.face = static_cast<std::uint8_t>(stream.below(6u));
    key.level = static_cast<std::uint8_t>(stream.below(23u));
    key.i = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
    key.j = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
    std::uint32_t const cells = n % 2 == 0 ? 64u : 32u;
    CAPTURE(planet::describe(key));
    CHECK(planet::keyAt(planet::tileCentreDirection(key, cells), key.level) == key);
    // And a quarter of the way in, both ways.
    CHECK(planet::keyAt(planet::sampleDirection(key, static_cast<std::int32_t>(cells / 4), static_cast<std::int32_t>(cells * 3 / 4), cells), key.level) == key);
  }
  // A cube's corner is held by three faces and goes to one, by the tie rule: the lower axis, the positive side.
  double const third = 1.0 / std::sqrt(3.0);
  CHECK(planet::facePointOf(glm::dvec3(third, third, third)).face == 0);
  CHECK(planet::facePointOf(glm::dvec3(-third, third, third)).face == 1);
  CHECK(planet::facePointOf(glm::dvec3(0.0, third, third)).face == 2);
  CHECK(planet::facePointOf(glm::dvec3(0.0, -third, third)).face == 3);
  CHECK(planet::facePointOf(glm::dvec3(0.0, 0.0, -1.0)).face == 5);
  CHECK(planet::facePointOf(glm::dvec3(0.0, 0.0, 1.0)).face == 4);
  // Nothing to point at is face 0 at the middle.
  for (glm::dvec3 const &bad : {glm::dvec3(0.0), glm::dvec3(std::nan(""), 1.0, 0.0), glm::dvec3(1.0, HUGE_VAL, 0.0)}) {
    planet::FacePoint const found = planet::facePointOf(bad);
    CHECK(found.face == 0);
    CHECK(found.s == 0.0);
    CHECK(found.t == 0.0);
  }
  // A direction on the last edge of a face clamps to the last tile and not past it.
  // (On face 0 `s` runs along y and `t` along z: the point is on the edge `s` = 1 and in the middle of `t`, which the tile after the middle holds.)
  CHECK(planet::keyAt(glm::dvec3(1.0, 1.0, 0.0), 3).i == 7);
  CHECK(planet::keyAt(glm::dvec3(1.0, 1.0, 0.0), 3).j == 4);
  CHECK(planet::keyAt(glm::dvec3(1.0, 1.0, 0.0), 3).face == 0);
}

namespace {

/** The hash of every sample's direction over one tile, for the golden. */
std::uint64_t tileHash(planet::TileKey key, std::uint32_t cells) {
  math::Hasher64 hasher;
  for (std::int32_t b = -1; b <= static_cast<std::int32_t>(cells) + 1; ++b) {
    for (std::int32_t a = -1; a <= static_cast<std::int32_t>(cells) + 1; ++a) {
      glm::dvec3 const d = planet::sampleDirection(key, a, b, cells);
      hasher.addFloat(d.x);
      hasher.addFloat(d.y);
      hasher.addFloat(d.z);
    }
  }
  return hasher.digest();
}

/** A fixed set of tiles over the whole planet: every face at levels 0 to 3 and some deep ones. */
std::vector<planet::TileKey> goldenTiles() {
  std::vector<planet::TileKey> tiles;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (unsigned level = 0; level <= 3; ++level) {
      std::uint32_t const count = std::uint32_t{1} << level;
      for (std::uint32_t i = 0; i < count; ++i) {
        for (std::uint32_t j = 0; j < count; ++j) {
          tiles.push_back({static_cast<std::uint8_t>(face), static_cast<std::uint8_t>(level), i, j});
        }
      }
    }
    tiles.push_back({static_cast<std::uint8_t>(face), 18, 131071, 7});
    tiles.push_back({static_cast<std::uint8_t>(face), 24, 8388607, 8388608});
  }
  return tiles;
}

// This implementation's own output (the apron included), pinned: the bits of every direction must be the same on every machine and at any thread count.
constexpr std::uint64_t goldenMappingHash = 0x60ebc7742cf18b7eull;

} // namespace

TEST_CASE("planet_the_directions_of_a_set_of_tiles_are_pinned_at_any_number_of_workers") {
  std::vector<planet::TileKey> const tiles = goldenTiles();
  auto const combine = [](std::vector<std::uint64_t> const &parts) {
    math::Hasher64 total;
    for (std::uint64_t const part : parts) {
      total.add(part);
    }
    return total.digest();
  };
  std::vector<std::uint64_t> reference(tiles.size());
  for (std::size_t n = 0; n < tiles.size(); ++n) {
    reference[n] = tileHash(tiles[n], 16);
  }
  CHECK(combine(reference) == goldenMappingHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    std::vector<std::uint64_t> parts(tiles.size());
    pool.parallelFor(tiles.size(), 3, [&](std::size_t first, std::size_t last) noexcept {
      for (std::size_t n = first; n < last; ++n) {
        parts[n] = tileHash(tiles[n], 16);
      }
    });
    CAPTURE(workers);
    CHECK(combine(parts) == goldenMappingHash);
  }
}

// The inverse is a lookup that people will feed whatever a camera or a file gives it: a direction that is not one (a zero vector, a NaN or an infinity in any of the three components) is
// face 0 at (0, 0), as the header says, never a face made of a NaN. Each component is tried on its own, since the test of finiteness is written once for each.
TEST_CASE("planet_the_inverse_of_something_that_is_not_a_direction_is_face_zero_at_the_middle") {
  double const nan = std::numeric_limits<double>::quiet_NaN();
  double const inf = std::numeric_limits<double>::infinity();
  std::vector<glm::dvec3> bad = {glm::dvec3(0.0)};
  for (double const value : {nan, inf, -inf}) {
    bad.push_back(glm::dvec3(value, 1.0, 1.0));
    bad.push_back(glm::dvec3(1.0, value, 1.0));
    bad.push_back(glm::dvec3(1.0, 1.0, value));
    bad.push_back(glm::dvec3(0.3, 0.2, value));
    bad.push_back(glm::dvec3(5.0, -2.0, value));
  }
  for (glm::dvec3 const &direction : bad) {
    planet::FacePoint const point = planet::facePointOf(direction);
    CHECK_MESSAGE(point.face == 0, "direction ", direction.x, ", ", direction.y, ", ", direction.z);
    CHECK(point.s == 0.0);
    CHECK(point.t == 0.0);
  }
  // And a direction that is only small or only large is a direction all the same.
  CHECK(planet::facePointOf(glm::dvec3(1.0e-300, 0.0, 0.0)).face == 0);
  CHECK(planet::facePointOf(glm::dvec3(0.0, 1.0e300, 0.0)).face == 2);
  CHECK(planet::facePointOf(glm::dvec3(0.0, 0.0, -1.0e-300)).face == 5);
}

// A tile key made with no arguments is the root of the first face, and two keys are equal exactly when all four fields are.
TEST_CASE("planet_a_default_tile_key_is_the_root_of_face_zero") {
  planet::TileKey const key;
  CHECK(key.face == 0);
  CHECK(key.level == 0);
  CHECK(key.i == 0);
  CHECK(key.j == 0);
  CHECK(key == planet::TileKey{0, 0, 0, 0});
  CHECK(!(key == planet::TileKey{1, 0, 0, 0}));
  CHECK(!(key == planet::TileKey{0, 1, 0, 0}));
  CHECK(!(key == planet::TileKey{0, 1, 1, 0}));
  CHECK(!(key == planet::TileKey{0, 1, 0, 1}));
}
