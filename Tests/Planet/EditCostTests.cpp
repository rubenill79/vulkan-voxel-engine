#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "Planet/Edits.hpp"
#include "Planet/Voxels.hpp"
#include "Support/PlanetFixtures.hpp"

// What the overlay costs (Docs/adr/018-edits-overlay-and-far-summary.md, "Result"): the copy that a snapshot is, the cost of a chunk that has edits near it against one that has none, and the batch
// a console command makes. The numbers go to the log (run `CoreTests --test-case="planet_edit_cost*"` in Release for the ones the record quotes); the bounds are loose, so that a Debug run or a busy
// machine passes and a cost that grew with the square of something does not.

namespace {

using planet::Cell;
using planet::CellEdit;
using planet::ChunkKey;

double microsecondsSince(std::chrono::steady_clock::time_point begin) { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count(); }

/** `chunks` chunks of one layer of a face, each with one stone cell, as a batch. */
std::vector<CellEdit> scattered(std::int32_t chunks) {
  std::vector<CellEdit> edits;
  for (std::int32_t n = 0; n < chunks; ++n) {
    edits.push_back({Cell{0, 100000 + (n % 100) * 32 + 5, 100000 + (n / 100) * 32 + 5, 40}, planet::blocks::stone});
  }
  return edits;
}

} // namespace

TEST_CASE("planet_edit_cost_a_snapshot_is_a_copy_of_a_map_of_pointers_and_grows_with_the_chunks_edited_not_the_cells") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  double previous = 0.0;
  for (std::int32_t const chunks : {10, 100, 1000, 10000}) {
    planet::EditOverlay overlay(world.lattice);
    REQUIRE(overlay.setMany(scattered(chunks)).has_value());
    (void)overlay.snapshot();
    // One more edit, then the snapshot that the next job would take: the map of `chunks` pointers is copied.
    constexpr int rounds = 20;
    double total = 0.0;
    for (int round = 0; round < rounds; ++round) {
      auto const begin = std::chrono::steady_clock::now();
      REQUIRE(overlay.set(Cell{0, 100000 + 5, 100000 + 5, 41 + round}, planet::blocks::stone).has_value());
      auto const snapshot = overlay.snapshot();
      total += microsecondsSince(begin);
      REQUIRE(snapshot->chunks().size() == static_cast<std::size_t>(chunks));
    }
    double const each = total / rounds;
    MESSAGE(chunks, " chunks edited: one more edit and its snapshot take ", each, " us (", each * 1000.0 / chunks, " ns a chunk)");
    CHECK(each < 50000.0);
    previous = each;
  }
  (void)previous;
}

TEST_CASE("planet_edit_cost_a_chunk_with_edits_near_it_costs_about_what_one_without_does") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  std::vector<CellEdit> const colony = planet_test::colonyEdits(testPlanet, world, 0, 150010, 150010);
  planet::EditOverlay overlay(world.lattice);
  auto const change = overlay.setMany(colony);
  REQUIRE(change.has_value());
  auto const snapshot = overlay.snapshot();
  // The chunk with the pit in it, at the layer of the ground, and its surface.
  ChunkKey const column{0, 150010 / 32, 150010 / 32, 0};
  std::int32_t const level = planet_test::groundLevelAt(testPlanet, world, 0, 150015, 150015);
  ChunkKey const key = planet::chunkOf(Cell{0, 150015, 150015, level});
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, key, heights);
  planet::ChunkKey const far{0, column.ci + 40, column.cj, key.ck};
  std::vector<float> farHeights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, far, farHeights);

  constexpr int rounds = 200;
  auto const time = [&](ChunkKey chunk, std::vector<float> const &surface, planet::EditSnapshot const *edits) {
    std::uint64_t sink = 0;
    auto const begin = std::chrono::steady_clock::now();
    for (int n = 0; n < rounds; ++n) {
      planet::ChunkBlocks const blocks = planet::fillChunk(world, chunk, surface, edits);
      sink += blocks.blocks.size() + static_cast<std::uint64_t>(blocks.kind) + 1;
    }
    double const each = microsecondsSince(begin) / rounds;
    CHECK(sink > 0);
    return each;
  };
  double const base = time(key, heights, nullptr);
  double const empty = time(key, heights, overlay.snapshot().get());
  double const edited = time(key, heights, snapshot.get());
  double const awayWithEdits = time(far, farHeights, snapshot.get());
  double const awayBase = time(far, farHeights, nullptr);
  MESSAGE("fillChunk of the chunk with the pit: no snapshot ", base, " us, a snapshot with the colony ", edited, " us; a chunk 40 columns away: no snapshot ", awayBase, " us, with the colony's snapshot ", awayWithEdits,
          " us");
  (void)empty;
  CHECK(edited < base * 4.0 + 200.0);
  CHECK(awayWithEdits < awayBase * 2.0 + 50.0);

  // `chunksChangedBy` for the cells of the colony, and a batch's cost.
  auto const begin = std::chrono::steady_clock::now();
  std::size_t listed = 0;
  for (CellEdit const &edit : colony) {
    listed += planet::chunksChangedBy(world.lattice, edit.cell).size();
  }
  double const changedBy = microsecondsSince(begin) / static_cast<double>(colony.size());
  planet::EditOverlay other(world.lattice);
  auto const batchBegin = std::chrono::steady_clock::now();
  REQUIRE(other.setMany(colony).has_value());
  double const batch = microsecondsSince(batchBegin);
  MESSAGE("chunksChangedBy: ", changedBy, " us a cell (", listed, " chunks listed for ", colony.size(), " cells); setMany of the colony: ", batch, " us for ", colony.size(), " edits");
  CHECK(changedBy < 200.0);
  CHECK(batch < 200000.0);
}
