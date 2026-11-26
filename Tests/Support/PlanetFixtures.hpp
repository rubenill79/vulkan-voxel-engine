#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Planet/Planet.hpp"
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

} // namespace planet_test
