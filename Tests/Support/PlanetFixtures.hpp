#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Math/Integer.hpp"
#include "Planet/Edits.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Planet.hpp"
#include "Planet/Voxels.hpp"
#include "Support/GenFixtures.hpp"

/**
 * @file
 * What the planet's tests share (Docs/adr/015-far-terrain-on-a-sphere.md): a small planet as a generation graph, the program it compiles to, and a shape that fits it. The
 * graph is `2000 * fractal3(p / 1e6) + 1500 * ridged3(p / 2.5e5)` over the sample point `p` in metres, so its heights run from about -2,100 to 3,600 and its slope is a few
 * thousandths; the shape says 0.05, ten times more, and the tests that measure the real slope hold it to that.
 */
namespace planet_test {

inline gen::GraphFile planetGraph() {
  using gen_test::node;
  gen::GraphFile graph;
  graph.nodes = {
      node("x", "position.x"),
      node("y", "position.y"),
      node("z", "position.z"),
      node("cx", "f64.scale", {{"in", "x"}}, {{"by", 1.0e-6}}),
      node("cy", "f64.scale", {{"in", "y"}}, {{"by", 1.0e-6}}),
      node("cz", "f64.scale", {{"in", "z"}}, {{"by", 1.0e-6}}),
      node("continent", "noise.fractal3", {{"x", "cx"}, {"y", "cy"}, {"z", "cz"}}, {{"octaves", 4}, {"seed", 3}}),
      node("mx", "f64.scale", {{"in", "x"}}, {{"by", 4.0e-6}}),
      node("my", "f64.scale", {{"in", "y"}}, {{"by", 4.0e-6}}),
      node("mz", "f64.scale", {{"in", "z"}}, {{"by", 4.0e-6}}),
      node("mountain", "noise.ridged3", {{"x", "mx"}, {"y", "my"}, {"z", "mz"}}, {{"octaves", 3}, {"seed", 5}}),
      node("c2000", "f32.const", {}, {{"value", 2000.0}}),
      node("c1500", "f32.const", {}, {{"value", 1500.0}}),
      node("base", "f32.mul", {{"a", "c2000"}, {"b", "continent"}}),
      node("peaks", "f32.mul", {{"a", "c1500"}, {"b", "mountain"}}),
      node("height", "f32.add", {{"a", "base"}, {"b", "peaks"}}),
      // The sample point itself, as floats, so that a test can see where the sampler asked.
      node("px", "f64.to_f32", {{"in", "x"}}),
      node("py", "f64.to_f32", {{"in", "y"}}),
      node("pz", "f64.to_f32", {{"in", "z"}}),
  };
  return graph;
}

struct TestPlanet {
  gen::Program program;
  std::size_t height = 0;
  std::size_t px = 0;
  std::size_t py = 0;
  std::size_t pz = 0;
  planet::Shape shape;
};

/** @brief The planet of the fixture, with tiles of `cells` cells: the Earth's radius, a sea at 0 and a range of -3,000 to 4,000 m. */
inline TestPlanet makeTestPlanet(std::uint32_t cells = 16) {
  std::vector<std::string> const outputs = {"height", "px", "py", "pz"};
  auto compiled = gen::compile(planetGraph(), outputs);
  REQUIRE_MESSAGE(compiled.has_value(), compiled.error().text());
  TestPlanet result;
  result.program = std::move(*compiled);
  result.height = result.program.find("height");
  result.px = result.program.find("px");
  result.py = result.program.find("py");
  result.pz = result.program.find("pz");
  result.shape.radius = 6371000.0;
  result.shape.seaLevel = 0.0;
  result.shape.hasSea = true;
  result.shape.lowestHeight = -3000.0;
  result.shape.highestHeight = 4000.0;
  result.shape.steepestSlope = 0.05;
  result.shape.seed = 12345;
  result.shape.cells = cells;
  result.shape.finestLevel = 18;
  return result;
}

/** @brief The voxels' world of the fixture's planet: its shape and the unturned lattice of its radius. */
inline planet::VoxelWorld voxelWorldOf(TestPlanet const &testPlanet) {
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.lattice = planet::makeLattice(world.shape.radius);
  return world;
}

/** @brief The ground's level at cell `(i, j)` of a face: `surfaceLevel` of the graph's height at the column's middle, as the voxels' own blocks have it. */
inline std::int32_t groundLevelAt(TestPlanet const &testPlanet, planet::VoxelWorld const &world, unsigned face, std::int32_t i, std::int32_t j) {
  planet::ChunkKey const column{static_cast<std::uint8_t>(face), math::floorDiv<std::int32_t>(i, 32), math::floorDiv<std::int32_t>(j, 32), 0};
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, column, heights);
  auto const pi = static_cast<std::size_t>(math::floorMod<std::int32_t>(i, 32) + 1);
  auto const pj = static_cast<std::size_t>(math::floorMod<std::int32_t>(j, 32) + 1);
  return planet::surfaceLevel(world, heights[pj * planet::paddedCells + pi]);
}

/**
 * @brief A pit of 10 x 10 x 5 and a tower of 3 x 3 x 9 beside it, around cell `(i, j)` of a face (the tower six columns to the low side of `i`): across a chunk border and across blocks of the
 * far summary in each direction when `i` and `j` are placed for it.
 */
inline std::vector<planet::CellEdit> colonyEdits(TestPlanet const &testPlanet, planet::VoxelWorld const &world, unsigned face, std::int32_t i, std::int32_t j) {
  std::vector<planet::CellEdit> edits;
  for (std::int32_t di = 0; di < 10; ++di) {
    for (std::int32_t dj = 0; dj < 10; ++dj) {
      std::int32_t const level = groundLevelAt(testPlanet, world, face, i + di, j + dj);
      for (std::int32_t d = 0; d < 5; ++d) {
        edits.push_back({planet::Cell{static_cast<std::uint8_t>(face), i + di, j + dj, level - d}, planet::blocks::air});
      }
    }
  }
  for (std::int32_t di = 0; di < 3; ++di) {
    for (std::int32_t dj = 0; dj < 3; ++dj) {
      std::int32_t const level = groundLevelAt(testPlanet, world, face, i - 6 + di, j + dj);
      for (std::int32_t h = 1; h <= 9; ++h) {
        edits.push_back({planet::Cell{static_cast<std::uint8_t>(face), i - 6 + di, j + dj, level + h}, planet::blocks::stone});
      }
    }
  }
  return edits;
}

} // namespace planet_test
