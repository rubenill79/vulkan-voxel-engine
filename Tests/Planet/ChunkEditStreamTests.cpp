#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include <doctest/doctest.h>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Planet/ChunkField.hpp"
#include "Support/PlanetFixtures.hpp"

// Edits in the streaming (Docs/adr/018-edits-overlay-and-far-summary.md, section C): a job makes its chunks with the snapshot it was submitted with, a field made with edits is what `generateChunk` gives with
// them at any number of workers, an edit makes exactly the chunks it touches be made again (and shows the old ones until the new ones arrive), a job that began before an edit never puts its answer in, and an
// edit that reaches nothing the field holds does nothing.

namespace {

using planet::Cell;
using planet::CellEdit;
using planet::ChunkBuilt;
using planet::ChunkKey;
using planet::ColumnKey;

using planet_test::colonyEdits;
using planet_test::groundLevelAt;
using planet_test::voxelWorldOf;

std::shared_ptr<gen::Program const> shared(planet_test::TestPlanet const &testPlanet) { return std::make_shared<gen::Program const>(testPlanet.program); }

std::uint64_t builtHash(ChunkBuilt const &chunk) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(chunk.kind));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.lowestSurface)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.highestSurface)));
  if (chunk.mesh) {
    hasher.add(static_cast<std::uint64_t>(chunk.mesh->faces));
    for (auto const &v : chunk.mesh->vertices) {
      for (float const f : v.position) {
        hasher.addFloat(f);
      }
      hasher.addFloat(v.texcoord[0]);
    }
    for (std::uint32_t const index : chunk.mesh->indices) {
      hasher.add(static_cast<std::uint64_t>(index));
    }
  }
  return hasher.digest();
}

/** The chunk as one thing at a time makes it, with the edits. */
ChunkBuilt direct(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, ChunkKey key, planet::EditSnapshot const *edits) {
  planet::ChunkBlocks const blocks = planet::generateChunk(testPlanet.program, testPlanet.height, world, key, memory::threadScratch(), edits);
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

glm::dvec3 groundCamera(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, unsigned face, std::int32_t i, std::int32_t j) {
  return planet::cellCentre(world.lattice, Cell{static_cast<std::uint8_t>(face), i, j, groundLevelAt(testPlanet, world, face, i, j) + 4});
}

planet::FieldOptions smallOptions() {
  planet::FieldOptions options;
  options.loadRadius = 48.0;
  options.keepMargin = 32.0;
  options.reselectDistance = 8.0;
  return options;
}

/** A field and what its caller holds: the hash of each chunk handed out and not dropped, and how many times each was handed out. */
struct Rig {
  planet_test::TestPlanet testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld world = voxelWorldOf(testPlanet);
  jobs::JobSystem pool;
  planet::ChunkField field;
  std::uint64_t frame = 0;
  std::map<ChunkKey, std::uint64_t> held;
  std::map<ChunkKey, std::size_t> times;
  std::set<ChunkKey> droppedKeys;

  explicit Rig(unsigned workers) : pool(workers), field(pool, shared(testPlanet), testPlanet.height, world, smallOptions()) {}

  void update(glm::dvec3 const &position) {
    field.update(position, ++frame, jobs::Budget::unlimited());
    for (ChunkBuilt const &chunk : field.built()) {
      held[chunk.key] = builtHash(chunk);
      ++times[chunk.key];
    }
    for (ChunkKey const key : field.evicted()) {
      held.erase(key);
      droppedKeys.insert(key);
    }
  }

  void settle(glm::dvec3 const &position) {
    for (int round = 0; round < 400; ++round) {
      update(position);
      if (field.settled()) {
        return;
      }
      field.waitIdle();
    }
  }

  /** Every resident chunk against a direct build with `edits`. */
  std::size_t checkAgainstDirect(planet::EditSnapshot const *edits) {
    std::size_t withFaces = 0;
    for (ChunkKey const key : field.resident()) {
      REQUIRE(held.contains(key));
      ChunkBuilt const expected = direct(testPlanet, world, key, edits);
      CHECK(held[key] == builtHash(expected));
      withFaces += expected.mesh ? 1 : 0;
    }
    return withFaces;
  }
};

constexpr std::int32_t centreI = 150000;
constexpr std::int32_t centreJ = 150000;

} // namespace

TEST_CASE("planet_chunk_edit_stream_a_column_job_makes_its_chunks_with_the_snapshot_it_was_submitted_with_and_says_which") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = voxelWorldOf(testPlanet);
  std::int32_t const layer = math::floorDiv<std::int32_t>(groundLevelAt(testPlanet, world, 0, centreI + 12, centreJ + 12), 32);
  std::vector<ChunkKey> keys;
  for (std::int32_t ci = centreI / 32 - 1; ci <= centreI / 32 + 1; ++ci) {
    for (std::int32_t ck = layer - 1; ck <= layer + 1; ++ck) {
      keys.push_back(ChunkKey{0, ci, centreJ / 32, ck});
    }
  }
  planet::EditOverlay overlay(world.lattice);
  REQUIRE(overlay.setMany(colonyEdits(testPlanet, world, 0, centreI + 10, centreJ + 10)).has_value());
  auto const first = overlay.snapshot();
  REQUIRE(overlay.set(Cell{0, centreI + 11, centreJ + 11, groundLevelAt(testPlanet, world, 0, centreI + 11, centreJ + 11) + 20}, planet::blocks::stone).has_value());
  auto const second = overlay.snapshot();
  REQUIRE(first->revision() == 1u);
  REQUIRE(second->revision() == 2u);

  // The chunks come out in the order they finished, which is the workers': what is compared is each phase's hash by key.
  std::map<unsigned, std::vector<std::map<ChunkKey, std::uint64_t>>> hashesByWorkers;
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    jobs::JobSystem pool(workers);
    planet::ChunkStreamer streamer(pool, shared(testPlanet), testPlanet.height, world);
    CHECK(streamer.edits() == nullptr);
    std::vector<std::map<ChunkKey, std::uint64_t>> hashes(3);
    // A column submitted with the first snapshot is made with it even when the overlay has moved on by the time the job runs.
    streamer.setEdits(first);
    REQUIRE(streamer.want(keys).first == 3);
    streamer.setEdits(second);
    streamer.waitIdle();
    std::vector<ChunkBuilt> out;
    streamer.collect(out);
    REQUIRE(out.size() == keys.size());
    std::size_t differing = 0;
    for (ChunkBuilt const &chunk : out) {
      CHECK(chunk.editRevision == 1u);
      ChunkBuilt const expected = direct(testPlanet, world, chunk.key, first.get());
      CHECK(builtHash(chunk) == builtHash(expected));
      differing += builtHash(chunk) != builtHash(direct(testPlanet, world, chunk.key, nullptr)) ? 1 : 0;
      hashes[0][chunk.key] = builtHash(chunk);
    }
    CHECK(differing >= 2); // the colony changes some chunks of these columns: the test would prove nothing otherwise
    // Asked for again after the second snapshot was set, the column is made with that one.
    REQUIRE(streamer.want(keys).first == 3);
    streamer.waitIdle();
    out.clear();
    streamer.collect(out);
    REQUIRE(out.size() == keys.size());
    for (ChunkBuilt const &chunk : out) {
      CHECK(chunk.editRevision == 2u);
      CHECK(builtHash(chunk) == builtHash(direct(testPlanet, world, chunk.key, second.get())));
      hashes[1][chunk.key] = builtHash(chunk);
    }
    // And with no edits at all the chunks are the base's and say revision 0.
    streamer.setEdits(nullptr);
    REQUIRE(streamer.want(keys).first == 3);
    streamer.waitIdle();
    out.clear();
    streamer.collect(out);
    for (ChunkBuilt const &chunk : out) {
      CHECK(chunk.editRevision == 0u);
      CHECK(builtHash(chunk) == builtHash(direct(testPlanet, world, chunk.key, nullptr)));
      hashes[2][chunk.key] = builtHash(chunk);
    }
    hashesByWorkers[workers] = hashes;
  }
  for (unsigned const workers : {1u, 4u, 16u}) {
    CHECK(hashesByWorkers[workers] == hashesByWorkers[0]);
  }
}

TEST_CASE("planet_chunk_edit_stream_a_field_that_settles_with_edits_holds_what_generate_chunk_gives_with_them_at_any_number_of_workers") {
  std::map<unsigned, std::map<ChunkKey, std::uint64_t>> byWorkers;
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    Rig rig(workers);
    planet::EditOverlay overlay(rig.world.lattice);
    auto const change = overlay.setMany(colonyEdits(rig.testPlanet, rig.world, 0, centreI + 10, centreJ + 10));
    REQUIRE(change.has_value());
    // Told of the overlay before anything is made: nothing is resident or in flight, so nothing is stale, and what is made is made with the edits.
    rig.field.edited(overlay.snapshot(), change->chunks);
    CHECK(rig.field.stats().stale == 0);
    rig.settle(groundCamera(rig.testPlanet, rig.world, 0, centreI, centreJ));
    REQUIRE(rig.field.settled());
    CHECK(rig.field.stats().staleDiscarded == 0);
    std::size_t const withFaces = rig.checkAgainstDirect(overlay.snapshot().get());
    CHECK(withFaces > 5);
    byWorkers[workers] = rig.held;
  }
  for (unsigned const workers : {1u, 4u, 16u}) {
    CHECK(byWorkers[workers] == byWorkers[0]);
  }
}

TEST_CASE("planet_chunk_edit_stream_an_edit_makes_exactly_the_chunks_it_touches_be_made_again_and_the_old_ones_stay_until_the_new_ones_come") {
  Rig rig(2);
  glm::dvec3 const camera = groundCamera(rig.testPlanet, rig.world, 0, centreI, centreJ);
  rig.settle(camera);
  REQUIRE(rig.field.settled());
  std::map<ChunkKey, std::uint64_t> const before = rig.held;
  std::map<ChunkKey, std::size_t> const timesBefore = rig.times;
  std::size_t const handedBefore = rig.field.stats().built;
  REQUIRE(rig.checkAgainstDirect(nullptr) > 5);

  planet::EditOverlay overlay(rig.world.lattice);
  auto const change = overlay.setMany(colonyEdits(rig.testPlanet, rig.world, 0, centreI + 10, centreJ + 10));
  REQUIRE(change.has_value());
  rig.field.edited(overlay.snapshot(), change->chunks);

  // The listed chunks that the field holds are stale and still held; the rest are untouched.
  std::set<ChunkKey> const listed(change->chunks.begin(), change->chunks.end());
  std::size_t listedResident = 0;
  for (ChunkKey const key : rig.field.resident()) {
    listedResident += listed.contains(key) ? 1 : 0;
  }
  CHECK(listedResident > 3);
  CHECK(rig.field.stats().stale == listedResident);
  CHECK(!rig.field.settled());
  for (auto const &[key, hash] : before) {
    if (listed.contains(key)) {
      CHECK(rig.field.contains(key)); // still on show
      CHECK(rig.field.info(key)->stale);
    }
  }

  rig.settle(camera);
  REQUIRE(rig.field.settled());
  CHECK(rig.field.stats().stale == 0);
  CHECK(rig.checkAgainstDirect(overlay.snapshot().get()) > 5);
  // Exactly the listed chunks that were resident were made again, once each; the others were not handed out a second time.
  std::size_t again = 0;
  std::size_t changedHash = 0;
  for (auto const &[key, hash] : before) {
    std::size_t const extra = rig.times[key] - timesBefore.at(key);
    if (listed.contains(key)) {
      CHECK(extra == 1u);
      again += extra;
      changedHash += rig.held[key] != hash ? 1 : 0;
    } else {
      CHECK(extra == 0u);
      CHECK(rig.held[key] == hash);
    }
  }
  CHECK(again == listedResident);
  CHECK(rig.field.stats().built == handedBefore + again);
  CHECK(changedHash >= 3); // and the colony did change some of them
  CHECK(rig.droppedKeys.empty()); // nothing was dropped to make room
}

TEST_CASE("planet_chunk_edit_stream_a_job_that_began_before_an_edit_never_puts_its_old_answer_in") {
  Rig rig(0); // no workers: the jobs a first update submits wait in the queue, so "began before the edit" is a state the test stands in
  glm::dvec3 const camera = groundCamera(rig.testPlanet, rig.world, 0, centreI, centreJ);
  rig.update(camera);
  REQUIRE(rig.field.stats().columnsInFlight > 0);
  REQUIRE(rig.held.empty());

  planet::EditOverlay overlay(rig.world.lattice);
  auto const change = overlay.setMany(colonyEdits(rig.testPlanet, rig.world, 0, centreI + 10, centreJ + 10));
  REQUIRE(change.has_value());
  rig.field.edited(overlay.snapshot(), change->chunks);

  rig.settle(camera);
  REQUIRE(rig.field.settled());
  planet::FieldStats const stats = rig.field.stats();
  CHECK(stats.staleDiscarded > 0); // the answers of the jobs that had the old snapshot
  CHECK(stats.stale == 0);
  CHECK(rig.checkAgainstDirect(overlay.snapshot().get()) > 5);
  // No chunk the edit touches was ever handed out with the old blocks: what the caller got first for each of them is already the new one.
  std::size_t listedHeld = 0;
  for (ChunkKey const key : rig.field.resident()) {
    if (std::binary_search(change->chunks.begin(), change->chunks.end(), key)) {
      CHECK(rig.times[key] == 1u);
      ++listedHeld;
    }
  }
  CHECK(listedHeld > 3);
}

TEST_CASE("planet_chunk_edit_stream_an_edit_that_reaches_nothing_the_field_holds_does_nothing_and_the_chunks_are_made_with_it_when_the_camera_comes") {
  Rig rig(2);
  glm::dvec3 const camera = groundCamera(rig.testPlanet, rig.world, 0, centreI, centreJ);
  rig.settle(camera);
  REQUIRE(rig.field.settled());
  std::map<ChunkKey, std::uint64_t> const before = rig.held;
  std::uint64_t const framesBefore = rig.field.stats().scans;

  // Two kilometres away along the row: far from everything the field holds.
  planet::EditOverlay overlay(rig.world.lattice);
  auto const change = overlay.setMany(colonyEdits(rig.testPlanet, rig.world, 0, centreI + 2000, centreJ));
  REQUIRE(change.has_value());
  rig.field.edited(overlay.snapshot(), change->chunks);
  CHECK(rig.field.stats().stale == 0);
  rig.settle(camera);
  CHECK(rig.field.settled());
  CHECK(rig.held == before);
  CHECK(rig.field.stats().staleDiscarded == 0);
  CHECK(rig.field.stats().evictedStale == 0);
  (void)framesBefore;

  // The camera goes there: the field makes the chunks with the edits (it was told of the overlay, so every job is submitted with it).
  glm::dvec3 const there = groundCamera(rig.testPlanet, rig.world, 0, centreI + 2005, centreJ + 5);
  rig.settle(there);
  REQUIRE(rig.field.settled());
  CHECK(rig.checkAgainstDirect(overlay.snapshot().get()) > 5);
}

TEST_CASE("planet_chunk_edit_stream_a_stale_chunk_that_only_the_margin_keeps_is_dropped_and_one_that_is_wanted_is_kept_and_made_again") {
  Rig rig(2);
  glm::dvec3 const start = groundCamera(rig.testPlanet, rig.world, 0, centreI, centreJ);
  rig.settle(start);
  REQUIRE(rig.field.settled());
  // Walk 20 m along the row: the chunks behind that are no longer wanted stay (the margin is 32 m) until something makes them stale.
  glm::dvec3 const there = groundCamera(rig.testPlanet, rig.world, 0, centreI + 20, centreJ);
  rig.settle(there);
  REQUIRE(rig.field.settled());
  std::set<ChunkKey> const wanted(rig.field.wanted().begin(), rig.field.wanted().end());
  std::vector<ChunkKey> kept;
  std::vector<ChunkKey> inUse;
  for (ChunkKey const key : rig.field.resident()) {
    (wanted.contains(key) ? inUse : kept).push_back(key);
  }
  REQUIRE(!kept.empty()); // the margin kept some
  REQUIRE(!inUse.empty());
  ChunkKey const margin = kept.front();
  ChunkKey const wantedOne = inUse.front();
  std::uint64_t const keptDropsBefore = rig.field.stats().evictedStale;

  planet::EditOverlay overlay(rig.world.lattice);
  auto const change = overlay.setMany(std::vector<CellEdit>{{planet::cellOfLocal(margin, 16 * 1024 + 16 * 32 + 16), planet::blocks::stone}, {planet::cellOfLocal(wantedOne, 16 * 1024 + 16 * 32 + 16), planet::blocks::stone}});
  REQUIRE(change.has_value());
  rig.field.edited(overlay.snapshot(), change->chunks);
  rig.update(there);
  CHECK(!rig.field.contains(margin)); // dropped: a stale mesh at the edge of the margin is wrong, and cheap to make again
  CHECK(rig.droppedKeys.contains(margin));
  CHECK(rig.field.stats().evictedStale > keptDropsBefore);
  CHECK(rig.field.contains(wantedOne)); // wanted: kept on show while it is made again
  rig.settle(there);
  REQUIRE(rig.field.settled());
  CHECK(rig.field.contains(wantedOne));
  CHECK(rig.checkAgainstDirect(overlay.snapshot().get()) > 5);
}
