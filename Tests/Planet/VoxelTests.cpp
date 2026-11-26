#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Math/Random.hpp"
#include "Planet/ChunkMesh.hpp"
#include "Planet/Voxels.hpp"
#include "Support/PlanetFixtures.hpp"

// The voxel chunks of a planet (Docs/adr/016-voxels-on-a-sphere.md, sections C, E, F and G): keys, the placeholder rules, a block as a function of its cell (a chunk's padding is the
// neighbour's own cells, across a cube's edge too), the culled mesh, and which chunks lie around a point.

namespace {

using planet::Block;
using planet::ChunkBlocks;
using planet::ChunkKey;

constexpr double earthRadius = 6371000.0;

planet::VoxelWorld makeWorld(planet_test::TestPlanet const &testPlanet) {
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.lattice = planet::makeLattice(world.shape.radius);
  return world;
}

/** The chunk of the column `(ci, cj)` of a face whose layer holds the surface of the column's middle: a chunk with ground and sky in it, mostly. */
ChunkKey surfaceChunk(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, unsigned face, std::int32_t ci, std::int32_t cj) {
  ChunkKey key{static_cast<std::uint8_t>(face), ci, cj, 0};
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, key, heights);
  std::int32_t const middle = planet::surfaceLevel(world, heights[(planet::paddedCells / 2) * planet::paddedCells + planet::paddedCells / 2]);
  key.ck = math::floorDiv<std::int32_t>(middle, static_cast<std::int32_t>(planet::chunkCells));
  return key;
}

/** The first chunk along a row of a face, from `cj`, whose surface has a step in it (a side face to mesh, not only 1,024 tops): the test planet is nearly flat across 32 m, so about one in five has one. */
ChunkKey steppedChunk(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, unsigned face, std::int32_t ci, std::int32_t cj) {
  for (std::int32_t step = 0; step < 400; ++step) {
    ChunkKey const key = surfaceChunk(testPlanet, world, face, ci, cj + step);
    ChunkBlocks const chunk = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
    if (chunk.kind == planet::ChunkKind::Mixed && chunk.lowestSurface != chunk.highestSurface) {
      return key;
    }
  }
  FAIL("no chunk with a step in 400 tries");
  return {};
}

glm::dquat quaternionFor(math::Stream &stream) {
  return glm::normalize(glm::dquat(stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5));
}

/** A chunk of blocks that a test makes up: one solid cell of stone in the air, or random blocks. */
ChunkBlocks airChunk(ChunkKey key) {
  ChunkBlocks chunk;
  chunk.key = key;
  chunk.kind = planet::ChunkKind::Mixed;
  chunk.blocks.assign(planet::paddedCount, planet::blocks::air);
  return chunk;
}

void put(ChunkBlocks &chunk, std::uint32_t x, std::uint32_t y, std::uint32_t z, Block block) {
  chunk.blocks[(static_cast<std::size_t>(z + 1) * planet::paddedCells + (y + 1)) * planet::paddedCells + (x + 1)] = block;
}

} // namespace

TEST_CASE("planet_voxels_a_cell_is_in_the_chunk_of_its_floor_division_and_a_chunk_holds_its_thirty_two_cubed_cells") {
  CHECK(planet::chunkOf(planet::Cell{2, 0, 0, 0}) == ChunkKey{2, 0, 0, 0});
  CHECK(planet::chunkOf(planet::Cell{2, 31, 31, 31}) == ChunkKey{2, 0, 0, 0});
  CHECK(planet::chunkOf(planet::Cell{2, 32, 32, 32}) == ChunkKey{2, 1, 1, 1});
  CHECK(planet::chunkOf(planet::Cell{5, 1000, 70, -1}) == ChunkKey{5, 31, 2, -1});
  CHECK(planet::chunkOf(planet::Cell{0, 0, 0, -32}) == ChunkKey{0, 0, 0, -1});
  CHECK(planet::chunkOf(planet::Cell{0, 0, 0, -33}) == ChunkKey{0, 0, 0, -2});
  CHECK(planet::chunkOf(planet::Cell{0, 0, 0, std::numeric_limits<std::int32_t>::min()}).ck == -(1 << 26));
  CHECK(planet::chunkOf(planet::Cell{0, 0, 0, std::numeric_limits<std::int32_t>::max()}).ck == (1 << 26) - 1);

  math::Stream stream(41);
  for (int n = 0; n < 200; ++n) {
    ChunkKey const key{static_cast<std::uint8_t>(stream.below(6u)), static_cast<std::int32_t>(stream.below(300000u)), static_cast<std::int32_t>(stream.below(300000u)),
                       static_cast<std::int32_t>(stream.below(2000u)) - 1000};
    planet::Cell const first = planet::firstCellOf(key);
    CHECK(planet::chunkOf(first) == key);
    CHECK(planet::chunkOf(planet::Cell{first.face, first.i + 31, first.j + 31, first.k + 31}) == key);
    CHECK(planet::chunkOf(planet::Cell{first.face, first.i + 32, first.j, first.k}).ci == key.ci + 1);
    CHECK(planet::chunkOf(planet::Cell{first.face, first.i - 1, first.j, first.k}).ci == key.ci - 1);
    CHECK(planet::chunkOf(planet::Cell{first.face, first.i, first.j, first.k - 1}).ck == key.ck - 1);
  }
}

TEST_CASE("planet_voxels_a_chunk_is_valid_inside_the_face_and_its_origin_is_its_lowest_corner") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  std::int32_t const chunks = static_cast<std::int32_t>(lattice.cells / planet::chunkCells);
  CHECK(chunks == 312736);
  CHECK(planet::isValid(lattice, ChunkKey{0, 0, 0, 0}));
  CHECK(planet::isValid(lattice, ChunkKey{5, chunks - 1, chunks - 1, 12345}));
  CHECK(planet::isValid(lattice, ChunkKey{3, 7, 9, -100000}));
  CHECK(!planet::isValid(lattice, ChunkKey{6, 0, 0, 0}));
  CHECK(!planet::isValid(lattice, ChunkKey{0, chunks, 0, 0}));
  CHECK(!planet::isValid(lattice, ChunkKey{0, 0, chunks, 0}));
  CHECK(!planet::isValid(lattice, ChunkKey{0, -1, 0, 0}));
  CHECK(!planet::isValid(lattice, ChunkKey{0, 0, -1, 0}));

  ChunkKey const key{4, 1234, 5678, 3};
  glm::dvec3 const origin = planet::chunkOrigin(lattice, key);
  glm::dvec3 const corner = planet::vertexPosition(lattice, 4, 1234 * 32, 5678 * 32, 3 * 32);
  CHECK(origin.x == corner.x);
  CHECK(origin.y == corner.y);
  CHECK(origin.z == corner.z);
  // The origin is the corner nearest the centre, in the chunk's lowest layer: its radius is the layer's.
  CHECK(glm::length(origin) == doctest::Approx(lattice.baseRadius + 96.0).epsilon(1e-12));
}

TEST_CASE("planet_voxels_the_terrains_top_is_the_floor_of_its_height_clamped_to_the_planets_range") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  // The shape's range is -3,000 to 4,000.
  CHECK(planet::surfaceLevel(world, 0.0f) == 0);
  CHECK(planet::surfaceLevel(world, 0.999f) == 0);
  CHECK(planet::surfaceLevel(world, 1.0f) == 1);
  CHECK(planet::surfaceLevel(world, 12.5f) == 12);
  CHECK(planet::surfaceLevel(world, -0.0f) == 0);
  CHECK(planet::surfaceLevel(world, -0.25f) == -1);
  CHECK(planet::surfaceLevel(world, -1.0f) == -1);
  CHECK(planet::surfaceLevel(world, -1.5f) == -2);
  CHECK(planet::surfaceLevel(world, 3999.5f) == 3999);
  CHECK(planet::surfaceLevel(world, 4000.0f) == 4000);
  CHECK(planet::surfaceLevel(world, 4001.0f) == 4000);
  CHECK(planet::surfaceLevel(world, 1e30f) == 4000);
  CHECK(planet::surfaceLevel(world, -3000.0f) == -3000);
  CHECK(planet::surfaceLevel(world, -3000.5f) == -3000);
  CHECK(planet::surfaceLevel(world, -1e30f) == -3000);
  CHECK(planet::surfaceLevel(world, std::numeric_limits<float>::quiet_NaN()) == -3000);
  CHECK(planet::surfaceLevel(world, std::numeric_limits<float>::infinity()) == 4000);
  CHECK(planet::surfaceLevel(world, -std::numeric_limits<float>::infinity()) == -3000);
  // A range with fractions: the floor of each end.
  planet::VoxelWorld fractional = world;
  fractional.shape.lowestHeight = -10.5;
  fractional.shape.highestHeight = 20.5;
  CHECK(planet::surfaceLevel(fractional, -100.0f) == -11);
  CHECK(planet::surfaceLevel(fractional, 100.0f) == 20);
}

TEST_CASE("planet_voxels_the_block_numbers_the_defaults_and_the_rules_lines_are_the_ones_written_down") {
  // The numbers are a format: a save, an edit and a hash will hold them, so a change needs a stated reason.
  namespace b = planet::blocks;
  CHECK(b::air == 0);
  CHECK(b::stone == 1);
  CHECK(b::soil == 2);
  CHECK(b::grass == 3);
  CHECK(b::sand == 4);
  CHECK(b::snow == 5);
  CHECK(b::water == 6);
  for (Block const solid : {b::stone, b::soil, b::grass, b::sand, b::snow}) {
    CHECK(planet::isSolid(solid));
  }
  CHECK(!planet::isSolid(b::air));
  CHECK(!planet::isSolid(b::water));

  ChunkKey const key;
  CHECK(key == ChunkKey{0, 0, 0, 0});
  CHECK(key != ChunkKey{1, 0, 0, 0});
  CHECK(key != ChunkKey{0, 1, 0, 0});
  CHECK(key != ChunkKey{0, 0, 1, 0});
  CHECK(key != ChunkKey{0, 0, 0, 1});
  CHECK(ChunkKey{0, 0, 0, 1} < ChunkKey{0, 0, 1, 0});
  CHECK(ChunkKey{0, 0, 1, 0} < ChunkKey{0, 1, 0, 0});
  CHECK(ChunkKey{0, 1, 0, 0} < ChunkKey{1, 0, 0, 0});
  ChunkBlocks const blocksOf;
  CHECK(blocksOf.kind == planet::ChunkKind::Empty);
  CHECK(blocksOf.lowestSurface == 0);
  CHECK(blocksOf.highestSurface == 0);
  CHECK(blocksOf.blocks.empty());

  // The placeholder rules, as they come: four layers of ground, two of beach, rock from 2,200 and snow from 3,200 above the sea.
  planet::VoxelRules const rules;
  CHECK(rules.soilDepth == 4);
  CHECK(rules.beach == 2);
  CHECK(rules.rockLine == 2200);
  CHECK(rules.snowLine == 3200);
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  CHECK(world.rules.soilDepth == 4);
  CHECK(planet::blockAt(world, 2, 2) == b::sand);
  CHECK(planet::blockAt(world, 3, 3) == b::grass);
  CHECK(planet::blockAt(world, 2199, 2199) == b::grass);
  CHECK(planet::blockAt(world, 2200, 2200) == b::stone);
  CHECK(planet::blockAt(world, 3199, 3199) == b::stone);
  CHECK(planet::blockAt(world, 3200, 3200) == b::snow);
  CHECK(planet::blockAt(world, 3200, 3196) == b::stone);
  CHECK(planet::blockAt(world, 3200, 3197) == b::soil);
}

TEST_CASE("planet_voxels_a_column_is_water_air_top_soil_and_stone_in_that_order_by_the_rules") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld world = makeWorld(testPlanet);
  namespace b = planet::blocks;
  world.rules.soilDepth = 4;
  world.rules.beach = 2;
  world.rules.rockLine = 100;
  world.rules.snowLine = 200;

  // Dry land at 10 m, sea at 0: layers above the top are air, then the top, three of soil, stone.
  CHECK(planet::blockAt(world, 10, 11) == b::air);
  CHECK(planet::blockAt(world, 10, 1000) == b::air);
  CHECK(planet::blockAt(world, 10, 10) == b::grass);
  CHECK(planet::blockAt(world, 10, 9) == b::soil);
  CHECK(planet::blockAt(world, 10, 8) == b::soil);
  CHECK(planet::blockAt(world, 10, 7) == b::soil);
  CHECK(planet::blockAt(world, 10, 6) == b::stone);
  CHECK(planet::blockAt(world, 10, -5000) == b::stone);
  // Under the sea: water from just above the top to the sea's layer (0), then air.
  CHECK(planet::blockAt(world, -5, 1) == b::air);
  CHECK(planet::blockAt(world, -5, 0) == b::water);
  CHECK(planet::blockAt(world, -5, -4) == b::water);
  CHECK(planet::blockAt(world, -5, -5) == b::sand);
  CHECK(planet::blockAt(world, -5, -6) == b::soil);
  // A surface exactly at the sea level has no water above it; the beach is sand up to `beach` layers above the sea, grass after.
  CHECK(planet::blockAt(world, 0, 1) == b::air);
  CHECK(planet::blockAt(world, 0, 0) == b::sand);
  CHECK(planet::blockAt(world, 2, 2) == b::sand);
  CHECK(planet::blockAt(world, 3, 3) == b::grass);
  // The lines: rock from `rockLine`, snow from `snowLine`.
  CHECK(planet::blockAt(world, 99, 99) == b::grass);
  CHECK(planet::blockAt(world, 100, 100) == b::stone);
  CHECK(planet::blockAt(world, 199, 199) == b::stone);
  CHECK(planet::blockAt(world, 200, 200) == b::snow);
  CHECK(planet::blockAt(world, 200, 199) == b::soil);
  // A soil depth of 1 is the top and stone; of 2 one layer of soil.
  world.rules.soilDepth = 1;
  CHECK(planet::blockAt(world, 10, 10) == b::grass);
  CHECK(planet::blockAt(world, 10, 9) == b::stone);
  world.rules.soilDepth = 2;
  CHECK(planet::blockAt(world, 10, 9) == b::soil);
  CHECK(planet::blockAt(world, 10, 8) == b::stone);
  // A sea level between layers: its floor is the highest water layer (-0.5 gives -1).
  world.shape.seaLevel = -0.5;
  CHECK(planet::blockAt(world, -5, -1) == b::water);
  CHECK(planet::blockAt(world, -5, 0) == b::air);
  // A world with no sea has no water and no beach.
  world.shape.hasSea = false;
  world.shape.seaLevel = 0.0;
  CHECK(planet::blockAt(world, -5, 0) == b::air);
  CHECK(planet::blockAt(world, -5, -5) == b::grass);
  CHECK(planet::blockAt(world, 1, 1) == b::grass);
  // A surface at the int32's ends does not wrap in the soil test.
  world.rules.soilDepth = 4;
  CHECK(planet::blockAt(world, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::min()) == b::grass);
  CHECK(planet::blockAt(world, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()) == b::air);
  CHECK(planet::blockAt(world, std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::min()) == b::stone);
  CHECK(planet::blockAt(world, std::numeric_limits<std::int32_t>::max() - 1, std::numeric_limits<std::int32_t>::max() - 2) == b::soil);
}

TEST_CASE("planet_voxels_a_world_is_refused_in_a_sentence_at_each_edge_of_each_number") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const good = makeWorld(testPlanet);
  CHECK(!planet::checkVoxelWorld(good).has_value());

  planet::VoxelWorld world = good;
  world.lattice.cells = 100;
  CHECK(planet::checkVoxelWorld(world).value_or("").find("multiple of 32") != std::string::npos);
  world = good;
  world.shape.radius = -1.0;
  CHECK(planet::checkVoxelWorld(world).has_value());
  world = good;
  world.lattice.baseRadius += 0.25;
  CHECK(planet::checkVoxelWorld(world).value_or("").find("half a layer below") != std::string::npos);
  world = good;
  world.lattice.baseRadius = good.shape.radius; // the whole layer, not the half
  CHECK(planet::checkVoxelWorld(world).has_value());

  world = good;
  world.rules.soilDepth = 0;
  CHECK(planet::checkVoxelWorld(world).value_or("").find("soil depth") != std::string::npos);
  world.rules.soilDepth = 1;
  CHECK(!planet::checkVoxelWorld(world).has_value());
  world.rules.soilDepth = 4096;
  CHECK(!planet::checkVoxelWorld(world).has_value());
  world.rules.soilDepth = 4097;
  CHECK(planet::checkVoxelWorld(world).has_value());
  world = good;
  world.rules.beach = -1;
  CHECK(planet::checkVoxelWorld(world).value_or("").find("beach") != std::string::npos);
  world.rules.beach = 0;
  CHECK(!planet::checkVoxelWorld(world).has_value());
  world.rules.beach = 4096;
  CHECK(!planet::checkVoxelWorld(world).has_value());
  world.rules.beach = 4097;
  CHECK(planet::checkVoxelWorld(world).has_value());
  world = good;
  world.rules.rockLine = 3000;
  world.rules.snowLine = 3000;
  CHECK(!planet::checkVoxelWorld(world).has_value());
  world.rules.rockLine = 3001;
  CHECK(planet::checkVoxelWorld(world).value_or("").find("rock line") != std::string::npos);

  // A chunk request: the world's refusal, a chunk outside the face, a layer past what an index holds.
  planet::VoxelWorld bad = good;
  bad.rules.soilDepth = 0;
  CHECK(planet::checkChunkRequest(bad, ChunkKey{0, 0, 0, 0}).has_value());
  CHECK(!planet::checkChunkRequest(good, ChunkKey{0, 0, 0, 0}).has_value());
  CHECK(planet::checkChunkRequest(good, ChunkKey{6, 0, 0, 0}).value_or("").find("not a chunk") != std::string::npos);
  CHECK(planet::checkChunkRequest(good, ChunkKey{0, 312736, 0, 0}).value_or("").find("(faces 0 to 5, 312736 chunks a side)") != std::string::npos); // the Earth's 10,007,552 cells over 32
  CHECK(!planet::checkChunkRequest(good, ChunkKey{0, 312735, 312735, 0}).has_value());
  // The last chunk is the one whose cells end at the int32's largest: the next one would start at 32 * 2^26 = 2^31 (found 2026-11-26: the limit was 2^26 itself).
  CHECK(!planet::checkChunkRequest(good, ChunkKey{0, 0, 0, (1 << 26) - 1}).has_value());
  CHECK(planet::checkChunkRequest(good, ChunkKey{0, 0, 0, 1 << 26}).value_or("").find("layer") != std::string::npos);
  CHECK(planet::checkChunkRequest(good, ChunkKey{0, 0, 0, (1 << 26) + 1}).value_or("").find("layer") != std::string::npos);
  CHECK(!planet::checkChunkRequest(good, ChunkKey{0, 0, 0, -(1 << 26)}).has_value());
  CHECK(planet::checkChunkRequest(good, ChunkKey{0, 0, 0, -(1 << 26) - 1}).has_value());
}

TEST_CASE("planet_voxels_a_padded_column_is_the_face_as_it_is_and_one_past_an_edge_the_fold") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  std::int64_t const n = lattice.cells;
  // On the face: the cell itself.
  CHECK(planet::paddedColumn(lattice, 2, 5, 9) == planet::Cell{2, 5, 9, 0});
  CHECK(planet::paddedColumn(lattice, 2, 0, 0) == planet::Cell{2, 0, 0, 0});
  CHECK(planet::paddedColumn(lattice, 2, n - 1, n - 1) == planet::Cell{2, static_cast<std::int32_t>(n - 1), static_cast<std::int32_t>(n - 1), 0});
  // One past an edge: the neighbour across it, as `neighbour` says.
  planet::Cell const edge{2, static_cast<std::int32_t>(n - 1), 12345, 0};
  CHECK(planet::paddedColumn(lattice, 2, n, 12345) == planet::neighbour(lattice.cells, edge, planet::Side::PlusI));
  CHECK(planet::paddedColumn(lattice, 2, -1, 12345) == planet::neighbour(lattice.cells, planet::Cell{2, 0, 12345, 0}, planet::Side::MinusI));
  CHECK(planet::paddedColumn(lattice, 2, 777, n) == planet::neighbour(lattice.cells, planet::Cell{2, 777, static_cast<std::int32_t>(n - 1), 0}, planet::Side::PlusJ));
  CHECK(planet::paddedColumn(lattice, 2, 777, -1) == planet::neighbour(lattice.cells, planet::Cell{2, 777, 0, 0}, planet::Side::MinusJ));
  // The diagonal past a corner: no cell is there; the fold in `i` with `j` held inside.
  CHECK(planet::paddedColumn(lattice, 2, n, n) == planet::neighbour(lattice.cells, planet::Cell{2, static_cast<std::int32_t>(n - 1), static_cast<std::int32_t>(n - 1), 0}, planet::Side::PlusI));
  CHECK(planet::paddedColumn(lattice, 2, -1, -1) == planet::neighbour(lattice.cells, planet::Cell{2, 0, 0, 0}, planet::Side::MinusI));
  CHECK(planet::paddedColumn(lattice, 2, -1, n) == planet::neighbour(lattice.cells, planet::Cell{2, 0, static_cast<std::int32_t>(n - 1), 0}, planet::Side::MinusI));
  CHECK(planet::paddedColumn(lattice, 2, n, -1) == planet::neighbour(lattice.cells, planet::Cell{2, static_cast<std::int32_t>(n - 1), 0, 0}, planet::Side::PlusI));
  // Every padded column is a cell of the lattice.
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::int64_t const i : {std::int64_t{-1}, std::int64_t{0}, n - 1, n}) {
      for (std::int64_t const j : {std::int64_t{-1}, std::int64_t{0}, std::int64_t{7}, n - 1, n}) {
        CHECK(planet::isValid(lattice, planet::paddedColumn(lattice, face, i, j)));
      }
    }
  }
}

TEST_CASE("planet_voxels_a_cells_block_is_the_same_from_any_chunk_that_holds_it_in_its_own_cells_or_its_padding_across_a_cubes_edge_too") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  std::int32_t const chunks = static_cast<std::int32_t>(world.lattice.cells / planet::chunkCells);
  std::size_t compared = 0;
  std::size_t acrossFaces = 0;
  // The middle of each face's four sides, and its four corners: a chunk A at the edge, and the chunk B that holds the cells just past it.
  std::vector<std::pair<std::int32_t, std::int32_t>> const places = {{chunks - 1, chunks / 2}, {0, chunks / 3}, {chunks / 2, chunks - 1}, {chunks / 5, 0},
                                                                    {chunks - 1, chunks - 1}, {0, 0}, {0, chunks - 1}, {chunks - 1, 0}};
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (auto const &[ci, cj] : places) {
      ChunkKey const key = surfaceChunk(testPlanet, world, face, ci, cj);
      ChunkBlocks const a = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
      if (a.kind != planet::ChunkKind::Mixed) {
        continue;
      }
      // Every padded cell that is not a cell of this chunk: find the cell it stands for by stepping from an in-face cell, and the block that the chunk holding that cell has for it.
      std::int64_t const firstI = static_cast<std::int64_t>(key.ci) * planet::chunkCells - 1;
      std::int64_t const firstJ = static_cast<std::int64_t>(key.cj) * planet::chunkCells - 1;
      std::int64_t const firstK = static_cast<std::int64_t>(key.ck) * planet::chunkCells - 1;
      std::map<ChunkKey, ChunkBlocks> others;
      for (std::uint32_t pj = 0; pj < planet::paddedCells; ++pj) {
        for (std::uint32_t pi = 0; pi < planet::paddedCells; ++pi) {
          bool const insideColumn = pi >= 1 && pi <= planet::chunkCells && pj >= 1 && pj <= planet::chunkCells;
          if (insideColumn) {
            continue;
          }
          // A padded column that leaves the chunk but not the cube's face is the same face's cell; one that leaves the face is a fold, and the corner's diagonal is not asked for.
          std::int64_t const i = firstI + pi;
          std::int64_t const j = firstJ + pj;
          bool const outsideI = i < 0 || i >= static_cast<std::int64_t>(world.lattice.cells);
          bool const outsideJ = j < 0 || j >= static_cast<std::int64_t>(world.lattice.cells);
          if (outsideI && outsideJ) {
            continue;
          }
          bool const edgeI = pi == 0 || pi == planet::paddedCells - 1;
          bool const edgeJ = pj == 0 || pj == planet::paddedCells - 1;
          if (edgeI && edgeJ) {
            continue; // the chunk's own diagonal padding, which a culled mesh does not read
          }
          planet::Cell const column = planet::paddedColumn(world.lattice, key.face, i, j);
          ChunkKey const holder = planet::chunkOf(planet::Cell{column.face, column.i, column.j, static_cast<std::int32_t>(firstK + 1)});
          auto found = others.find(holder);
          if (found == others.end()) {
            found = others.emplace(holder, planet::generateChunk(testPlanet.program, testPlanet.height, world, holder)).first;
          }
          ChunkBlocks const &b = found->second;
          if (b.kind != planet::ChunkKind::Mixed) {
            continue;
          }
          acrossFaces += column.face != key.face ? 1 : 0;
          planet::Cell const first = planet::firstCellOf(holder);
          std::uint32_t const bi = static_cast<std::uint32_t>(column.i - first.i) + 1;
          std::uint32_t const bj = static_cast<std::uint32_t>(column.j - first.j) + 1;
          for (std::uint32_t pk = 1; pk <= planet::chunkCells; ++pk) {
            CHECK(a.at(pi, pj, pk) == b.at(bi, bj, pk));
            ++compared;
          }
        }
      }
    }
  }
  CHECK(compared > 10000);
  CHECK(acrossFaces > 2000); // the folds were looked at, not only chunks inside a face
}

TEST_CASE("planet_voxels_a_chunk_is_empty_in_the_sky_solid_in_the_ground_and_mixed_between_and_knows_it_without_a_fill") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  ChunkKey const key = surfaceChunk(testPlanet, world, 4, 150000, 150000);
  ChunkBlocks const mixed = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
  CHECK(mixed.kind == planet::ChunkKind::Mixed);
  CHECK(mixed.blocks.size() == planet::paddedCount);
  CHECK(mixed.lowestSurface <= mixed.highestSurface);

  // Far above and far below the same column.
  ChunkKey sky = key;
  sky.ck = math::floorDiv<std::int32_t>(mixed.highestSurface, 32) + 2;
  ChunkBlocks const empty = planet::generateChunk(testPlanet.program, testPlanet.height, world, sky);
  CHECK(empty.kind == planet::ChunkKind::Empty);
  CHECK(empty.blocks.empty());
  ChunkKey ground = key;
  ground.ck = math::floorDiv<std::int32_t>(mixed.lowestSurface, 32) - 3;
  ChunkBlocks const solid = planet::generateChunk(testPlanet.program, testPlanet.height, world, ground);
  CHECK(solid.kind == planet::ChunkKind::Solid);
  CHECK(solid.blocks.empty());

  // The edges of the classification, by hand: a flat surface at level 70 (the heights are what the fill sees). The padded layers of the chunk at ck = 2 are 63 to 96.
  std::vector<float> flat(planet::surfaceCount, 70.5f);
  ChunkKey const at2{4, 0, 0, 2};
  CHECK(planet::fillChunk(world, at2, flat).kind == planet::ChunkKind::Mixed);       // the surface is in the chunk
  std::vector<float> high(planet::surfaceCount, 62.5f);                              // top at 62: the padded layers start at 63: all above it
  CHECK(planet::fillChunk(world, at2, high).kind == planet::ChunkKind::Empty);
  std::vector<float> justSolid(planet::surfaceCount, 63.5f);                         // top at 63: the lowest padded cell is solid
  CHECK(planet::fillChunk(world, at2, justSolid).kind == planet::ChunkKind::Mixed);
  // Under the soil: stone everywhere in the padded block means the top is at least 96 + 4 = 100 above... the highest padded layer is 96 and the stone is at top - 4 or lower: top >= 100.
  std::vector<float> deep(planet::surfaceCount, 100.5f);
  CHECK(planet::fillChunk(world, at2, deep).kind == planet::ChunkKind::Solid);
  std::vector<float> almost(planet::surfaceCount, 99.5f);                            // top at 99: layer 96 is soil, not stone
  CHECK(planet::fillChunk(world, at2, almost).kind == planet::ChunkKind::Mixed);
  // One column in the padding that is lower or higher changes it.
  std::vector<float> oneLow(planet::surfaceCount, 100.5f);
  oneLow[0] = 99.5f;
  CHECK(planet::fillChunk(world, at2, oneLow).kind == planet::ChunkKind::Mixed);
  std::vector<float> oneHigh(planet::surfaceCount, 62.5f);
  oneHigh[planet::surfaceCount - 1] = 63.5f;
  CHECK(planet::fillChunk(world, at2, oneHigh).kind == planet::ChunkKind::Mixed);
  // The sea: a chunk with the sea's surface through it is mixed (water below, air above, and a face between), one wholly under it has no air to meet and is empty, as is one wholly above.
  std::vector<float> underSea(planet::surfaceCount, -50.0f);
  planet::ChunkBlocks const wet = planet::fillChunk(world, ChunkKey{4, 0, 0, 0}, underSea); // layers -1 to 32, the sea's top layer is 0
  CHECK(wet.kind == planet::ChunkKind::Mixed);
  CHECK(wet.at(5, 5, 0) == planet::blocks::water);  // layer -1
  CHECK(wet.at(5, 5, 1) == planet::blocks::water);  // layer 0
  CHECK(wet.at(5, 5, 2) == planet::blocks::air);    // layer 1
  CHECK(planet::fillChunk(world, ChunkKey{4, 0, 0, -1}, underSea).kind == planet::ChunkKind::Empty); // layers -33 to 0: all water
  CHECK(planet::fillChunk(world, ChunkKey{4, 0, 0, -2}, underSea).kind == planet::ChunkKind::Mixed); // layers -65 to -34: the ground at -50 is in it
  CHECK(planet::fillChunk(world, ChunkKey{4, 0, 0, 1}, underSea).kind == planet::ChunkKind::Empty);  // layers 31 to 64: all air
  planet::VoxelWorld dry = world;
  dry.shape.hasSea = false;
  CHECK(planet::fillChunk(dry, ChunkKey{4, 0, 0, 0}, underSea).kind == planet::ChunkKind::Empty); // with no sea it is air

  // The sea's top layer at the padded block's own first layer (layer 31 is the first of the chunk at ck = 1), and one layer below that: water in the first layer and a face above it, or only air.
  planet::VoxelWorld edge = world;
  edge.shape.seaLevel = 31.5;
  planet::ChunkBlocks const atEdge = planet::fillChunk(edge, ChunkKey{4, 0, 0, 1}, underSea);
  CHECK(atEdge.kind == planet::ChunkKind::Mixed);
  REQUIRE(atEdge.blocks.size() == planet::paddedCount);
  CHECK(atEdge.at(5, 5, 0) == planet::blocks::water); // layer 31
  CHECK(atEdge.at(5, 5, 1) == planet::blocks::air);   // layer 32
  edge.shape.seaLevel = 30.5;
  CHECK(planet::fillChunk(edge, ChunkKey{4, 0, 0, 1}, underSea).kind == planet::ChunkKind::Empty);
}

namespace {
int chunkFailures = 0;
void countChunkFailure(assertion::Failure const &) { ++chunkFailures; }
} // namespace

TEST_CASE("planet_voxels_a_chunk_that_is_not_the_lattices_is_a_failed_check_and_nothing_made") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  chunkFailures = 0;
  assertion::ScopedHandler const handler{&countChunkFailure};
  // A face that is not there, a column past the face's edge, a layer beyond what an index holds: each is refused before any cell of it is read, and each gives back its key with no blocks.
  for (ChunkKey const bad : {ChunkKey{6, 0, 0, 0}, ChunkKey{0, 312736, 0, 0}, ChunkKey{0, -1, 0, 0}, ChunkKey{3, 0, 0, (1 << 26) + 1}}) {
    ChunkBlocks const refused = planet::generateChunk(testPlanet.program, testPlanet.height, world, bad);
    CHECK(refused.key == bad);
    CHECK(refused.kind == planet::ChunkKind::Empty);
    CHECK(refused.blocks.empty());
  }
  CHECK(chunkFailures == 4);
  ChunkBlocks const fine = planet::generateChunk(testPlanet.program, testPlanet.height, world, surfaceChunk(testPlanet, world, 2, 1000, 1000));
  CHECK(fine.kind == planet::ChunkKind::Mixed);
  CHECK(chunkFailures == 4);
}

TEST_CASE("planet_voxels_a_chunks_blocks_are_the_cells_blocks_computed_one_at_a_time") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  math::Stream stream(42);
  for (int n = 0; n < 6; ++n) {
    unsigned const face = static_cast<unsigned>(stream.below(6u));
    ChunkKey const key = surfaceChunk(testPlanet, world, face, static_cast<std::int32_t>(stream.below(300000u)), static_cast<std::int32_t>(stream.below(300000u)));
    ChunkBlocks const chunk = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
    if (chunk.kind != planet::ChunkKind::Mixed) {
      continue;
    }
    for (int m = 0; m < 300; ++m) {
      std::uint32_t const pi = static_cast<std::uint32_t>(stream.below(34u));
      std::uint32_t const pj = static_cast<std::uint32_t>(stream.below(34u));
      std::uint32_t const pk = static_cast<std::uint32_t>(stream.below(34u));
      planet::Cell column = planet::paddedColumn(world.lattice, key.face, static_cast<std::int64_t>(key.ci) * 32 - 1 + pi, static_cast<std::int64_t>(key.cj) * 32 - 1 + pj);
      // The graph at this one cell's column, alone in a batch of one.
      glm::dvec3 const d = planet::cellCentreDirection(world.lattice, column);
      double const x = world.shape.radius * d.x;
      double const y = world.shape.radius * d.y;
      double const z = world.shape.radius * d.z;
      gen::Batch batch;
      batch.count = 1;
      batch.x = &x;
      batch.y = &y;
      batch.z = &z;
      batch.seed = world.shape.seed;
      float height = 0.0f;
      memory::Arena arena;
      gen::evaluate(testPlanet.program, testPlanet.height, batch, std::span<float>(&height, 1), arena);
      std::int32_t const k = key.ck * 32 - 1 + static_cast<std::int32_t>(pk);
      CHECK(chunk.at(pi, pj, pk) == planet::blockAt(world, planet::surfaceLevel(world, height), k));
    }
  }
}

namespace {

/** The hash of a chunk's blocks and its range, for the golden. */
std::uint64_t chunkHash(planet::ChunkBlocks const &chunk) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(chunk.kind));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.lowestSurface)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.highestSurface)));
  for (Block const block : chunk.blocks) {
    hasher.add(static_cast<std::uint64_t>(block));
  }
  return hasher.digest();
}

std::vector<ChunkKey> goldenChunks(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world) {
  std::vector<ChunkKey> keys;
  std::int32_t const chunks = static_cast<std::int32_t>(world.lattice.cells / planet::chunkCells);
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (auto const &[ci, cj] : std::vector<std::pair<std::int32_t, std::int32_t>>{{chunks / 2, chunks / 2}, {chunks - 1, chunks / 3}, {0, 0}, {123456, 654321 % chunks}}) {
      ChunkKey const key = steppedChunk(testPlanet, world, face, ci, std::min(cj, chunks - 401));
      keys.push_back(key);
      ChunkKey above = key;
      above.ck += 1;
      keys.push_back(above);
    }
  }
  return keys;
}

// The first values (2026-11-26): the placeholder rules over the test planet's graph. A change needs a stated reason.
constexpr std::uint64_t goldenChunksHash = 0x335644700c966a5full;

} // namespace

TEST_CASE("planet_voxels_a_set_of_chunks_is_the_same_blocks_at_any_number_of_workers") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  std::vector<ChunkKey> const keys = goldenChunks(testPlanet, world);
  auto const combine = [](std::vector<std::uint64_t> const &parts) {
    math::Hasher64 total;
    for (std::uint64_t const part : parts) {
      total.add(part);
    }
    return total.digest();
  };
  std::vector<std::uint64_t> reference(keys.size());
  for (std::size_t n = 0; n < keys.size(); ++n) {
    reference[n] = chunkHash(planet::generateChunk(testPlanet.program, testPlanet.height, world, keys[n]));
  }
  std::uint64_t const expected = combine(reference);
  CHECK(expected == goldenChunksHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    std::vector<std::uint64_t> parts(keys.size());
    pool.parallelFor(keys.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
      for (std::size_t n = first; n < last; ++n) {
        parts[n] = chunkHash(planet::generateChunk(testPlanet.program, testPlanet.height, world, keys[n]));
      }
    });
    CHECK(combine(parts) == expected);
  }
}

TEST_CASE("planet_voxels_a_chunk_of_random_blocks_has_exactly_the_exposed_faces_and_every_triangle_faces_out") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  math::Stream stream(43);
  for (int trial = 0; trial < 4; ++trial) {
    ChunkKey const key{static_cast<std::uint8_t>(trial + 1), 1000 + trial, 2000, 5};
    ChunkBlocks chunk = airChunk(key);
    for (Block &block : chunk.blocks) {
      std::uint64_t const roll = stream.below(10u);
      block = roll < 4 ? planet::blocks::air : (roll < 8 ? planet::blocks::stone : planet::blocks::water);
    }
    // Brute force: for each cell of the chunk's own, each of the six neighbours.
    std::size_t expected = 0;
    for (std::uint32_t z = 1; z <= 32; ++z) {
      for (std::uint32_t y = 1; y <= 32; ++y) {
        for (std::uint32_t x = 1; x <= 32; ++x) {
          Block const block = chunk.at(x, y, z);
          for (Block const other : {chunk.at(x + 1, y, z), chunk.at(x - 1, y, z), chunk.at(x, y + 1, z), chunk.at(x, y - 1, z), chunk.at(x, y, z + 1), chunk.at(x, y, z - 1)}) {
            if (block == planet::blocks::air) {
              continue;
            }
            expected += planet::isSolid(block) ? (planet::isSolid(other) ? 0 : 1) : (other == planet::blocks::air ? 1 : 0);
          }
        }
      }
    }
    planet::ChunkMeshData const mesh = planet::buildChunkMesh(world, chunk);
    CHECK(mesh.faces == expected);
    CHECK(mesh.vertices.size() == expected * 4);
    CHECK(mesh.indices.size() == expected * 6);
    // Every index is a vertex; every triangle's own normal agrees with its vertices' stored one; every normal is unit and points away from the planet's inside as the cell's side does.
    for (std::uint32_t index : mesh.indices) {
      REQUIRE(index < mesh.vertices.size());
    }
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
      glm::vec3 const p0(mesh.vertices[mesh.indices[t]].position[0], mesh.vertices[mesh.indices[t]].position[1], mesh.vertices[mesh.indices[t]].position[2]);
      glm::vec3 const p1(mesh.vertices[mesh.indices[t + 1]].position[0], mesh.vertices[mesh.indices[t + 1]].position[1], mesh.vertices[mesh.indices[t + 1]].position[2]);
      glm::vec3 const p2(mesh.vertices[mesh.indices[t + 2]].position[0], mesh.vertices[mesh.indices[t + 2]].position[1], mesh.vertices[mesh.indices[t + 2]].position[2]);
      glm::vec3 const stored(mesh.vertices[mesh.indices[t]].normal[0], mesh.vertices[mesh.indices[t]].normal[1], mesh.vertices[mesh.indices[t]].normal[2]);
      glm::vec3 const geometric = glm::normalize(glm::cross(p1 - p0, p2 - p0));
      CHECK(glm::dot(geometric, stored) > 0.999f);
      CHECK(glm::length(stored) == doctest::Approx(1.0).epsilon(1e-5));
    }
  }
}

TEST_CASE("planet_voxels_one_solid_cell_has_six_outward_faces_on_every_face_of_the_cube_and_under_a_turn") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  math::Stream stream(44);
  for (int variant = 0; variant < 2; ++variant) {
    planet::VoxelWorld world = makeWorld(testPlanet);
    if (variant == 1) {
      world.lattice = planet::makeLattice(world.shape.radius, quaternionFor(stream));
    }
    for (unsigned face = 0; face < planet::faceCount; ++face) {
      ChunkKey const key{static_cast<std::uint8_t>(face), 156375, 156380, 1}; // near the face's middle: a cell there is square to a degree
      ChunkBlocks chunk = airChunk(key);
      put(chunk, 10, 11, 12, planet::blocks::stone);
      planet::ChunkMeshData const mesh = planet::buildChunkMesh(world, chunk);
      REQUIRE(mesh.faces == 6);
      planet::Cell const cell{static_cast<std::uint8_t>(face), 156375 * 32 + 10, 156380 * 32 + 11, 32 + 12};
      glm::dvec3 const centre = planet::cellCentre(world.lattice, cell) - mesh.origin;
      std::set<int> axesSeen;
      for (std::uint32_t q = 0; q < mesh.faces; ++q) {
        glm::dvec3 middle(0.0);
        for (int c = 0; c < 4; ++c) {
          auto const &v = mesh.vertices[q * 4 + c];
          middle += glm::dvec3(v.position[0], v.position[1], v.position[2]) * 0.25;
        }
        glm::dvec3 const normal(mesh.vertices[q * 4].normal[0], mesh.vertices[q * 4].normal[1], mesh.vertices[q * 4].normal[2]);
        // The face's middle is half a cell from the cell's centre along its normal.
        CHECK(glm::dot(normal, middle - centre) > 0.3);
        CHECK(glm::dot(normal, middle - centre) < 0.8);
        // The six normals are the lattice's own three axes, both ways: the right-handed (i, j, k).
        glm::dvec3 const ei = planet::vertexPosition(world.lattice, face, cell.i + 1, cell.j, cell.k) - planet::vertexPosition(world.lattice, face, cell.i, cell.j, cell.k);
        glm::dvec3 const ej = planet::vertexPosition(world.lattice, face, cell.i, cell.j + 1, cell.k) - planet::vertexPosition(world.lattice, face, cell.i, cell.j, cell.k);
        glm::dvec3 const ek = planet::vertexPosition(world.lattice, face, cell.i, cell.j, cell.k + 1) - planet::vertexPosition(world.lattice, face, cell.i, cell.j, cell.k);
        double const along[3] = {glm::dot(normal, glm::normalize(ei)), glm::dot(normal, glm::normalize(ej)), glm::dot(normal, glm::normalize(ek))};
        for (int axis = 0; axis < 3; ++axis) {
          if (std::fabs(along[axis]) > 0.95) {
            axesSeen.insert(axis * 2 + (along[axis] > 0 ? 1 : 0));
          }
        }
      }
      CHECK(axesSeen.size() == 6); // +i, -i, +j, -j, +k, -k
    }
  }
}

TEST_CASE("planet_voxels_a_vertex_is_the_lattices_position_within_the_float_bound_and_two_chunks_agree_on_their_shared_corners_across_a_cubes_edge_too") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  std::int32_t const chunks = static_cast<std::int32_t>(world.lattice.cells / planet::chunkCells);
  double worst = 0.0;
  std::size_t shared = 0;
  // Chunk A at a face's last column, a solid cell at its last `i` and the chunk B across the edge with the cell beside it.
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    ChunkKey const keyA{static_cast<std::uint8_t>(face), chunks - 1, chunks / 2, 3};
    planet::Cell const a{static_cast<std::uint8_t>(face), chunks * 32 - 1, (chunks / 2) * 32 + 9, 3 * 32 + 4};
    planet::Cell const b = planet::neighbour(world.lattice.cells, a, planet::Side::PlusI);
    ChunkKey const keyB = planet::chunkOf(b);
    ChunkBlocks chunkA = airChunk(keyA);
    ChunkBlocks chunkB = airChunk(keyB);
    put(chunkA, 31, 9, 4, planet::blocks::stone);
    planet::Cell const firstB = planet::firstCellOf(keyB);
    put(chunkB, static_cast<std::uint32_t>(b.i - firstB.i), static_cast<std::uint32_t>(b.j - firstB.j), static_cast<std::uint32_t>(b.k - firstB.k), planet::blocks::stone);
    planet::ChunkMeshData const meshA = planet::buildChunkMesh(world, chunkA);
    planet::ChunkMeshData const meshB = planet::buildChunkMesh(world, chunkB);
    REQUIRE(meshA.faces == 6);
    REQUIRE(meshB.faces == 6);
    // Every vertex of A's mesh is a lattice vertex of its cell to within the float bound.
    for (auto const &v : meshA.vertices) {
      glm::dvec3 const absolute = meshA.origin + glm::dvec3(v.position[0], v.position[1], v.position[2]);
      double nearest = 1e9;
      for (int di = 0; di <= 1; ++di) {
        for (int dj = 0; dj <= 1; ++dj) {
          for (int dk = 0; dk <= 1; ++dk) {
            nearest = std::min(nearest, glm::length(absolute - planet::vertexPosition(world.lattice, face, a.i + di, a.j + dj, a.k + dk)));
          }
        }
      }
      worst = std::max(worst, nearest);
    }
    // The two cells share a face: A's four corners on its +i side are also corners of B's mesh, and A's mesh has them too.
    for (int dj = 0; dj <= 1; ++dj) {
      for (int dk = 0; dk <= 1; ++dk) {
        glm::dvec3 const corner = planet::vertexPosition(world.lattice, face, a.i + 1, a.j + dj, a.k + dk);
        double nearestB = 1e9;
        for (auto const &v : meshB.vertices) {
          nearestB = std::min(nearestB, glm::length(meshB.origin + glm::dvec3(v.position[0], v.position[1], v.position[2]) - corner));
        }
        double nearestA = 1e9;
        for (auto const &v : meshA.vertices) {
          nearestA = std::min(nearestA, glm::length(meshA.origin + glm::dvec3(v.position[0], v.position[1], v.position[2]) - corner));
        }
        CHECK(nearestB < 4e-6);
        CHECK(nearestA < 4e-6);
        ++shared;
      }
    }
  }
  CHECK(worst < 4e-6); // a float at 32 m has a spacing of 3.8e-6 m; the nearest of two roundings
  CHECK(shared == 24);
}

TEST_CASE("planet_voxels_a_chunk_that_is_empty_or_solid_has_no_faces_and_a_mesh_is_pinned") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  ChunkBlocks empty;
  empty.key = ChunkKey{1, 5, 5, 5};
  empty.kind = planet::ChunkKind::Empty;
  CHECK(planet::buildChunkMesh(world, empty).faces == 0);
  ChunkBlocks solid = empty;
  solid.kind = planet::ChunkKind::Solid;
  planet::ChunkMeshData const none = planet::buildChunkMesh(world, solid);
  CHECK(none.faces == 0);
  CHECK(none.vertices.empty());
  CHECK(none.origin == planet::chunkOrigin(world.lattice, solid.key));

  // A surface chunk of the test planet with a step in it: 32 x 32 tops, a few sides, and the sea or the ground's soil is not drawn.
  ChunkKey const key = steppedChunk(testPlanet, world, 4, 150000, 150000);
  ChunkBlocks const chunk = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
  planet::ChunkMeshData const mesh = planet::buildChunkMesh(world, chunk);
  CHECK(mesh.faces > 1024);
  CHECK(mesh.faces < 2048);
  // Every vertex has the ramp's row in `v` (the hash below leaves it out), and the bounds are the extremes of the positions on every axis: what the scene's culling reads.
  glm::vec3 lowest(std::numeric_limits<float>::max());
  glm::vec3 highest(std::numeric_limits<float>::lowest());
  for (auto const &v : mesh.vertices) {
    CHECK(v.texcoord[1] == 0.5f);
    for (int axis = 0; axis < 3; ++axis) {
      lowest[axis] = std::min(lowest[axis], v.position[axis]);
      highest[axis] = std::max(highest[axis], v.position[axis]);
    }
  }
  CHECK(mesh.boundsMin == lowest);
  CHECK(mesh.boundsMax == highest);
  for (int axis = 0; axis < 3; ++axis) {
    CHECK(mesh.boundsMin[axis] < mesh.boundsMax[axis]);
  }
  CHECK(mesh.boundsMax.x - mesh.boundsMin.x < 70.0f); // a chunk is 32 m across: its diagonal is under 46 m
  CHECK(none.boundsMin == glm::vec3(0.0f));
  CHECK(none.boundsMax == glm::vec3(0.0f));
  math::Hasher64 hasher;
  for (auto const &v : mesh.vertices) {
    for (float const f : v.position) {
      hasher.addFloat(f);
    }
    for (float const f : v.normal) {
      hasher.addFloat(f);
    }
    hasher.addFloat(v.texcoord[0]);
  }
  for (std::uint32_t const index : mesh.indices) {
    hasher.add(static_cast<std::uint64_t>(index));
  }
  CHECK(hasher.digest() == 0x8cfaefb48bc91f64ull); // the first value (2026-11-26); a change needs a stated reason
}

TEST_CASE("planet_voxels_water_is_drawn_against_air_and_the_ground_against_water_and_air_and_nothing_else") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  namespace b = planet::blocks;
  ChunkKey const key{4, 1000, 1000, 0};
  // A lone cell of anything that is not air has six faces.
  for (Block const lone : {b::stone, b::soil, b::grass, b::sand, b::snow, b::water}) {
    ChunkBlocks chunk = airChunk(key);
    put(chunk, 5, 5, 5, lone);
    CHECK(planet::buildChunkMesh(world, chunk).faces == 6);
  }
  // Stone, water beside it, water beside that: the stone's face towards water is drawn (water is not solid), the water's face towards stone is not, and two waters share none.
  ChunkBlocks chunk = airChunk(key);
  put(chunk, 5, 5, 5, b::stone);
  put(chunk, 6, 5, 5, b::water);
  CHECK(planet::buildChunkMesh(world, chunk).faces == 6 + 5);
  put(chunk, 7, 5, 5, b::water);
  CHECK(planet::buildChunkMesh(world, chunk).faces == 6 + 4 + 5);
  // A stack of stone, soil and grass shares its faces: 6 + 4 + 5.
  ChunkBlocks stack = airChunk(key);
  put(stack, 8, 8, 8, b::stone);
  put(stack, 8, 8, 9, b::soil);
  put(stack, 8, 8, 10, b::grass);
  CHECK(planet::buildChunkMesh(world, stack).faces == 5 + 4 + 5);
  // Water over stone: the ground's top is drawn, the water's underside is not.
  ChunkBlocks sea = airChunk(key);
  put(sea, 8, 8, 8, b::stone);
  put(sea, 8, 8, 9, b::water);
  CHECK(planet::buildChunkMesh(world, sea).faces == 6 + 5);
}

TEST_CASE("planet_voxels_a_mixed_chunk_without_faces_has_no_bounds_and_one_with_a_single_face_has_that_faces") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = makeWorld(testPlanet);
  ChunkKey const key{4, 1000, 1000, 0};
  planet::ChunkMeshData const nothing = planet::buildChunkMesh(world, airChunk(key));
  CHECK(nothing.faces == 0);
  CHECK(nothing.vertices.empty());
  CHECK(nothing.indices.empty());
  CHECK(nothing.boundsMin == glm::vec3(0.0f));
  CHECK(nothing.boundsMax == glm::vec3(0.0f));
  CHECK(nothing.origin == planet::chunkOrigin(world.lattice, key));

  // All stone, with one air cell in the padding beside the chunk's first cell on `i`: the only face is that cell's, towards -i.
  ChunkBlocks buried = airChunk(key);
  buried.blocks.assign(planet::paddedCount, planet::blocks::stone);
  buried.blocks[(6u * planet::paddedCells + 6u) * planet::paddedCells + 0u] = planet::blocks::air; // padded (0, 6, 6): the cell (-1, 5, 5)
  planet::ChunkMeshData const one = planet::buildChunkMesh(world, buried);
  REQUIRE(one.faces == 1);
  REQUIRE(one.vertices.size() == 4);
  CHECK(one.indices.size() == 6);
  glm::vec3 lowest(std::numeric_limits<float>::max());
  glm::vec3 highest(std::numeric_limits<float>::lowest());
  for (auto const &v : one.vertices) {
    for (int axis = 0; axis < 3; ++axis) {
      lowest[axis] = std::min(lowest[axis], v.position[axis]);
      highest[axis] = std::max(highest[axis], v.position[axis]);
    }
  }
  CHECK(one.boundsMin == lowest);
  CHECK(one.boundsMax == highest);
  // A face of one cell: about 1 m across in `j` and in `k`, so its box is a square metre or so on its diagonal.
  CHECK(glm::length(one.boundsMax - one.boundsMin) > 1.0f);
  CHECK(glm::length(one.boundsMax - one.boundsMin) < 2.0f);
}

TEST_CASE("planet_voxels_the_chunks_around_a_point_hold_every_cell_of_the_ball_and_none_far_from_it") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  math::Stream stream(45);
  // Random points, at the face's edges and corners too, with and without a turn.
  std::vector<glm::dvec3> directions;
  for (int n = 0; n < 6; ++n) {
    directions.push_back(glm::normalize(glm::dvec3(stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5)));
  }
  directions.push_back(glm::normalize(glm::dvec3(1.0, 1.0, 1.0)));                 // a cube's corner
  directions.push_back(glm::normalize(glm::dvec3(1.0, 1.0, 0.0001)));              // an edge, near its middle... and a corner away
  directions.push_back(glm::normalize(glm::dvec3(1.0, 0.0, 0.0)));                 // a face's centre
  directions.push_back(glm::normalize(glm::dvec3(1.0, 0.99999999, 0.99999999)));   // the corner, a hair off
  for (int variant = 0; variant < 2; ++variant) {
    planet::Lattice const lat = variant == 0 ? lattice : planet::makeLattice(earthRadius, quaternionFor(stream));
    for (glm::dvec3 const &direction : directions) {
      for (double const radius : {40.0, 150.0}) {
        glm::dvec3 const position = direction * (earthRadius + 1500.0);
        std::vector<ChunkKey> const keys = planet::chunksAround(lat, position, radius);
        REQUIRE(!keys.empty());
        CHECK(std::is_sorted(keys.begin(), keys.end()));
        CHECK(std::adjacent_find(keys.begin(), keys.end()) == keys.end());
        std::set<ChunkKey> const set(keys.begin(), keys.end());
        CHECK(set.count(planet::chunkOf(planet::cellAt(lat, position))) == 1);
        // Dense random points of the ball.
        for (int n = 0; n < 1500; ++n) {
          glm::dvec3 offset(stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0);
          if (glm::dot(offset, offset) > 1.0) {
            continue;
          }
          glm::dvec3 const point = position + offset * radius;
          CHECK(set.count(planet::chunkOf(planet::cellAt(lat, point))) == 1);
        }
        // None far: a chunk's nearest corner (of 8) to the point is within the radius plus the 16 m of reach and a chunk's own size (32 m each way, up to 1.41 times longer along a diagonal).
        for (ChunkKey const &key : keys) {
          double nearest = 1e18;
          for (int dx = 0; dx <= 1; ++dx) {
            for (int dy = 0; dy <= 1; ++dy) {
              for (int dz = 0; dz <= 1; ++dz) {
                glm::dvec3 const corner = planet::vertexPosition(lat, key.face, (key.ci + dx) * 32, (key.cj + dy) * 32, (key.ck + dz) * 32);
                nearest = std::min(nearest, glm::length(corner - position));
              }
            }
          }
          CHECK(nearest < radius + 16.0 + 80.0);
        }
      }
    }
  }
}

TEST_CASE("planet_voxels_the_chunks_around_a_point_on_a_small_planet_are_sorted_unique_and_hold_the_ball") {
  // A planet of 100 m, where the tangent plane rises 5 m over the point's own layer at the edge of the reach (130 m to 135 m from the centre), so a column's cells are in different layers of chunks: the columns are
  // found by their cells' faces and `ci`, `cj`, and each chunk of a column is made once for each layer of the ball.
  planet::Lattice const lattice = planet::makeLattice(100.0);
  REQUIRE(lattice.cells == 160u);
  math::Stream stream(47);
  std::vector<glm::dvec3> directions = {glm::normalize(glm::dvec3(1.0, 0.0, 0.0)), glm::normalize(glm::dvec3(1.0, 1.0, 1.0)), glm::normalize(glm::dvec3(1.0, 1.0, 0.0)),
                                        glm::normalize(glm::dvec3(0.2, -0.7, 0.4))};
  for (int n = 0; n < 4; ++n) {
    directions.push_back(glm::normalize(glm::dvec3(stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5)));
  }
  for (glm::dvec3 const &direction : directions) {
    glm::dvec3 const position = direction * 130.0; // 30 m over the ground: layer 30, the last of chunk layer 0
    double const radius = 20.0;
    std::vector<ChunkKey> const keys = planet::chunksAround(lattice, position, radius);
    REQUIRE(!keys.empty());
    CHECK(std::is_sorted(keys.begin(), keys.end()));
    CHECK(std::adjacent_find(keys.begin(), keys.end()) == keys.end());
    std::set<std::int32_t> layers;
    for (ChunkKey const &key : keys) {
      layers.insert(key.ck);
    }
    CHECK(layers == std::set<std::int32_t>{0, 1}); // the ball spans layers 10 to 50
    std::set<ChunkKey> const set(keys.begin(), keys.end());
    for (int n = 0; n < 1500; ++n) {
      glm::dvec3 offset(stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0);
      if (glm::dot(offset, offset) > 1.0) {
        continue;
      }
      CHECK(set.count(planet::chunkOf(planet::cellAt(lattice, position + offset * radius))) == 1);
    }
  }
}

TEST_CASE("planet_voxels_the_chunks_around_nothing_are_none") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  glm::dvec3 const here(0.0, 0.0, earthRadius + 10.0);
  CHECK(planet::chunksAround(lattice, here, 0.0).empty());
  CHECK(planet::chunksAround(lattice, here, -5.0).empty());
  CHECK(planet::chunksAround(lattice, here, std::numeric_limits<double>::quiet_NaN()).empty());
  CHECK(planet::chunksAround(lattice, here, std::numeric_limits<double>::infinity()).empty());
  CHECK(planet::chunksAround(lattice, glm::dvec3(0.0), 50.0).empty());
  CHECK(planet::chunksAround(lattice, glm::dvec3(std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0), 50.0).empty());
  // A small radius is a few chunks: one column of chunks, or four where the point is near a corner of one, with the layers the ball spans.
  std::vector<ChunkKey> const small = planet::chunksAround(lattice, here, 1.0);
  CHECK(small.size() >= 1);
  CHECK(small.size() <= 18); // a disc 34 m across spans at most three chunks along each axis, and two layers
  // And it grows with the radius.
  CHECK(planet::chunksAround(lattice, here, 100.0).size() > planet::chunksAround(lattice, here, 20.0).size());
}
