#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "Gen/Graph.hpp"
#include "Gen/Rules.hpp"
#include "Math/Hash.hpp"
#include "Math/Noise.hpp"
#include "Math/Scalar.hpp"

/**
 * @file
 * What the generation graph's tests share: a short way to write a node, and spike S3's terrain (`Spikes/S3/Terrain.cpp`) as the graph that it is, so
 * that the evaluator is held to the hand-written code it must reproduce (Docs/adr/014-generation-graph.md, section G), with the points it is held at,
 * the hand-written formulas and the pinned hash, which the evaluator's tests and the control that a fused build differs both use.
 */
namespace gen_test {

/** @brief Points of the world, as the three arrays that a batch takes. */
struct Points {
  std::vector<double> x;
  std::vector<double> y;
  std::vector<double> z;
  std::size_t size() const { return x.size(); }
  void add(double px, double py, double pz) {
    x.push_back(px);
    y.push_back(py);
    z.push_back(pz);
  }
};

/** @brief Places that break careless code: both signs, a chunk's edge, a fraction, a billion (12 x 12 x 5 points). */
inline Points terrainPoints() {
  Points points;
  double const xs[] = {-1.0e9, -123456.75, -257.0, -1.0, -0.5, 0.0, 0.25, 1.0, 255.0, 256.0, 99999.5, 1.0e9};
  double const zs[] = {0.0, 3.0, 17.0, 127.0, -5.5};
  for (double const x : xs) {
    for (double const y : xs) {
      for (double const z : zs) {
        points.add(x, y, z);
      }
    }
  }
  return points;
}

/** @brief The seeds the pinned hash is made over. */
inline constexpr std::uint32_t terrainSeeds[] = {0u, 1337u, 0xFFFFFFF0u};

/** @brief The hash of both fields (`height`, then `cave`) at `terrainPoints()` under each of `terrainSeeds`. A change needs a stated reason. */
inline constexpr std::uint64_t terrainGoldenHash = 0x4527e143501a6513ull;

// S3's formulas (Spikes/S3/Terrain.cpp, generateColumn), written out as the hand-written code writes them: float operations in the source's order of
// association (`44 + 60c + 80 m rise` is `(44 + 60c) + ((80m) rise)`), a position scaled in `double`, and the world's seed plus each noise's own.
inline float terrainHeight(double x, double y, std::uint32_t seed) {
  float const continent = math::noise::fractal(x * (1.0 / 256.0), y * (1.0 / 256.0), 4, seed);
  float const mountain = math::noise::ridged(x * (1.0 / 128.0), y * (1.0 / 128.0), 4, seed + 17u);
  float const rise = math::smoothstep(-0.1f, 0.25f, continent);
  return 44.0f + 60.0f * continent + 80.0f * mountain * rise;
}

inline float terrainCave(double x, double y, double z, std::uint32_t seed) { return math::noise::gradient(x * 0.045, y * 0.045, z * 0.06, seed + 99u); }

/**
 * @brief The pinned hash of fields given by `fieldsOf(entry, seed, points)`, which returns the entry's `points.size()` floats (entry 0 `height`, 1 `cave`).
 * The order is every seed, then each entry, then each point, as canonical floats.
 */
template <class FieldsOf> std::uint64_t terrainHash(FieldsOf const &fieldsOf) {
  Points const points = terrainPoints();
  math::Hasher64 hasher;
  for (std::uint32_t const seed : terrainSeeds) {
    for (std::size_t entry = 0; entry < 2; ++entry) {
      for (float const value : fieldsOf(entry, seed, points)) {
        hasher.addFloat(value);
      }
    }
  }
  return hasher.digest();
}

inline gen::Node node(std::string name, std::string op, std::map<std::string, std::string> inputs = {}, std::map<std::string, double> params = {}) {
  gen::Node result;
  result.name = std::move(name);
  result.op = std::move(op);
  result.inputs = std::move(inputs);
  result.params = std::move(params);
  return result;
}

/**
 * @brief S3's fields as nodes. The outputs are `height` and `cave`; the formulas are those of `generateColumn`, with the float operations in the
 * source's order of association:
 *
 *     continent = fractal(x / 256, y / 256, 4, seed)            mountain = ridged(x / 128, y / 128, 4, seed + 17)
 *     rise      = smoothstep(-0.1f, 0.25f, continent)
 *     height    = (44.0f + 60.0f * continent) + ((80.0f * mountain) * rise)
 *     cave      = gradient(x * 0.045, y * 0.045, z * 0.06, seed + 99)
 */
inline gen::GraphFile terrainGraph() {
  gen::GraphFile graph;
  auto &nodes = graph.nodes;
  nodes.push_back(node("x", "position.x"));
  nodes.push_back(node("y", "position.y"));
  nodes.push_back(node("z", "position.z"));
  nodes.push_back(node("cx", "f64.scale", {{"in", "x"}}, {{"by", 1.0 / 256.0}}));
  nodes.push_back(node("cy", "f64.scale", {{"in", "y"}}, {{"by", 1.0 / 256.0}}));
  nodes.push_back(node("continent", "noise.fractal2", {{"x", "cx"}, {"y", "cy"}}, {{"octaves", 4}, {"seed", 0}}));
  nodes.push_back(node("mx", "f64.scale", {{"in", "x"}}, {{"by", 1.0 / 128.0}}));
  nodes.push_back(node("my", "f64.scale", {{"in", "y"}}, {{"by", 1.0 / 128.0}}));
  nodes.push_back(node("mountain", "noise.ridged2", {{"x", "mx"}, {"y", "my"}}, {{"octaves", 4}, {"seed", 17}}));
  nodes.push_back(node("rise", "f32.smoothstep", {{"in", "continent"}}, {{"edge0", -0.1}, {"edge1", 0.25}}));
  nodes.push_back(node("c44", "f32.const", {}, {{"value", 44.0}}));
  nodes.push_back(node("c60", "f32.const", {}, {{"value", 60.0}}));
  nodes.push_back(node("c80", "f32.const", {}, {{"value", 80.0}}));
  nodes.push_back(node("lowland", "f32.mul", {{"a", "c60"}, {"b", "continent"}}));
  nodes.push_back(node("base", "f32.add", {{"a", "c44"}, {"b", "lowland"}}));
  nodes.push_back(node("peaks", "f32.mul", {{"a", "c80"}, {"b", "mountain"}}));
  nodes.push_back(node("ridges", "f32.mul", {{"a", "peaks"}, {"b", "rise"}}));
  nodes.push_back(node("height", "f32.add", {{"a", "base"}, {"b", "ridges"}}));
  nodes.push_back(node("caveX", "f64.scale", {{"in", "x"}}, {{"by", 0.045}}));
  nodes.push_back(node("caveY", "f64.scale", {{"in", "y"}}, {{"by", 0.045}}));
  nodes.push_back(node("caveZ", "f64.scale", {{"in", "z"}}, {{"by", 0.06}}));
  nodes.push_back(node("cave", "noise.gradient3", {{"x", "caveX"}, {"y", "caveY"}, {"z", "caveZ"}}, {{"seed", 99}}));
  return graph;
}

/** @brief The block ids of a made-up host: not 0 to n in the order of the document, so that a mix-up of names and ids shows. */
enum Block : std::uint32_t { Air = 10, Stone = 11, Grass = 12, Dirt = 13, Sand = 14, Snow = 15, Water = 16, TallGrass = 17, Gravel = 18 };

/** @brief The names a document may use for those ids. */
inline gen::Palette palette() {
  gen::Palette result;
  result.add("air", Air);
  result.add("stone", Stone);
  result.add("grass", Grass);
  result.add("dirt", Dirt);
  result.add("sand", Sand);
  result.add("snow", Snow);
  result.add("water", Water);
  result.add("tallgrass", TallGrass);
  result.add("gravel", Gravel);
  return result;
}

/** @brief S3's rules: a beach, a snow line, grass over dirt with tufts; caves; a sea at 36. */
inline gen::ColumnRules s3Rules() {
  gen::ColumnRules rules;
  rules.height = 128;
  rules.base = "stone";
  rules.empty = "air";
  rules.soilDepth = 4;
  rules.surface = {"height", 2, 124};
  gen::Profile beach;
  beach.to = 37;
  beach.top = "sand";
  beach.soil = "sand";
  gen::Profile snowy;
  snowy.from = 92;
  snowy.top = "stone";
  snowy.soil = "stone";
  snowy.cap = "snow";
  gen::Profile meadow;
  meadow.top = "grass";
  meadow.soil = "dirt";
  meadow.cover = gen::CoverRule{"tallgrass", 8, 3};
  rules.profiles = {beach, snowy, meadow};
  rules.carve = gen::CarveRule{"cave", 0.2f, 3, 4};
  rules.sea = gen::SeaRule{36, "water"};
  return rules;
}

/** @brief S3's terrain graph with S3's rules: the document `Spikes/S3/s3.generator.json` holds. */
inline gen::GraphFile s3Document() {
  gen::GraphFile document = terrainGraph();
  document.columns = s3Rules();
  return document;
}

} // namespace gen_test
