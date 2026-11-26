// The generation graph's document, op table and compiler (Docs/adr/014-generation-graph.md, sections A and D). What matters is that no graph, however
// wrong, reaches an `ENGINE_CHECK` or makes a program that is not what the document says, that each refusal names its node and its field, and that the
// limits hold at their edges.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Ops.hpp"
#include "Gen/Program.hpp"
#include "Math/Random.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Registry.hpp"
#include "Support/GenFixtures.hpp"

namespace {

using gen::Diagnostics;
using gen::GraphFile;
using gen::Limits;
using gen::Node;
using gen::Program;
using gen_test::node;

constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

int failures = 0;
void countFailure(assertion::Failure const &) { ++failures; }

/** For a test that says no `ENGINE_CHECK` fires: the failures are counted instead of stopping the program, from zero. */
struct CountChecks {
  CountChecks() { failures = 0; }
  assertion::ScopedHandler handler{&countFailure};
};

std::vector<std::string> outputs(std::initializer_list<char const *> names) { return std::vector<std::string>(names.begin(), names.end()); }

std::expected<Program, Diagnostics> compileOf(GraphFile const &graph, std::vector<std::string> const &names, Limits const &limits = {}) {
  return gen::compile(graph, names, limits);
}

/** The problems of a refusal, or nothing for a program: safe to put in a message that is evaluated whether or not the check passes (`-s`). */
std::string whyNot(std::expected<Program, Diagnostics> const &result) { return result.has_value() ? std::string() : result.error().text(); }

/** The text of every problem, for a test that looks for a sentence. */
std::string problemsOf(GraphFile const &graph, std::vector<std::string> const &names = {}, Limits const &limits = {}) {
  auto const result = compileOf(graph, names, limits);
  REQUIRE_MESSAGE(!result.has_value(), "the graph was accepted");
  return result.error().text();
}

bool contains(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

/** A chain: a constant, then `length - 1` negations, each of the one before. `length` nodes in all, the last named `end`. */
GraphFile chain(std::size_t length) {
  GraphFile graph;
  graph.nodes.push_back(node(length == 1 ? "end" : "n0", "f32.const", {}, {{"value", 1.0}}));
  for (std::size_t i = 1; i < length; ++i) {
    graph.nodes.push_back(node(i + 1 == length ? "end" : "n" + std::to_string(i), "f32.neg", {{"in", "n" + std::to_string(i - 1)}}));
  }
  return graph;
}

bool validUtf8(std::string const &text) {
  std::size_t i = 0;
  while (i < text.size()) {
    unsigned char const lead = static_cast<unsigned char>(text[i]);
    std::size_t const length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 0;
    if (length == 0 || i + length > text.size()) {
      return false;
    }
    for (std::size_t k = 1; k < length; ++k) {
      if ((static_cast<unsigned char>(text[i + k]) & 0xC0u) != 0x80u) {
        return false;
      }
    }
    i += length;
  }
  return true;
}

} // namespace

// --- the op table ---

TEST_CASE("the_op_table_is_pinned_as_text") {
  // What a person reads to know what to write, and what a change to an op must show up in. A new op or a new range is a stated change of this text.
  std::string const expected =
      "position.x -> F64 () {} cost 1\n"
      "position.y -> F64 () {} cost 1\n"
      "position.z -> F64 () {} cost 1\n"
      "f64.scale -> F64 (in: F64) {by required in [-1e+15, 1e+15]} cost 1\n"
      "f64.offset -> F64 (in: F64) {by required in [-1e+15, 1e+15]} cost 1\n"
      "f64.add -> F64 (a: F64, b: F64) {} cost 1\n"
      "f64.mul -> F64 (a: F64, b: F64) {} cost 1\n"
      "f64.to_f32 -> F32 (in: F64) {} cost 1\n"
      "noise.gradient2 -> F32 (x: F64, y: F64) {seed = 0 in [0, 4294967295] whole} cost 20\n"
      "noise.gradient3 -> F32 (x: F64, y: F64, z: F64) {seed = 0 in [0, 4294967295] whole} cost 40\n"
      "noise.fractal2 -> F32 (x: F64, y: F64) {octaves = 4 in [1, 16] whole, seed = 0 in [0, 4294967295] whole} cost 2 + 22 for each octave\n"
      "noise.ridged2 -> F32 (x: F64, y: F64) {octaves = 4 in [1, 16] whole, seed = 0 in [0, 4294967295] whole} cost 2 + 24 for each octave\n"
      "noise.fractal3 -> F32 (x: F64, y: F64, z: F64) {octaves = 4 in [1, 16] whole, seed = 0 in [0, 4294967295] whole} cost 2 + 44 for each octave\n"
      "noise.ridged3 -> F32 (x: F64, y: F64, z: F64) {octaves = 4 in [1, 16] whole, seed = 0 in [0, 4294967295] whole} cost 2 + 48 for each octave\n"
      "f32.const -> F32 () {value required in [-1e+30, 1e+30]} cost 1\n"
      "f32.add -> F32 (a: F32, b: F32) {} cost 1\n"
      "f32.sub -> F32 (a: F32, b: F32) {} cost 1\n"
      "f32.mul -> F32 (a: F32, b: F32) {} cost 1\n"
      "f32.div -> F32 (a: F32, b: F32) {} cost 4\n"
      "f32.min -> F32 (a: F32, b: F32) {} cost 1\n"
      "f32.max -> F32 (a: F32, b: F32) {} cost 1\n"
      "f32.abs -> F32 (in: F32) {} cost 1\n"
      "f32.neg -> F32 (in: F32) {} cost 1\n"
      "f32.clamp -> F32 (in: F32) {lo required in [-1e+30, 1e+30], hi required in [-1e+30, 1e+30]} cost 2\n"
      "f32.mix -> F32 (a: F32, b: F32, t: F32) {} cost 3\n"
      "f32.smoothstep -> F32 (in: F32) {edge0 required in [-1e+30, 1e+30], edge1 required in [-1e+30, 1e+30]} cost 6\n"
      "f32.smootherstep -> F32 (in: F32) {} cost 5\n"
      "f32.pow -> F32 (a: F32, b: F32) {} cost 60\n"
      "f32.exp -> F32 (in: F32) {} cost 40\n"
      "f32.log -> F32 (in: F32) {} cost 40\n";
  CHECK(gen::describeOps() == expected);
}

TEST_CASE("every_op_of_the_table_is_well_formed") {
  std::set<std::string_view> names;
  for (gen::OpInfo const &op : gen::ops()) {
    CAPTURE(op.name);
    CHECK(names.insert(op.name).second);
    CHECK(op.ports.size() <= gen::maxPorts);
    CHECK(op.params.size() <= gen::maxParams);
    // An op runs through its function, except the three that give a coordinate of the point, which the evaluator reads in place.
    CHECK((op.evaluate == nullptr) == (op.axis != gen::PointAxis::None));
    if (op.axis != gen::PointAxis::None) {
      CHECK(op.ports.empty());
      CHECK(op.params.empty());
      CHECK(op.result == gen::ValueType::F64);
    }
    CHECK(gen::findOp(op.name) == &op);
    CHECK(&gen::ops()[gen::indexOf(op)] == &op);
    for (gen::ParamInfo const &param : op.params) {
      CAPTURE(param.name);
      CHECK(param.min <= param.max);
      if (!param.required) {
        CHECK(param.defaultValue >= param.min);
        CHECK(param.defaultValue <= param.max);
        if (param.integer) {
          CHECK(std::floor(param.defaultValue) == param.defaultValue);
        }
      }
    }
    // The op that has octaves is the op that has a cost for each of them, and the other way round.
    bool hasOctaves = false;
    for (gen::ParamInfo const &param : op.params) {
      hasOctaves = hasOctaves || param.name == "octaves";
    }
    CHECK((op.octaveCost != 0) == hasOctaves);
  }
  CHECK(gen::findOp("noise.simplex") == nullptr);
  CHECK(gen::findOp("") == nullptr);
}

TEST_CASE("the_cost_of_an_op_counts_its_octaves") {
  gen::OpInfo const &fractal = *gen::findOp("noise.fractal2");
  CHECK(gen::costOf(fractal, {1.0, 0.0}) == 2 + 22);
  CHECK(gen::costOf(fractal, {4.0, 0.0}) == 2 + 4 * 22);
  CHECK(gen::costOf(fractal, {16.0, 7.0}) == 2 + 16 * 22);
  CHECK(gen::costOf(*gen::findOp("noise.ridged2"), {3.0, 0.0}) == 2 + 3 * 24);
  // The 3D forms cost twice a 2D octave: the table's own units give a 3D gradient 40 against 20 (ADR 015).
  CHECK(gen::costOf(*gen::findOp("noise.fractal3"), {5.0, 0.0}) == 2 + 5 * 44);
  CHECK(gen::costOf(*gen::findOp("noise.ridged3"), {2.0, 9.0}) == 2 + 2 * 48);
  CHECK(gen::costOf(*gen::findOp("noise.gradient3"), {0.0}) == 40);
  CHECK(gen::costOf(*gen::findOp("f32.pow"), {}) == 60);
}

// --- the document ---

TEST_CASE("a_graph_is_a_described_value_that_round_trips_through_json") {
  serialization::TypeRegistry registry;
  REQUIRE(registry.add<GraphFile>());
  GraphFile const graph = gen_test::terrainGraph();
  auto const text = serialization::dumpJson(graph);
  REQUIRE(text.has_value());
  CHECK(text->find("\"$version\"") != std::string::npos);
  CHECK(text->find("\"noise.fractal2\"") != std::string::npos);
  GraphFile read;
  auto const report = serialization::loadJson(*text, read);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  REQUIRE(read.nodes.size() == graph.nodes.size());
  for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
    CAPTURE(i);
    CHECK(read.nodes[i].name == graph.nodes[i].name);
    CHECK(read.nodes[i].op == graph.nodes[i].op);
    CHECK(read.nodes[i].inputs == graph.nodes[i].inputs);
    CHECK(read.nodes[i].params == graph.nodes[i].params);
  }
  // The parameters that are decimals come back as the very same doubles (the writer gives the shortest text that reads back to the same bits).
  CHECK(read.nodes[9].params.at("edge0") == -0.1);
  CHECK(read.nodes[10].params.at("value") == 44.0);
  CHECK(read.nodes[3].params.at("by") == 1.0 / 256.0);
  CHECK(read.nodes[19].params.at("by") == 0.045);
}

TEST_CASE("a_float_parameter_of_the_terrain_graph_is_the_literal_it_replaces") {
  // A float parameter is the document's double rounded to float. For the values that spike S3's source writes as float literals that is the same
  // float as the literal (a decimal rounded twice can differ from one rounded once in rare cases: this is the check that these are not those).
  CHECK(static_cast<float>(-0.1) == -0.1f);
  CHECK(static_cast<float>(0.25) == 0.25f);
  CHECK(static_cast<float>(44.0) == 44.0f);
  CHECK(static_cast<float>(60.0) == 60.0f);
  CHECK(static_cast<float>(80.0) == 80.0f);
}

// --- compiling ---

TEST_CASE("a_valid_graph_compiles_to_steps_in_which_every_input_comes_before_its_user") {
  GraphFile const graph = gen_test::terrainGraph();
  auto const program = compileOf(graph, outputs({"height", "cave"}));
  REQUIRE_MESSAGE(program.has_value(), whyNot(program));
  REQUIRE(program->entries.size() == 2);
  CHECK(program->find("height") == 0);
  CHECK(program->find("cave") == 1);
  CHECK(program->find("nothing") == 2);
  for (gen::Entry const &entry : program->entries) {
    CAPTURE(entry.name);
    REQUIRE(!entry.steps.empty());
    for (std::size_t s = 0; s < entry.steps.size(); ++s) {
      gen::OpInfo const &op = gen::ops()[entry.steps[s].op];
      for (std::size_t p = 0; p < op.ports.size(); ++p) {
        CHECK(entry.steps[s].inputs[p] < s);
        // The type of the register an input reads is the type its port wants.
        CHECK(gen::ops()[entry.steps[entry.steps[s].inputs[p]].op].result == op.ports[p].type);
      }
    }
    CHECK(gen::ops()[entry.steps.back().op].result == gen::ValueType::F32);
  }
  // `height` needs 17 of the 22 nodes and `cave` 7 (the three coordinates, their three scalings and the noise: it shares only x and y with the height).
  CHECK(program->entries[0].steps.size() == 17);
  CHECK(program->entries[1].steps.size() == 7);
  // The cost: three noise calls of 2 + 4 octaves each and the arithmetic. (height: fractal 90, ridged 98, smoothstep 6, 3 consts, 5 muls and adds, the
  // four scalings and the 3 coordinates; cave: gradient3 40, three scalings and three coordinates.)
  CHECK(program->entries[1].cost == 40 + 3 + 3);
}

TEST_CASE("the_parameters_of_a_step_are_in_the_ops_order_with_the_defaults_applied") {
  GraphFile graph;
  graph.nodes.push_back(node("x", "position.x"));
  graph.nodes.push_back(node("y", "position.y"));
  graph.nodes.push_back(node("n", "noise.fractal2", {{"x", "x"}, {"y", "y"}}, {{"seed", 9}}));
  auto const program = compileOf(graph, outputs({"n"}));
  REQUIRE_MESSAGE(program.has_value(), whyNot(program));
  gen::Step const &step = program->entries[0].steps.back();
  CHECK(step.params[0] == 4.0); // octaves: the default
  CHECK(step.params[1] == 9.0); // seed: given
}

TEST_CASE("a_node_that_no_output_reaches_is_checked_and_left_out") {
  GraphFile graph = gen_test::terrainGraph();
  auto const before = compileOf(graph, outputs({"cave"}));
  REQUIRE(before.has_value());
  CHECK(before->entries[0].steps.size() == 7);
  graph.nodes.push_back(node("unused", "f32.neg", {{"in", "nothing"}}));
  CHECK(contains(problemsOf(graph, outputs({"cave"})), "there is no node named \"nothing\""));
  graph.nodes.back().inputs["in"] = "height";
  auto const after = compileOf(graph, outputs({"cave"}));
  REQUIRE(after.has_value());
  CHECK(after->entries[0].steps.size() == 7);
}

TEST_CASE("a_graph_with_no_outputs_is_still_checked") {
  CHECK(compileOf(gen_test::terrainGraph(), {}).has_value());
  GraphFile graph = gen_test::terrainGraph();
  graph.nodes[5].op = "noise.simplex";
  CHECK(contains(problemsOf(graph), "$.nodes[5] (\"continent\").op: there is no op called \"noise.simplex\""));
}

TEST_CASE("a_node_used_twice_is_one_step") {
  GraphFile graph;
  graph.nodes.push_back(node("one", "f32.const", {}, {{"value", 1.0}}));
  graph.nodes.push_back(node("sum", "f32.add", {{"a", "one"}, {"b", "one"}}));
  auto const program = compileOf(graph, outputs({"sum"}));
  REQUIRE(program.has_value());
  REQUIRE(program->entries[0].steps.size() == 2);
  CHECK(program->entries[0].steps[1].inputs[0] == 0);
  CHECK(program->entries[0].steps[1].inputs[1] == 0);
}

TEST_CASE("the_order_of_the_nodes_in_the_file_does_not_matter_for_what_runs") {
  // A name may point forward: the same graph with its nodes reversed compiles to the same steps (the order of the steps is by dependency, and the
  // result of each step is the same node).
  GraphFile forward = gen_test::terrainGraph();
  GraphFile backward;
  backward.nodes.assign(forward.nodes.rbegin(), forward.nodes.rend());
  auto const a = compileOf(forward, outputs({"height"}));
  auto const b = compileOf(backward, outputs({"height"}));
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  REQUIRE(a->entries[0].steps.size() == b->entries[0].steps.size());
  CHECK(a->entries[0].cost == b->entries[0].cost);
  // The multiset of ops is the same, and so are the parameters of each op.
  std::multiset<std::string> opsA;
  std::multiset<std::string> opsB;
  for (gen::Step const &step : a->entries[0].steps) {
    opsA.insert(std::string(gen::ops()[step.op].name) + std::to_string(step.params[0]) + "," + std::to_string(step.params[1]));
  }
  for (gen::Step const &step : b->entries[0].steps) {
    opsB.insert(std::string(gen::ops()[step.op].name) + std::to_string(step.params[0]) + "," + std::to_string(step.params[1]));
  }
  CHECK(opsA == opsB);
}

// --- every refusal, with its message ---

TEST_CASE("each_refusal_names_the_node_and_the_field") {
  struct Case {
    char const *what;
    void (*change)(GraphFile &);
    char const *message;
  };
  Case const cases[] = {
      {"an unknown op", [](GraphFile &g) { g.nodes[9].op = "f32.smooth"; }, "$.nodes[9] (\"rise\").op: there is no op called \"f32.smooth\""},
      {"a port that is not connected", [](GraphFile &g) { g.nodes[9].inputs.clear(); }, "$.nodes[9] (\"rise\").inputs.in: is not connected (f32.smoothstep wants a F32)"},
      {"a node that does not exist", [](GraphFile &g) { g.nodes[9].inputs["in"] = "continents"; }, "$.nodes[9] (\"rise\").inputs.in: there is no node named \"continents\""},
      {"a port the op does not have", [](GraphFile &g) { g.nodes[9].inputs["extra"] = "x"; }, "$.nodes[9] (\"rise\").inputs[\"extra\"]: f32.smoothstep has no such port"},
      {"a field into a domain port", [](GraphFile &g) { g.nodes[3].inputs["in"] = "continent"; }, "$.nodes[3] (\"cx\").inputs.in: \"continent\" gives F32 and the port wants F64"},
      {"a position into a field port", [](GraphFile &g) { g.nodes[9].inputs["in"] = "x"; }, "$.nodes[9] (\"rise\").inputs.in: \"x\" gives F64 and the port wants F32"},
      {"a parameter that is required and missing", [](GraphFile &g) { g.nodes[9].params.erase("edge1"); }, "$.nodes[9] (\"rise\").params.edge1: is required by f32.smoothstep"},
      {"a parameter the op does not have", [](GraphFile &g) { g.nodes[9].params["edge2"] = 1.0; }, "$.nodes[9] (\"rise\").params[\"edge2\"]: f32.smoothstep has no such parameter"},
      {"a parameter that is not a number", [](GraphFile &g) { g.nodes[9].params["edge0"] = notANumber; }, "$.nodes[9] (\"rise\").params.edge0: is not a finite number"},
      {"a parameter that is infinite", [](GraphFile &g) { g.nodes[9].params["edge0"] = -infinity; }, "$.nodes[9] (\"rise\").params.edge0: is not a finite number"},
      {"a parameter too big", [](GraphFile &g) { g.nodes[9].params["edge1"] = 1.0e300; }, "$.nodes[9] (\"rise\").params.edge1: is 1e+300, not from -1e+30 to 1e+30"},
      {"too many octaves", [](GraphFile &g) { g.nodes[5].params["octaves"] = 17; }, "$.nodes[5] (\"continent\").params.octaves: is 17, not from 1 to 16"},
      {"no octaves", [](GraphFile &g) { g.nodes[5].params["octaves"] = 0; }, "$.nodes[5] (\"continent\").params.octaves: is 0, not from 1 to 16"},
      {"half an octave", [](GraphFile &g) { g.nodes[5].params["octaves"] = 2.5; }, "$.nodes[5] (\"continent\").params.octaves: is 2.5, not a whole number"},
      {"a seed below zero", [](GraphFile &g) { g.nodes[8].params["seed"] = -1; }, "$.nodes[8] (\"mountain\").params.seed: is -1, not from 0 to 4294967295"},
      {"a seed past 32 bits", [](GraphFile &g) { g.nodes[8].params["seed"] = 4294967296.0; }, "$.nodes[8] (\"mountain\").params.seed: is 4294967296, not from 0 to 4294967295"},
      {"a name that is empty", [](GraphFile &g) { g.nodes[4].name = ""; }, "$.nodes[4].name: is empty"},
      {"a name used twice", [](GraphFile &g) { g.nodes[4].name = "cx"; }, "$.nodes[4] (\"cx\").name: is also the name of $.nodes[3]"},
      {"a name over the limit", [](GraphFile &g) { g.nodes[4].name = std::string(129, 'n'); }, "$.nodes[4].name: is 129 bytes, over the limit of 128"},
  };
  for (Case const &c : cases) {
    CAPTURE(c.what);
    GraphFile graph = gen_test::terrainGraph();
    c.change(graph);
    std::string const text = problemsOf(graph, outputs({"height"}));
    CHECK_MESSAGE(contains(text, c.message), text);
  }
}

TEST_CASE("a_cycle_is_refused_and_the_nodes_that_depend_on_it_are_named") {
  GraphFile graph;
  graph.nodes.push_back(node("a", "f32.neg", {{"in", "b"}}));
  graph.nodes.push_back(node("b", "f32.neg", {{"in", "a"}}));
  graph.nodes.push_back(node("c", "f32.neg", {{"in", "b"}}));
  graph.nodes.push_back(node("d", "f32.const", {}, {{"value", 1.0}}));
  std::string const text = problemsOf(graph, outputs({"d"}));
  CHECK(contains(text, "$.nodes[0] (\"a\"): is in a cycle, or depends on one"));
  CHECK(contains(text, "$.nodes[1] (\"b\"): is in a cycle, or depends on one"));
  CHECK(contains(text, "$.nodes[2] (\"c\"): is in a cycle, or depends on one"));
  CHECK(!contains(text, "(\"d\")"));
}

TEST_CASE("a_node_that_feeds_itself_is_a_cycle") {
  GraphFile graph;
  graph.nodes.push_back(node("a", "f32.neg", {{"in", "a"}}));
  CHECK(contains(problemsOf(graph), "$.nodes[0] (\"a\"): is in a cycle, or depends on one"));
}

TEST_CASE("the_depth_limit_holds_at_its_edge") {
  Limits limits;
  limits.maxDepth = 64;
  CHECK(compileOf(chain(64), outputs({"end"}), limits).has_value());
  std::string const text = problemsOf(chain(65), outputs({"end"}), limits);
  CHECK(contains(text, "is the 65th node of a chain, over the limit of 64"));
  // Only the first node past the limit is named, not every node after it.
  CHECK(compileOf(chain(1), outputs({"end"}), limits).has_value());
  limits.maxDepth = 3;
  CHECK(compileOf(chain(3), outputs({"end"}), limits).has_value());
  CHECK(!compileOf(chain(4), outputs({"end"}), limits).has_value());
  std::string const longer = problemsOf(chain(10), outputs({"end"}), limits);
  CHECK(contains(longer, "is the 4th node"));
  CHECK(!contains(longer, "is the 5th node"));
}

TEST_CASE("the_node_limit_holds_at_its_edge_and_stops_everything_else") {
  Limits limits;
  limits.maxNodes = 3;
  CHECK(compileOf(chain(3), outputs({"end"}), limits).has_value());
  std::string const text = problemsOf(chain(4), outputs({"end"}), limits);
  CHECK(contains(text, "$.nodes: 4 nodes, over the limit of 3"));
  // Nothing else is looked at once the count is over: a graph of 4,097 nodes that are all wrong gives one sentence.
  GraphFile huge;
  huge.nodes.assign(gen::Limits{}.maxNodes + 1, node("same", "nothing"));
  Diagnostics const huge_ = compileOf(huge, {}).error();
  CHECK(huge_.problems.size() == 1);
  CHECK(huge_.omitted == 0);
  CHECK(contains(huge_.text(), "$.nodes: 4097 nodes, over the limit of 4096"));
}

TEST_CASE("the_name_limit_holds_at_its_edge") {
  GraphFile graph;
  graph.nodes.push_back(node(std::string(128, 'n'), "f32.const", {}, {{"value", 1.0}}));
  CHECK(compileOf(graph, {}).has_value());
  graph.nodes[0].name.push_back('n');
  CHECK(!compileOf(graph, {}).has_value());
  Limits limits;
  limits.maxNameBytes = 129;
  CHECK(compileOf(graph, {}, limits).has_value());
}

TEST_CASE("the_outputs_must_exist_and_be_fields") {
  GraphFile const graph = gen_test::terrainGraph();
  CHECK(contains(problemsOf(graph, outputs({"hight"})), "output \"hight\": there is no node of that name"));
  CHECK(contains(problemsOf(graph, outputs({"x"})), "output \"x\": the node gives F64, and an output must be a field (F32)"));
  // Every wrong output is a problem of its own.
  std::string const both = problemsOf(graph, outputs({"hight", "x", "height"}));
  CHECK(contains(both, "\"hight\""));
  CHECK(contains(both, "output \"x\""));
}

TEST_CASE("the_cost_limit_holds_at_its_edge") {
  GraphFile const graph = gen_test::terrainGraph();
  std::uint64_t const cost = compileOf(graph, outputs({"height"}))->entries[0].cost;
  Limits limits;
  limits.maxCostPerSample = cost;
  CHECK(compileOf(graph, outputs({"height"}), limits).has_value());
  limits.maxCostPerSample = cost - 1;
  std::string const text = problemsOf(graph, outputs({"height"}), limits);
  CHECK(contains(text, "output \"height\": costs " + std::to_string(cost) + " for each sample, over the limit of " + std::to_string(cost - 1)));
  // The cost is that of the nodes an output needs, so another output with a low cost is not held by this one.
  limits.maxCostPerSample = cost - 1;
  CHECK(compileOf(graph, outputs({"cave"}), limits).has_value());
}

TEST_CASE("many_octaves_of_noise_are_over_the_default_cost_limit_and_few_are_not") {
  // A mod's graph that could take seconds for one piece of work is refused. `count` fractal nodes of `octaves` octaves, summed in a chain (a chain of
  // that length is over the depth limit, which is raised here so that it is the cost that is looked at).
  auto const sumOf = [](int count, int octaves) {
    GraphFile graph;
    graph.nodes.push_back(node("x", "position.x"));
    graph.nodes.push_back(node("y", "position.y"));
    graph.nodes.push_back(node("sum", "f32.const", {}, {{"value", 0.0}}));
    std::string previous = "sum";
    for (int i = 0; i < count; ++i) {
      std::string const name = "f" + std::to_string(i);
      graph.nodes.push_back(node(name, "noise.fractal2", {{"x", "x"}, {"y", "y"}}, {{"octaves", octaves}, {"seed", i}}));
      std::string const added = "s" + std::to_string(i);
      graph.nodes.push_back(node(added, "f32.add", {{"a", previous}, {"b", name}}));
      previous = added;
    }
    graph.nodes.back().name = "total";
    return graph;
  };
  Limits limits;
  limits.maxDepth = 1000;
  // 300 of 16 octaves: 300 * (2 + 16 * 22 + 1) = 106,500 and a little more, over 100,000.
  std::string const text = problemsOf(sumOf(300, 16), outputs({"total"}), limits);
  CHECK(contains(text, "output \"total\": costs "));
  CHECK(contains(text, " for each sample, over the limit of 100000"));
  // 100 of 4 octaves: 100 * (2 + 4 * 22 + 1) = 9,100 and the three leaves: well inside it.
  auto const small = compileOf(sumOf(100, 4), outputs({"total"}), limits);
  REQUIRE_MESSAGE(small.has_value(), whyNot(small));
  CHECK(small->entries[0].cost == 3 + 100 * (2 + 4 * 22) + 100 * 1);
  // And the same chain under the default depth limit is refused for its depth, which is checked first.
  CHECK(contains(problemsOf(sumOf(100, 4), outputs({"total"})), "over the limit of 64"));
}

TEST_CASE("many_problems_are_reported_twenty_at_a_time_and_the_rest_counted") {
  GraphFile graph;
  for (int i = 0; i < 30; ++i) {
    graph.nodes.push_back(node("n" + std::to_string(i), "nothing"));
  }
  Diagnostics const diagnostics = compileOf(graph, {}).error();
  CHECK(diagnostics.problems.size() == 20);
  CHECK(diagnostics.omitted == 10);
  CHECK(diagnostics.problems.front().starts_with("$.nodes[0] (\"n0\").op"));
  CHECK(diagnostics.problems.back().starts_with("$.nodes[19] (\"n19\").op"));
  std::string const text = diagnostics.text();
  CHECK(text.ends_with("...and 10 more\n"));
  CHECK(Diagnostics{}.text().empty());
  // One problem a line, each with its own line end, and the count after them.
  CHECK(std::count(text.begin(), text.end(), '\n') == 21);
  CHECK(text.starts_with(diagnostics.problems[0] + "\n" + diagnostics.problems[1] + "\n"));
  Diagnostics few;
  few.problems = {"a", "b"};
  CHECK(few.text() == "a\nb\n");
}

TEST_CASE("clip_keeps_forty_eight_bytes_and_says_so_when_it_cuts") {
  CHECK(gen::clip("").empty());
  CHECK(gen::clip(std::string(48, 'a')) == std::string(48, 'a'));
  CHECK(gen::clip(std::string(49, 'a')) == std::string(48, 'a') + "...");
  CHECK(gen::clip(std::string(47, 'a')) == std::string(47, 'a'));
  // A line end or a tab is a question mark, whatever the length.
  CHECK(gen::clip("a\nb\tc") == "a?b?c");
  CHECK(gen::clip(std::string(60, '\n')) == std::string(48, '?') + "...");
  // A cut that would fall inside a two-byte character backs up to the start of it: the character from byte 47 to 48 is dropped, one that ends at byte 48 stays.
  CHECK(gen::clip(std::string(47, 'a') + "\xC3\xA9" + "tail") == std::string(47, 'a') + "...");
  CHECK(gen::clip(std::string(46, 'a') + "\xC3\xA9" + "tail") == std::string(46, 'a') + "\xC3\xA9" + "...");
  // Bytes that are all continuation bytes (not UTF-8: a name made in code) back up to nothing and do not run off the front of the text.
  CHECK(gen::clip(std::string(60, '\x80')) == "...");
  CHECK(gen::clip("\x80" + std::string(60, 'a')) == "\x80" + std::string(47, 'a') + "...");
}

TEST_CASE("a_port_of_the_first_node_is_checked_against_the_type_of_its_producer_like_any_other") {
  // The producer comes later in the list than its user, which the order of checking allows.
  GraphFile graph;
  graph.nodes.push_back(node("first", "f32.neg", {{"in", "where"}}));
  graph.nodes.push_back(node("where", "position.x"));
  CHECK(contains(problemsOf(graph), "$.nodes[0] (\"first\").inputs.in: \"where\" gives F64 and the port wants F32"));
}

TEST_CASE("every_problem_of_a_graph_is_found_in_one_run") {
  GraphFile graph = gen_test::terrainGraph();
  graph.nodes[9].op = "nothing";
  graph.nodes[5].params["octaves"] = 99;
  graph.nodes[3].inputs["in"] = "continent";
  std::string const text = problemsOf(graph, outputs({"height"}));
  CHECK(contains(text, "$.nodes[9]"));
  CHECK(contains(text, "$.nodes[5]"));
  CHECK(contains(text, "$.nodes[3]"));
}

TEST_CASE("a_name_that_is_a_million_bytes_or_has_a_line_end_makes_one_short_line") {
  GraphFile graph;
  graph.nodes.push_back(node(std::string(1'000'000, 'a'), "f32.neg", {{"in", std::string(1'000'000, 'b')}}));
  graph.nodes.push_back(node("multi\nline\tname", "nothing"));
  Diagnostics const diagnostics = compileOf(graph, {}).error();
  REQUIRE(diagnostics.problems.size() >= 3);
  for (std::string const &problem : diagnostics.problems) {
    CHECK(problem.size() < 200);
    CHECK(problem.find('\n') == std::string::npos);
    CHECK(problem.find('\t') == std::string::npos);
  }
  CHECK(contains(diagnostics.text(), "multi?line?name"));
}

TEST_CASE("a_name_is_cut_in_the_message_only_between_utf8_sequences") {
  // 100 two-byte characters is 200 bytes, over the limit of 128, and the message clips it to 48 bytes: an even number of them, so never half of one.
  std::string name;
  for (int i = 0; i < 100; ++i) {
    name += "\xC3\xA9";
  }
  GraphFile graph;
  graph.nodes.push_back(node(name, "f32.const", {}, {{"value", 1.0}}));
  std::string const first = compileOf(graph, {}).error().text();
  CHECK(validUtf8(first));
  // And with a three-byte character that would be cut in the middle at byte 48 (16 of them end exactly there; one byte of padding shifts them).
  std::string shifted = "x";
  for (int i = 0; i < 80; ++i) {
    shifted += "\xE2\x82\xAC";
  }
  GraphFile other;
  other.nodes.push_back(node(shifted, "f32.const", {}, {{"value", 1.0}}));
  std::string const second = compileOf(other, {}).error().text();
  CHECK(validUtf8(second));
  CHECK(contains(second, "..."));
}

// --- hostile files, through the real reader ---

TEST_CASE("hostile_json_is_refused_by_the_reader_or_the_compiler_and_never_stops_the_program") {
  CountChecks guard;
  auto const load = [](std::string const &text, GraphFile &graph) { return serialization::loadJson(text, graph); };
  GraphFile graph;
  // A number that no double holds: the reader refuses it.
  CHECK(!load(R"({"nodes": [{"name": "a", "op": "f32.const", "params": {"value": 1e400}}]})", graph).has_value());
  // One that a double holds and the op's range does not: the compiler.
  graph = {};
  REQUIRE(load(R"({"nodes": [{"name": "a", "op": "f32.const", "params": {"value": 1e300}}]})", graph).has_value());
  CHECK(contains(problemsOf(graph), "params.value: is 1e+300, not from -1e+30 to 1e+30"));
  // A hundred thousand levels of nesting.
  graph = {};
  CHECK(!load("{\"nodes\": " + std::string(100'000, '[') + std::string(100'000, ']') + "}", graph).has_value());
  // Five thousand nodes, over the limit.
  std::string text = "{\"nodes\": [";
  for (int i = 0; i < 5000; ++i) {
    text += std::string(i == 0 ? "" : ",") + "{\"name\": \"n" + std::to_string(i) + "\", \"op\": \"f32.const\", \"params\": {\"value\": 1}}";
  }
  text += "]}";
  graph = {};
  REQUIRE(load(text, graph).has_value());
  CHECK(graph.nodes.size() == 5000);
  CHECK(contains(problemsOf(graph), "$.nodes: 5000 nodes, over the limit of 4096"));
  // A node with a hundred thousand ports that the op does not have: twenty sentences and a count, in a moment.
  Node wide = node("w", "f32.neg", {{"in", "w2"}});
  for (int i = 0; i < 100'000; ++i) {
    wide.inputs["p" + std::to_string(i)] = "w2";
  }
  graph = {};
  graph.nodes.push_back(wide);
  graph.nodes.push_back(node("w2", "f32.const", {}, {{"value", 1.0}}));
  Diagnostics const diagnostics = compileOf(graph, {}).error();
  CHECK(diagnostics.problems.size() == 20);
  CHECK(diagnostics.omitted == 100'000 - 20);
  CHECK(failures == 0);
}

TEST_CASE("no_random_graph_reaches_an_engine_check_and_every_accepted_one_is_consistent") {
  CountChecks guard;
  math::Stream random(0x6a09e667u, 14);
  std::vector<std::string> opNames;
  for (gen::OpInfo const &op : gen::ops()) {
    opNames.emplace_back(op.name);
  }
  opNames.push_back("nothing");
  opNames.push_back("");
  double const values[] = {0.0, 1.0, -1.0, 2.5, 4.0, 16.0, 17.0, 99.0, 1.0e300, -1.0e300, 4294967295.0, 4294967296.0, notANumber, infinity, -infinity, 0.25, 1.0e-300};
  // The values a parameter may be given when the graph is meant to be valid (inside every range of the table, whole numbers included).
  double const safe[] = {0.0, 1.0, 2.0, 4.0, 7.0, 16.0, 0.25, -3.5, 1000.0};
  int accepted = 0;
  int refused = 0;
  for (int round = 0; round < 4000; ++round) {
    // Half the rounds are written to be valid (each port reads an earlier node of the type it wants, the parameters are in range): they are what
    // checks that an accepted graph is what the document says. The others are hostile in every way the compiler checks.
    bool const hostile = random.below(2u) == 0;
    std::uint32_t const count = random.below(14u);
    GraphFile graph;
    std::vector<gen::ValueType> types;
    for (std::uint32_t i = 0; i < count; ++i) {
      Node node;
      node.name = hostile && random.below(40u) == 0 ? std::string() : "n" + std::to_string(hostile && random.below(40u) == 0 ? i + 1 : i);
      gen::OpInfo const *op = nullptr;
      if (hostile) {
        node.op = random.below(10u) == 0 ? "junk" : opNames[random.below(static_cast<std::uint32_t>(opNames.size()))];
        op = gen::findOp(node.op);
      } else {
        // An op whose every port has an earlier node of its type to read (a few tries, then a constant, which has no ports).
        for (int attempt = 0; attempt < 8; ++attempt) {
          op = &gen::ops()[random.below(static_cast<std::uint32_t>(gen::ops().size()))];
          bool satisfiable = true;
          for (gen::PortInfo const &port : op->ports) {
            bool found = false;
            for (std::uint32_t k = 0; k < i; ++k) {
              found = found || types[k] == port.type;
            }
            satisfiable = satisfiable && found;
          }
          if (satisfiable) {
            break;
          }
          op = gen::findOp("f32.const");
        }
        node.op = std::string(op->name);
      }
      if (op != nullptr) {
        for (gen::PortInfo const &port : op->ports) {
          if (hostile) {
            if (random.below(8u) != 0) {
              node.inputs[std::string(port.name)] = random.below(20u) == 0 ? "ghost" : "n" + std::to_string(random.below(count + 1u));
            }
            continue;
          }
          std::vector<std::uint32_t> candidates;
          for (std::uint32_t k = 0; k < i; ++k) {
            if (types[k] == port.type) {
              candidates.push_back(k);
            }
          }
          if (!candidates.empty()) {
            node.inputs[std::string(port.name)] = "n" + std::to_string(candidates[random.below(static_cast<std::uint32_t>(candidates.size()))]);
          }
        }
        for (gen::ParamInfo const &param : op->params) {
          if (hostile) {
            if (random.below(10u) < 7u) {
              node.params[std::string(param.name)] = values[random.below(static_cast<std::uint32_t>(std::size(values)))];
            }
          } else if (param.required || random.below(2u) == 0) {
            double value = safe[random.below(static_cast<std::uint32_t>(std::size(safe)))];
            value = std::clamp(value, param.min, param.max);
            node.params[std::string(param.name)] = param.integer ? std::floor(value) : value;
          }
        }
      }
      types.push_back(op != nullptr ? op->result : gen::ValueType::F64);
      if (hostile && random.below(12u) == 0) {
        node.inputs["stray"] = "n0";
      }
      if (hostile && random.below(12u) == 0) {
        node.params["stray"] = 1.0;
      }
      graph.nodes.push_back(std::move(node));
    }
    std::vector<std::string> names;
    for (std::uint32_t k = random.below(3u); k > 0; --k) {
      if (hostile) {
        names.push_back("n" + std::to_string(random.below(count + 2u)));
        continue;
      }
      std::vector<std::uint32_t> fields;
      for (std::uint32_t n = 0; n < count; ++n) {
        if (types[n] == gen::ValueType::F32) {
          fields.push_back(n);
        }
      }
      if (!fields.empty()) {
        names.push_back("n" + std::to_string(fields[random.below(static_cast<std::uint32_t>(fields.size()))]));
      }
    }
    auto const result = gen::compile(graph, names);
    if (!result) {
      ++refused;
      CHECK(!result.error().problems.empty());
      CHECK(result.error().problems.size() <= 20);
      continue;
    }
    ++accepted;
    CHECK(result->entries.size() == names.size());
    for (gen::Entry const &entry : result->entries) {
      REQUIRE(!entry.steps.empty());
      CHECK(entry.cost <= Limits{}.maxCostPerSample);
      for (std::size_t s = 0; s < entry.steps.size(); ++s) {
        REQUIRE(entry.steps[s].op < gen::ops().size());
        gen::OpInfo const &op = gen::ops()[entry.steps[s].op];
        for (std::size_t p = 0; p < op.ports.size(); ++p) {
          REQUIRE(entry.steps[s].inputs[p] < s);
        }
        for (std::size_t q = 0; q < op.params.size(); ++q) {
          CHECK(std::isfinite(entry.steps[s].params[q]));
          CHECK(entry.steps[s].params[q] >= op.params[q].min);
          CHECK(entry.steps[s].params[q] <= op.params[q].max);
        }
      }
      CHECK(gen::ops()[entry.steps.back().op].result == gen::ValueType::F32);
    }
  }
  CHECK(failures == 0);
  // The generator reaches both outcomes often enough for the check to mean something.
  MESSAGE("accepted ", accepted, ", refused ", refused);
  CHECK(accepted > 800);
  CHECK(refused > 800);
}
