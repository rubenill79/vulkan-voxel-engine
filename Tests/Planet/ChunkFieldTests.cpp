#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Planet/ChunkField.hpp"
#include "Support/PlanetFixtures.hpp"

// The chunks around a camera (Docs/adr/017-streaming-chunks-and-the-hand-over.md, section C): what is wanted, what stays (a margin of hysteresis, a memory budget under LRU), what is handed out
// and what is dropped, the same set at any number of workers, and a settled field that does no work.

namespace {

using planet::ChunkKey;

std::shared_ptr<gen::Program const> shared(planet_test::TestPlanet const &testPlanet) { return std::make_shared<gen::Program const>(testPlanet.program); }

planet::VoxelWorld worldOf(planet_test::TestPlanet const &testPlanet) {
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.lattice = planet::makeLattice(world.shape.radius);
  return world;
}

/** A point in the middle of the layer of chunks that holds the ground at cell `(i, j)` of a face: within a chunk of the surface. */
glm::dvec3 groundCamera(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, unsigned face, std::int32_t i, std::int32_t j) {
  ChunkKey const column{static_cast<std::uint8_t>(face), math::floorDiv<std::int32_t>(i, 32), math::floorDiv<std::int32_t>(j, 32), 0};
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, column, heights);
  std::int32_t const level = planet::surfaceLevel(world, heights[(planet::paddedCells / 2) * planet::paddedCells + planet::paddedCells / 2]);
  return planet::cellCentre(world.lattice, planet::Cell{static_cast<std::uint8_t>(face), i, j, level + 4});
}

std::uint64_t builtHash(planet::ChunkBuilt const &chunk) {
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

/** A field with its pool and the bookkeeping that every test wants: what was handed out, what was dropped, and whether either was ever said twice. */
struct Rig {
  planet_test::TestPlanet testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld world = worldOf(testPlanet);
  jobs::JobSystem pool;
  planet::ChunkField field;
  std::uint64_t frame = 0;
  /** What the caller holds: handed out and not yet dropped. */
  std::map<ChunkKey, std::uint64_t> held;
  /** The frame each held chunk was handed out in. */
  std::map<ChunkKey, std::uint64_t> builtIn;
  std::size_t handedOut = 0;
  std::size_t dropped = 0;
  std::size_t handedOutTwice = 0;
  std::size_t droppedUnheld = 0;

  explicit Rig(unsigned workers, planet::FieldOptions options)
      : pool(workers), field(pool, shared(testPlanet), testPlanet.height, world, options) {}

  void update(glm::dvec3 const &position, jobs::Budget budget = jobs::Budget::unlimited()) {
    field.update(position, ++frame, budget);
    for (planet::ChunkBuilt const &chunk : field.built()) {
      ++handedOut;
      handedOutTwice += held.contains(chunk.key) ? 1 : 0;
      held[chunk.key] = builtHash(chunk);
      builtIn[chunk.key] = frame;
    }
    for (ChunkKey const key : field.evicted()) {
      ++dropped;
      droppedUnheld += held.erase(key) == 0 ? 1 : 0;
    }
  }

  /** Update, wait for the jobs and update again until the field has settled (or 400 rounds). */
  void settle(glm::dvec3 const &position) {
    for (int round = 0; round < 400; ++round) {
      update(position);
      if (field.settled()) {
        return;
      }
      field.waitIdle();
    }
  }
};

planet::FieldOptions smallOptions() {
  planet::FieldOptions options;
  options.loadRadius = 48.0;
  options.keepMargin = 32.0;
  options.reselectDistance = 8.0;
  return options;
}

} // namespace

TEST_CASE("planet_chunk_field_the_options_have_the_written_defaults_and_are_refused_in_a_sentence_at_each_edge") {
  planet::FieldOptions const defaults;
  CHECK(defaults.loadRadius == 192.0);
  CHECK(defaults.keepMargin == 64.0);
  CHECK(defaults.reselectDistance == 8.0);
  CHECK(defaults.maxRequest == 512);
  CHECK(defaults.budgetBytes == (std::uint64_t{512} << 20));
  CHECK(defaults.stream.maxInFlight == 16);
  CHECK(!planet::checkFieldOptions(defaults).has_value());

  auto const problem = [](auto change) {
    planet::FieldOptions options;
    change(options);
    return planet::checkFieldOptions(options).value_or("");
  };
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  constexpr double inf = std::numeric_limits<double>::infinity();
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = 0.0; }).find("the load radius must be above 0") != std::string::npos); // not the reselect distance's sentence, which also says "load radius"
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = -1.0; }).find("load radius") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = nan; }).find("load radius") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = inf; }).find("load radius") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = 1024.5; }).find("(it is 1024.5)") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = 1024.0; o.reselectDistance = 8.0; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.loadRadius = 0.5; o.reselectDistance = 0.5; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.keepMargin = -0.5; }).find("keep margin") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.keepMargin = nan; }).find("keep margin") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.keepMargin = 1025.0; }).find("keep margin") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.keepMargin = 0.0; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.keepMargin = 1024.0; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.reselectDistance = 0.0; }).find("reselect distance") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.reselectDistance = nan; }).find("reselect distance") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.reselectDistance = 192.5; }).find("reselect distance") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.reselectDistance = 192.0; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.maxRequest = 0; }).find("1 to 65536") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.maxRequest = 65537; }).find("(it is 65537)") != std::string::npos);
  CHECK(problem([](planet::FieldOptions &o) { o.maxRequest = 1; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.maxRequest = 65536; }).empty());
  CHECK(problem([](planet::FieldOptions &o) { o.budgetBytes = 0; }).empty());
}

TEST_CASE("planet_chunk_field_a_chunks_centre_is_the_centre_of_its_middle_cell") {
  Rig rig(0, smallOptions());
  ChunkKey const key{2, 1000, 2000, 7};
  glm::dvec3 const expected = planet::cellCentre(rig.world.lattice, planet::Cell{2, 1000 * 32 + 16, 2000 * 32 + 16, 7 * 32 + 16});
  CHECK(rig.field.chunkCentre(key) == expected);
  // The chunk's own cells are within the bound the field uses for "near enough" (half a diagonal of 32 cells and a margin).
  glm::dvec3 const corner = planet::chunkOrigin(rig.world.lattice, key);
  CHECK(glm::length(corner - expected) < 42.0);
  CHECK(glm::length(corner - expected) > 20.0);
  // A chunk at the end of a face, on the layer limit, has a centre that does not wrap in 32 bits.
  ChunkKey const far{1, 312735, 312735, (1 << 26) - 1};
  glm::dvec3 const highest = rig.field.chunkCentre(far);
  CHECK(std::isfinite(highest.x));
  CHECK(glm::length(highest) > 2.14e9); // 2^31 metres out (the last layer of the int32's range), not wrapped to a negative layer
  CHECK(glm::length(highest) < 2.16e9);
}

TEST_CASE("planet_chunk_field_after_a_flight_the_wanted_chunks_are_resident_at_any_number_of_workers_with_the_same_chunks") {
  struct Snapshot {
    std::vector<ChunkKey> resident;
    std::map<ChunkKey, std::uint64_t> hashes;
    std::vector<ChunkKey> wanted;
  };
  std::vector<std::vector<Snapshot>> byWorkers;
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    Rig rig(workers, smallOptions());
    std::vector<Snapshot> snapshots;
    // Six places 5 m apart along a row of the face: the wanted set is made again at about every second one.
    for (std::int32_t step = 0; step < 6; ++step) {
      glm::dvec3 const camera = groundCamera(rig.testPlanet, rig.world, 0, 150000 + 5 * step, 150000);
      rig.settle(camera);
      REQUIRE(rig.field.settled());
      std::vector<ChunkKey> const wanted(rig.field.wanted().begin(), rig.field.wanted().end());
      std::set<ChunkKey> const resident = [&] {
        std::vector<ChunkKey> const keys = rig.field.resident();
        return std::set<ChunkKey>(keys.begin(), keys.end());
      }();
      CHECK(!wanted.empty());
      for (ChunkKey const key : wanted) {
        CHECK(resident.contains(key));
      }
      CHECK(rig.field.stats().missing == 0);
      CHECK(rig.field.stats().columnsInFlight == 0);
      // What the caller holds is what the field says is resident, chunk for chunk.
      CHECK(rig.held.size() == resident.size());
      for (ChunkKey const key : resident) {
        CHECK(rig.held.contains(key));
      }
      snapshots.push_back({rig.field.resident(), rig.held, wanted});
    }
    CHECK(rig.handedOutTwice == 0);
    CHECK(rig.droppedUnheld == 0);
    byWorkers.push_back(std::move(snapshots));
  }
  for (std::size_t n = 1; n < byWorkers.size(); ++n) {
    REQUIRE(byWorkers[n].size() == byWorkers[0].size());
    for (std::size_t step = 0; step < byWorkers[0].size(); ++step) {
      CAPTURE(n);
      CAPTURE(step);
      CHECK(byWorkers[n][step].resident == byWorkers[0][step].resident);
      CHECK(byWorkers[n][step].wanted == byWorkers[0][step].wanted);
      CHECK(byWorkers[n][step].hashes == byWorkers[0][step].hashes);
    }
  }
}

TEST_CASE("planet_chunk_field_a_resident_chunk_is_the_chunk_generate_and_mesh_make_and_the_wanted_are_in_columns_nearest_first") {
  Rig rig(2, smallOptions());
  glm::dvec3 const camera = groundCamera(rig.testPlanet, rig.world, 3, 40000, 90000);
  rig.settle(camera);
  REQUIRE(rig.field.settled());
  std::span<ChunkKey const> const wanted = rig.field.wanted();
  REQUIRE(wanted.size() > 20);
  // By column: a column is one run of the list (so one job and one sampling), the columns come nearest first by their nearest chunk (ties by key) and a column's chunks nearest first (ties by
  // key): the same list on every machine.
  auto const distanceOf = [&](ChunkKey key) { return glm::length(rig.field.chunkCentre(key) - camera); };
  std::set<planet::ColumnKey> seen;
  double previousNearest = -1.0;
  planet::ColumnKey previousColumn{};
  std::size_t columns = 0;
  std::size_t multiChunkColumns = 0;
  for (std::size_t at = 0; at < wanted.size();) {
    planet::ColumnKey const column = planet::columnOf(wanted[at]);
    CHECK(seen.insert(column).second); // a column does not come back later
    double const nearest = distanceOf(wanted[at]);
    std::size_t end = at + 1;
    while (end < wanted.size() && planet::columnOf(wanted[end]) == column) {
      double const before = distanceOf(wanted[end - 1]);
      double const here = distanceOf(wanted[end]);
      CHECK(before <= here); // the first of a column is its nearest, and the rest follow nearest first
      if (before == here) {
        CHECK(wanted[end - 1] < wanted[end]);
      }
      ++end;
    }
    if (columns > 0) {
      CHECK(previousNearest <= nearest);
      if (previousNearest == nearest) {
        CHECK(previousColumn < column);
      }
    }
    previousNearest = nearest;
    previousColumn = column;
    multiChunkColumns += end - at > 1 ? 1 : 0;
    ++columns;
    at = end;
  }
  CHECK(columns > 3);
  CHECK(multiChunkColumns == columns); // the ball of 48 m spans several layers wherever it is
  // The wanted set is what `chunksAround` says, as a set.
  std::vector<ChunkKey> const around = planet::chunksAround(rig.world.lattice, camera, 48.0);
  std::vector<ChunkKey> sorted(wanted.begin(), wanted.end());
  std::sort(sorted.begin(), sorted.end());
  CHECK(sorted == around);
  // And each resident chunk is the chunk a direct build gives (a sample of them: the Mixed ones with faces, and the others).
  std::size_t checkedWithFaces = 0;
  std::size_t checkedWithout = 0;
  for (ChunkKey const key : wanted) {
    planet::ChunkBlocks const blocks = planet::generateChunk(rig.testPlanet.program, rig.testPlanet.height, rig.world, key);
    std::optional<planet::ChunkInfo> const info = rig.field.info(key);
    REQUIRE(info.has_value());
    CHECK(info->kind == blocks.kind);
    if (blocks.kind == planet::ChunkKind::Mixed) {
      planet::ChunkMeshData const mesh = planet::buildChunkMesh(rig.world, blocks);
      CHECK(info->faces == mesh.faces);
      CHECK(info->bytes == (mesh.faces > 0 ? planet::meshBytes(mesh) : 0));
      checkedWithFaces += mesh.faces > 0 ? 1 : 0;
    } else {
      CHECK(info->faces == 0);
      CHECK(info->bytes == 0);
      ++checkedWithout;
    }
  }
  CHECK(checkedWithFaces > 0);
  CHECK(checkedWithout > 0);
  CHECK(!rig.field.info(ChunkKey{5, 5, 5, 5}).has_value());
  CHECK(!rig.field.contains(ChunkKey{5, 5, 5, 5}));
  std::uint64_t bytes = 0;
  for (ChunkKey const key : rig.field.resident()) {
    bytes += rig.field.info(key)->bytes;
  }
  CHECK(rig.field.stats().residentBytes == bytes);
  CHECK(rig.field.stats().resident == rig.field.resident().size());
  CHECK(rig.field.stats().wanted == wanted.size());
  CHECK(rig.field.stats().built == rig.handedOut);
}

TEST_CASE("planet_chunk_field_a_camera_that_goes_back_and_forth_inside_the_margin_makes_nothing_twice_and_without_a_margin_it_does") {
  for (double const margin : {32.0, 0.0}) {
    CAPTURE(margin);
    planet::FieldOptions options = smallOptions();
    options.keepMargin = margin;
    Rig rig(0, options);
    glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
    glm::dvec3 const b = groundCamera(rig.testPlanet, rig.world, 0, 150014, 150000);
    rig.settle(a);
    std::size_t const first = rig.handedOut;
    rig.settle(b);
    std::size_t const afterB = rig.handedOut;
    CHECK(afterB > first); // the far side of the ball is new
    rig.settle(a);
    std::size_t const back = rig.handedOut - afterB;
    if (margin > 0.0) {
      // Everything that was wanted at a is still held at b, because it is within the margin: nothing to make on the way back.
      CHECK(back == 0);
      CHECK(rig.field.evicted().empty());
    } else {
      // The control: with no margin the chunks that b did not want were dropped, and a wants them again.
      CHECK(back > 0);
    }
    CHECK(rig.handedOutTwice == 0); // dropped first, so made again and not held twice
  }
}

TEST_CASE("planet_chunk_field_a_camera_that_flies_far_drops_what_it_left_once_each_and_keeps_only_what_is_near") {
  Rig rig(0, smallOptions());
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.settle(a);
  std::set<ChunkKey> const atA = [&] {
    std::vector<ChunkKey> const keys = rig.field.resident();
    return std::set<ChunkKey>(keys.begin(), keys.end());
  }();
  glm::dvec3 const b = groundCamera(rig.testPlanet, rig.world, 0, 150000 + 400, 150000);
  rig.update(b);
  // Every chunk of a is far from b: all of them dropped, in the one update that noticed, each key said once.
  CHECK(rig.field.evicted().size() == atA.size());
  std::set<ChunkKey> const said(rig.field.evicted().begin(), rig.field.evicted().end());
  CHECK(said == atA);
  CHECK(rig.droppedUnheld == 0);
  CHECK(rig.field.stats().evictedByDistance == atA.size());
  CHECK(rig.field.stats().evictedByBudget == 0);
  rig.settle(b);
  CHECK(rig.droppedUnheld == 0); // the list is the last update's: a key said once is not said again by the updates that follow
  CHECK(rig.dropped == atA.size());
  // What stays is the wanted set and what is near it: nothing farther than the load radius plus the margin and the chunk's own size from b.
  std::set<ChunkKey> const wantedAtB(rig.field.wanted().begin(), rig.field.wanted().end());
  for (ChunkKey const key : rig.field.resident()) {
    CHECK((wantedAtB.contains(key) || glm::length(rig.field.chunkCentre(key) - b) - 42.0 <= 48.0 + 32.0));
    CHECK(!atA.contains(key));
  }
}

TEST_CASE("planet_chunk_field_a_budget_drops_the_oldest_chunks_outside_the_wanted_set_and_never_one_of_it") {
  // First a run with no budget, to know the bytes: at a, then at b 22 m on.
  glm::dvec3 a;
  glm::dvec3 b;
  std::uint64_t total = 0;
  std::uint64_t wantedBytes = 0;
  {
    Rig rig(0, smallOptions());
    a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
    b = groundCamera(rig.testPlanet, rig.world, 0, 150022, 150000);
    rig.settle(a);
    rig.settle(b);
    total = rig.field.stats().residentBytes;
    for (ChunkKey const key : rig.field.wanted()) {
      wantedBytes += rig.field.info(key)->bytes;
    }
    CHECK(total > wantedBytes); // there is something to drop
    CHECK(rig.field.stats().evictedByBudget == 0);
    CHECK(!rig.field.stats().overBudget);
  }
  planet::FieldOptions options = smallOptions();
  options.budgetBytes = (total + wantedBytes) / 2;
  Rig rig(0, options);
  rig.settle(a);
  rig.settle(b);
  planet::FieldStats const stats = rig.field.stats();
  CHECK(stats.evictedByBudget > 0);
  CHECK(!stats.overBudget);
  CHECK(stats.residentBytes <= options.budgetBytes);
  // Every wanted chunk is resident.
  for (ChunkKey const key : rig.field.wanted()) {
    CHECK(rig.field.contains(key));
  }
  // Least recently used first: no chunk that stayed outside the wanted set is older than one that was dropped by the budget. The frame of a chunk outside the set is the one it was handed out in.
  std::set<ChunkKey> const wanted(rig.field.wanted().begin(), rig.field.wanted().end());
  std::set<ChunkKey> const resident = [&] {
    std::vector<ChunkKey> const keys = rig.field.resident();
    return std::set<ChunkKey>(keys.begin(), keys.end());
  }();
  std::vector<ChunkKey> kept;
  for (ChunkKey const key : resident) {
    if (!wanted.contains(key)) {
      kept.push_back(key);
    }
  }
  std::vector<ChunkKey> gone;
  for (auto const &[key, frame] : rig.builtIn) {
    if (!resident.contains(key) && !wanted.contains(key)) {
      gone.push_back(key);
    }
  }
  CHECK(!gone.empty());
  CHECK(!kept.empty());
  for (ChunkKey const dropped : gone) {
    for (ChunkKey const stayed : kept) {
      CHECK(rig.builtIn.at(dropped) <= rig.builtIn.at(stayed));
    }
  }
  CHECK(rig.droppedUnheld == 0);
  CHECK(rig.handedOutTwice == 0);
}

TEST_CASE("planet_chunk_field_a_budget_that_the_wanted_set_alone_passes_is_reported_and_not_obeyed") {
  planet::FieldOptions options = smallOptions();
  options.budgetBytes = 1;
  Rig rig(0, options);
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.settle(a);
  planet::FieldStats const stats = rig.field.stats();
  CHECK(stats.overBudget);
  CHECK(stats.residentBytes > 1);
  CHECK(stats.evictedByBudget == 0); // nothing outside the wanted set to drop
  CHECK(stats.missing == 0);
  CHECK(rig.field.settled());
  // Moving away drops what is no longer wanted, even within the margin, because the budget asks for it.
  glm::dvec3 const b = groundCamera(rig.testPlanet, rig.world, 0, 150030, 150000);
  rig.settle(b);
  CHECK(rig.field.stats().evictedByBudget > 0);
  CHECK(rig.field.resident().size() == rig.field.wanted().size());
  CHECK(rig.field.stats().overBudget);
}

TEST_CASE("planet_chunk_field_a_settled_field_with_a_still_camera_does_no_work") {
  Rig rig(1, smallOptions());
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.settle(a);
  REQUIRE(rig.field.settled());
  planet::FieldStats const before = rig.field.stats();
  for (int n = 0; n < 5; ++n) {
    rig.update(a);
    CHECK(rig.field.built().empty());
    CHECK(rig.field.evicted().empty());
    CHECK(rig.field.settled());
  }
  planet::FieldStats const after = rig.field.stats();
  CHECK(after.selections == before.selections);
  CHECK(after.scans == before.scans);
  CHECK(after.built == before.built);
  // Moving less than the reselect distance does not make the set again either (and 8 m exactly does).
  rig.update(a + glm::dvec3(7.9, 0.0, 0.0));
  CHECK(rig.field.stats().selections == before.selections);
  rig.update(a + glm::dvec3(8.0, 0.0, 0.0));
  CHECK(rig.field.stats().selections == before.selections + 1);
  // The reselect is measured from where the set was made, not from the last update: a creep of 3 m a frame reselects every third frame.
  std::uint64_t const selections = rig.field.stats().selections;
  for (int n = 1; n <= 6; ++n) {
    rig.update(a + glm::dvec3(8.0 + 3.0 * n, 0.0, 0.0));
  }
  CHECK(rig.field.stats().selections == selections + 2);
}

TEST_CASE("planet_chunk_field_a_spent_budget_takes_one_column_an_update_and_the_field_still_settles") {
  Rig rig(0, smallOptions());
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  int rounds = 0;
  std::size_t largest = 0;
  while (rounds < 2000) {
    rig.update(a, jobs::Budget::microseconds(0));
    largest = std::max(largest, rig.field.built().size());
    ++rounds;
    if (rig.field.settled()) {
      break;
    }
    rig.field.waitIdle();
  }
  CHECK(rig.field.settled());
  CHECK(rig.field.stats().missing == 0);
  // A column is at most 32 layers of a ball of 48 m (3 chunks of layers) and a few more: never the whole ball in one update.
  CHECK(largest > 0);
  CHECK(largest < rig.field.wanted().size());
}

TEST_CASE("planet_chunk_field_no_more_than_the_most_requested_chunks_are_asked_for_in_one_update") {
  planet::FieldOptions options = smallOptions();
  options.maxRequest = 3;
  Rig rig(0, options);
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.update(a);
  // The wanted set is far more than 3, the first request is of at most 3 chunks: at most 3 columns, and in the nearest first order.
  CHECK(rig.field.wanted().size() > 3);
  CHECK(rig.field.streamStats().submittedColumns <= 3);
  CHECK(rig.field.streamStats().submittedColumns >= 1);
  rig.settle(a);
  CHECK(rig.field.settled());
  CHECK(rig.field.stats().missing == 0);
}

TEST_CASE("planet_chunk_field_each_column_is_sampled_once_when_all_its_chunks_are_asked_for_together_and_at_most_once_more_for_each_cut") {
  for (std::size_t const maxRequest : {std::size_t{512}, std::size_t{7}}) {
    CAPTURE(maxRequest);
    planet::FieldOptions options = smallOptions();
    options.maxRequest = maxRequest;
    Rig rig(0, options);
    glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
    rig.settle(a);
    REQUIRE(rig.field.settled());
    std::set<planet::ColumnKey> columns;
    for (ChunkKey const key : rig.field.wanted()) {
      columns.insert(planet::columnOf(key));
    }
    CHECK(columns.size() > 3);
    CHECK(rig.field.wanted().size() > 20);
    std::uint64_t const samplings = rig.field.streamStats().builtColumns;
    CHECK(samplings >= columns.size());
    if (maxRequest >= rig.field.wanted().size()) {
      CHECK(samplings == columns.size()); // one scan asks for everything: one job for each column, one sampling
    } else {
      // Each scan can cut one column in two: the cut one is sampled again for the chunks that were left.
      CHECK(samplings <= columns.size() + rig.field.stats().scans);
    }
  }
}

TEST_CASE("planet_chunk_field_a_column_that_finishes_after_the_camera_left_is_dropped_on_arrival_and_counted") {
  Rig rig(0, smallOptions());
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.update(a);
  rig.pool.runQueued(); // the first columns are made
  glm::dvec3 const b = groundCamera(rig.testPlanet, rig.world, 0, 150000 + 900, 150000);
  rig.update(b);
  // What arrived was for a, and b is nowhere near it.
  CHECK(rig.field.stats().discarded > 0);
  CHECK(rig.field.built().empty());
  CHECK(rig.held.empty());
  CHECK(rig.field.resident().empty());
  rig.settle(b);
  CHECK(rig.field.settled());
  CHECK(rig.field.stats().missing == 0);
}

#ifndef NDEBUG
namespace {
std::size_t countedFailures = 0;
void countingHandler(assertion::Failure const &) { ++countedFailures; }
} // namespace

TEST_CASE("planet_chunk_field_a_frame_of_zero_or_one_that_goes_back_is_a_failed_assertion") {
  assertion::ScopedHandler const handler(&countingHandler);
  Rig rig(0, smallOptions());
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  countedFailures = 0;
  rig.field.update(a, 0);
  CHECK(countedFailures == 1);
  rig.field.update(a, 5);
  CHECK(countedFailures == 1);
  rig.field.update(a, 4);
  CHECK(countedFailures == 2);
  rig.field.update(a, 5);
  CHECK(countedFailures == 2);
}
#endif

TEST_CASE("planet_chunk_field_options_that_fail_the_check_are_a_failed_check_at_construction") {
  struct Handler {
    static std::size_t &count() {
      static std::size_t value = 0;
      return value;
    }
    static void handle(assertion::Failure const &) { ++count(); }
  };
  assertion::ScopedHandler const handler(&Handler::handle);
  Handler::count() = 0;
  planet::FieldOptions options;
  options.loadRadius = -1.0;
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  jobs::JobSystem pool(0);
  planet::ChunkField field(pool, shared(testPlanet), testPlanet.height, worldOf(testPlanet), options);
  CHECK(Handler::count() == 1);
}

TEST_CASE("planet_chunk_field_a_new_field_has_selected_scanned_made_and_dropped_nothing") {
  Rig rig(0, smallOptions());
  planet::FieldStats const stats = rig.field.stats();
  CHECK(stats.wanted == 0);
  CHECK(stats.resident == 0);
  CHECK(stats.residentBytes == 0);
  CHECK(stats.selections == 0);
  CHECK(stats.scans == 0);
  CHECK(stats.built == 0);
  CHECK(stats.discarded == 0);
  CHECK(stats.evictedByDistance == 0);
  CHECK(stats.evictedByBudget == 0);
  CHECK(stats.missing == 0);
  CHECK(stats.columnsInFlight == 0);
  CHECK(!stats.overBudget);
  CHECK(!rig.field.settled());
  CHECK(rig.field.wanted().empty());
  CHECK(rig.field.built().empty());
  CHECK(rig.field.evicted().empty());
  CHECK(rig.field.resident().empty());
  CHECK(rig.field.streamStats().submittedColumns == 0);
  CHECK(rig.field.streamStats().inFlight == 0);
}

TEST_CASE("planet_chunk_field_the_columns_that_are_out_are_counted_in_the_stats") {
  Rig rig(0, smallOptions());
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.update(a);
  planet::FieldStats const stats = rig.field.stats();
  CHECK(stats.columnsInFlight == planet::ChunkStreamOptions{}.maxInFlight); // the ball has more columns than the room
  CHECK(stats.columnsInFlight == rig.field.streamStats().inFlight);
  CHECK(stats.selections == 1);
  CHECK(stats.scans == 1);
  CHECK(stats.missing == stats.wanted); // nothing has finished
}

TEST_CASE("planet_chunk_field_columns_of_one_chunk_come_nearest_first_whatever_their_order_by_key") {
  // A ball of 4 m at a corner of four columns, in the middle of a layer: every column holds one chunk of the list, so the order of the list is the order of the chunks' distances (ties by key) and
  // nothing else. A run of a column that took its neighbour for its own chunk would put the pair in the order of the first one's distance.
  planet::FieldOptions options;
  options.loadRadius = 4.0;
  options.keepMargin = 0.0;
  options.reselectDistance = 2.0;
  Rig rig(0, options);
  glm::dvec3 const camera = planet::cellCentre(rig.world.lattice, planet::Cell{0, 150010, 150013, 16});
  std::vector<ChunkKey> const around = planet::chunksAround(rig.world.lattice, camera, options.loadRadius);
  std::set<planet::ColumnKey> columns;
  for (ChunkKey const key : around) {
    columns.insert(planet::columnOf(key));
  }
  REQUIRE(around.size() >= 4);
  REQUIRE(columns.size() == around.size()); // one chunk in each column
  std::vector<std::pair<double, ChunkKey>> expected;
  for (ChunkKey const key : around) {
    expected.emplace_back(glm::length(rig.field.chunkCentre(key) - camera), key);
  }
  std::sort(expected.begin(), expected.end());
  rig.update(camera);
  std::span<ChunkKey const> const wanted = rig.field.wanted();
  REQUIRE(wanted.size() == expected.size());
  for (std::size_t n = 0; n < expected.size(); ++n) {
    CHECK(wanted[n] == expected[n].second);
  }
}

TEST_CASE("planet_chunk_field_a_chunk_that_arrives_after_the_camera_moved_but_is_still_near_is_kept_handed_out_and_not_dropped_in_the_same_update") {
  // The budget is 1 byte, so anything that may be dropped is dropped: a chunk that is not wanted any more but is within the margin, and that arrives in this very update, must stay (the caller
  // is handed it, and a chunk that is handed out and dropped in one update is a mesh made for nothing).
  planet::FieldOptions options = smallOptions();
  options.budgetBytes = 1;
  Rig rig(0, options);
  glm::dvec3 const a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  glm::dvec3 const b = groundCamera(rig.testPlanet, rig.world, 0, 150000 + 40, 150000);
  rig.update(a);
  rig.pool.runQueued(); // the first columns are made, for a
  rig.update(b);        // the camera has moved, and they are taken
  std::set<ChunkKey> const wantedAtB(rig.field.wanted().begin(), rig.field.wanted().end());
  std::set<ChunkKey> const dropped(rig.field.evicted().begin(), rig.field.evicted().end());
  REQUIRE(!rig.field.built().empty());
  std::size_t nearButNotWanted = 0;
  for (planet::ChunkBuilt const &chunk : rig.field.built()) {
    CHECK(!dropped.contains(chunk.key));
    CHECK(rig.field.contains(chunk.key));
    nearButNotWanted += wantedAtB.contains(chunk.key) ? 0 : 1;
  }
  CHECK(nearButNotWanted > 0); // the case the test is about is there
  CHECK(rig.field.stats().discarded == 0);
  CHECK(rig.field.stats().evictedByBudget == 0);
  CHECK(rig.field.stats().overBudget);
}

TEST_CASE("planet_chunk_field_a_field_that_leaves_the_ground_for_the_sky_is_no_longer_over_its_budget") {
  planet::FieldOptions options = smallOptions();
  options.budgetBytes = 1;
  Rig rig(0, options);
  glm::dvec3 const ground = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
  rig.settle(ground);
  CHECK(rig.field.stats().overBudget);
  CHECK(rig.field.stats().residentBytes > 1);
  planet::Cell above = planet::cellAt(rig.world.lattice, ground);
  above.k += 3000; // 3 km up: only air, which has no mesh
  rig.settle(planet::cellCentre(rig.world.lattice, above));
  CHECK(rig.field.settled());
  CHECK(rig.field.stats().residentBytes == 0);
  CHECK(!rig.field.stats().overBudget);
}

namespace {

/**
 * The rule of the budget as an outsider sees it, kept apart from the field's own bookkeeping: a chunk's frame is the one it was handed out in, or the last selection in which it was wanted; what the
 * budget drops is the oldest of the chunks that are not wanted and not new, in the order of (frame, key), as few as bring the bytes under the budget.
 */
struct LruModel {
  std::map<ChunkKey, std::uint64_t> frame;
  std::map<ChunkKey, std::uint64_t> bytes;
  std::uint64_t selections = 0;
};

/** Update the rig at `position` and check what the budget dropped against the model. Returns the keys it dropped. */
std::set<ChunkKey> checkedUpdate(Rig &rig, LruModel &model, glm::dvec3 const &position, std::uint64_t budget) {
  rig.update(position);
  std::uint64_t const frame = rig.frame;
  planet::FieldStats const stats = rig.field.stats();
  CHECK(stats.evictedByDistance == 0); // these walks stay inside the margin: only the budget drops chunks
  for (planet::ChunkBuilt const &chunk : rig.field.built()) {
    model.frame[chunk.key] = frame;
    model.bytes[chunk.key] = chunk.mesh ? planet::meshBytes(*chunk.mesh) : 0;
  }
  if (stats.selections != model.selections) {
    model.selections = stats.selections;
    for (ChunkKey const key : rig.field.wanted()) {
      auto const at = model.frame.find(key);
      if (at != model.frame.end()) {
        at->second = std::max(at->second, frame);
      }
    }
  }
  std::set<ChunkKey> const wanted(rig.field.wanted().begin(), rig.field.wanted().end());
  struct Candidate {
    std::uint64_t frame;
    ChunkKey key;
  };
  std::vector<Candidate> candidates;
  std::set<ChunkKey> candidateKeys;
  for (auto const &[key, used] : model.frame) {
    if (used < frame && !wanted.contains(key)) {
      candidates.push_back({used, key});
      candidateKeys.insert(key);
    }
  }
  std::sort(candidates.begin(), candidates.end(), [](Candidate const &x, Candidate const &y) { return x.frame != y.frame ? x.frame < y.frame : x.key < y.key; });
  std::set<ChunkKey> const dropped(rig.field.evicted().begin(), rig.field.evicted().end());
  CHECK(dropped.size() == rig.field.evicted().size());
  for (ChunkKey const key : dropped) {
    CHECK(candidateKeys.contains(key)); // never a wanted chunk, never one that arrived in this update
  }
  REQUIRE(dropped.size() <= candidates.size());
  for (std::size_t n = 0; n < candidates.size(); ++n) {
    CHECK((n < dropped.size()) == dropped.contains(candidates[n].key)); // the oldest first: the dropped are the front of the order
  }
  if (dropped.size() < candidates.size()) {
    CHECK(stats.residentBytes <= budget); // it stopped because it was under the budget, not before
  }
  if (!dropped.empty()) {
    CHECK(stats.residentBytes + model.bytes.at(candidates[dropped.size() - 1].key) > budget); // and not after: the last one was needed
  }
  for (ChunkKey const key : dropped) {
    model.frame.erase(key);
    model.bytes.erase(key);
  }
  return dropped;
}

void checkedSettle(Rig &rig, LruModel &model, glm::dvec3 const &position, std::uint64_t budget) {
  for (int round = 0; round < 400; ++round) {
    checkedUpdate(rig, model, position, budget);
    if (rig.field.settled()) {
      return;
    }
    rig.field.waitIdle();
  }
}

} // namespace

TEST_CASE("planet_chunk_field_a_budget_that_the_oldest_chunks_fill_to_the_byte_drops_exactly_those_and_is_not_over") {
  // A dry run with no budget says which chunks the move to b leaves unwanted, in the order of their age, and the bytes of each; the budget of the second run is the bytes after dropping the first k of them,
  // exactly, so the loop must stop on the byte and not one chunk later.
  glm::dvec3 a;
  glm::dvec3 b;
  std::uint64_t totalAtA = 0;
  std::vector<ChunkKey> order;
  std::vector<std::uint64_t> bytesOfOrder;
  {
    Rig rig(0, smallOptions());
    a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
    b = groundCamera(rig.testPlanet, rig.world, 0, 150022, 150000);
    rig.settle(a);
    totalAtA = rig.field.stats().residentBytes;
    rig.update(b);
    std::set<ChunkKey> const wanted(rig.field.wanted().begin(), rig.field.wanted().end());
    std::vector<std::pair<std::pair<std::uint64_t, ChunkKey>, std::uint64_t>> candidates;
    for (ChunkKey const key : rig.field.resident()) {
      if (!wanted.contains(key)) {
        candidates.push_back({{rig.builtIn.at(key), key}, rig.field.info(key)->bytes});
      }
    }
    std::sort(candidates.begin(), candidates.end());
    for (auto const &[at, bytes] : candidates) {
      order.push_back(at.second);
      bytesOfOrder.push_back(bytes);
    }
  }
  REQUIRE(order.size() >= 6);
  std::size_t k = 0;
  std::uint64_t dropBytes = 0;
  for (std::size_t n = 0; n < order.size() - 1; ++n) {
    dropBytes += bytesOfOrder[n];
    if (n + 1 >= order.size() / 2 && bytesOfOrder[n] > 0) {
      k = n + 1; // a prefix that ends on a chunk with bytes, with at least one more after it
      break;
    }
  }
  REQUIRE(k > 0);
  REQUIRE(dropBytes > 0);
  planet::FieldOptions options = smallOptions();
  options.budgetBytes = totalAtA - dropBytes;
  Rig rig(0, options);
  LruModel model;
  checkedSettle(rig, model, a, options.budgetBytes);
  REQUIRE(rig.field.stats().residentBytes == totalAtA); // all wanted: nothing could be dropped, and the same chunks as the dry run
  std::set<ChunkKey> const dropped = checkedUpdate(rig, model, b, options.budgetBytes);
  CHECK(dropped == std::set<ChunkKey>(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(k)));
  CHECK(rig.field.stats().residentBytes == options.budgetBytes);
  CHECK(!rig.field.stats().overBudget); // exactly at the budget is not over it
  CHECK(rig.field.stats().evictedByBudget == k);
}

TEST_CASE("planet_chunk_field_under_a_budget_the_least_recently_used_go_first_and_a_chunk_wanted_at_a_selection_is_younger_than_one_that_was_not") {
  // Three positions 16 m apart. With no pressure until the third, the chunks of the first that the second still wanted were used at the second's selection and those it did not want were not: when
  // new chunks come in at the third and the budget asks for room, the second kind goes first, whatever order the chunks were made in.
  glm::dvec3 a;
  glm::dvec3 b;
  glm::dvec3 c;
  std::uint64_t totalAtB = 0;
  {
    Rig rig(0, smallOptions());
    a = groundCamera(rig.testPlanet, rig.world, 0, 150000, 150000);
    b = groundCamera(rig.testPlanet, rig.world, 0, 150016, 150000);
    c = groundCamera(rig.testPlanet, rig.world, 0, 150032, 150000);
    rig.settle(a);
    rig.settle(b);
    totalAtB = rig.field.stats().residentBytes;
  }
  planet::FieldOptions options = smallOptions();
  options.budgetBytes = totalAtB;
  Rig rig(0, options);
  LruModel model;
  checkedSettle(rig, model, a, options.budgetBytes);
  checkedSettle(rig, model, b, options.budgetBytes);
  CHECK(rig.field.stats().evictedByBudget == 0);
  CHECK(rig.field.stats().residentBytes == totalAtB);
  checkedUpdate(rig, model, c, options.budgetBytes); // the selection at c
  rig.pool.runQueued();                              // the first columns for c are made
  std::set<ChunkKey> const dropped = checkedUpdate(rig, model, c, options.budgetBytes);
  CHECK(!dropped.empty()); // there was pressure, and the model said who was to go
  checkedSettle(rig, model, c, options.budgetBytes);
  CHECK(rig.field.stats().evictedByBudget > 0);
  CHECK(rig.droppedUnheld == 0);
  CHECK(rig.handedOutTwice == 0);
}
