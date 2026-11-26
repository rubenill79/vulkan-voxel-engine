// The generation graph's evaluator (Docs/adr/014-generation-graph.md, sections B and C). Each lane of a batch is a pure function of its point and the
// seed, so the checks are bit for bit: against the formulas of spike S3 written out here, against a scalar reference for every op of the table (at the
// coordinates that break careless code: negative, 1e9, infinite, NaN), across batch sizes and orders, and across worker counts. This file is also built
// a second time with `-mfma -O2` (FmaTests), where it must give the same pinned values.

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Ops.hpp"
#include "Gen/Program.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Exact.hpp"
#include "Math/Hash.hpp"
#include "Math/Noise.hpp"
#include "Math/Random.hpp"
#include "Math/Scalar.hpp"
#include "Memory/Arena.hpp"
#include "Support/CanaryResource.hpp"
#include "Support/CountingResource.hpp"
#include "Support/GenFixtures.hpp"

namespace {

using gen::Batch;
using gen::GraphFile;
using gen::Program;
using gen_test::node;
using gen_test::Points;
using gen_test::terrainCave;
using gen_test::terrainHeight;
using gen_test::terrainPoints;

constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();

int evaluateFailures = 0;
void countEvaluateFailure(assertion::Failure const &) { ++evaluateFailures; }

/** No `ENGINE_ASSERT` or `ENGINE_CHECK` fires while this is alive (and the count is read to say so). */
struct WatchAssertions {
  WatchAssertions() { evaluateFailures = 0; }
  assertion::ScopedHandler handler{&countEvaluateFailure};
};

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

/** The same float: the same bits, except that every NaN is one value (a NaN's sign and payload are not part of the contract). */
bool same(float a, float b) { return (std::isnan(a) && std::isnan(b)) || bitsOf(a) == bitsOf(b); }

Batch batchOf(Points const &points, std::size_t begin, std::size_t count, std::uint32_t seed) {
  Batch batch;
  batch.count = count;
  batch.x = points.x.data() + begin;
  batch.y = points.y.data() + begin;
  batch.z = points.z.data() + begin;
  batch.seed = seed;
  return batch;
}

Program compiled(GraphFile const &graph, std::vector<std::string> const &outputs) {
  auto result = gen::compile(graph, outputs);
  REQUIRE_MESSAGE(result.has_value(), (result.has_value() ? std::string() : result.error().text()));
  return std::move(*result);
}

/** The entry evaluated over all the points as one batch. */
std::vector<float> run(Program const &program, std::size_t entry, Points const &points, std::uint32_t seed) {
  std::vector<float> out(points.size());
  gen::evaluate(program, entry, batchOf(points, 0, points.size(), seed), out);
  return out;
}

/** The entry evaluated in batches of `size` (the last one shorter). */
std::vector<float> runInBatches(Program const &program, std::size_t entry, Points const &points, std::uint32_t seed, std::size_t size) {
  std::vector<float> out(points.size());
  for (std::size_t begin = 0; begin < points.size(); begin += size) {
    std::size_t const count = std::min(size, points.size() - begin);
    gen::evaluate(program, entry, batchOf(points, begin, count, seed), std::span<float>(out.data() + begin, count));
  }
  return out;
}

/** `count` points from a stream: a fraction, up to a million on each side in x and y, and a height. */
Points randomPoints(std::size_t count, std::uint64_t seed) {
  math::Stream random(seed, 3);
  Points points;
  for (std::size_t i = 0; i < count; ++i) {
    points.add((random.nextDouble() - 0.5) * 2.0e6, (random.nextDouble() - 0.5) * 2.0e6, random.nextDouble() * 128.0);
  }
  return points;
}

std::vector<std::size_t> shuffledOrder(std::size_t count, std::uint64_t seed) {
  std::vector<std::size_t> order(count);
  for (std::size_t i = 0; i < count; ++i) {
    order[i] = i;
  }
  math::Stream random(seed, 9);
  for (std::size_t i = count; i > 1; --i) {
    std::size_t const j = random.below(static_cast<std::uint64_t>(i));
    std::swap(order[i - 1], order[j]);
  }
  return order;
}

} // namespace

// --- the terrain, against the hand-written formulas ---

TEST_CASE("evaluate_the_terrain_graph_gives_the_bits_of_the_hand_written_formulas") {
  WatchAssertions watch;
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = terrainPoints();
  REQUIRE(points.size() == 12 * 12 * 5);
  for (std::uint32_t const seed : {0u, 1337u, 0xFFFFFFF0u}) {
    CAPTURE(seed);
    std::vector<float> const height = run(program, 0, points, seed);
    std::vector<float> const cave = run(program, 1, points, seed);
    std::size_t different = 0;
    for (std::size_t i = 0; i < points.size(); ++i) {
      different += same(height[i], terrainHeight(points.x[i], points.y[i], seed)) ? 0 : 1;
      different += same(cave[i], terrainCave(points.x[i], points.y[i], points.z[i], seed)) ? 0 : 1;
    }
    CHECK(different == 0);
  }
  CHECK(evaluateFailures == 0);
}

TEST_CASE("evaluate_the_terrain_graph_at_ten_thousand_random_places") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = randomPoints(10'000, 0x5eed);
  std::vector<float> const height = run(program, 0, points, 1337u);
  std::vector<float> const cave = run(program, 1, points, 1337u);
  std::size_t different = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    different += same(height[i], terrainHeight(points.x[i], points.y[i], 1337u)) ? 0 : 1;
    different += same(cave[i], terrainCave(points.x[i], points.y[i], points.z[i], 1337u)) ? 0 : 1;
  }
  CHECK(different == 0);
  // The fields are not constant (a graph that returned zeros would match a reference that is broken in the same way): they span the terrain's range.
  CHECK(*std::min_element(height.begin(), height.end()) < 20.0f);
  CHECK(*std::max_element(height.begin(), height.end()) > 90.0f);
  CHECK(*std::min_element(cave.begin(), cave.end()) < -0.3f);
  CHECK(*std::max_element(cave.begin(), cave.end()) > 0.3f);
}

TEST_CASE("evaluate_the_terrain_hash_is_the_pinned_one") {
  // A golden over the bits of both fields at the places and seeds of the fixture (canonical floats). A change needs a stated reason, as every golden
  // does; the same value is held by `FmaTests`, where this file is compiled a second time with -mfma -O2, and a build that may fuse gives another
  // (the control `gen_evaluator_that_may_fuse_gives_other_hashes`).
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  std::uint64_t const hash = gen_test::terrainHash([&program](std::size_t entry, std::uint32_t seed, Points const &points) { return run(program, entry, points, seed); });
  CHECK(hash == gen_test::terrainGoldenHash);
}

TEST_CASE("evaluate_the_pinned_hash_is_the_hash_of_the_hand_written_formulas") {
  // So that the golden is the generator's own bits and not only this evaluator's: the formulas of spike S3 give it too, with no graph in between.
  std::uint64_t const hash = gen_test::terrainHash([](std::size_t entry, std::uint32_t seed, Points const &points) {
    std::vector<float> fields(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
      fields[i] = entry == 0 ? terrainHeight(points.x[i], points.y[i], seed) : terrainCave(points.x[i], points.y[i], points.z[i], seed);
    }
    return fields;
  });
  CHECK(hash == gen_test::terrainGoldenHash);
}

// --- batches: size, order and the lanes beside a lane change nothing ---

TEST_CASE("evaluate_gives_the_same_bits_in_batches_of_any_size") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = randomPoints(1000, 77);
  for (std::size_t entry = 0; entry < 2; ++entry) {
    CAPTURE(entry);
    std::vector<float> const alone = runInBatches(program, entry, points, 1337u, 1);
    for (std::size_t const size : {2u, 3u, 7u, 8u, 9u, 31u, 32u, 33u, 63u, 64u, 65u, 255u, 1000u, 4096u}) {
      CAPTURE(size);
      std::vector<float> const batched = runInBatches(program, entry, points, 1337u, size);
      std::size_t different = 0;
      for (std::size_t i = 0; i < points.size(); ++i) {
        different += same(alone[i], batched[i]) ? 0 : 1;
      }
      CHECK(different == 0);
    }
  }
}

TEST_CASE("evaluate_gives_the_same_bits_in_any_order_of_the_lanes") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = randomPoints(1000, 78);
  for (std::uint64_t const seed : {1u, 2u, 3u}) {
    std::vector<std::size_t> const order = shuffledOrder(points.size(), seed);
    Points shuffled;
    for (std::size_t const index : order) {
      shuffled.add(points.x[index], points.y[index], points.z[index]);
    }
    for (std::size_t entry = 0; entry < 2; ++entry) {
      std::vector<float> const straight = run(program, entry, points, 1337u);
      std::vector<float> const permuted = run(program, entry, shuffled, 1337u);
      std::size_t different = 0;
      for (std::size_t i = 0; i < order.size(); ++i) {
        different += same(permuted[i], straight[order[i]]) ? 0 : 1;
      }
      CHECK(different == 0);
    }
  }
}

TEST_CASE("evaluate_a_lane_does_not_depend_on_its_neighbours") {
  // The same point with a hostile neighbour on each side (NaN, infinity, a billion) gives the same bits as the point alone.
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  double const probes[][3] = {{12.5, -300.25, 40.0}, {-1.0e9, 1.0e9, 3.0}, {0.0, 0.0, 0.0}};
  for (auto const &probe : probes) {
    Points alone;
    alone.add(probe[0], probe[1], probe[2]);
    Points crowded;
    crowded.add(notANumber, infinity, -infinity);
    crowded.add(1.0e300, -1.0e300, notANumber);
    crowded.add(probe[0], probe[1], probe[2]);
    crowded.add(-infinity, notANumber, 1.0e9);
    for (std::size_t entry = 0; entry < 2; ++entry) {
      CHECK(same(run(program, entry, alone, 5u)[0], run(program, entry, crowded, 5u)[2]));
    }
  }
}

TEST_CASE("evaluate_gives_the_same_bits_at_any_number_of_workers") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = randomPoints(20'000, 79);
  std::vector<float> const reference = run(program, 0, points, 1337u);
  math::Hasher64 expected;
  for (float const value : reference) {
    expected.addFloat(value);
  }
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    jobs::JobSystem pool(workers);
    std::vector<float> out(points.size());
    constexpr std::size_t grain = 512;
    pool.parallelFor(points.size(), grain, [&](std::size_t first, std::size_t last) noexcept {
      // Each piece uses its own thread's scratch arena (the default) and writes its own range of the output.
      gen::evaluate(program, 0, batchOf(points, first, last - first, 1337u), std::span<float>(out.data() + first, last - first));
    });
    math::Hasher64 hasher;
    for (float const value : out) {
      hasher.addFloat(value);
    }
    CHECK(hasher.digest() == expected.digest());
  }
}

// --- every op of the table, against a scalar reference ---

namespace {

/** What one op is held to: a graph with the op in it and the float that each point must give. */
struct OpCase {
  GraphFile graph;
  std::function<float(double, double, double, std::uint32_t)> reference;
};

/** `a`, `b` and `c` are the point's x, y and z as fields. */
void addFields(GraphFile &graph) {
  graph.nodes.push_back(node("px", "position.x"));
  graph.nodes.push_back(node("py", "position.y"));
  graph.nodes.push_back(node("pz", "position.z"));
  graph.nodes.push_back(node("a", "f64.to_f32", {{"in", "px"}}));
  graph.nodes.push_back(node("b", "f64.to_f32", {{"in", "py"}}));
  graph.nodes.push_back(node("c", "f64.to_f32", {{"in", "pz"}}));
}

OpCase positionCase(char const *op, int axis) {
  OpCase result;
  addFields(result.graph);
  result.graph.nodes.push_back(node("p", op));
  result.graph.nodes.push_back(node("out", "f64.to_f32", {{"in", "p"}}));
  result.reference = [axis](double x, double y, double z, std::uint32_t) { return static_cast<float>(axis == 0 ? x : axis == 1 ? y : z); };
  return result;
}

OpCase domainCase(char const *op, std::map<std::string, double> params, bool two, std::function<double(double, double)> function) {
  OpCase result;
  addFields(result.graph);
  std::map<std::string, std::string> inputs;
  if (two) {
    inputs = {{"a", "px"}, {"b", "py"}};
  } else {
    // Not register 0 of the culled program, which is where an unset input points (only the nodes the output needs are kept, in order: a graph that read
    // just `py` would have it first): the program is `px`, `py`, their sum, the op, so an op that read port 1 or 2 by mistake would see `px`, not the sum.
    result.graph.nodes.push_back(node("sum", "f64.add", {{"a", "px"}, {"b", "py"}}));
    inputs = {{"in", "sum"}};
  }
  result.graph.nodes.push_back(node("d", op, inputs, std::move(params)));
  result.graph.nodes.push_back(node("out", "f64.to_f32", {{"in", "d"}}));
  result.reference = [function, two](double x, double y, double, std::uint32_t) { return static_cast<float>(two ? function(x, y) : function(x + y, 0.0)); };
  return result;
}

OpCase noiseCase(char const *op, std::map<std::string, double> params, std::function<float(double, double, double, std::uint32_t)> function) {
  OpCase result;
  addFields(result.graph);
  std::string const name = op;
  bool const threeD = name == "noise.gradient3" || name == "noise.fractal3" || name == "noise.ridged3";
  std::map<std::string, std::string> inputs = {{"x", "px"}, {"y", "py"}};
  if (threeD) {
    inputs["z"] = "pz";
  }
  result.graph.nodes.push_back(node("out", op, inputs, std::move(params)));
  result.reference = std::move(function);
  return result;
}

OpCase fieldCase(char const *op, std::map<std::string, double> params, int ports, std::function<float(float, float, float)> function) {
  OpCase result;
  addFields(result.graph);
  std::map<std::string, std::string> inputs;
  if (ports == 1) {
    inputs = {{"in", "a"}};
  } else if (ports == 2) {
    inputs = {{"a", "a"}, {"b", "b"}};
  } else if (ports == 3) {
    inputs = {{"a", "a"}, {"b", "b"}, {"t", "c"}};
  }
  result.graph.nodes.push_back(node("out", op, inputs, std::move(params)));
  result.reference = [function](double x, double y, double z, std::uint32_t) { return function(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)); };
  return result;
}

/** One case for each op of the table, with parameters that are not the defaults (a seed, a different edge) so that a mixed-up parameter shows. */
std::map<std::string, OpCase> opCases() {
  std::map<std::string, OpCase> cases;
  cases["position.x"] = positionCase("position.x", 0);
  cases["position.y"] = positionCase("position.y", 1);
  cases["position.z"] = positionCase("position.z", 2);
  cases["f64.scale"] = domainCase("f64.scale", {{"by", 0.37}}, false, [](double x, double) { return x * 0.37; });
  cases["f64.offset"] = domainCase("f64.offset", {{"by", -123.456}}, false, [](double x, double) { return x + -123.456; });
  cases["f64.add"] = domainCase("f64.add", {}, true, [](double x, double y) { return x + y; });
  cases["f64.mul"] = domainCase("f64.mul", {}, true, [](double x, double y) { return x * y; });
  {
    OpCase toFloat;
    addFields(toFloat.graph);
    toFloat.graph.nodes.push_back(node("out", "f64.to_f32", {{"in", "pz"}}));
    toFloat.reference = [](double, double, double z, std::uint32_t) { return static_cast<float>(z); };
    cases["f64.to_f32"] = std::move(toFloat);
  }
  cases["noise.gradient2"] = noiseCase("noise.gradient2", {{"seed", 5}}, [](double x, double y, double, std::uint32_t seed) { return math::noise::gradient(x, y, seed + 5u); });
  cases["noise.gradient3"] = noiseCase("noise.gradient3", {{"seed", 6}}, [](double x, double y, double z, std::uint32_t seed) { return math::noise::gradient(x, y, z, seed + 6u); });
  cases["noise.fractal2"] = noiseCase("noise.fractal2", {{"octaves", 3}, {"seed", 7}}, [](double x, double y, double, std::uint32_t seed) { return math::noise::fractal(x, y, 3, seed + 7u); });
  cases["noise.ridged2"] = noiseCase("noise.ridged2", {{"octaves", 5}, {"seed", 8}}, [](double x, double y, double, std::uint32_t seed) { return math::noise::ridged(x, y, 5, seed + 8u); });
  cases["noise.fractal3"] = noiseCase("noise.fractal3", {{"octaves", 3}, {"seed", 9}}, [](double x, double y, double z, std::uint32_t seed) { return math::noise::fractal(x, y, z, 3, seed + 9u); });
  cases["noise.ridged3"] = noiseCase("noise.ridged3", {{"octaves", 5}, {"seed", 10}}, [](double x, double y, double z, std::uint32_t seed) { return math::noise::ridged(x, y, z, 5, seed + 10u); });
  {
    OpCase constant;
    addFields(constant.graph);
    constant.graph.nodes.push_back(node("out", "f32.const", {}, {{"value", 0.1}}));
    constant.reference = [](double, double, double, std::uint32_t) { return 0.1f; };
    cases["f32.const"] = std::move(constant);
  }
  cases["f32.add"] = fieldCase("f32.add", {}, 2, [](float a, float b, float) { return a + b; });
  cases["f32.sub"] = fieldCase("f32.sub", {}, 2, [](float a, float b, float) { return a - b; });
  cases["f32.mul"] = fieldCase("f32.mul", {}, 2, [](float a, float b, float) { return a * b; });
  cases["f32.div"] = fieldCase("f32.div", {}, 2, [](float a, float b, float) { return a / b; });
  cases["f32.min"] = fieldCase("f32.min", {}, 2, [](float a, float b, float) { return (math::min)(a, b); });
  cases["f32.max"] = fieldCase("f32.max", {}, 2, [](float a, float b, float) { return (math::max)(a, b); });
  cases["f32.abs"] = fieldCase("f32.abs", {}, 1, [](float a, float, float) { return std::fabs(a); });
  cases["f32.neg"] = fieldCase("f32.neg", {}, 1, [](float a, float, float) { return -a; });
  cases["f32.clamp"] = fieldCase("f32.clamp", {{"lo", -2.5}, {"hi", 7.0}}, 1, [](float a, float, float) { return math::clamp(a, -2.5f, 7.0f); });
  cases["f32.mix"] = fieldCase("f32.mix", {}, 3, [](float a, float b, float t) { return math::mix(a, b, t); });
  cases["f32.smoothstep"] = fieldCase("f32.smoothstep", {{"edge0", -1.0}, {"edge1", 3.0}}, 1, [](float a, float, float) { return math::smoothstep(-1.0f, 3.0f, a); });
  cases["f32.smootherstep"] = fieldCase("f32.smootherstep", {}, 1, [](float a, float, float) { return math::smootherStep(a); });
  cases["f32.pow"] = fieldCase("f32.pow", {}, 2, [](float a, float b, float) { return math::pow(a, b); });
  cases["f32.exp"] = fieldCase("f32.exp", {}, 1, [](float a, float, float) { return math::exp(a); });
  cases["f32.log"] = fieldCase("f32.log", {}, 1, [](float a, float, float) { return math::log(a); });
  return cases;
}

/** Values that break careless arithmetic, in every coordinate. */
Points hostilePoints() {
  Points points;
  double const values[] = {0.0,   -0.0, 1.0,    -1.0,  0.5,  2.75, -3.125, 1.0e-30, -1.0e-30, 1.0e10, -1.0e10,
                           3.0e38, -3.0e38, 1.0e300, -1.0e300, infinity, -infinity, notANumber};
  double const heights[] = {0.0, 1.5, -2.0, infinity, notANumber};
  for (double const x : values) {
    for (double const y : values) {
      for (double const z : heights) {
        points.add(x, y, z);
      }
    }
  }
  return points;
}

} // namespace

TEST_CASE("evaluate_every_op_of_the_table_has_a_reference_case") {
  std::map<std::string, OpCase> const cases = opCases();
  std::set<std::string> const covered = [&cases] {
    std::set<std::string> names;
    for (auto const &[name, unused] : cases) {
      names.insert(name);
    }
    return names;
  }();
  std::set<std::string> all;
  for (gen::OpInfo const &op : gen::ops()) {
    all.insert(std::string(op.name));
  }
  // A new op without a case here fails this test (and an op that was taken out leaves a case with nothing to hold).
  CHECK(covered == all);
}

TEST_CASE("evaluate_every_op_gives_the_bits_of_its_scalar_reference_at_hostile_points") {
  WatchAssertions watch;
  std::map<std::string, OpCase> const cases = opCases();
  Points const points = hostilePoints();
  REQUIRE(points.size() == 18 * 18 * 5);
  for (auto const &[name, opCase] : cases) {
    CAPTURE(name);
    Program const program = compiled(opCase.graph, {"out"});
    for (std::uint32_t const seed : {0u, 1337u, 0xFFFFFFFEu}) {
      CAPTURE(seed);
      std::vector<float> const result = run(program, 0, points, seed);
      std::size_t different = 0;
      std::size_t first = 0;
      for (std::size_t i = 0; i < points.size(); ++i) {
        if (!same(result[i], opCase.reference(points.x[i], points.y[i], points.z[i], seed))) {
          first = different == 0 ? i : first;
          ++different;
        }
      }
      CHECK_MESSAGE(different == 0, "the first at (" << points.x[first] << ", " << points.y[first] << ", " << points.z[first] << ")");
    }
  }
  CHECK(evaluateFailures == 0);
}

TEST_CASE("evaluate_every_op_gives_the_bits_of_its_scalar_reference_at_ordinary_points") {
  // The same at places that are not hostile, so that a case that is NaN at every hostile point cannot pass by being NaN on both sides.
  std::map<std::string, OpCase> const cases = opCases();
  Points const points = randomPoints(2000, 91);
  for (auto const &[name, opCase] : cases) {
    CAPTURE(name);
    Program const program = compiled(opCase.graph, {"out"});
    std::vector<float> const result = run(program, 0, points, 42u);
    std::size_t different = 0;
    std::size_t finite = 0;
    for (std::size_t i = 0; i < points.size(); ++i) {
      different += same(result[i], opCase.reference(points.x[i], points.y[i], points.z[i], 42u)) ? 0 : 1;
      finite += std::isfinite(result[i]) ? 1 : 0;
    }
    CHECK(different == 0);
    // (`f32.log` of a negative number is NaN, `f32.pow` of a base up to a million to an exponent up to a million is infinite or zero or NaN, and `f32.exp`
    // overflows above 88: about a quarter to a half of the points are finite there, all of them elsewhere. Enough to show it is not NaN against NaN.)
    CHECK(finite > 300);
  }
}

// --- parameters ---

TEST_CASE("evaluate_a_float_parameter_is_the_documents_double_rounded_once") {
  Points points;
  points.add(0.0, 0.0, 0.0);
  points.add(1.0, 2.0, 3.0);
  struct Case {
    double value;
    float expected;
  };
  Case const cases[] = {
      {0.1, 0.1f},
      {44.0, 44.0f},
      {-0.1, -0.1f},
      {16777217.0, 16777216.0f},                // 2^24 + 1 is half way between two floats: to the even one
      {1.0000000596046448, 1.0f},               // 1 + 2^-24, the midpoint above 1: to the even one
      {1.0000001788139343, 1.00000024f},        // 1 + 3 * 2^-24, the midpoint below the next float: to the even one
      {1.0e30, 1.0e30f},
      {-1.0e30, -1.0e30f},
      {0.0, 0.0f},
  };
  for (Case const &c : cases) {
    CAPTURE(c.value);
    GraphFile graph;
    graph.nodes.push_back(node("out", "f32.const", {}, {{"value", c.value}}));
    Program const program = compiled(graph, {"out"});
    std::vector<float> const result = run(program, 0, points, 0u);
    CHECK(bitsOf(result[0]) == bitsOf(c.expected));
    CHECK(bitsOf(result[1]) == bitsOf(c.expected));
  }
}

TEST_CASE("evaluate_a_noise_seed_is_added_to_the_worlds_with_wrapping") {
  Points points = randomPoints(200, 55);
  GraphFile graph;
  graph.nodes.push_back(node("px", "position.x"));
  graph.nodes.push_back(node("py", "position.y"));
  graph.nodes.push_back(node("out", "noise.gradient2", {{"x", "px"}, {"y", "py"}}, {{"seed", 4294967295.0}}));
  Program const program = compiled(graph, {"out"});
  // 2 + 4294967295 is 1 once it has wrapped, and the world's seed alone is the seed with the parameter left out.
  std::vector<float> const wrapped = run(program, 0, points, 2u);
  std::vector<float> const wraps = run(program, 0, points, 0xFFFFFFFFu);
  for (std::size_t i = 0; i < points.size(); ++i) {
    CHECK(same(wrapped[i], math::noise::gradient(points.x[i], points.y[i], 1u)));
    CHECK(same(wraps[i], math::noise::gradient(points.x[i], points.y[i], 0xFFFFFFFEu)));
  }
  graph.nodes[2].params.clear();
  Program const plain = compiled(graph, {"out"});
  std::vector<float> const unshifted = run(plain, 0, points, 9u);
  for (std::size_t i = 0; i < points.size(); ++i) {
    CHECK(same(unshifted[i], math::noise::gradient(points.x[i], points.y[i], 9u)));
  }
}

TEST_CASE("evaluate_the_default_octaves_are_four") {
  Points const points = randomPoints(100, 56);
  GraphFile graph;
  graph.nodes.push_back(node("px", "position.x"));
  graph.nodes.push_back(node("py", "position.y"));
  graph.nodes.push_back(node("out", "noise.fractal2", {{"x", "px"}, {"y", "py"}}));
  Program const program = compiled(graph, {"out"});
  std::vector<float> const result = run(program, 0, points, 3u);
  for (std::size_t i = 0; i < points.size(); ++i) {
    CHECK(same(result[i], math::noise::fractal(points.x[i], points.y[i], 4, 3u)));
  }
}

// --- what evaluating allocates ---

TEST_CASE("evaluate_gives_back_the_scratch_it_took_and_allocates_nothing_after_the_first_run") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = randomPoints(1000, 57);
  std::vector<float> out(points.size());

  // The thread's own scratch arena goes back to where it was.
  std::size_t const used = memory::threadScratch().usedBytes();
  gen::evaluate(program, 0, batchOf(points, 0, points.size(), 1u), out);
  CHECK(memory::threadScratch().usedBytes() == used);

  // An arena of our own over a resource that counts: the first run asks for blocks, the second asks for none, and nothing is held between runs.
  support::CountingResource upstream;
  memory::ArenaOptions options;
  options.upstream = &upstream;
  memory::Arena arena(options);
  gen::evaluate(program, 0, batchOf(points, 0, points.size(), 1u), out, arena);
  CHECK(arena.usedBytes() == 0);
  std::uint64_t const after = upstream.allocations.load();
  CHECK(after > 0);
  gen::evaluate(program, 1, batchOf(points, 0, points.size(), 1u), out, arena);
  gen::evaluate(program, 0, batchOf(points, 0, points.size(), 1u), out, arena);
  CHECK(arena.usedBytes() == 0);
  CHECK(upstream.allocations.load() == after);
}

TEST_CASE("evaluate_writes_nothing_past_the_end_of_a_register_in_any_op") {
  // A block of 1 byte makes every request that follows get a block of its own: the bytes asked for and, after them, the alignment asked for as slack that
  // nobody was given. A loop that runs one lane too far writes into that slack, and the canary there is changed. (The poison that a Debug arena writes
  // over what it gives back would hide it, so it is off.)
  constexpr std::size_t count = 50; // a register of 50 floats or doubles is not the size of the table of pointers, so the blocks can be told apart
  constexpr std::size_t slack = 32;  // the alignment evaluate asks for a register with
  Points const points = randomPoints(count, 7);
  std::size_t tested = 0;
  for (auto const &[name, opCase] : opCases()) {
    CAPTURE(name);
    Program const program = compiled(opCase.graph, {"out"});
    std::size_t expected = 0;
    for (gen::Step const &step : program.entries[0].steps) {
      expected += gen::ops()[step.op].axis == gen::PointAxis::None ? 1 : 0;
    }
    support::CanaryResource upstream;
    memory::ArenaOptions options;
    options.blockBytes = 1;
    options.upstream = &upstream;
    options.poisonFreed = false;
    memory::Arena arena(options);
    std::vector<float> out(count);
    gen::evaluate(program, 0, batchOf(points, 0, count, 5u), out, arena);
    std::size_t registers = 0;
    bool intact = true;
    for (support::CanaryResource::Block const &block : upstream.blocks) {
      if (block.size != count * sizeof(float) + slack && block.size != count * sizeof(double) + slack) {
        continue; // the table of pointers
      }
      ++registers;
      intact = intact && support::CanaryResource::tailIntact(block, slack);
    }
    CHECK(registers == expected);
    CHECK(intact);
    ++tested;
  }
  CHECK(tested == gen::ops().size());
}

TEST_CASE("evaluate_a_large_batch_is_the_same_as_small_ones") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points const points = randomPoints(100'000, 58);
  std::vector<float> const large = run(program, 0, points, 1337u);
  std::vector<float> const small = runInBatches(program, 0, points, 1337u, 997);
  std::size_t different = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    different += same(large[i], small[i]) ? 0 : 1;
  }
  CHECK(different == 0);
}

TEST_CASE("evaluate_an_empty_batch_does_nothing") {
  Program const program = compiled(gen_test::terrainGraph(), {"height"});
  support::CountingResource upstream;
  memory::ArenaOptions options;
  options.upstream = &upstream;
  memory::Arena arena(options);
  Batch batch;
  std::vector<float> out;
  gen::evaluate(program, 0, batch, out, arena);
  CHECK(upstream.allocations.load() == 0);
  CHECK(arena.usedBytes() == 0);
}

TEST_CASE("evaluate_refuses_a_wrong_sized_output_and_leaves_it_as_it_was") {
  WatchAssertions watch;
  Program const program = compiled(gen_test::terrainGraph(), {"height"});
  Points const points = randomPoints(10, 59);
  std::vector<float> out(9, -7.0f);
  gen::evaluate(program, 0, batchOf(points, 0, 10, 1u), out);
  for (float const value : out) {
    CHECK(bitsOf(value) == bitsOf(-7.0f));
  }
  std::vector<float> longer(11, -7.0f);
  gen::evaluate(program, 0, batchOf(points, 0, 10, 1u), longer);
  for (float const value : longer) {
    CHECK(bitsOf(value) == bitsOf(-7.0f));
  }
  // An entry that the program does not have: the first one past the last (the edge of the guard), and one far beyond it.
  for (std::size_t const missing : {program.entries.size(), program.entries.size() + 4}) {
    CAPTURE(missing);
    std::vector<float> exact(10, -7.0f);
    gen::evaluate(program, missing, batchOf(points, 0, 10, 1u), exact);
    for (float const value : exact) {
      CHECK(bitsOf(value) == bitsOf(-7.0f));
    }
  }
#ifndef NDEBUG
  // With assertions on, each of the four was an `ENGINE_ASSERT` that said so.
  CHECK(evaluateFailures == 4);
#endif
}

// --- the rule against fusing ---

TEST_CASE("evaluate_a_multiply_then_an_add_is_two_roundings_and_never_a_fused_one") {
  // There is no multiply-add op on purpose (the order of association and the roundings are the graph's own). So `a * b + c` as three nodes must be
  // `(a * b) + c` with the product rounded, which differs from a fused multiply-add on a good share of random inputs: the control that shows the
  // comparison can tell the two apart.
  GraphFile graph;
  graph.nodes.push_back(node("px", "position.x"));
  graph.nodes.push_back(node("py", "position.y"));
  graph.nodes.push_back(node("pz", "position.z"));
  graph.nodes.push_back(node("a", "f64.to_f32", {{"in", "px"}}));
  graph.nodes.push_back(node("b", "f64.to_f32", {{"in", "py"}}));
  graph.nodes.push_back(node("c", "f64.to_f32", {{"in", "pz"}}));
  graph.nodes.push_back(node("product", "f32.mul", {{"a", "a"}, {"b", "b"}}));
  graph.nodes.push_back(node("out", "f32.add", {{"a", "product"}, {"b", "c"}}));
  Program const program = compiled(graph, {"out"});
  math::Stream random(0xfeed, 5);
  Points points;
  for (int i = 0; i < 20'000; ++i) {
    points.add(static_cast<double>(random.nextFloat() * 4.0f - 2.0f), static_cast<double>(random.nextFloat() * 4.0f - 2.0f), static_cast<double>(random.nextFloat() * 4.0f - 2.0f));
  }
  std::vector<float> const result = run(program, 0, points, 0u);
  std::size_t unfused = 0;
  std::size_t fusedDiffers = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    float const a = static_cast<float>(points.x[i]);
    float const b = static_cast<float>(points.y[i]);
    float const c = static_cast<float>(points.z[i]);
    volatile float product = a * b;
    unfused += same(result[i], product + c) ? 0 : 1;
    fusedDiffers += same(result[i], std::fma(a, b, c)) ? 0 : 1;
  }
  CHECK(unfused == 0);
  CHECK(fusedDiffers > 500);
}
