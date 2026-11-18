// What the evaluator does with big batches and with columns (Docs/adr/014-generation-graph.md, section B): a batch is worked through in tiles of
// `gen::tilePoints`, so the registers do not grow with it; the coordinates of the point are read in place and copied nowhere; and the 3D noise op makes
// the part of its work that comes from (x, y) once for a run of lanes that share them, as the points of one column of a voxel world do. All of it must give
// the bits of the plain formulas, whatever the size and the order of the batch. This file is also built a second time with `-mfma -O2` (FmaTests).

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Gen/Evaluate.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Ops.hpp"
#include "Gen/Program.hpp"
#include "Math/Noise.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Support/CountingResource.hpp"
#include "Support/GenFixtures.hpp"

namespace {

using gen::Batch;
using gen::GraphFile;
using gen::Program;
using gen_test::node;
using gen_test::Points;

constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();

std::uint32_t bitsOf(float value) { return std::bit_cast<std::uint32_t>(value); }

/** The same float: the same bits, except that every NaN is one value (a NaN's sign and payload are not part of the contract: Docs/adr/002-determinism.md). */
bool same(float a, float b) { return (std::isnan(a) && std::isnan(b)) || bitsOf(a) == bitsOf(b); }

Program compiled(GraphFile const &graph, std::vector<std::string> const &outputs) {
  auto result = gen::compile(graph, outputs);
  REQUIRE_MESSAGE(result.has_value(), (result.has_value() ? std::string() : result.error().text()));
  return std::move(*result);
}

Batch batchOf(Points const &points, std::size_t begin, std::size_t count, std::uint32_t seed) {
  Batch batch;
  batch.count = count;
  batch.x = points.x.data() + begin;
  batch.y = points.y.data() + begin;
  batch.z = points.z.data() + begin;
  batch.seed = seed;
  return batch;
}

std::vector<float> runInBatches(Program const &program, std::size_t entry, Points const &points, std::uint32_t seed, std::size_t size) {
  std::vector<float> out(points.size());
  for (std::size_t begin = 0; begin < points.size(); begin += size) {
    std::size_t const count = std::min(size, points.size() - begin);
    gen::evaluate(program, entry, batchOf(points, begin, count, seed), std::span<float>(out.data() + begin, count));
  }
  return out;
}

/** The 3D noise of the position itself, with a seed offset of 99: the op `noise.gradient3` on `position.x`, `.y`, `.z`. */
GraphFile gradientGraph() {
  GraphFile graph;
  graph.nodes.push_back(node("x", "position.x"));
  graph.nodes.push_back(node("y", "position.y"));
  graph.nodes.push_back(node("z", "position.z"));
  graph.nodes.push_back(node("field", "noise.gradient3", {{"x", "x"}, {"y", "y"}, {"z", "z"}}, {{"seed", 99.0}}));
  return graph;
}

float gradientReference(double x, double y, double z, std::uint32_t seed) { return math::noise::gradient(x, y, z, seed + 99u); }

/** Points in columns: `runs` gives how many points each column has; x and y are the column's, z climbs from -3. */
Points columnsOf(std::vector<std::size_t> const &runs, std::uint64_t seed) {
  math::Stream random(seed, 5);
  Points points;
  for (std::size_t column = 0; column < runs.size(); ++column) {
    double const x = (random.nextDouble() - 0.5) * 2000.0;
    double const y = (random.nextDouble() - 0.5) * 2000.0;
    for (std::size_t k = 0; k < runs[column]; ++k) {
      points.add(x, y, static_cast<double>(k) * 0.37 - 3.0);
    }
  }
  return points;
}

std::size_t differing(std::vector<float> const &got, Points const &points, std::uint32_t seed) {
  std::size_t different = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    different += same(got[i], gradientReference(points.x[i], points.y[i], points.z[i], seed)) ? 0 : 1;
  }
  return different;
}

} // namespace

TEST_CASE("the_tile_is_a_few_hundred_points") {
  // The documented size: small enough for the registers of a program to stay in the first cache, large enough that a call of an op is paid for many points.
  CHECK(gen::tilePoints >= 64);
  CHECK(gen::tilePoints <= 4096);
}

TEST_CASE("sizes_around_the_tile_give_the_bits_of_the_formulas") {
  // 255, 256 and 257 points are one tile less one, one tile, and one tile and one point; the same at two, three and ten tiles.
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  std::size_t const tile = gen::tilePoints;
  for (std::size_t const count : {std::size_t{1}, tile - 1, tile, tile + 1, 2 * tile - 1, 2 * tile, 2 * tile + 1, 3 * tile + 7, 10 * tile, 10 * tile + 1}) {
    CAPTURE(count);
    Points points;
    math::Stream random(0x74696c65ull + count, 1);
    for (std::size_t i = 0; i < count; ++i) {
      points.add((random.nextDouble() - 0.5) * 2.0e6, (random.nextDouble() - 0.5) * 2.0e6, random.nextDouble() * 128.0);
    }
    for (std::uint32_t const seed : {0u, 1337u, 0xFFFFFFF0u}) {
      std::vector<float> const height = runInBatches(program, 0, points, seed, count);
      std::vector<float> const cave = runInBatches(program, 1, points, seed, count);
      std::size_t different = 0;
      for (std::size_t i = 0; i < count; ++i) {
        different += same(height[i], gen_test::terrainHeight(points.x[i], points.y[i], seed)) ? 0 : 1;
        different += same(cave[i], gen_test::terrainCave(points.x[i], points.y[i], points.z[i], seed)) ? 0 : 1;
      }
      CHECK(different == 0);
    }
  }
}

TEST_CASE("one_batch_and_batches_of_every_size_give_the_same_bits_across_tile_edges") {
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  std::size_t const tile = gen::tilePoints;
  Points points;
  math::Stream random(0x65646765ull, 2);
  std::size_t const total = 5 * tile + 13;
  for (std::size_t i = 0; i < total; ++i) {
    points.add((random.nextDouble() - 0.5) * 1.0e5, (random.nextDouble() - 0.5) * 1.0e5, random.nextDouble() * 128.0);
  }
  for (std::size_t entry = 0; entry < 2; ++entry) {
    std::vector<float> const whole = runInBatches(program, entry, points, 1337u, total);
    for (std::size_t const size : {std::size_t{1}, std::size_t{7}, tile - 1, tile, tile + 1, 2 * tile, 3 * tile - 1}) {
      CAPTURE(entry);
      CAPTURE(size);
      std::vector<float> const parts = runInBatches(program, entry, points, 1337u, size);
      std::size_t different = 0;
      for (std::size_t i = 0; i < total; ++i) {
        different += same(whole[i], parts[i]) ? 0 : 1;
      }
      CHECK(different == 0);
    }
  }
}

TEST_CASE("the_registers_are_a_tile_wide_whatever_the_size_of_the_batch") {
  // 17 steps over a million points would be 17 x 8 MB of registers if they were the batch's size. They are a tile's: a few tens of kilobytes.
  Program const program = compiled(gen_test::terrainGraph(), {"height"});
  Points points;
  math::Stream random(0x6269676ull, 3);
  std::size_t const count = 1'000'000;
  for (std::size_t i = 0; i < count; ++i) {
    points.add((random.nextDouble() - 0.5) * 1.0e5, (random.nextDouble() - 0.5) * 1.0e5, 0.0);
  }
  support::CountingResource upstream;
  memory::ArenaOptions options;
  options.upstream = &upstream;
  memory::Arena arena(options);
  std::vector<float> out(count);
  gen::evaluate(program, 0, batchOf(points, 0, count, 1337u), out, arena);
  CHECK(arena.usedBytes() == 0);
  std::size_t const steps = program.entries[0].steps.size();
  std::size_t const bound = steps * gen::tilePoints * sizeof(double) + steps * 64 + 4096;
  CHECK(arena.reservedBytes() <= std::max<std::size_t>(bound, memory::defaultArenaBlockBytes));
  CHECK(arena.reservedBytes() < count);
  // And the answer is still the formulas' (a sample of lanes, across the whole batch and its last, short tile).
  for (std::size_t const i : {std::size_t{0}, std::size_t{1}, gen::tilePoints - 1, gen::tilePoints, count / 2, count - 2, count - 1}) {
    CAPTURE(i);
    CHECK(same(out[i], gen_test::terrainHeight(points.x[i], points.y[i], 1337u)));
  }
}

TEST_CASE("a_program_never_writes_into_the_batchs_own_arrays") {
  // The coordinates' registers are the batch's arrays: an op that wrote to its input would change the caller's points.
  Program const program = compiled(gen_test::terrainGraph(), {"height", "cave"});
  Points points = columnsOf({50, 300, 1, 257, 256, 255, 2}, 11);
  Points const before = points;
  for (std::size_t entry = 0; entry < 2; ++entry) {
    std::vector<float> out(points.size());
    gen::evaluate(program, entry, batchOf(points, 0, points.size(), 7u), out);
  }
  CHECK(points.x == before.x);
  CHECK(points.y == before.y);
  CHECK(points.z == before.z);
}

TEST_CASE("columns_of_the_same_x_and_y_give_the_bits_of_the_plain_noise") {
  // Runs of every length that matters: 1, a few, a tile less one, a tile, a tile and one more, and several tiles; the runs start at every offset in a tile.
  Program const program = compiled(gradientGraph(), {"field"});
  std::size_t const tile = gen::tilePoints;
  std::vector<std::size_t> const runs = {1, 2, 3, 50, 1, tile - 1, tile, tile + 1, 1, 2 * tile + 5, 7, 128, 128, 128, 3 * tile, 1, 1};
  Points const points = columnsOf(runs, 21);
  for (std::uint32_t const seed : {0u, 1337u, 0xFFFFFFFFu}) {
    CAPTURE(seed);
    for (std::size_t const batchSize : {points.size(), std::size_t{4096}, std::size_t{1000}, tile, tile + 1, std::size_t{37}}) {
      CAPTURE(batchSize);
      CHECK(differing(runInBatches(program, 0, points, seed, batchSize), points, seed) == 0);
    }
  }
}

TEST_CASE("a_column_in_a_shuffled_order_gives_the_same_bits_as_in_order") {
  // The same lanes with the runs broken up: every lane computes its own plane, and must agree with the lanes that shared one.
  Program const program = compiled(gradientGraph(), {"field"});
  Points const ordered = columnsOf({64, 64, 64, 64, 64, 64, 64, 64}, 31);
  std::vector<float> const inOrder = runInBatches(program, 0, ordered, 1337u, ordered.size());
  Points shuffled;
  std::vector<std::size_t> order(ordered.size());
  for (std::size_t i = 0; i < order.size(); ++i) {
    order[i] = i;
  }
  math::Stream random(0x73687566ull, 4);
  for (std::size_t i = order.size(); i > 1; --i) {
    std::swap(order[i - 1], order[random.below(static_cast<std::uint64_t>(i))]);
  }
  for (std::size_t const i : order) {
    shuffled.add(ordered.x[i], ordered.y[i], ordered.z[i]);
  }
  std::vector<float> const mixed = runInBatches(program, 0, shuffled, 1337u, shuffled.size());
  std::size_t different = 0;
  for (std::size_t k = 0; k < order.size(); ++k) {
    different += same(mixed[k], inOrder[order[k]]) ? 0 : 1;
  }
  CHECK(different == 0);
}

TEST_CASE("a_run_is_broken_by_any_difference_in_the_bits_of_x_or_y") {
  // Neighbours that differ by one ulp, by the sign of a zero, or by being a NaN or an infinity must not share a plane. (A plane shared by mistake would give
  // the neighbour the previous lane's noise.)
  Program const program = compiled(gradientGraph(), {"field"});
  Points points;
  double const baseX = 12.3456789;
  double const baseY = -7.5;
  double const nextX = std::nextafter(baseX, infinity);
  double const nextY = std::nextafter(baseY, infinity);
  // Cells and their edges: one ulp below a whole number is the cell before, the whole number itself is the next.
  double const belowWhole = std::nextafter(13.0, 0.0);
  struct Position {
    double x;
    double y;
  };
  std::vector<Position> const positions = {{baseX, baseY},  {baseX, baseY},      {nextX, baseY},   {nextX, baseY}, {nextX, nextY},  {baseX, nextY},
                                           {belowWhole, 0.0}, {13.0, 0.0},        {13.0, -0.0},     {13.0, 0.0},    {-0.0, 0.0},     {0.0, 0.0},
                                           {0.0, -0.0},      {notANumber, 1.0}, {notANumber, 1.0}, {1.0, notANumber}, {infinity, 1.0}, {-infinity, 1.0},
                                           {1.0, infinity},  {1.0, infinity},   {1.0e18, 2.0},    {1.0e18, 2.0}};
  for (Position const &position : positions) {
    // Three heights in each place, so that a shared plane is used more than once.
    for (double const z : {-1.5, 0.0, 17.25}) {
      points.add(position.x, position.y, z);
    }
  }
  for (std::uint32_t const seed : {0u, 99u, 0xFFFFFFFFu}) {
    CAPTURE(seed);
    std::vector<float> const got = runInBatches(program, 0, points, seed, points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
      CAPTURE(i);
      CAPTURE(points.x[i]);
      CAPTURE(points.y[i]);
      CAPTURE(points.z[i]);
      CHECK(same(got[i], gradientReference(points.x[i], points.y[i], points.z[i], seed)));
    }
  }
}

TEST_CASE("a_nan_column_is_a_column_of_nans_and_does_not_poison_the_next") {
  Program const program = compiled(gradientGraph(), {"field"});
  Points points;
  for (int k = 0; k < 10; ++k) {
    points.add(notANumber, 4.0, k * 0.5);
  }
  for (int k = 0; k < 10; ++k) {
    points.add(4.0, 4.0, k * 0.5);
  }
  std::vector<float> const got = runInBatches(program, 0, points, 5u, points.size());
  for (std::size_t i = 0; i < 10; ++i) {
    CHECK(std::isnan(got[i]));
  }
  for (std::size_t i = 10; i < 20; ++i) {
    CHECK(same(got[i], gradientReference(4.0, 4.0, points.z[i], 5u)));
    CHECK_FALSE(std::isnan(got[i]));
  }
}
