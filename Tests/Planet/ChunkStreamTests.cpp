#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Planet/ChunkStream.hpp"
#include "Profiler/Profiler.hpp"
#include "Support/PlanetFixtures.hpp"

// The chunks made on jobs, a column at a time (Docs/adr/017-streaming-chunks-and-the-hand-over.md, sections A and B): the same chunks as one at a time, one sampling for each column,
// the tile streamer's contract (order, room, cancel, budget, nothing kept) and the same bits at any number of workers.

namespace {

using planet::ChunkBuilt;
using planet::ChunkKey;
using planet::ColumnKey;

std::shared_ptr<gen::Program const> shared(planet_test::TestPlanet const &testPlanet) { return std::make_shared<gen::Program const>(testPlanet.program); }

planet::VoxelWorld worldOf(planet_test::TestPlanet const &testPlanet) {
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.lattice = planet::makeLattice(world.shape.radius);
  return world;
}

/** The layer of chunks that holds the ground at the middle of a column. */
std::int32_t groundLayer(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, ColumnKey column) {
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, ChunkKey{column.face, column.ci, column.cj, 0}, heights);
  std::int32_t const middle = planet::surfaceLevel(world, heights[(planet::paddedCells / 2) * planet::paddedCells + planet::paddedCells / 2]);
  return math::floorDiv<std::int32_t>(middle, static_cast<std::int32_t>(planet::chunkCells));
}

/** The chunks of a column from `below` layers under the ground's to `above` over it. */
std::vector<ChunkKey> layers(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, ColumnKey column, int below, int above) {
  std::int32_t const ground = groundLayer(testPlanet, world, column);
  std::vector<ChunkKey> keys;
  for (int step = -below; step <= above; ++step) {
    keys.push_back(ChunkKey{column.face, column.ci, column.cj, ground + step});
  }
  return keys;
}

std::uint64_t meshHash(planet::ChunkMeshData const &mesh) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(mesh.faces));
  for (auto const &v : mesh.vertices) {
    for (float const f : v.position) {
      hasher.addFloat(f);
    }
    for (float const f : v.normal) {
      hasher.addFloat(f);
    }
    hasher.addFloat(v.texcoord[0]);
    hasher.addFloat(v.texcoord[1]);
  }
  for (std::uint32_t const index : mesh.indices) {
    hasher.add(static_cast<std::uint64_t>(index));
  }
  return hasher.digest();
}

/** What a built chunk is, as one number: its kind, its range and its mesh (0 for none). */
std::uint64_t builtHash(ChunkBuilt const &chunk) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(chunk.key.face));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.key.ci)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.key.cj)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.key.ck)));
  hasher.add(static_cast<std::uint64_t>(chunk.kind));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.lowestSurface)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.highestSurface)));
  hasher.add(chunk.mesh ? meshHash(*chunk.mesh) : 0ull);
  return hasher.digest();
}

/** The chunk as one thing at a time makes it: `generateChunk` and `buildChunkMesh`. */
ChunkBuilt direct(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, ChunkKey key) {
  planet::ChunkBlocks const blocks = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
  ChunkBuilt built;
  built.key = key;
  built.kind = blocks.kind;
  built.lowestSurface = blocks.lowestSurface;
  built.highestSurface = blocks.highestSurface;
  if (blocks.kind == planet::ChunkKind::Mixed) {
    planet::ChunkMeshData mesh = planet::buildChunkMesh(world, blocks);
    if (mesh.faces > 0) {
      built.mesh = std::make_shared<planet::ChunkMeshData const>(std::move(mesh));
    }
  }
  return built;
}

/** Run what is queued and take everything that finished. */
std::vector<ChunkBuilt> finish(jobs::JobSystem &pool, planet::ChunkStreamer &streamer) {
  pool.runQueued();
  streamer.waitIdle();
  std::vector<ChunkBuilt> out;
  streamer.collect(out);
  return out;
}

std::vector<ColumnKey> testColumns() {
  // The middle of a face, two places along other faces' rows, and the corners of the cube where three faces meet.
  return {ColumnKey{0, 150000, 150000}, ColumnKey{2, 5000, 280000}, ColumnKey{5, 0, 0}, ColumnKey{1, 312735, 312735}, ColumnKey{4, 312735, 0}};
}

} // namespace

TEST_CASE("planet_chunk_stream_a_column_is_ordered_by_face_then_i_then_j_and_a_chunk_belongs_to_one") {
  CHECK(planet::columnOf(ChunkKey{3, 7, 9, -4}) == ColumnKey{3, 7, 9});
  CHECK(planet::columnOf(ChunkKey{3, 7, 9, 100}) == planet::columnOf(ChunkKey{3, 7, 9, -4}));
  CHECK(planet::columnOf(ChunkKey{3, 7, 9, 0}) != planet::columnOf(ChunkKey{3, 7, 10, 0}));
  CHECK(ColumnKey{0, 9, 9} < ColumnKey{1, 0, 0});
  CHECK(ColumnKey{1, 0, 9} < ColumnKey{1, 1, 0});
  CHECK(ColumnKey{1, 1, 0} < ColumnKey{1, 1, 1});
  CHECK(ColumnKey{} == ColumnKey{0, 0, 0});
}

TEST_CASE("planet_chunk_stream_a_chunk_from_a_column_job_is_the_chunk_generate_and_mesh_make_one_at_a_time") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::set<planet::ChunkKind> kinds;
  bool withFaces = false;
  bool mixedWithoutFaces = false;
  for (ColumnKey const column : testColumns()) {
    std::vector<ChunkKey> const keys = layers(testPlanet, world, column, 2, 2);
    CHECK(streamer.want(keys).first == 1);
    std::vector<ChunkBuilt> const out = finish(pool, streamer);
    REQUIRE(out.size() == keys.size());
    for (std::size_t n = 0; n < keys.size(); ++n) {
      CAPTURE(n);
      CHECK(out[n].key == keys[n]); // in the order they were asked for
      ChunkBuilt const expected = direct(testPlanet, world, keys[n]);
      CHECK(out[n].kind == expected.kind);
      CHECK(out[n].lowestSurface == expected.lowestSurface);
      CHECK(out[n].highestSurface == expected.highestSurface);
      CHECK(static_cast<bool>(out[n].mesh) == static_cast<bool>(expected.mesh));
      CHECK(builtHash(out[n]) == builtHash(expected));
      kinds.insert(out[n].kind);
      withFaces = withFaces || out[n].mesh != nullptr;
      mixedWithoutFaces = mixedWithoutFaces || (out[n].kind == planet::ChunkKind::Mixed && !out[n].mesh);
      if (out[n].kind != planet::ChunkKind::Mixed) {
        CHECK(!out[n].mesh); // nothing to draw in the sky or in the ground
      }
    }
  }
  // The columns are not all sky or all ground: the test would prove nothing otherwise.
  CHECK(kinds.contains(planet::ChunkKind::Empty));
  CHECK(kinds.contains(planet::ChunkKind::Solid));
  CHECK(kinds.contains(planet::ChunkKind::Mixed));
  CHECK(withFaces);
}

TEST_CASE("planet_chunk_stream_a_column_samples_its_surface_once_whatever_the_number_of_its_layers") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ChunkKey> keys;
  std::vector<ColumnKey> const columns = testColumns();
  std::uint64_t const began = profiler::now();
  for (std::size_t n = 0; n < 3; ++n) {
    for (ChunkKey const key : layers(testPlanet, world, columns[n], 7, 7)) {
      keys.push_back(key);
    }
  }
  CHECK(keys.size() == 45);
  CHECK(streamer.want(keys).first == 3);
  std::vector<ChunkBuilt> const out = finish(pool, streamer);
  CHECK(out.size() == 45);
  planet::ChunkStreamStats const stats = streamer.stats();
  CHECK(stats.builtColumns == 3); // one sampling each: a job for each chunk would have made 45
  CHECK(stats.submittedColumns == 3);
  CHECK(stats.chunks == 45);
  CHECK(stats.skippedColumns == 0);
  CHECK(stats.buildMicroseconds > 0.0);
  CHECK(stats.longestBuildMicroseconds > 0.0);
  CHECK(stats.longestBuildMicroseconds <= stats.buildMicroseconds);
  // The jobs ran inside this call on this thread, so the time they report is part of the time it took (in microseconds, from the profiler's clock in nanoseconds).
  double const elapsedMicroseconds = static_cast<double>(profiler::now() - began) / 1000.0;
  CHECK(stats.buildMicroseconds <= elapsedMicroseconds);
}

TEST_CASE("planet_chunk_stream_a_streamer_without_a_program_or_over_a_world_that_fails_its_check_is_a_failed_check") {
  struct Handler {
    static std::size_t &count() {
      static std::size_t value = 0;
      return value;
    }
    static void handle(assertion::Failure const &) { ++count(); }
  };
  assertion::ScopedHandler const handler(&Handler::handle);
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  Handler::count() = 0;
  { planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world); }
  CHECK(Handler::count() == 0);
  { planet::ChunkStreamer streamer(pool, nullptr, testPlanet.height, world); }
  CHECK(Handler::count() == 1);
  world.rules.soilDepth = 0;
  CHECK(planet::checkVoxelWorld(world).has_value());
  { planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world); }
  CHECK(Handler::count() == 2);
}

TEST_CASE("planet_chunk_stream_the_columns_start_in_the_order_of_the_list_with_their_chunks_in_the_lists_order_and_no_more_than_the_room_allows") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamOptions options;
  options.maxInFlight = 2;
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world, options);
  std::vector<ColumnKey> const columns = testColumns();
  std::vector<ChunkKey> const a = layers(testPlanet, world, columns[0], 1, 1);
  std::vector<ChunkKey> const b = layers(testPlanet, world, columns[1], 1, 1);
  std::vector<ChunkKey> const c = layers(testPlanet, world, columns[2], 1, 1);
  // The list interleaves the columns, and a column is as urgent as its first chunk: a, b, c.
  std::vector<ChunkKey> const list = {a[1], b[1], a[0], c[1], b[2], a[2]};
  auto const first = streamer.want(list);
  CHECK(first.first == 2);
  CHECK(first.second == 0);
  CHECK(streamer.stats().inFlight == 2);
  CHECK(streamer.inFlight(columns[0]));
  CHECK(streamer.inFlight(columns[1]));
  CHECK(!streamer.inFlight(columns[2]));
  CHECK(streamer.want(list).first == 0); // no room, and nothing out is new
  std::vector<ChunkBuilt> out = finish(pool, streamer);
  REQUIRE(out.size() == 5);
  // Column a's chunks in the list's order, then b's.
  CHECK(out[0].key == a[1]);
  CHECK(out[1].key == a[0]);
  CHECK(out[2].key == a[2]);
  CHECK(out[3].key == b[1]);
  CHECK(out[4].key == b[2]);
  // The owner has those, so the list is what is left; the room is free again.
  CHECK(streamer.want(std::vector<ChunkKey>{c[1]}).first == 1);
  out = finish(pool, streamer);
  REQUIRE(out.size() == 1);
  CHECK(out[0].key == c[1]);
}

TEST_CASE("planet_chunk_stream_a_column_that_is_no_longer_wanted_is_skipped_when_its_turn_comes") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ColumnKey> const columns = testColumns();
  std::vector<ChunkKey> const a = layers(testPlanet, world, columns[0], 0, 1);
  std::vector<ChunkKey> const b = layers(testPlanet, world, columns[1], 0, 1);
  std::vector<ChunkKey> const c = layers(testPlanet, world, columns[2], 0, 1);
  std::vector<ChunkKey> list = a;
  list.insert(list.end(), b.begin(), b.end());
  streamer.want(list);
  // The camera moved: column a is no longer wanted, and column c is.
  std::vector<ChunkKey> next = b;
  next.insert(next.end(), c.begin(), c.end());
  CHECK(streamer.want(next).first == 1);
  planet::ChunkStreamStats const before = streamer.stats();
  CHECK(before.inFlight == 3);
  CHECK(before.cancelledInFlight == 1);
  std::vector<ChunkBuilt> const out = finish(pool, streamer);
  REQUIRE(out.size() == 4);
  CHECK(out[0].key == b[0]);
  CHECK(out[2].key == c[0]);
  planet::ChunkStreamStats const after = streamer.stats();
  CHECK(after.skippedColumns == 1);
  CHECK(after.builtColumns == 2);
  CHECK(after.unwanted == 0); // both were still wanted when they finished
  CHECK(after.inFlight == 0);
  CHECK(after.cancelledInFlight == 0);
  // A skipped column can be wanted again.
  CHECK(streamer.want(a).first == 1);
  CHECK(finish(pool, streamer).size() == 2);
}

TEST_CASE("planet_chunk_stream_a_column_that_finishes_after_it_stopped_being_wanted_is_handed_out_and_counted") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ChunkKey> const a = layers(testPlanet, world, testColumns()[0], 1, 1);
  streamer.want(a);
  pool.runQueued();  // it is built...
  streamer.want({}); // ...and then the owner stops wanting it, before it collects
  std::vector<ChunkBuilt> out;
  CHECK(streamer.collect(out) == 3);
  REQUIRE(out.size() == 3);
  CHECK(streamer.stats().unwanted == 1);
  CHECK(streamer.stats().builtColumns == 1);
}

TEST_CASE("planet_chunk_stream_a_layer_wanted_after_its_column_was_submitted_is_made_by_the_next_job") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ChunkKey> const a = layers(testPlanet, world, testColumns()[0], 0, 1);
  CHECK(streamer.want(std::vector<ChunkKey>{a[0]}).first == 1);
  // The column is out with one layer: wanting a second layer submits nothing (the column is out), and the job makes the first only.
  CHECK(streamer.want(a).first == 0);
  std::vector<ChunkBuilt> out = finish(pool, streamer);
  REQUIRE(out.size() == 1);
  CHECK(out[0].key == a[0]);
  // The owner asks again for what is missing, and the next job of the column makes it.
  CHECK(streamer.want(std::vector<ChunkKey>{a[1]}).first == 1);
  out = finish(pool, streamer);
  REQUIRE(out.size() == 1);
  CHECK(out[0].key == a[1]);
  CHECK(builtHash(out[0]) == builtHash(direct(testPlanet, world, a[1])));
  CHECK(streamer.stats().builtColumns == 2);
}

TEST_CASE("planet_chunk_stream_chunks_the_lattice_cannot_hold_are_refused_and_counted_and_a_chunk_asked_twice_is_made_once") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ChunkKey> const a = layers(testPlanet, world, testColumns()[0], 0, 0);
  std::vector<ChunkKey> const list = {ChunkKey{6, 0, 0, 0}, a[0], ChunkKey{0, -1, 0, 0}, a[0], ChunkKey{0, 312736, 0, 0}, ChunkKey{3, 0, 0, 1 << 26}, a[0]};
  auto const [submitted, refused] = streamer.want(list);
  CHECK(submitted == 1);
  CHECK(refused == 4);
  std::vector<ChunkBuilt> const out = finish(pool, streamer);
  REQUIRE(out.size() == 1); // three times asked, once made
  CHECK(out[0].key == a[0]);
}

TEST_CASE("planet_chunk_stream_a_spent_budget_still_takes_one_column_and_loses_none") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ColumnKey> const columns = testColumns();
  std::vector<ChunkKey> list;
  std::vector<std::size_t> counts;
  for (std::size_t n = 0; n < 4; ++n) {
    std::vector<ChunkKey> const keys = layers(testPlanet, world, columns[n], 0, static_cast<int>(n));
    list.insert(list.end(), keys.begin(), keys.end());
    counts.push_back(keys.size());
  }
  streamer.want(list);
  pool.runQueued();
  std::vector<ChunkBuilt> seen;
  for (std::size_t n = 0; n < 4; ++n) {
    std::vector<ChunkBuilt> out;
    std::size_t const taken = streamer.collect(out, jobs::Budget::microseconds(0));
    CHECK(taken == counts[n]); // the budget is spent from the start: one column a call, and the rest wait in order
    CHECK(out.size() == counts[n]);
    seen.insert(seen.end(), out.begin(), out.end());
  }
  CHECK(seen.size() == list.size());
  for (std::size_t n = 0; n < list.size(); ++n) {
    CHECK(seen[n].key == list[n]);
  }
  std::vector<ChunkBuilt> none;
  CHECK(streamer.collect(none) == 0);
  CHECK(streamer.stats().inFlight == 0);
}

TEST_CASE("planet_chunk_stream_a_streamer_that_goes_with_jobs_queued_does_not_hang_and_leaves_no_job_behind") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  for (unsigned const workers : {0u, 2u}) {
    jobs::JobSystem pool(workers);
    {
      planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
      std::vector<ChunkKey> keys;
      for (ColumnKey const column : testColumns()) {
        for (ChunkKey const key : layers(testPlanet, world, column, 1, 1)) {
          keys.push_back(key);
        }
      }
      streamer.want(keys);
    } // cancelled and waited for
    CHECK(pool.runQueued() == 0);
  }
}

TEST_CASE("planet_chunk_stream_cancelling_all_skips_the_queued_columns_and_hands_none_out") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  std::vector<ChunkKey> keys;
  for (ColumnKey const column : testColumns()) {
    for (ChunkKey const key : layers(testPlanet, world, column, 0, 1)) {
      keys.push_back(key);
    }
  }
  streamer.want(keys);
  streamer.cancelAllAndWait();
  std::vector<ChunkBuilt> out;
  CHECK(streamer.collect(out) == 0);
  CHECK(out.empty());
  planet::ChunkStreamStats const stats = streamer.stats();
  CHECK(stats.skippedColumns == 5);
  CHECK(stats.builtColumns == 0);
  CHECK(stats.inFlight == 0);
}

TEST_CASE("planet_chunk_stream_a_room_of_none_is_one") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  jobs::JobSystem pool(0);
  planet::ChunkStreamOptions options;
  options.maxInFlight = 0;
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world, options);
  std::vector<ChunkKey> keys;
  for (ColumnKey const column : testColumns()) {
    keys.push_back(layers(testPlanet, world, column, 0, 0)[0]);
  }
  CHECK(streamer.want(keys).first == 1);
  CHECK(streamer.stats().inFlight == 1);
}

TEST_CASE("planet_chunk_stream_the_default_room_is_sixteen_columns") {
  planet::ChunkStreamOptions const options;
  CHECK(options.maxInFlight == 16);
  CHECK(options.priority == jobs::Priority::Normal);
}

TEST_CASE("planet_chunk_stream_the_bytes_of_a_mesh_are_its_vertices_and_its_indices") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  planet::ChunkMeshData none;
  CHECK(planet::meshBytes(none) == 0);
  jobs::JobSystem pool(0);
  planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
  streamer.want(layers(testPlanet, world, testColumns()[0], 0, 0));
  std::vector<ChunkBuilt> const out = finish(pool, streamer);
  REQUIRE(out.size() == 1);
  REQUIRE(out[0].mesh != nullptr);
  planet::ChunkMeshData const &mesh = *out[0].mesh;
  CHECK(planet::meshBytes(mesh) == mesh.vertices.size() * 32 + mesh.indices.size() * 4);
  CHECK(planet::meshBytes(mesh) == static_cast<std::uint64_t>(mesh.faces) * (4 * 32 + 6 * 4));
}

// The first values (2026-11-26, ADR 017): the chunks of five columns, seven layers each, from the placeholder rules over the test planet's graph. A change needs a stated reason.
constexpr std::uint64_t goldenStreamedChunksHash = 0xc2fb7c71284ab274ull;

TEST_CASE("planet_chunk_stream_streamed_chunks_are_the_same_at_any_number_of_workers") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = worldOf(testPlanet);
  std::vector<ChunkKey> keys;
  for (ColumnKey const column : testColumns()) {
    for (ChunkKey const key : layers(testPlanet, world, column, 3, 3)) {
      keys.push_back(key);
    }
  }
  std::map<ChunkKey, std::uint64_t> reference;
  for (ChunkKey const key : keys) {
    reference[key] = builtHash(direct(testPlanet, world, key));
  }
  math::Hasher64 total;
  for (auto const &[key, hash] : reference) {
    total.add(hash);
  }
  CHECK(total.digest() == goldenStreamedChunksHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    planet::ChunkStreamOptions options;
    options.maxInFlight = 2;
    planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world, options);
    std::map<ChunkKey, std::uint64_t> got;
    std::vector<ChunkKey> missing = keys;
    for (int round = 0; round < 40 && got.size() < keys.size(); ++round) {
      streamer.want(missing);
      pool.runQueued();
      streamer.waitIdle();
      std::vector<ChunkBuilt> out;
      streamer.collect(out);
      for (ChunkBuilt const &chunk : out) {
        got[chunk.key] = builtHash(chunk);
      }
      std::erase_if(missing, [&got](ChunkKey key) { return got.contains(key); });
    }
    CAPTURE(workers);
    CHECK(got == reference);
  }
}
