#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Bounds.hpp"
#include "Planet/Mesh.hpp"
#include "Planet/Sampler.hpp"
#include "Support/PlanetFixtures.hpp"

// The mesh of a tile (Docs/adr/015-far-terrain-on-a-sphere.md, sections C and D): its positions against the world's `double` ones, its normals against a plain
// computation and against the neighbour's, its winding, its skirt and a pinned hash of bytes.

namespace {

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

planet::TileKey randomKey(math::Stream &stream, unsigned deepest) {
  planet::TileKey key;
  key.face = static_cast<std::uint8_t>(stream.below(6u));
  key.level = static_cast<std::uint8_t>(stream.below(deepest + 1u));
  key.i = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
  key.j = static_cast<std::uint32_t>(stream.below(std::uint64_t{1} << key.level));
  return key;
}

glm::dvec3 positionOf(gen::TileVertex const &vertex) { return glm::dvec3(vertex.position[0], vertex.position[1], vertex.position[2]); }
glm::dvec3 normalOf(gen::TileVertex const &vertex) { return glm::dvec3(vertex.normal[0], vertex.normal[1], vertex.normal[2]); }

struct Made {
  planet::TileSamples samples;
  planet::TileMeshData mesh;
};

Made make(planet_test::TestPlanet const &planet, planet::TileKey key, memory::Arena &arena) {
  Made made;
  made.samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
  made.mesh = planet::buildTileMesh(planet.shape, made.samples);
  return made;
}

} // namespace

TEST_CASE("planet_a_mesh_has_the_grid_and_the_four_skirts_in_the_counts_the_adr_gives") {
  for (std::uint32_t const cells : {4u, 16u, 64u}) {
    planet_test::TestPlanet const planet = planet_test::makeTestPlanet(cells);
    memory::Arena arena;
    Made const made = make(planet, planet::TileKey{3, 6, 20, 41}, arena);
    CHECK(made.mesh.gridSide == cells + 1);
    CHECK(made.mesh.vertices.size() == (cells + 1) * (cells + 1) + 4 * (cells + 1));
    CHECK(made.mesh.gridIndexCount == 6 * cells * cells);
    CHECK(made.mesh.indices.size() == 6 * cells * cells + 24 * cells);
    // 512 triangles of skirt at 64 cells, 6.2% of the grid's 8,192.
    CHECK((made.mesh.indices.size() - made.mesh.gridIndexCount) / 3 == 8 * cells);
    for (std::uint32_t const index : made.mesh.indices) {
      CHECK(index < made.mesh.vertices.size());
    }
  }
}

TEST_CASE("planet_the_positions_are_the_worlds_double_positions_to_the_float_bound") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(51);
  for (int n = 0; n < 30; ++n) {
    planet::TileKey const key = randomKey(stream, 18);
    Made const made = make(planet, key, arena);
    double widest = 0.0;
    for (std::uint32_t b = 0; b <= 16; ++b) {
      for (std::uint32_t a = 0; a <= 16; ++a) {
        gen::TileVertex const &vertex = made.mesh.vertices[b * 17 + a];
        glm::dvec3 const direction = planet::sampleDirection(key, static_cast<std::int32_t>(a), static_cast<std::int32_t>(b), 16);
        float const shown = planet::shownHeight(planet.shape, made.samples.at(static_cast<std::int32_t>(a), static_cast<std::int32_t>(b)));
        glm::dvec3 const world = direction * (planet.shape.radius + static_cast<double>(shown));
        glm::dvec3 const rebuilt = made.mesh.centre + positionOf(vertex);
        widest = std::max(widest, glm::length(positionOf(vertex)));
        CAPTURE(planet::describe(key));
        // One rounding of a float of this size: 6e-8 of the largest component, twice for safety.
        double const bound = 1.3e-7 * std::max({std::fabs(vertex.position[0]), std::fabs(vertex.position[1]), std::fabs(vertex.position[2]), 1e-3f});
        CHECK(glm::length(world - rebuilt) <= bound * 1.8);
      }
    }
    // The numbers are as big as the tile and not as big as the planet: a few tile sizes at most.
    double const cell = planet::cellSize(planet.shape, key);
    CHECK(widest < 16.0 * cell * 1.6 + 8000.0);
  }
}

TEST_CASE("planet_the_centre_is_the_middle_sample_and_the_bounds_hold_every_vertex") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(52);
  for (int n = 0; n < 20; ++n) {
    planet::TileKey const key = randomKey(stream, 16);
    Made const made = make(planet, key, arena);
    glm::dvec3 const direction = planet::tileCentreDirection(key, 16);
    float const shown = planet::shownHeight(planet.shape, made.samples.at(8, 8));
    glm::dvec3 const expected = direction * (planet.shape.radius + static_cast<double>(shown));
    CHECK(glm::length(made.mesh.centre - expected) < 1e-9);
    // The middle vertex is at the origin of the tile's own coordinates, to the float's rounding of a few metres' difference at most.
    glm::dvec3 const middle = positionOf(made.mesh.vertices[8 * 17 + 8]);
    CHECK(glm::length(middle) < 1e-3);
    glm::vec3 lowest = made.mesh.boundsMin;
    glm::vec3 highest = made.mesh.boundsMax;
    glm::vec3 seenLowest(1e30f);
    glm::vec3 seenHighest(-1e30f);
    for (gen::TileVertex const &vertex : made.mesh.vertices) {
      glm::vec3 const p(vertex.position[0], vertex.position[1], vertex.position[2]);
      seenLowest = glm::min(seenLowest, p);
      seenHighest = glm::max(seenHighest, p);
    }
    CHECK(lowest == seenLowest);
    CHECK(highest == seenHighest);
  }
}

TEST_CASE("planet_the_normals_are_the_central_differences_of_the_apron_positions") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(53);
  for (int n = 0; n < 25; ++n) {
    planet::TileKey const key = randomKey(stream, 18);
    Made const made = make(planet, key, arena);
    auto const world = [&](std::int32_t a, std::int32_t b) {
      glm::dvec3 const direction = planet::sampleDirection(key, a, b, 16);
      return direction * (planet.shape.radius + static_cast<double>(planet::shownHeight(planet.shape, made.samples.at(a, b))));
    };
    for (std::int32_t b = 0; b <= 16; ++b) {
      for (std::int32_t a = 0; a <= 16; ++a) {
        glm::dvec3 const expected = glm::normalize(glm::cross(world(a + 1, b) - world(a - 1, b), world(a, b + 1) - world(a, b - 1)));
        glm::dvec3 const actual = normalOf(made.mesh.vertices[static_cast<std::size_t>(b) * 17 + a]);
        CAPTURE(planet::describe(key));
        CHECK(glm::length(actual - expected) < 1e-6);
        CHECK(std::fabs(glm::length(actual) - 1.0) < 1e-6);
        // Outwards: on the side of the sphere's own up.
        CHECK(glm::dot(actual, planet::sampleDirection(key, a, b, 16)) > 0.3);
      }
    }
  }
}

TEST_CASE("planet_a_vertex_two_tiles_share_has_the_same_normal_in_both_to_the_bit") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(54);
  std::size_t compared = 0;
  for (int n = 0; n < 40; ++n) {
    planet::TileKey a = randomKey(stream, 16);
    if (a.level == 0) {
      continue;
    }
    if (a.i + 1 >= (std::uint32_t{1} << a.level)) {
      a.i -= 1;
    }
    planet::TileKey const next{a.face, a.level, a.i + 1, a.j};
    Made const left = make(planet, a, arena);
    Made const right = make(planet, next, arena);
    for (std::uint32_t b = 0; b <= 16; ++b) {
      gen::TileVertex const &mine = left.mesh.vertices[b * 17 + 16];
      gen::TileVertex const &theirs = right.mesh.vertices[b * 17 + 0];
      for (int k = 0; k < 3; ++k) {
        CHECK(bitsOf(mine.normal[k]) == bitsOf(theirs.normal[k]));
      }
      CHECK(bitsOf(mine.texcoord[0]) == bitsOf(theirs.texcoord[0]));
      // The same point of the world: the two tiles' own origins differ, the sum does not by more than a float's rounding.
      glm::dvec3 const here = left.mesh.centre + positionOf(mine);
      glm::dvec3 const there = right.mesh.centre + positionOf(theirs);
      // Each is a float of the size of its tile: a rounding of 6e-8 of it, twice, and a little more.
      CHECK(glm::length(here - there) <= 3.0e-7 * std::max(glm::length(positionOf(mine)), glm::length(positionOf(theirs))) + 1e-6);
      ++compared;
    }
  }
  CHECK(compared > 300);
}

TEST_CASE("planet_the_normals_on_the_two_sides_of_a_cubes_edge_agree_to_a_small_angle") {
  // Across an edge of the cube the two tiles' stencils are not the same samples (each reaches into its own lattice), so the normals are not bit for bit: they are the same
  // function of nearly the same points. Measured here for the fixture planet at the finest level the graph needs, and bounded.
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  // Face 0 (+x) and face 4 (+z) meet along x = z: the +x face's last tile in t and the +z face's last tile in a.
  unsigned const level = 6;
  std::uint32_t const last = (std::uint32_t{1} << level) - 1;
  double widest = 0.0;
  for (std::uint32_t k = 0; k <= last; k += 7) {
    // On face 0 (u = y, v = z) the edge with the +z face is t = +1; on face 4 (u = x, v = y) it is s = -... the +x side: the edge is s = +1, running along y.
    Made const onX = make(planet, planet::TileKey{0, static_cast<std::uint8_t>(level), k, last}, arena);
    Made const onZ = make(planet, planet::TileKey{4, static_cast<std::uint8_t>(level), last, k}, arena);
    for (std::uint32_t a = 0; a <= 16; ++a) {
      // The vertex of face 0 at t = +1 (b = 16 of the last tile) and the vertex of face 4 at s = +1 (a = 16 of the last tile): the same point of the cube.
      gen::TileVertex const &vx = onX.mesh.vertices[16 * 17 + a];
      gen::TileVertex const &vz = onZ.mesh.vertices[a * 17 + 16];
      glm::dvec3 const px = onX.mesh.centre + positionOf(vx);
      glm::dvec3 const pz = onZ.mesh.centre + positionOf(vz);
      CHECK(glm::length(px - pz) < 0.05);
      double const angle = std::acos(std::clamp(glm::dot(normalOf(vx), normalOf(vz)), -1.0, 1.0));
      widest = std::max(widest, angle);
    }
  }
  // 0.0058 rad (a third of a degree) was measured; the bound leaves room for another planet and the check is that it is a small angle and not a seam.
  CHECK(widest < 0.02);
  CHECK(widest > 0.0); // and the two are not the same samples, which this says out loud
}

TEST_CASE("planet_every_triangle_of_the_grid_faces_outwards_and_every_skirt_triangle_faces_away_from_its_tile") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(55);
  for (int n = 0; n < 30; ++n) {
    planet::TileKey const key = randomKey(stream, 18);
    Made const made = make(planet, key, arena);
    glm::dvec3 const centreDirection = planet::tileCentreDirection(key, 16);
    for (std::size_t t = 0; t + 2 < made.mesh.indices.size(); t += 3) {
      glm::dvec3 const p0 = positionOf(made.mesh.vertices[made.mesh.indices[t]]);
      glm::dvec3 const p1 = positionOf(made.mesh.vertices[made.mesh.indices[t + 1]]);
      glm::dvec3 const p2 = positionOf(made.mesh.vertices[made.mesh.indices[t + 2]]);
      glm::dvec3 const normal = glm::cross(p1 - p0, p2 - p0);
      CAPTURE(planet::describe(key));
      CAPTURE(t);
      if (t < made.mesh.gridIndexCount) {
        // The grid: the geometric normal is on the side of the sphere's up at the tile's middle (the terrain here is nowhere a cliff past vertical).
        CHECK(glm::dot(normal, centreDirection) > 0.0);
      } else {
        // The skirt: the triangle faces away from the tile's middle (sideways in the tile's plane), and has an area.
        glm::dvec3 const middle = (p0 + p1 + p2) / 3.0;
        glm::dvec3 const sideways = middle - centreDirection * glm::dot(middle, centreDirection);
        CHECK(glm::length(normal) > 0.0);
        CHECK(glm::dot(normal, sideways) > 0.0);
      }
    }
  }
}

TEST_CASE("planet_the_skirt_hangs_from_the_border_by_the_drop_and_borrows_the_normal") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  memory::Arena arena;
  math::Stream stream(56);
  for (int n = 0; n < 20; ++n) {
    planet::TileKey const key = randomKey(stream, 16);
    Made const made = make(planet, key, arena);
    double const drop = planet::skirtDrop(planet.shape, key);
    std::size_t const grid = 17 * 17;
    for (std::uint32_t k = 0; k <= 16; ++k) {
      std::size_t const tops[4] = {k * 17 + 0, k * 17 + 16, 0 * 17 + k, 16 * 17 + k};
      for (std::size_t border = 0; border < 4; ++border) {
        gen::TileVertex const &top = made.mesh.vertices[tops[border]];
        gen::TileVertex const &bottom = made.mesh.vertices[grid + border * 17 + k];
        CAPTURE(planet::describe(key));
        CHECK(std::fabs(glm::length(positionOf(top) - positionOf(bottom)) - drop) <=
              3.0e-7 * std::max(glm::length(positionOf(top)), glm::length(positionOf(bottom))) + 1e-3);
        for (int c = 0; c < 3; ++c) {
          CHECK(bitsOf(top.normal[c]) == bitsOf(bottom.normal[c]));
        }
        CHECK(bitsOf(top.texcoord[0]) == bitsOf(bottom.texcoord[0]));
        // Lower: nearer the planet's centre than the vertex it hangs from.
        glm::dvec3 const worldTop = made.mesh.centre + positionOf(top);
        glm::dvec3 const worldBottom = made.mesh.centre + positionOf(bottom);
        CHECK(glm::length(worldBottom) < glm::length(worldTop));
      }
    }
  }
}

TEST_CASE("planet_the_sea_is_the_tile_at_the_sea_level_and_the_colour_follows_the_range") {
  planet_test::TestPlanet planet = planet_test::makeTestPlanet(16);
  planet.shape.seaLevel = 500.0;
  memory::Arena arena;
  math::Stream stream(57);
  std::size_t flooded = 0;
  std::size_t dry = 0;
  for (int n = 0; n < 40; ++n) {
    planet::TileKey const key = randomKey(stream, 6);
    Made const made = make(planet, key, arena);
    for (std::uint32_t b = 0; b <= 16; ++b) {
      for (std::uint32_t a = 0; a <= 16; ++a) {
        gen::TileVertex const &vertex = made.mesh.vertices[b * 17 + a];
        float const field = made.samples.at(static_cast<std::int32_t>(a), static_cast<std::int32_t>(b));
        float const shown = planet::shownHeight(planet.shape, field);
        // The vertex is at the radius plus the shown height.
        double const radial = glm::length(made.mesh.centre + positionOf(vertex));
        // (Up to the float's rounding of a position as large as the tile: up to 0.2 m at level 0 to 6 on an Earth.)
        CHECK(std::fabs(radial - (planet.shape.radius + static_cast<double>(shown))) <= 3.0e-7 * glm::length(positionOf(vertex)) + 1e-3);
        CHECK(vertex.texcoord[0] == planet::rampPosition(planet.shape, shown));
        CHECK(vertex.texcoord[1] == 0.5f);
        if (field < 500.0f) {
          ++flooded;
          CHECK(shown == 500.0f);
        } else {
          ++dry;
        }
      }
    }
  }
  CHECK(flooded > 100);
  CHECK(dry > 100);
}

TEST_CASE("planet_a_graph_that_gives_nan_makes_a_finite_mesh") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  planet::TileSamples samples;
  samples.key = planet::TileKey{2, 4, 3, 9};
  samples.cells = 8;
  samples.side = 11;
  samples.heights.assign(121, std::nanf(""));
  samples.heights[5 * 11 + 5] = std::numeric_limits<float>::infinity();
  planet::finishRange(samples);
  planet::TileMeshData const mesh = planet::buildTileMesh(planet.shape, samples);
  REQUIRE(!mesh.vertices.empty());
  for (gen::TileVertex const &vertex : mesh.vertices) {
    for (int c = 0; c < 3; ++c) {
      CHECK(std::isfinite(vertex.position[c]));
      CHECK(std::isfinite(vertex.normal[c]));
    }
    CHECK(std::isfinite(vertex.texcoord[0]));
  }
}

namespace {

std::uint64_t meshHash(planet_test::TestPlanet const &planet, planet::TileKey key, memory::Arena &arena) {
  Made const made = make(planet, key, arena);
  math::Hasher64 hasher;
  for (gen::TileVertex const &vertex : made.mesh.vertices) {
    for (int c = 0; c < 3; ++c) {
      hasher.addFloat(vertex.position[c]);
    }
    for (int c = 0; c < 3; ++c) {
      hasher.addFloat(vertex.normal[c]);
    }
    hasher.addFloat(vertex.texcoord[0]);
    hasher.addFloat(vertex.texcoord[1]);
  }
  for (std::uint32_t const index : made.mesh.indices) {
    hasher.add(index);
  }
  hasher.addFloat(static_cast<float>(made.mesh.centre.x));
  hasher.addFloat(static_cast<float>(made.mesh.centre.y));
  hasher.addFloat(static_cast<float>(made.mesh.centre.z));
  return hasher.digest();
}

// This implementation's own output, pinned: the meshes of a set of tiles of the fixture planet.
constexpr std::uint64_t goldenMeshHash = 0xffaf36e12c704170ull;

} // namespace

TEST_CASE("planet_the_meshes_of_a_set_of_tiles_are_pinned_at_any_number_of_workers") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  std::vector<planet::TileKey> tiles;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    tiles.push_back({static_cast<std::uint8_t>(face), 0, 0, 0});
    tiles.push_back({static_cast<std::uint8_t>(face), 2, 1, 2});
    tiles.push_back({static_cast<std::uint8_t>(face), 9, 311, 77});
    tiles.push_back({static_cast<std::uint8_t>(face), 18, 131071, 131072});
  }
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
    reference[n] = meshHash(planet, tiles[n], arena);
  }
  CHECK(combine(reference) == goldenMeshHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    std::vector<std::uint64_t> parts(tiles.size());
    pool.parallelFor(tiles.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
      memory::Arena local;
      for (std::size_t n = first; n < last; ++n) {
        parts[n] = meshHash(planet, tiles[n], local);
      }
    });
    CAPTURE(workers);
    CHECK(combine(parts) == goldenMeshHash);
  }
}
