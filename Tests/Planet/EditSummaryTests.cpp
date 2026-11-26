#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

#include <doctest/doctest.h>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Bounds.hpp"
#include "Planet/EditSummary.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Mesh.hpp"
#include "Planet/Stream.hpp"
#include "Support/PlanetFixtures.hpp"

// What the far field shows of the edits (Docs/adr/018-edits-overlay-and-far-summary.md, section E): a column's summary as area means over blocks of 8 x 8 cells, the table that keeps it up to date, the kernel
// that spreads it over a tile (conserving what the blocks hold, reaching only what it must), the tile that results (heights, marks, the extra sink under the chunks), and the streamer that makes it on the
// jobs, drops the answer of a job an edit has overtaken and gives the same tile at any number of workers.

namespace {

using planet::Block;
using planet::BlockSummary;
using planet::Cell;
using planet::CellEdit;
using planet::ChunkKey;
using planet::ColumnKey;
using planet::SummaryKey;
using planet::TileKey;

using planet_test::colonyEdits;
using planet_test::groundLevelAt;
using planet_test::voxelWorldOf;

std::shared_ptr<gen::Program const> shared(planet_test::TestPlanet const &testPlanet) { return std::make_shared<gen::Program const>(testPlanet.program); }

bool isSolid(Block block) { return block != planet::blocks::air && block != planet::blocks::water; }

/** The summary as the definition says it, from the list of edits alone, one cell column at a time: no sort, no chunks, no shortcuts. */
std::map<SummaryKey, BlockSummary> referenceSummary(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, std::vector<CellEdit> const &edits) {
  std::map<std::tuple<unsigned, std::int32_t, std::int32_t>, std::map<std::int32_t, Block>> columns;
  for (CellEdit const &edit : edits) {
    columns[{edit.cell.face, edit.cell.i, edit.cell.j}][edit.cell.k] = edit.block;
  }
  struct Sums {
    std::int64_t delta = 0;
    std::int64_t built = 0;
    std::int64_t dug = 0;
    std::int64_t deepest = 0;
  };
  std::map<SummaryKey, Sums> sums;
  for (auto const &[where, layers] : columns) {
    auto const [face, i, j] = where;
    std::int32_t const surface = groundLevelAt(testPlanet, world, face, i, j);
    Sums &block = sums[SummaryKey{static_cast<std::uint8_t>(face), math::floorDiv<std::int32_t>(i, 8), math::floorDiv<std::int32_t>(j, 8)}];
    std::optional<std::int32_t> top;
    for (auto at = layers.rbegin(); at != layers.rend(); ++at) {
      if (at->first > surface && isSolid(at->second)) {
        top = at->first;
        break;
      }
    }
    if (top) {
      block.delta += *top - surface;
      ++block.built;
      continue;
    }
    std::int64_t run = 0;
    for (std::int32_t k = surface;; --k) {
      auto const at = layers.find(k);
      if (at == layers.end() || isSolid(at->second)) {
        break;
      }
      ++run;
    }
    if (run > 0) {
      block.delta -= run;
      ++block.dug;
      block.deepest = std::max(block.deepest, run);
    }
  }
  std::map<SummaryKey, BlockSummary> result;
  for (auto const &[key, s] : sums) {
    BlockSummary summary;
    summary.heightDelta = static_cast<float>(static_cast<double>(s.delta) / 64.0);
    summary.built = static_cast<float>(static_cast<double>(s.built) / 64.0);
    summary.dug = static_cast<float>(static_cast<double>(s.dug) / 64.0);
    summary.deepest = static_cast<float>(s.deepest);
    if (!summary.empty()) {
      result[key] = summary;
    }
  }
  return result;
}

std::map<SummaryKey, BlockSummary> entriesOf(planet::EditSummary const &summary) {
  std::map<SummaryKey, BlockSummary> result;
  for (planet::EditSummary::Entry const &entry : summary.entries()) {
    CHECK(!result.contains(entry.key));
    result[entry.key] = entry.summary;
  }
  return result;
}

std::uint64_t hashOfMesh(planet::TileMeshData const &mesh) {
  math::Hasher64 hasher;
  for (gen::TileVertex const &vertex : mesh.vertices) {
    for (int c = 0; c < 3; ++c) {
      hasher.addFloat(vertex.position[c]);
      hasher.addFloat(vertex.normal[c]);
    }
    hasher.addFloat(vertex.texcoord[0]);
    hasher.addFloat(vertex.texcoord[1]);
  }
  for (std::uint32_t const index : mesh.indices) {
    hasher.add(index);
  }
  hasher.addFloat(static_cast<float>(mesh.centre.x));
  hasher.addFloat(static_cast<float>(mesh.centre.y));
  hasher.addFloat(static_cast<float>(mesh.centre.z));
  return hasher.digest();
}

constexpr std::int32_t centreI = 150000;
constexpr std::int32_t centreJ = 150000;

/** The summary of a colony at the usual place, made by the table with the jobs. */
struct Colony {
  planet_test::TestPlanet testPlanet = planet_test::makeTestPlanet(16);
  planet::VoxelWorld world = voxelWorldOf(testPlanet);
  std::vector<CellEdit> edits = colonyEdits(testPlanet, world, 0, centreI + 10, centreJ + 10);
  planet::EditOverlay overlay{world.lattice};
  std::shared_ptr<planet::EditSummary const> summary;
  std::shared_ptr<planet::EditSnapshot const> snapshot;

  explicit Colony(unsigned workers = 0) {
    auto change = overlay.setMany(edits);
    REQUIRE(change.has_value());
    snapshot = overlay.snapshot();
    jobs::JobSystem pool(workers);
    planet::EditSummaryTable table(shared(testPlanet), testPlanet.height, world);
    summary = table.update(pool, *snapshot, change->columns);
  }

  /** The tile of the colony's middle at a level, and the key `di`, `dj` tiles away. */
  TileKey tileAt(unsigned level, std::int32_t di = 0, std::int32_t dj = 0) const {
    glm::dvec3 const direction = planet::cellCentreDirection(world.lattice, Cell{0, centreI + 14, centreJ + 14, 0});
    TileKey key = planet::keyAt(direction, level);
    key.i = static_cast<std::uint32_t>(static_cast<std::int64_t>(key.i) + di);
    key.j = static_cast<std::uint32_t>(static_cast<std::int64_t>(key.j) + dj);
    return key;
  }
};

} // namespace

TEST_CASE("planet_summary_a_column_is_summarized_block_by_block_as_area_means_of_what_edits_did_to_its_surface") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = voxelWorldOf(testPlanet);
  std::vector<float> const heights(planet::surfaceCount, 10.3f); // the ground is at level 10 everywhere
  REQUIRE(planet::surfaceLevel(world, 10.3f) == 10);
  ColumnKey const column{0, 5, 5}; // cells 160 to 191 along each axis
  planet::EditOverlay overlay(world.lattice);
  std::vector<CellEdit> edits;
  auto const put = [&edits](std::int32_t i, std::int32_t j, std::int32_t k, Block block) { edits.push_back({Cell{0, i, j, k}, block}); };
  // Block (0, 0), cells 160 to 167: a pit of 4 x 4 columns dug 3 deep.
  for (std::int32_t i = 161; i <= 164; ++i) {
    for (std::int32_t j = 161; j <= 164; ++j) {
      for (std::int32_t k = 8; k <= 10; ++k) {
        put(i, j, k, planet::blocks::air);
      }
    }
  }
  // Block (1, 0), cells 168 to 175 by 160 to 167: a tower of 2 x 2 columns 5 high, one stone floating at 13, and four things that are not built: air above the ground, stone in the ground's own
  // layer, water above it, and an edit that digs nothing.
  for (std::int32_t i = 170; i <= 171; ++i) {
    for (std::int32_t j = 162; j <= 163; ++j) {
      for (std::int32_t k = 11; k <= 15; ++k) {
        put(i, j, k, planet::blocks::stone);
      }
    }
  }
  put(172, 165, 13, planet::blocks::stone);
  put(173, 166, 12, planet::blocks::air);
  put(174, 166, 10, planet::blocks::stone);
  put(175, 160, 11, planet::blocks::water);
  // Block (2, 0), cells 176 to 183: a dig with a gap (air at 10 and 8: one deep), one that starts below the ground (air at 9 only: nothing), one stopped by stone (air, stone, air: one deep).
  put(177, 161, 10, planet::blocks::air);
  put(177, 161, 8, planet::blocks::air);
  put(178, 161, 9, planet::blocks::air);
  put(179, 161, 10, planet::blocks::air);
  put(179, 161, 9, planet::blocks::stone);
  put(179, 161, 8, planet::blocks::air);
  // Block (3, 3), cells 184 to 191: a tower from 11 to 40 (across the chunk layers 0 and 1), and a column that is both built (stone at 12) and has a dug cell under it (air at 10): it counts as built.
  for (std::int32_t k = 11; k <= 40; ++k) {
    put(186, 186, k, planet::blocks::stone);
  }
  put(187, 187, 12, planet::blocks::stone);
  put(187, 187, 10, planet::blocks::air);
  REQUIRE(overlay.setMany(edits).has_value());
  auto const snapshot = overlay.snapshot();

  planet::ColumnBlocks const blocks = planet::summarizeColumn(world, heights, column, *snapshot);
  auto const at = [&blocks](std::size_t bi, std::size_t bj) -> BlockSummary const & { return blocks[bj * planet::summaryBlocksAcross + bi]; };
  CHECK(at(0, 0) == BlockSummary{-48.0f / 64.0f, 0.0f, 16.0f / 64.0f, 3.0f});
  CHECK(at(1, 0) == BlockSummary{23.0f / 64.0f, 5.0f / 64.0f, 0.0f, 0.0f});
  CHECK(at(2, 0) == BlockSummary{-2.0f / 64.0f, 0.0f, 2.0f / 64.0f, 1.0f});
  CHECK(at(3, 3) == BlockSummary{32.0f / 64.0f, 2.0f / 64.0f, 0.0f, 0.0f});
  std::size_t empty = 0;
  for (BlockSummary const &block : blocks) {
    empty += block.empty() ? 1 : 0;
  }
  CHECK(empty == 12);

  // Another column has none of it, and a column nobody edited is all zeros.
  for (ColumnKey const other : {ColumnKey{0, 5, 6}, ColumnKey{0, 4, 5}, ColumnKey{1, 5, 5}}) {
    for (BlockSummary const &block : planet::summarizeColumn(world, heights, other, *snapshot)) {
      CHECK(block.empty());
    }
  }
  planet::EditOverlay none(world.lattice);
  for (BlockSummary const &block : planet::summarizeColumn(world, heights, column, *none.snapshot())) {
    CHECK(block.empty());
  }
}

TEST_CASE("planet_summary_the_table_gives_the_definitions_summary_of_a_colony_at_any_number_of_workers") {
  Colony const reference(0);
  std::map<SummaryKey, BlockSummary> const expected = referenceSummary(reference.testPlanet, reference.world, reference.edits);
  REQUIRE(!expected.empty());
  // The colony is a pit of 10 x 10 and a tower of 3 x 3 over four blocks and two: the totals are the edits' own.
  double delta = 0.0;
  double built = 0.0;
  double dug = 0.0;
  float deepest = 0.0f;
  for (auto const &[key, summary] : expected) {
    delta += static_cast<double>(summary.heightDelta) * 64.0;
    built += static_cast<double>(summary.built) * 64.0;
    dug += static_cast<double>(summary.dug) * 64.0;
    deepest = std::max(deepest, summary.deepest);
  }
  CHECK(delta == doctest::Approx(-500.0 + 81.0));
  CHECK(built == doctest::Approx(9.0));
  CHECK(dug == doctest::Approx(100.0));
  CHECK(deepest == 5.0f);

  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    Colony const colony(workers);
    CHECK(entriesOf(*colony.summary) == expected);
    CHECK(colony.summary->revision() == colony.snapshot->revision());
    CHECK(colony.summary->size() == expected.size());
    for (auto const &[key, summary] : expected) {
      BlockSummary const *const found = colony.summary->find(key);
      REQUIRE(found != nullptr);
      CHECK(*found == summary);
    }
    CHECK(colony.summary->find(SummaryKey{0, 1, 1}) == nullptr);
    CHECK(colony.summary->find(SummaryKey{3, expected.begin()->first.bi, expected.begin()->first.bj}) == nullptr);
    // The entries are sorted by key, and a block's middle is where its cells' middle is.
    planet::SummaryKey previous;
    bool first = true;
    for (planet::EditSummary::Entry const &entry : colony.summary->entries()) {
      if (!first) {
        CHECK(previous < entry.key);
      }
      previous = entry.key;
      first = false;
      glm::dvec3 const centre = planet::cellCentreDirection(colony.world.lattice, Cell{entry.key.face, entry.key.bi * 8 + 4, entry.key.bj * 8 + 4, 0});
      CHECK(entry.centre == centre);
    }
  }
}

TEST_CASE("planet_summary_an_update_keeps_the_blocks_of_columns_it_was_not_told_about_and_drops_the_ones_whose_edits_are_gone") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = voxelWorldOf(testPlanet);
  jobs::JobSystem pool(4);
  planet::EditOverlay overlay(world.lattice);
  planet::EditSummaryTable table(shared(testPlanet), testPlanet.height, world);
  CHECK(table.current() != nullptr);
  CHECK(table.current()->empty());
  CHECK(table.current()->revision() == 0);

  std::vector<CellEdit> const colonyA = colonyEdits(testPlanet, world, 0, centreI + 10, centreJ + 10);
  std::vector<CellEdit> const colonyB = colonyEdits(testPlanet, world, 2, 90000, 40000);
  auto first = overlay.setMany(colonyA);
  REQUIRE(first.has_value());
  auto const afterA = table.update(pool, *overlay.snapshot(), first->columns);
  CHECK(entriesOf(*afterA) == referenceSummary(testPlanet, world, colonyA));
  CHECK(afterA->revision() == 1);

  // A second colony: only its columns are said to have changed, and the first one's blocks stay as they were (the same records).
  auto second = overlay.setMany(colonyB);
  REQUIRE(second.has_value());
  auto const afterB = table.update(pool, *overlay.snapshot(), second->columns);
  std::vector<CellEdit> both = colonyA;
  both.insert(both.end(), colonyB.begin(), colonyB.end());
  CHECK(entriesOf(*afterB) == referenceSummary(testPlanet, world, both));
  CHECK(afterB->revision() == 2);
  CHECK(afterB.get() != afterA.get());
  CHECK(entriesOf(*afterA) == referenceSummary(testPlanet, world, colonyA)); // the old summary is immutable

  // The first colony is taken out (the overlay is replaced by the second alone): its columns are the ones said to have changed, and their blocks go.
  auto third = overlay.replace(colonyB);
  REQUIRE(third.has_value());
  auto const afterReplace = table.update(pool, *overlay.snapshot(), third->columns);
  CHECK(entriesOf(*afterReplace) == referenceSummary(testPlanet, world, colonyB));

  // A column that is said to have changed and has no edit left is just gone; one that did not change is not looked at, even if it were wrong.
  auto fourth = overlay.clear();
  auto const afterClear = table.update(pool, *overlay.snapshot(), fourth.columns);
  CHECK(afterClear->empty());
  CHECK(afterClear->revision() == overlay.revision());
}

TEST_CASE("planet_summary_a_tile_no_block_reaches_is_untouched_and_a_tile_one_reaches_has_the_blocks_spread_over_it") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  // Nothing: another face, a coarse tile of the opposite side of the planet, an empty summary.
  planet::EditSummaryTable empty(shared(colony.testPlanet), colony.testPlanet.height, colony.world);
  CHECK(!planet::splatSummary(shape, colony.tileAt(17), *empty.current()).has_value());
  CHECK(!planet::splatSummary(shape, TileKey{3, 17, 70000, 70000}, *colony.summary).has_value());
  CHECK(!planet::splatSummary(shape, TileKey{5, 4, 3, 3}, *colony.summary).has_value());
  CHECK(!planet::splatSummary(shape, colony.tileAt(17, 40, 0), *colony.summary).has_value()); // 40 tiles of 76 cells away

  // The tile of the colony: a change of height and a mark at every sample with its apron.
  TileKey const key = colony.tileAt(17);
  std::optional<planet::TileEdits> const edits = planet::splatSummary(shape, key, *colony.summary);
  REQUIRE(edits.has_value());
  std::size_t const count = static_cast<std::size_t>(shape.cells + 3) * (shape.cells + 3);
  REQUIRE(edits->delta.size() == count);
  REQUIRE(edits->mark.size() == count);
  float lowest = 0.0f;
  float highest = 0.0f;
  std::size_t zeros = 0;
  for (std::size_t n = 0; n < count; ++n) {
    lowest = std::min(lowest, edits->delta[n]);
    highest = std::max(highest, edits->delta[n]);
    zeros += edits->delta[n] == 0.0f ? 1 : 0;
    CHECK(edits->mark[n] >= -1.0f);
    CHECK(edits->mark[n] <= 1.0f);
    CHECK((edits->delta[n] == 0.0f) == (edits->mark[n] == 0.0f));
  }
  // The pit is dug by a mean of about 2.8 m in its fullest block, the tower built by 1.3 m, and the kernel gives a sample at most the block's own value: the pit shows as a dent, the tower as a rise.
  CHECK(lowest < -1.5f);
  CHECK(lowest > -5.0f);
  CHECK(highest > 0.5f);
  CHECK(highest < 1.4f);
  CHECK(*std::min_element(edits->mark.begin(), edits->mark.end()) < -0.3f);
  CHECK(*std::max_element(edits->mark.begin(), edits->mark.end()) > 0.0f);
  // The kernel is 8 cells wide on a tile of 76: most of the tile is not reached, and that is exactly zero.
  CHECK(zeros > count / 2);
  // The tile sinks by the deepest dig a block that can reach it holds (5) and the largest rise of its own samples.
  CHECK(edits->sink >= 5.0f);
  CHECK(edits->sink <= 5.0f + 1.4f);
  CHECK(edits->sink >= 5.0f + highest);

  // The same bits every time, and on every call.
  std::optional<planet::TileEdits> const again = planet::splatSummary(shape, key, *colony.summary);
  REQUIRE(again.has_value());
  CHECK(again->delta == edits->delta);
  CHECK(again->mark == edits->mark);
  CHECK(again->sink == edits->sink);
}

TEST_CASE("planet_summary_the_kernel_conserves_what_the_blocks_hold_over_a_block_of_tiles") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  double expected = 0.0;
  for (planet::EditSummary::Entry const &entry : colony.summary->entries()) {
    expected += static_cast<double>(entry.summary.heightDelta) * 64.0;
  }
  CHECK(expected == doctest::Approx(-419.0));
  for (unsigned const level : {19u, 20u}) {
    CAPTURE(level);
    // Every own sample of 5 x 5 tiles around the colony's tile, each counted once, times the area one stands for (in cells of the lattice: the tile's spacing).
    double const spacing = static_cast<double>(colony.world.lattice.cells) / (static_cast<double>(std::uint32_t{1} << level) * shape.cells);
    std::int32_t const reach = level == 19 ? 2 : 4;
    double sum = 0.0;
    for (std::int32_t di = -reach; di <= reach; ++di) {
      for (std::int32_t dj = -reach; dj <= reach; ++dj) {
        std::optional<planet::TileEdits> const edits = planet::splatSummary(shape, colony.tileAt(level, di, dj), *colony.summary);
        if (!edits) {
          continue;
        }
        std::uint32_t const side = shape.cells + 3;
        for (std::uint32_t b = 0; b < shape.cells; ++b) {
          for (std::uint32_t a = 0; a < shape.cells; ++a) {
            sum += static_cast<double>(edits->delta[static_cast<std::size_t>(b + 1) * side + (a + 1)]) * spacing * spacing;
          }
        }
      }
    }
    // The kernel is a partition of unity only up to the way a hat of 8 cells is sampled every `spacing` cells: within 2% of the total.
    CHECK(sum == doctest::Approx(expected).epsilon(0.02));
  }
}

TEST_CASE("planet_summary_the_kernel_is_as_wide_as_the_larger_of_a_block_and_the_tiles_spacing_in_the_lattices_own_cells") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  planet::Lattice const &lattice = colony.world.lattice;
  std::uint32_t const side = shape.cells + 3;
  for (unsigned const level : {14u, 15u, 20u}) {
    CAPTURE(level);
    // The width the kernel must have: 8 cells (a block) on a tile finer than that, the tile's own spacing on a coarser one, in the lattice's cells. A lattice cell is measured here from two neighbouring
    // cells' centres at the colony (it is 0.7 m or so, so near a cube's corner), and not taken from the formula the code uses.
    Cell const colonyCell{0, centreI + 14, centreJ + 14, 0};
    double const cellMetres = glm::length(planet::cellCentre(lattice, Cell{0, colonyCell.i + 1, colonyCell.j, 0}) - planet::cellCentre(lattice, colonyCell));
    double const spacing = planet::cellSize(shape, colony.tileAt(level)) / cellMetres;
    double const width = std::max(8.0, spacing);
    double widest = 0.0;
    std::size_t nonzero = 0;
    for (std::int32_t di = -1; di <= 1; ++di) {
      for (std::int32_t dj = -1; dj <= 1; ++dj) {
        TileKey const key = colony.tileAt(level, di, dj);
        std::optional<planet::TileEdits> const edits = planet::splatSummary(shape, key, *colony.summary);
        for (std::uint32_t b = 0; b < shape.cells; ++b) {
          for (std::uint32_t a = 0; a < shape.cells; ++a) {
            planet::LatticePoint const point = planet::latticePointOf(lattice, planet::sampleDirection(key, static_cast<std::int32_t>(a), static_cast<std::int32_t>(b), shape.cells));
            // The distance to the nearest block of the summary on the sample's face, in the kernel's own measure: the larger of the two axes' (a hat of one width on each).
            double nearest = 1.0e30;
            for (planet::EditSummary::Entry const &entry : colony.summary->entries()) {
              if (entry.key.face == point.face) {
                nearest = std::min(nearest, std::max(std::abs(point.x - (8.0 * entry.key.bi + 4.0)), std::abs(point.y - (8.0 * entry.key.bj + 4.0))));
              }
            }
            bool const moved = edits.has_value() && edits->delta[static_cast<std::size_t>(b + 1) * side + (a + 1)] != 0.0f;
            nonzero += moved ? 1 : 0;
            if (moved) {
              widest = std::max(widest, nearest);
              // Inside the kernel of a block (a block's centre is placed within half a cell of where the test puts it).
              CHECK_MESSAGE(nearest < width * 1.03 + 0.6, "a moved sample ", nearest, " cells from the nearest block, the kernel is ", width, " wide");
            }
            if (nearest < 0.9 * width - 0.6) {
              CHECK_MESSAGE(moved, "a sample ", nearest, " cells from a block did not move, the kernel is ", width, " wide");
            }
          }
        }
      }
    }
    MESSAGE("level ", level, ": spacing ", spacing, " cells, kernel ", width, ", ", nonzero, " samples moved, the farthest ", widest, " cells from a block");
    CHECK(nonzero > 0);
    if (spacing > 16.0) {
      // A tile coarser than a block: its samples that moved include some that a block-wide kernel would not have reached.
      CHECK(widest > 0.5 * width);
    }
  }
}

TEST_CASE("planet_summary_a_tile_that_changes_is_one_the_summary_can_reach_and_the_test_for_it_never_says_no_wrongly") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  std::vector<ColumnKey> columns;
  for (planet::EditSummary::Entry const &entry : colony.summary->entries()) {
    ColumnKey const column{entry.key.face, math::floorDiv<std::int32_t>(entry.key.bi, 4), math::floorDiv<std::int32_t>(entry.key.bj, 4)};
    if (columns.empty() || !(columns.back() == column)) {
      columns.push_back(column);
    }
  }
  REQUIRE(!columns.empty());
  std::size_t reached = 0;
  std::size_t said = 0;
  for (unsigned level = 6; level <= 20; ++level) {
    for (std::int32_t di = -3; di <= 3; ++di) {
      for (std::int32_t dj = -3; dj <= 3; ++dj) {
        TileKey key = colony.tileAt(level, 0, 0);
        std::int64_t const i = static_cast<std::int64_t>(key.i) + di;
        std::int64_t const j = static_cast<std::int64_t>(key.j) + dj;
        if (i < 0 || j < 0 || i >= (std::int64_t{1} << level) || j >= (std::int64_t{1} << level)) {
          continue;
        }
        key.i = static_cast<std::uint32_t>(i);
        key.j = static_cast<std::uint32_t>(j);
        bool const touches = planet::summaryTouchesTile(shape, colony.world.lattice, key, columns);
        bool const changes = planet::splatSummary(shape, key, *colony.summary).has_value();
        reached += changes ? 1 : 0;
        said += touches ? 1 : 0;
        if (changes) {
          CHECK_MESSAGE(touches, "level ", level, " tile ", key.i, ", ", key.j);
        }
      }
    }
  }
  CHECK(reached > 20);
  CHECK(said >= reached);
  // Far from the colony it says no, and with no column it says no.
  CHECK(!planet::summaryTouchesTile(shape, colony.world.lattice, TileKey{3, 12, 100, 100}, columns));
  CHECK(!planet::summaryTouchesTile(shape, colony.world.lattice, colony.tileAt(12), {}));
}

TEST_CASE("planet_summary_a_column_whose_blocks_would_reach_a_tiles_samples_is_always_listed_by_the_test_for_it_wherever_the_tile_lies_around_the_column") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  planet::Lattice const &lattice = colony.world.lattice;
  Cell const colonyCell{0, centreI + 14, centreJ + 14, 0};
  double const cellMetres = glm::length(planet::cellCentre(lattice, Cell{0, colonyCell.i + 1, colonyCell.j, 0}) - planet::cellCentre(lattice, colonyCell));
  std::size_t reaching = 0;
  std::size_t listed = 0;
  std::size_t asked = 0;
  for (unsigned const level : {14u, 16u, 18u, 20u}) {
    CAPTURE(level);
    double const width = std::max(8.0, planet::cellSize(shape, colony.tileAt(level)) / cellMetres);
    for (std::int32_t di = -2; di <= 2; ++di) {
      for (std::int32_t dj = -2; dj <= 2; ++dj) {
        TileKey const key = colony.tileAt(level, di, dj);
        // Every sample of the tile (its apron too) where it lies on the lattice, and the column the tile's middle is in.
        std::vector<planet::LatticePoint> points;
        for (std::int32_t b = -1; b <= static_cast<std::int32_t>(shape.cells) + 1; ++b) {
          for (std::int32_t a = -1; a <= static_cast<std::int32_t>(shape.cells) + 1; ++a) {
            points.push_back(planet::latticePointOf(lattice, planet::sampleDirection(key, a, b, shape.cells)));
          }
        }
        planet::LatticePoint const middle = planet::latticePointOf(lattice, planet::tileCentreDirection(key, shape.cells));
        std::int32_t const baseI = math::floorDiv<std::int32_t>(static_cast<std::int32_t>(std::floor(middle.x)), 32);
        std::int32_t const baseJ = math::floorDiv<std::int32_t>(static_cast<std::int32_t>(std::floor(middle.y)), 32);
        for (std::int32_t ci = baseI - 3; ci <= baseI + 3; ++ci) {
          for (std::int32_t cj = baseJ - 3; cj <= baseJ + 3; ++cj) {
            // The definition: some block of the column (4 x 4 blocks of 8 cells) has a sample of the tile inside its kernel, in the kernel's own measure.
            bool reaches = false;
            for (std::int32_t bi = 0; bi < 4 && !reaches; ++bi) {
              for (std::int32_t bj = 0; bj < 4 && !reaches; ++bj) {
                double const centreX = static_cast<double>(ci * 32 + bi * 8 + 4);
                double const centreY = static_cast<double>(cj * 32 + bj * 8 + 4);
                for (planet::LatticePoint const &point : points) {
                  if (point.face == middle.face && std::abs(point.x - centreX) < width && std::abs(point.y - centreY) < width) {
                    reaches = true;
                    break;
                  }
                }
              }
            }
            ColumnKey const column{static_cast<std::uint8_t>(middle.face), ci, cj};
            bool const touches = planet::summaryTouchesTile(shape, lattice, key, std::span<ColumnKey const>(&column, 1));
            ++asked;
            reaching += reaches ? 1 : 0;
            listed += touches ? 1 : 0;
            if (reaches) {
              CHECK_MESSAGE(touches, "level ", level, " tile ", key.i, ", ", key.j, ": the column ", ci, ", ", cj, " reaches it and the test says no");
            }
          }
        }
      }
    }
  }
  MESSAGE(asked, " pairs of a tile and a column, ", reaching, " reach and ", listed, " are listed");
  CHECK(reaching > 100);
  CHECK(listed >= reaching);
  CHECK(listed < asked); // a test that says yes to everything is no test
}

TEST_CASE("planet_summary_the_tile_sinks_far_enough_that_it_lies_under_the_voxels_of_a_crater_and_not_without_it") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  TileKey const key = colony.tileAt(17);
  std::optional<planet::TileEdits> const edits = planet::splatSummary(shape, key, *colony.summary);
  REQUIRE(edits.has_value());
  std::uint32_t const side = shape.cells + 3;
  // The tile's grid is the lattice's own (the lattice is not turned): sample `a` is at the lattice coordinate `(tile * cells + a) * spacing`.
  double const spacing = static_cast<double>(colony.world.lattice.cells) / (static_cast<double>(std::uint32_t{1} << key.level) * shape.cells);
  auto const deltaAt = [&](double x, double y) {
    double const fa = x / spacing - static_cast<double>(key.i) * shape.cells;
    double const fb = y / spacing - static_cast<double>(key.j) * shape.cells;
    auto const a = static_cast<std::int64_t>(std::floor(fa));
    auto const b = static_cast<std::int64_t>(std::floor(fb));
    REQUIRE(a >= -1);
    REQUIRE(b >= -1);
    REQUIRE(a + 1 <= static_cast<std::int64_t>(shape.cells) + 1);
    REQUIRE(b + 1 <= static_cast<std::int64_t>(shape.cells) + 1);
    double const u = fa - static_cast<double>(a);
    double const v = fb - static_cast<double>(b);
    auto const sample = [&](std::int64_t sa, std::int64_t sb) { return static_cast<double>(edits->delta[static_cast<std::size_t>(sb + 1) * side + static_cast<std::size_t>(sa + 1)]); };
    return (1 - u) * (1 - v) * sample(a, b) + u * (1 - v) * sample(a + 1, b) + (1 - u) * v * sample(a, b + 1) + u * v * sample(a + 1, b + 1);
  };
  // A voxel column's top is half a metre over its level, and the tile is within a metre of the level before an edit: the tile is under the voxel tops by the drop less half a metre, once
  // the tile is lowered by the drop and by what the summary says. Over the pit's 100 columns, the tile less the sink is under the dug floor; the tile itself is not (the pit is 5 deep, the dent 2.8).
  std::size_t over = 0;
  for (std::int32_t di = 0; di < 10; ++di) {
    for (std::int32_t dj = 0; dj < 10; ++dj) {
      std::int32_t const i = centreI + 10 + di;
      std::int32_t const j = centreJ + 10 + dj;
      std::int32_t const level = groundLevelAt(colony.testPlanet, colony.world, 0, i, j);
      ChunkKey const column{0, math::floorDiv<std::int32_t>(i, 32), math::floorDiv<std::int32_t>(j, 32), 0};
      std::vector<float> heights(planet::surfaceCount);
      planet::sampleSurface(colony.testPlanet.program, colony.testPlanet.height, colony.world, column, heights);
      double const ground = static_cast<double>(heights[static_cast<std::size_t>(math::floorMod<std::int32_t>(j, 32) + 1) * planet::paddedCells + static_cast<std::size_t>(math::floorMod<std::int32_t>(i, 32) + 1)]);
      double const tile = ground + deltaAt(static_cast<double>(i) + 0.5, static_cast<double>(j) + 0.5);
      double const floorTop = static_cast<double>(level - 5) + 0.5;
      CHECK(tile - static_cast<double>(edits->sink) < floorTop + 0.5 + 0.3);
      over += tile > floorTop + 0.8 ? 1 : 0;
    }
  }
  // Without the sink the tile would be above the dug floor over most of the pit: the check above can fail.
  CHECK(over > 50);
}

TEST_CASE("planet_summary_edits_applied_to_a_tile_move_every_sample_and_the_range_and_mark_the_mesh") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  TileKey const key = colony.tileAt(17);
  memory::Arena arena;
  planet::TileSamples const base = planet::sampleTile(colony.testPlanet.program, colony.testPlanet.height, shape, key, arena);
  planet::TileSamples moved = base;
  std::optional<planet::TileEdits> const edits = planet::splatSummary(shape, key, *colony.summary);
  REQUIRE(edits.has_value());
  planet::applyTileEdits(moved, *edits);
  REQUIRE(moved.heights.size() == base.heights.size());
  float lowest = moved.heights[0];
  float highest = moved.heights[0];
  std::size_t changed = 0;
  for (std::size_t n = 0; n < base.heights.size(); ++n) {
    CHECK(moved.heights[n] == base.heights[n] + edits->delta[n]);
    changed += moved.heights[n] != base.heights[n] ? 1 : 0;
  }
  CHECK(changed > 10);
  // The range is the own samples' (the apron is not part of it), as the sampler makes it.
  planet::TileSamples again = moved;
  planet::finishRange(again);
  CHECK(moved.lowest == again.lowest);
  CHECK(moved.highest == again.highest);
  CHECK(moved.lowest < base.lowest + 0.001f);
  (void)lowest;
  (void)highest;

  // The mesh: the mark moves the texcoord's `v` from 0.5 by a third of the mark, the grid vertex and the skirt vertex under it alike; with no edits `v` is 0.5 on every vertex, the bits of before.
  planet::TileMeshData const plain = planet::buildTileMesh(shape, base);
  planet::TileMeshData const marked = planet::buildTileMesh(shape, moved, &*edits);
  planet::TileMeshData const unmarked = planet::buildTileMesh(shape, moved);
  REQUIRE(plain.vertices.size() == marked.vertices.size());
  for (gen::TileVertex const &vertex : plain.vertices) {
    CHECK(vertex.texcoord[1] == 0.5f);
  }
  for (gen::TileVertex const &vertex : unmarked.vertices) {
    CHECK(vertex.texcoord[1] == 0.5f);
  }
  std::uint32_t const grid = shape.cells + 1;
  float lowestV = 0.5f;
  float highestV = 0.5f;
  for (std::uint32_t b = 0; b < grid; ++b) {
    for (std::uint32_t a = 0; a < grid; ++a) {
      float const mark = edits->mark[static_cast<std::size_t>(b + 1) * (shape.cells + 3) + (a + 1)];
      float const v = marked.vertices[static_cast<std::size_t>(b) * grid + a].texcoord[1];
      CHECK(v == (mark == 0.0f ? 0.5f : 0.5f + mark / 3.0f));
      lowestV = std::min(lowestV, v);
      highestV = std::max(highestV, v);
    }
  }
  CHECK(lowestV < 0.5f);
  CHECK(highestV > 0.5f);
  CHECK(lowestV >= 0.5f - 1.0f / 3.0f);
  CHECK(highestV <= 0.5f + 1.0f / 3.0f);
  // The skirt's vertices hang from the border's, with its mark.
  for (std::uint32_t k = 0; k < grid; ++k) {
    CHECK(marked.vertices[static_cast<std::size_t>(grid) * grid + 0 * grid + k].texcoord[1] == marked.vertices[static_cast<std::size_t>(k) * grid + 0].texcoord[1]);
    CHECK(marked.vertices[static_cast<std::size_t>(grid) * grid + 1 * grid + k].texcoord[1] == marked.vertices[static_cast<std::size_t>(k) * grid + shape.cells].texcoord[1]);
    CHECK(marked.vertices[static_cast<std::size_t>(grid) * grid + 2 * grid + k].texcoord[1] == marked.vertices[static_cast<std::size_t>(0) * grid + k].texcoord[1]);
    CHECK(marked.vertices[static_cast<std::size_t>(grid) * grid + 3 * grid + k].texcoord[1] == marked.vertices[static_cast<std::size_t>(shape.cells) * grid + k].texcoord[1]);
  }
  // The positions are those of the moved tile (the mesh built from the moved samples with or without the marks differ only in `v`).
  for (std::size_t n = 0; n < marked.vertices.size(); ++n) {
    for (int c = 0; c < 3; ++c) {
      CHECK(marked.vertices[n].position[c] == unmarked.vertices[n].position[c]);
      CHECK(marked.vertices[n].normal[c] == unmarked.vertices[n].normal[c]);
    }
    CHECK(marked.vertices[n].texcoord[0] == unmarked.vertices[n].texcoord[0]);
  }
  CHECK(marked.indices == unmarked.indices);
}

namespace {

/** The tile as one thing at a time makes it with a summary, and the figures a streamer reports about it. */
struct DirectTile {
  std::uint64_t meshHash = 0;
  float lowest = 0.0f;
  float highest = 0.0f;
  float sink = 0.0f;
};

DirectTile directTile(planet_test::TestPlanet const &testPlanet, TileKey key, planet::EditSummary const *summary) {
  memory::Arena arena;
  planet::TileSamples samples = planet::sampleTile(testPlanet.program, testPlanet.height, testPlanet.shape, key, arena);
  std::optional<planet::TileEdits> edits;
  if (summary != nullptr && !summary->empty()) {
    edits = planet::splatSummary(testPlanet.shape, key, *summary);
    if (edits) {
      planet::applyTileEdits(samples, *edits);
    }
  }
  DirectTile result;
  result.meshHash = hashOfMesh(planet::buildTileMesh(testPlanet.shape, samples, edits ? &*edits : nullptr));
  result.lowest = samples.lowest;
  result.highest = samples.highest;
  result.sink = edits ? edits->sink : 0.0f;
  return result;
}

std::vector<planet::TileBuilt> collectAll(jobs::JobSystem &pool, planet::TileStreamer &streamer) {
  pool.runQueued();
  streamer.waitIdle();
  std::vector<planet::TileBuilt> out;
  streamer.collect(out);
  return out;
}

} // namespace

TEST_CASE("planet_summary_streamed_tiles_are_the_direct_builds_with_the_summary_at_any_number_of_workers_and_a_tile_out_of_reach_is_untouched") {
  Colony const colony;
  planet_test::TestPlanet const &testPlanet = colony.testPlanet;
  std::vector<TileKey> keys;
  for (std::int32_t di = -1; di <= 1; ++di) {
    for (std::int32_t dj = -1; dj <= 1; ++dj) {
      keys.push_back(colony.tileAt(17, di, dj));
    }
  }
  keys.push_back(colony.tileAt(17, 60, 0));     // the same level, far away: no block reaches it
  keys.push_back(TileKey{4, 9, 100, 200});       // another side of the planet
  keys.push_back(colony.tileAt(10));             // a coarse tile that holds the colony: the kernel is as wide as its cells
  std::map<TileKey, DirectTile> expected;
  std::size_t touched = 0;
  for (TileKey const key : keys) {
    expected[key] = directTile(testPlanet, key, colony.summary.get());
    touched += planet::splatSummary(testPlanet.shape, key, *colony.summary).has_value() ? 1 : 0;
  }
  // The kernel is 8 cells wide on tiles of 76: the colony's own tile is reached, and the neighbours it spills into, and the coarse tile that holds it; the far ones are not.
  CHECK(planet::splatSummary(testPlanet.shape, colony.tileAt(17), *colony.summary).has_value());
  CHECK(planet::splatSummary(testPlanet.shape, colony.tileAt(10), *colony.summary).has_value());
  CHECK(!planet::splatSummary(testPlanet.shape, colony.tileAt(17, 60, 0), *colony.summary).has_value());
  CHECK(touched >= 3);
  CHECK(touched < keys.size());

  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    jobs::JobSystem pool(workers);
    planet::TileStreamer streamer(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
    CHECK(streamer.summary() == nullptr);
    streamer.setSummary(colony.summary, {});
    CHECK(streamer.summary() == colony.summary);
    REQUIRE(streamer.want(keys).first == keys.size());
    std::vector<planet::TileBuilt> const built = collectAll(pool, streamer);
    REQUIRE(built.size() == keys.size());
    std::size_t withSink = 0;
    for (planet::TileBuilt const &tile : built) {
      DirectTile const &direct = expected.at(tile.key);
      REQUIRE(tile.mesh != nullptr);
      CHECK(hashOfMesh(*tile.mesh) == direct.meshHash);
      CHECK(tile.relief.lowest == direct.lowest);
      CHECK(tile.relief.highest == direct.highest);
      CHECK(tile.sink == direct.sink);
      CHECK(tile.editRevision == colony.summary->revision());
      withSink += tile.sink > 0.0f ? 1 : 0;
    }
    CHECK(withSink == touched);
    CHECK(streamer.stats().staleDiscarded == 0);
  }

  // A tile no block reaches is the tile the sampler makes, bit for bit, with or without a summary.
  jobs::JobSystem pool(0);
  planet::TileStreamer plain(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
  planet::TileStreamer withSummary(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
  withSummary.setSummary(colony.summary, {});
  TileKey const far = colony.tileAt(17, 60, 0);
  REQUIRE(plain.want(std::vector<TileKey>{far}).first == 1);
  REQUIRE(withSummary.want(std::vector<TileKey>{far}).first == 1);
  std::vector<planet::TileBuilt> const a = collectAll(pool, plain);
  std::vector<planet::TileBuilt> const b = collectAll(pool, withSummary);
  REQUIRE(a.size() == 1);
  REQUIRE(b.size() == 1);
  CHECK(hashOfMesh(*a[0].mesh) == hashOfMesh(*b[0].mesh));
  CHECK(a[0].relief.lowest == b[0].relief.lowest);
  CHECK(a[0].relief.highest == b[0].relief.highest);
  CHECK(b[0].sink == 0.0f);
  CHECK(a[0].editRevision == 0);
  CHECK(b[0].editRevision == colony.summary->revision());
}

TEST_CASE("planet_summary_a_job_that_an_edit_overtakes_is_dropped_and_one_it_cannot_reach_is_kept") {
  Colony colony;
  planet_test::TestPlanet const &testPlanet = colony.testPlanet;
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
  streamer.setSummary(colony.summary, {});

  // A second change: a tower beside the colony, in the columns of the first.
  std::vector<CellEdit> more;
  for (std::int32_t k = 1; k <= 20; ++k) {
    more.push_back({Cell{0, centreI + 3, centreJ + 12, groundLevelAt(testPlanet, colony.world, 0, centreI + 3, centreJ + 12) + k}, planet::blocks::stone});
  }
  auto change = colony.overlay.setMany(more);
  REQUIRE(change.has_value());
  jobs::JobSystem tablePool(0);
  planet::EditSummaryTable table(shared(testPlanet), testPlanet.height, colony.world);
  std::vector<ColumnKey> everything;
  for (planet::EditSummary::Entry const &entry : colony.summary->entries()) {
    everything.push_back(ColumnKey{entry.key.face, math::floorDiv<std::int32_t>(entry.key.bi, 4), math::floorDiv<std::int32_t>(entry.key.bj, 4)});
  }
  for (ColumnKey const column : change->columns) {
    everything.push_back(column);
  }
  auto const second = table.update(tablePool, *colony.overlay.snapshot(), everything);
  REQUIRE(second->revision() == colony.overlay.revision());
  REQUIRE(second->revision() > colony.summary->revision());

  TileKey const near = colony.tileAt(17);
  TileKey const farAway = colony.tileAt(17, 60, 0);
  REQUIRE(planet::summaryTouchesTile(testPlanet.shape, colony.world.lattice, near, change->columns));
  REQUIRE(!planet::summaryTouchesTile(testPlanet.shape, colony.world.lattice, farAway, change->columns));

  // Both jobs run with the first summary and finish; then the second summary is set, and what it can reach is dropped at `collect`.
  REQUIRE(streamer.want(std::vector<TileKey>{near, farAway}).first == 2);
  pool.runQueued();
  streamer.setSummary(second, change->columns);
  std::vector<planet::TileBuilt> out;
  CHECK(streamer.collect(out) == 1);
  REQUIRE(out.size() == 1);
  CHECK(out[0].key == farAway);
  CHECK(out[0].editRevision == colony.summary->revision()); // made with the first summary, and nothing in the second reaches it
  CHECK(streamer.stats().staleDiscarded == 1);
  CHECK(!streamer.inFlight(near));
  CHECK(!streamer.relief(near).has_value()); // the dropped tile's range was not recorded

  // Wanted again, it is made with the second summary and differs from the first.
  REQUIRE(streamer.want(std::vector<TileKey>{near}).first == 1);
  out.clear();
  CHECK(collectAll(pool, streamer).size() == 1);
  planet::TileStreamer fresh(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
  fresh.setSummary(second, {});
  REQUIRE(fresh.want(std::vector<TileKey>{near}).first == 1);
  std::vector<planet::TileBuilt> const remade = collectAll(pool, fresh);
  REQUIRE(remade.size() == 1);
  CHECK(remade[0].editRevision == second->revision());
  CHECK(hashOfMesh(*remade[0].mesh) == directTile(testPlanet, near, second.get()).meshHash);
  CHECK(hashOfMesh(*remade[0].mesh) != directTile(testPlanet, near, colony.summary.get()).meshHash);

  // A job still queued when the edit comes is cancelled and skipped (it never ran, so nothing is dropped, and it counts as skipped).
  planet::TileStreamer queued(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
  queued.setSummary(colony.summary, {});
  REQUIRE(queued.want(std::vector<TileKey>{near, farAway}).first == 2);
  queued.setSummary(second, change->columns);
  std::vector<planet::TileBuilt> done = collectAll(pool, queued);
  REQUIRE(done.size() == 1);
  CHECK(done[0].key == farAway);
  CHECK(queued.stats().skipped == 1);
  CHECK(queued.stats().staleDiscarded == 0);
  CHECK(!queued.inFlight(near));

  // A change that names no column, or a null summary, drops nothing.
  planet::TileStreamer calm(pool, shared(testPlanet), testPlanet.height, testPlanet.shape);
  calm.setSummary(colony.summary, {});
  REQUIRE(calm.want(std::vector<TileKey>{near}).first == 1);
  pool.runQueued();
  calm.setSummary(second, {});
  std::vector<planet::TileBuilt> kept;
  CHECK(calm.collect(kept) == 1);
  CHECK(calm.stats().staleDiscarded == 0);
  calm.setSummary(nullptr, change->columns);
  CHECK(calm.summary() == nullptr);
}

TEST_CASE("planet_summary_what_each_level_shows_of_a_pit_and_a_tower_and_what_it_costs") {
  Colony const colony;
  planet::Shape const &shape = colony.testPlanet.shape;
  // The pit is dug 5 m and the tower built 9 m, over a few blocks of 8 cells (the fullest block of the pit holds 36 dug columns of 64, the tower's 9 built ones 9 high). The kernel is a block wide down to the
  // level whose spacing is a block, and as wide as a tile's cells above it: the area is conserved, so the peak falls as the kernel widens. For each level the tiles that cover 40 cells around the colony are
  // made, and the table is what the deepest sample of any of them shows: a number said in the ADR.
  struct Row {
    float dent = 0.0f;
    float rise = 0.0f;
  };
  std::map<unsigned, Row> rows;
  for (unsigned level = 20; level >= 12; --level) {
    double const spacing = static_cast<double>(colony.world.lattice.cells) / (static_cast<double>(std::uint32_t{1} << level) * shape.cells);
    auto const reach = static_cast<std::int32_t>(std::ceil(40.0 / (spacing * shape.cells))) + 1;
    Row row;
    std::size_t moved = 0;
    std::size_t tiles = 0;
    double microseconds = 0.0;
    for (std::int32_t di = -reach; di <= reach; ++di) {
      for (std::int32_t dj = -reach; dj <= reach; ++dj) {
        TileKey const key = colony.tileAt(level, di, dj);
        auto const begin = std::chrono::steady_clock::now();
        std::optional<planet::TileEdits> const edits = planet::splatSummary(shape, key, *colony.summary);
        microseconds += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count();
        if (!edits) {
          continue;
        }
        ++tiles;
        for (float const delta : edits->delta) {
          row.dent = std::max(row.dent, -delta);
          row.rise = std::max(row.rise, delta);
          moved += delta != 0.0f ? 1 : 0;
        }
      }
    }
    rows[level] = row;
    MESSAGE("level ", level, ": spacing ", spacing, " cells, kernel ", std::max(8.0, spacing), " cells, the deepest dent ", row.dent, " m (the pit's fullest block: 2.8 of 5), the highest rise ", row.rise,
            " m (the tower's block: 1.3 of 9), ", moved, " samples moved in ", tiles, " tiles, ", microseconds / static_cast<double>(std::max<std::size_t>(tiles, 1)), " us a tile");
  }
  // The finest tiles show the pit's block means (a dent of about 2.7 m and a rise of about 1.3 m); the coarsest here show less than a hundredth of a metre of them.
  CHECK(rows[20].dent > 2.0f);
  CHECK(rows[20].rise > 1.0f);
  CHECK(rows[12].dent < 0.05f);
  CHECK(rows[12].rise < 0.05f);
}
