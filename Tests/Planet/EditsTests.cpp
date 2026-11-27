#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Math/Random.hpp"
#include "Planet/Edits.hpp"
#include "Support/PlanetFixtures.hpp"

// The sparse overlay of edits (Docs/adr/018-edits-overlay-and-far-summary.md, sections A and B): a cell's one address, one block per cell, immutable snapshots, the chunks an edit changes checked
// against the mapping's own, and the blocks of a chunk with edits checked against a brute-force reading of every padded cell.

namespace {

using planet::Block;
using planet::Cell;
using planet::CellEdit;
using planet::ChunkKey;

constexpr double earthRadius = 6371000.0;

/** A planet of a few chunks a face, whose range of heights is -10 to 10 m, so that surface levels run through the chunk layers -3 to 1. */
planet::VoxelWorld smallWorld(planet_test::TestPlanet const &testPlanet, double radius) {
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.shape.radius = radius;
  world.shape.lowestHeight = -10.0;
  world.shape.highestHeight = 10.0;
  world.shape.seaLevel = 0.0;
  world.lattice = planet::makeLattice(radius);
  return world;
}

std::uint64_t blocksHash(planet::ChunkBlocks const &chunk) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(chunk.kind));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.lowestSurface)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunk.highestSurface)));
  for (Block const block : chunk.blocks) {
    hasher.add(static_cast<std::uint64_t>(block));
  }
  return hasher.digest();
}

/** Every edit of a snapshot, in the order the map and the lists keep, as the model would list them. */
std::map<Cell, Block> contentsOf(planet::EditSnapshot const &snapshot) {
  std::map<Cell, Block> result;
  for (auto const &[key, edits] : snapshot.chunks()) {
    REQUIRE(edits->key == key);
    REQUIRE(edits->cells.size() == edits->blocks.size());
    REQUIRE(edits->size() > 0);
    for (std::size_t n = 0; n < edits->size(); ++n) {
      if (n > 0) {
        REQUIRE(edits->cells[n - 1] < edits->cells[n]); // sorted, no index twice
      }
      REQUIRE(edits->cells[n] < planet::cellsInChunk);
      Cell const cell = planet::cellOfLocal(key, edits->cells[n]);
      REQUIRE(planet::chunkOf(cell) == key);
      result.emplace(cell, edits->blocks[n]);
    }
  }
  return result;
}

} // namespace

TEST_CASE("planet_edits_a_cell_is_the_local_index_of_its_chunk_and_back_negative_layers_included") {
  CHECK(planet::localIndexOf(Cell{0, 0, 0, 0}) == 0u);
  CHECK(planet::localIndexOf(Cell{0, 31, 0, 0}) == 31u);
  CHECK(planet::localIndexOf(Cell{0, 0, 1, 0}) == 32u);
  CHECK(planet::localIndexOf(Cell{0, 0, 0, 1}) == 1024u);
  CHECK(planet::localIndexOf(Cell{3, 31, 31, 31}) == planet::cellsInChunk - 1);
  CHECK(planet::localIndexOf(Cell{0, 32, 0, -1}) == 31u * 1024u);
  CHECK(planet::localIndexOf(Cell{0, 0, 0, -32}) == 0u);
  CHECK(planet::localIndexOf(Cell{0, 0, 0, -33}) == 31u * 1024u);
  CHECK(planet::cellsInChunk == 32768u);

  math::Stream stream(71);
  for (int n = 0; n < 2000; ++n) {
    Cell const cell{static_cast<std::uint8_t>(stream.below(6u)), static_cast<std::int32_t>(stream.below(300000u)), static_cast<std::int32_t>(stream.below(300000u)),
                    static_cast<std::int32_t>(stream.below(4000u)) - 2000};
    ChunkKey const key = planet::chunkOf(cell);
    std::uint32_t const local = planet::localIndexOf(cell);
    REQUIRE(local < planet::cellsInChunk);
    CHECK(planet::cellOfLocal(key, local) == cell);
  }
  // The extreme layers a chunk can hold.
  Cell const low{1, 5, 5, -(1 << 30)};
  CHECK(planet::cellOfLocal(planet::chunkOf(low), planet::localIndexOf(low)) == low);
  Cell const high{1, 5, 5, (1 << 30) - 1};
  CHECK(planet::cellOfLocal(planet::chunkOf(high), planet::localIndexOf(high)) == high);
}

TEST_CASE("planet_edits_an_edit_is_refused_in_a_sentence_for_a_cell_off_the_lattice_a_layer_too_far_and_a_block_that_is_not_known") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  auto const problem = [&](Cell cell, Block block) { return planet::checkEdit(lattice, cell, block).value_or(""); };
  CHECK(problem(Cell{0, 0, 0, 0}, planet::blocks::stone).empty());
  CHECK(problem(Cell{5, static_cast<std::int32_t>(lattice.cells) - 1, static_cast<std::int32_t>(lattice.cells) - 1, 100}, planet::blocks::water).empty());
  CHECK(problem(Cell{6, 0, 0, 0}, 1).find("not one of the lattice's") != std::string::npos);
  CHECK(problem(Cell{0, -1, 0, 0}, 1).find("not one of the lattice's") != std::string::npos);
  CHECK(problem(Cell{0, 0, -1, 0}, 1).find("not one of the lattice's") != std::string::npos);
  CHECK(problem(Cell{0, static_cast<std::int32_t>(lattice.cells), 0, 0}, 1).find("not one of the lattice's") != std::string::npos);
  CHECK(problem(Cell{0, 0, static_cast<std::int32_t>(lattice.cells), 0}, 1).find("not one of the lattice's") != std::string::npos);
  CHECK(problem(Cell{0, 0, 0, (1 << 30) - 1}, 1).empty());
  CHECK(problem(Cell{0, 0, 0, 1 << 30}, 1).find("layer") != std::string::npos);
  CHECK(problem(Cell{0, 0, 0, -(1 << 30)}, 1).empty());
  CHECK(problem(Cell{0, 0, 0, -(1 << 30) - 1}, 1).find("layer") != std::string::npos);
  CHECK(problem(Cell{0, 0, 0, 0}, planet::mostBlock).empty());
  CHECK(problem(Cell{0, 0, 0, 0}, planet::mostBlock + 1).find("not one this piece knows") != std::string::npos);
  CHECK(problem(Cell{0, 0, 0, 0}, 255).find("not one this piece knows") != std::string::npos);
  CHECK(planet::mostBlock == planet::blocks::water);
}

TEST_CASE("planet_edits_one_block_for_each_cell_the_last_write_wins_and_a_write_of_what_is_held_changes_nothing") {
  planet::EditOverlay overlay(planet::makeLattice(earthRadius));
  CHECK(overlay.revision() == 0u);
  CHECK(overlay.editCount() == 0u);
  CHECK(!overlay.get(Cell{1, 10, 10, 10}).has_value());

  auto first = overlay.set(Cell{1, 10, 10, 10}, planet::blocks::stone);
  REQUIRE(first.has_value());
  CHECK(first->cells == 1u);
  CHECK(!first->empty());
  CHECK(overlay.revision() == 1u);
  CHECK(overlay.editCount() == 1u);
  CHECK(overlay.get(Cell{1, 10, 10, 10}) == std::optional<Block>(planet::blocks::stone));

  // The same block again: nothing changes, not even the revision.
  auto same = overlay.set(Cell{1, 10, 10, 10}, planet::blocks::stone);
  REQUIRE(same.has_value());
  CHECK(same->empty());
  CHECK(same->chunks.empty());
  CHECK(same->columns.empty());
  CHECK(overlay.revision() == 1u);

  // Another block: the cell changes, the count does not.
  auto other = overlay.set(Cell{1, 10, 10, 10}, planet::blocks::air);
  REQUIRE(other.has_value());
  CHECK(other->cells == 1u);
  CHECK(overlay.revision() == 2u);
  CHECK(overlay.editCount() == 1u);
  CHECK(overlay.get(Cell{1, 10, 10, 10}) == std::optional<Block>(planet::blocks::air)); // air is an edit: a dug cell, not an absent one

  // A batch: one revision, the last write of a cell wins, the same write twice counts once.
  std::vector<CellEdit> const batch = {{Cell{1, 10, 10, 10}, planet::blocks::sand}, {Cell{1, 11, 10, 10}, planet::blocks::stone}, {Cell{1, 10, 10, 10}, planet::blocks::water},
                                       {Cell{1, 11, 10, 10}, planet::blocks::stone}, {Cell{2, 5, 5, -3}, planet::blocks::snow}};
  auto many = overlay.setMany(batch);
  REQUIRE(many.has_value());
  CHECK(many->cells == 3u);
  CHECK(overlay.revision() == 3u);
  CHECK(overlay.editCount() == 3u);
  CHECK(overlay.get(Cell{1, 10, 10, 10}) == std::optional<Block>(planet::blocks::water));
  CHECK(overlay.get(Cell{1, 11, 10, 10}) == std::optional<Block>(planet::blocks::stone));
  CHECK(overlay.get(Cell{2, 5, 5, -3}) == std::optional<Block>(planet::blocks::snow));
  CHECK(!overlay.get(Cell{2, 5, 5, -2}).has_value());

  // A batch of writes that all hold the same: no revision.
  auto none = overlay.setMany(std::vector<CellEdit>{{Cell{1, 11, 10, 10}, planet::blocks::stone}, {Cell{2, 5, 5, -3}, planet::blocks::snow}});
  REQUIRE(none.has_value());
  CHECK(none->empty());
  CHECK(overlay.revision() == 3u);
  auto empty = overlay.setMany({});
  REQUIRE(empty.has_value());
  CHECK(empty->empty());
  CHECK(overlay.revision() == 3u);
}

TEST_CASE("planet_edits_a_batch_with_one_bad_edit_changes_nothing_and_says_which") {
  planet::EditOverlay overlay(planet::makeLattice(earthRadius));
  REQUIRE(overlay.set(Cell{0, 1, 1, 1}, planet::blocks::stone).has_value());
  std::uint64_t const revision = overlay.revision();
  std::vector<CellEdit> const batch = {{Cell{0, 2, 2, 2}, planet::blocks::stone}, {Cell{0, 3, 3, 3}, planet::blocks::stone}, {Cell{9, 3, 3, 3}, planet::blocks::stone}, {Cell{0, 4, 4, 4}, 1}};
  auto refused = overlay.setMany(batch);
  REQUIRE(!refused.has_value());
  CHECK(refused.error().find("edit 2: ") == 0);
  CHECK(refused.error().find("not one of the lattice's") != std::string::npos);
  CHECK(overlay.revision() == revision);
  CHECK(overlay.editCount() == 1u);
  CHECK(!overlay.get(Cell{0, 2, 2, 2}).has_value());

  auto badBlock = overlay.setMany(std::vector<CellEdit>{{Cell{0, 2, 2, 2}, 1}, {Cell{0, 3, 3, 3}, 200}});
  REQUIRE(!badBlock.has_value());
  CHECK(badBlock.error().find("edit 1: ") == 0);
  CHECK(!overlay.get(Cell{0, 2, 2, 2}).has_value());

  auto refusedSet = overlay.set(Cell{0, -5, 0, 0}, 1);
  CHECK(!refusedSet.has_value());
  auto refusedReplace = overlay.replace(std::vector<CellEdit>{{Cell{0, 7, 7, 7}, 1}, {Cell{7, 7, 7, 7}, 1}});
  REQUIRE(!refusedReplace.has_value());
  CHECK(refusedReplace.error().find("edit 1: ") == 0);
  CHECK(overlay.editCount() == 1u); // a refused replace keeps what was there
  CHECK(overlay.get(Cell{0, 1, 1, 1}).has_value());
  // The bad edit may be the first: the checks of a replacement start at the first edit, and nothing is cleared before they are done.
  auto refusedFirst = overlay.replace(std::vector<CellEdit>{{Cell{9, 7, 7, 7}, 1}});
  REQUIRE(!refusedFirst.has_value());
  CHECK(refusedFirst.error().find("edit 0: ") == 0);
  CHECK(overlay.editCount() == 1u);
  CHECK(overlay.get(Cell{0, 1, 1, 1}).has_value());
  CHECK(overlay.revision() == revision);
}

TEST_CASE("planet_edits_a_snapshot_is_the_overlay_as_it_was_the_same_object_until_a_change_and_never_changes") {
  planet::EditOverlay overlay(planet::makeLattice(earthRadius));
  auto const empty = overlay.snapshot();
  REQUIRE(empty != nullptr);
  CHECK(empty->empty());
  CHECK(empty->revision() == 0u);
  CHECK(empty->bytes() == 0u);
  CHECK(overlay.snapshot() == empty); // cached

  REQUIRE(overlay.set(Cell{4, 100, 200, 300}, planet::blocks::stone).has_value());
  auto const one = overlay.snapshot();
  CHECK(one != empty);
  CHECK(one->revision() == 1u);
  CHECK(one->editCount() == 1u);
  CHECK(one->bytes() == 3u);
  CHECK(overlay.snapshot() == one);
  CHECK(one->at(Cell{4, 100, 200, 300}) == std::optional<Block>(planet::blocks::stone));
  CHECK(one->find(planet::chunkOf(Cell{4, 100, 200, 300})) != nullptr);
  CHECK(one->find(ChunkKey{4, 0, 0, 0}) == nullptr);
  CHECK(!one->at(Cell{4, 100, 200, 301}).has_value());

  // Edits after the snapshot do not reach it, and a chunk it holds is not copied into by a later edit of the same chunk.
  REQUIRE(overlay.set(Cell{4, 100, 200, 301}, planet::blocks::sand).has_value());
  REQUIRE(overlay.set(Cell{4, 100, 200, 300}, planet::blocks::air).has_value());
  CHECK(one->editCount() == 1u);
  CHECK(one->at(Cell{4, 100, 200, 300}) == std::optional<Block>(planet::blocks::stone));
  CHECK(!one->at(Cell{4, 100, 200, 301}).has_value());
  auto const two = overlay.snapshot();
  CHECK(two->editCount() == 2u);
  CHECK(two->revision() == 3u);
  CHECK(two->at(Cell{4, 100, 200, 300}) == std::optional<Block>(planet::blocks::air));

  // A chunk that did not change is shared between snapshots, not copied.
  REQUIRE(overlay.set(Cell{5, 1, 1, 1}, planet::blocks::stone).has_value());
  auto const three = overlay.snapshot();
  CHECK(three->find(planet::chunkOf(Cell{4, 100, 200, 300})) == two->find(planet::chunkOf(Cell{4, 100, 200, 300})));
  CHECK(three->find(planet::chunkOf(Cell{5, 1, 1, 1})) != nullptr);
  CHECK(two->find(planet::chunkOf(Cell{5, 1, 1, 1})) == nullptr);

  // A write of what a chunk already holds changes nothing, and the chunk's list stays the very one the snapshots hold (not an equal copy of it).
  auto const unchanged = overlay.set(Cell{5, 1, 1, 1}, planet::blocks::stone);
  REQUIRE(unchanged.has_value());
  CHECK(unchanged->empty());
  CHECK(overlay.snapshot() == three); // no change: the same snapshot
  REQUIRE(overlay.set(Cell{4, 100, 200, 302}, planet::blocks::stone).has_value());
  auto const four = overlay.snapshot();
  CHECK(four != three);
  CHECK(four->find(planet::chunkOf(Cell{5, 1, 1, 1})) == three->find(planet::chunkOf(Cell{5, 1, 1, 1})));
}

TEST_CASE("planet_edits_the_overlay_agrees_with_a_plain_map_over_random_batches_clears_and_replacements") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  planet::EditOverlay overlay(lattice);
  std::map<Cell, Block> model;
  math::Stream stream(73);
  // Cells in a few small regions, at chunk borders and across a cube's edge, so that batches collide often.
  auto const pick = [&]() {
    std::uint64_t const region = stream.below(4u);
    auto const n = static_cast<std::int32_t>(lattice.cells);
    Cell cell;
    switch (region) {
    case 0:
      cell = Cell{0, 30 + static_cast<std::int32_t>(stream.below(5u)), 30 + static_cast<std::int32_t>(stream.below(5u)), 30 + static_cast<std::int32_t>(stream.below(5u)) - 40};
      break;
    case 1:
      cell = Cell{2, n - 3 + static_cast<std::int32_t>(stream.below(3u)), static_cast<std::int32_t>(stream.below(3u)), static_cast<std::int32_t>(stream.below(4u)) - 2};
      break;
    case 2:
      cell = Cell{5, 62 + static_cast<std::int32_t>(stream.below(4u)), 1000 + static_cast<std::int32_t>(stream.below(3u)), 31 + static_cast<std::int32_t>(stream.below(3u))};
      break;
    default:
      cell = Cell{static_cast<std::uint8_t>(stream.below(6u)), static_cast<std::int32_t>(stream.below(100000u)), static_cast<std::int32_t>(stream.below(100000u)),
                  static_cast<std::int32_t>(stream.below(200u)) - 100};
      break;
    }
    return cell;
  };
  auto const block = [&]() { return static_cast<Block>(stream.below(7u)); };
  std::uint64_t revision = 0;
  for (int step = 0; step < 300; ++step) {
    std::uint64_t const what = stream.below(20u);
    if (what < 14) {
      std::vector<CellEdit> batch;
      std::size_t const count = 1 + stream.below(12u);
      for (std::size_t n = 0; n < count; ++n) {
        batch.push_back({pick(), block()});
      }
      // The model: the last write of a cell wins; what changed is a cell that was not there or held another block.
      std::map<Cell, Block> writes;
      for (CellEdit const &edit : batch) {
        writes[edit.cell] = edit.block;
      }
      std::size_t changed = 0;
      std::vector<Cell> changedCells;
      for (auto const &[cell, value] : writes) {
        auto const at = model.find(cell);
        if (at == model.end() || at->second != value) {
          ++changed;
          changedCells.push_back(cell);
        }
        model[cell] = value;
      }
      auto const result = overlay.setMany(batch);
      REQUIRE(result.has_value());
      CHECK(result->cells == changed);
      revision += changed > 0 ? 1 : 0;
      // Every changed cell's own chunk is listed, whatever else is; a cell written with what it held is not a change.
      for (Cell const &cell : changedCells) {
        CHECK(std::binary_search(result->chunks.begin(), result->chunks.end(), planet::chunkOf(cell)));
        CHECK(std::binary_search(result->columns.begin(), result->columns.end(), planet::columnOf(planet::chunkOf(cell))));
      }
      if (changed == 0) {
        CHECK(result->chunks.empty());
        CHECK(result->columns.empty());
      }
      CHECK(std::is_sorted(result->chunks.begin(), result->chunks.end()));
      CHECK(std::adjacent_find(result->chunks.begin(), result->chunks.end()) == result->chunks.end());
      CHECK(std::is_sorted(result->columns.begin(), result->columns.end()));
      CHECK(std::adjacent_find(result->columns.begin(), result->columns.end()) == result->columns.end());
    } else if (what < 16) {
      Cell const cell = pick();
      Block const value = block();
      auto const result = overlay.set(cell, value);
      REQUIRE(result.has_value());
      auto const at = model.find(cell);
      bool const differs = at == model.end() || at->second != value;
      CHECK(result->cells == (differs ? 1u : 0u));
      revision += differs ? 1 : 0;
      model[cell] = value;
    } else if (what < 18) {
      std::vector<CellEdit> batch;
      std::size_t const count = stream.below(10u);
      std::map<Cell, Block> next;
      for (std::size_t n = 0; n < count; ++n) {
        CellEdit const edit{pick(), block()};
        batch.push_back(edit);
        next[edit.cell] = edit.block;
      }
      auto const result = overlay.replace(batch);
      REQUIRE(result.has_value());
      CHECK(result->cells == model.size() + next.size()); // the cells it cleared and the cells it set
      // Every place of the old edits and of the new ones is in the change.
      for (auto const &[cell, value] : model) {
        CHECK(std::binary_search(result->chunks.begin(), result->chunks.end(), planet::chunkOf(cell)));
      }
      for (auto const &[cell, value] : next) {
        CHECK(std::binary_search(result->chunks.begin(), result->chunks.end(), planet::chunkOf(cell)));
        CHECK(std::binary_search(result->columns.begin(), result->columns.end(), planet::columnOf(planet::chunkOf(cell))));
      }
      CHECK(std::is_sorted(result->chunks.begin(), result->chunks.end()));
      CHECK(std::adjacent_find(result->chunks.begin(), result->chunks.end()) == result->chunks.end());
      CHECK(std::is_sorted(result->columns.begin(), result->columns.end()));
      CHECK(std::adjacent_find(result->columns.begin(), result->columns.end()) == result->columns.end());
      revision += (model.empty() && next.empty()) ? 0 : 1; // a replacement is one revision
      model = next;
    } else {
      auto const result = overlay.clear();
      CHECK(result.cells == model.size());
      for (auto const &[cell, value] : model) {
        CHECK(std::binary_search(result.chunks.begin(), result.chunks.end(), planet::chunkOf(cell)));
      }
      revision += model.empty() ? 0 : 1;
      model.clear();
    }
    REQUIRE(overlay.editCount() == model.size());
    REQUIRE(overlay.revision() == revision);
    auto const snapshot = overlay.snapshot();
    REQUIRE(snapshot->editCount() == model.size());
    REQUIRE(snapshot->revision() == revision);
    if (step % 10 == 0) {
      CHECK(contentsOf(*snapshot) == model);
      for (auto const &[cell, value] : model) {
        REQUIRE(overlay.get(cell) == std::optional<Block>(value));
        REQUIRE(snapshot->at(cell) == std::optional<Block>(value));
      }
      for (int probe = 0; probe < 20; ++probe) {
        Cell const cell = pick();
        auto const at = model.find(cell);
        REQUIRE(overlay.get(cell) == (at == model.end() ? std::nullopt : std::optional<Block>(at->second)));
      }
    }
  }
}

TEST_CASE("planet_edits_the_chunks_an_edit_changes_are_one_for_an_inside_cell_and_up_to_eight_at_a_corner") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  using Keys = std::vector<ChunkKey>;
  // The inside of a chunk: only the chunk.
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 5, 5, 5}) == Keys{ChunkKey{0, 0, 0, 0}});
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 100, 70, -20}) == Keys{ChunkKey{0, 3, 2, -1}});
  // One border: the chunk across it.
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 32, 5, 5}) == Keys{ChunkKey{0, 0, 0, 0}, ChunkKey{0, 1, 0, 0}});
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 31, 5, 5}) == Keys{ChunkKey{0, 0, 0, 0}, ChunkKey{0, 1, 0, 0}});
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 5, 63, 5}) == Keys{ChunkKey{0, 0, 1, 0}, ChunkKey{0, 0, 2, 0}});
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 5, 5, 31}) == Keys{ChunkKey{0, 0, 0, 0}, ChunkKey{0, 0, 0, 1}});
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 5, 5, 0}) == Keys{ChunkKey{0, 0, 0, -1}, ChunkKey{0, 0, 0, 0}});
  // Two borders: the diagonal chunk too.
  CHECK(planet::chunksChangedBy(lattice, Cell{0, 32, 32, 5}) == Keys{ChunkKey{0, 0, 0, 0}, ChunkKey{0, 0, 1, 0}, ChunkKey{0, 1, 0, 0}, ChunkKey{0, 1, 1, 0}});
  // Three: the eight around the corner.
  Keys const corner = planet::chunksChangedBy(lattice, Cell{0, 32, 32, 32});
  CHECK(corner.size() == 8u);
  CHECK(corner.front() == ChunkKey{0, 0, 0, 0});
  CHECK(corner.back() == ChunkKey{0, 1, 1, 1});
  // At a cube's edge the chunk across is on another face.
  Keys const edge = planet::chunksChangedBy(lattice, Cell{0, 0, 5, 5});
  CHECK(edge.size() == 2u);
  CHECK(std::count_if(edge.begin(), edge.end(), [](ChunkKey const &key) { return key.face != 0; }) == 1);
  CHECK(std::count(edge.begin(), edge.end(), ChunkKey{0, 0, 0, 0}) == 1);
}

namespace {

/** For every chunk of a planet of `chunksAcross` chunks a side, in layers -1 to 1, the cells of its padded block by canonical address: which chunks hold each cell in their padding. */
std::vector<std::pair<Cell, ChunkKey>> paddedHolders(planet::Lattice const &lattice) {
  std::vector<std::pair<Cell, ChunkKey>> holders;
  auto const chunks = static_cast<std::int32_t>(lattice.cells / planet::chunkCells);
  constexpr auto size = static_cast<std::int32_t>(planet::chunkCells);
  for (unsigned face = 0; face < 6; ++face) {
    for (std::int32_t ci = 0; ci < chunks; ++ci) {
      for (std::int32_t cj = 0; cj < chunks; ++cj) {
        for (std::int32_t ck = -1; ck <= 1; ++ck) {
          ChunkKey const key{static_cast<std::uint8_t>(face), ci, cj, ck};
          for (std::uint32_t pj = 0; pj < planet::paddedCells; ++pj) {
            for (std::uint32_t pi = 0; pi < planet::paddedCells; ++pi) {
              Cell cell = planet::paddedColumn(lattice, face, static_cast<std::int64_t>(ci) * size - 1 + pi, static_cast<std::int64_t>(cj) * size - 1 + pj);
              for (std::uint32_t pk = 0; pk < planet::paddedCells; ++pk) {
                cell.k = ck * size - 1 + static_cast<std::int32_t>(pk);
                holders.emplace_back(cell, key);
              }
            }
          }
        }
      }
    }
  }
  std::stable_sort(holders.begin(), holders.end());
  holders.erase(std::unique(holders.begin(), holders.end()), holders.end());
  return holders;
}

/**
 * Whether the chunks that hold each cell in their padded block are exactly the ones `chunksChangedBy` lists, for every cell of layers -31 to 62 (the layers the three chunk layers of `paddedHolders` cover whole:
 * a cell at a chunk layer's last or first cell is in the padding of the next layer's chunk, which is not enumerated). A chunk missing from the list is a stale mesh and a failure, and so is a chunk listed that does not
 * hold the cell (a wasted rebuild): the list is exact, a cube's corners included, where three faces meet and the fold's neighbours are not a grid.
 */
void checkChangedCoversHolders(planet::Lattice const &lattice) {
  auto const holders = paddedHolders(lattice);
  std::size_t cellsChecked = 0;
  std::size_t shared = 0;
  std::size_t extra = 0;
  for (std::size_t first = 0; first < holders.size();) {
    std::size_t last = first;
    while (last + 1 < holders.size() && holders[last + 1].first == holders[first].first) {
      ++last;
    }
    Cell const cell = holders[first].first;
    if (cell.k >= -31 && cell.k <= 62) {
      ++cellsChecked;
      shared += last > first ? 1 : 0;
      std::vector<ChunkKey> const changed = planet::chunksChangedBy(lattice, cell);
      for (std::size_t at = first; at <= last; ++at) {
        REQUIRE_MESSAGE(std::binary_search(changed.begin(), changed.end(), holders[at].second),
                        "cell (face ", static_cast<unsigned>(cell.face), ", ", cell.i, ", ", cell.j, ", ", cell.k, ") is in the padding of chunk (face ", static_cast<unsigned>(holders[at].second.face), ", ",
                        holders[at].second.ci, ", ", holders[at].second.cj, ", ", holders[at].second.ck, ") which `chunksChangedBy` does not list");
      }
      extra += changed.size() > last - first + 1 ? changed.size() - (last - first + 1) : 0;
    }
    first = last + 1;
  }
  CHECK(cellsChecked > 0);
  CHECK(shared > 0);
  CHECK(extra == 0);
  MESSAGE("cells checked: ", cellsChecked, ", held by several chunks: ", shared, ", chunks listed that do not hold the cell: ", extra);
}

} // namespace

TEST_CASE("planet_edits_every_chunk_whose_padding_holds_a_cell_is_listed_for_it_on_a_planet_of_one_chunk_a_face_where_every_chunk_meets_three_faces") {
  planet::Lattice const lattice = planet::makeLattice(20.0);
  REQUIRE(lattice.cells == 32u);
  checkChangedCoversHolders(lattice);
}

TEST_CASE("planet_edits_every_chunk_whose_padding_holds_a_cell_is_listed_for_it_on_a_planet_of_two_chunks_a_face") {
  planet::Lattice const lattice = planet::makeLattice(40.0);
  REQUIRE(lattice.cells == 64u);
  checkChangedCoversHolders(lattice);
}

namespace {

/** What a chunk's blocks are, read cell by cell as the definition says: the edit of the canonical cell if there is one, else the base's block of its column and layer. */
planet::ChunkBlocks bruteForceChunk(planet::VoxelWorld const &world, ChunkKey key, std::span<float const> heights, planet::EditSnapshot const &edits) {
  planet::ChunkBlocks chunk;
  chunk.key = key;
  chunk.blocks.resize(planet::paddedCount);
  constexpr auto size = static_cast<std::int32_t>(planet::chunkCells);
  bool uniform = true;
  for (std::uint32_t pj = 0; pj < planet::paddedCells; ++pj) {
    for (std::uint32_t pi = 0; pi < planet::paddedCells; ++pi) {
      Cell cell = planet::paddedColumn(world.lattice, key.face, static_cast<std::int64_t>(key.ci) * size - 1 + pi, static_cast<std::int64_t>(key.cj) * size - 1 + pj);
      std::int32_t const level = planet::surfaceLevel(world, heights[static_cast<std::size_t>(pj) * planet::paddedCells + pi]);
      for (std::uint32_t pk = 0; pk < planet::paddedCells; ++pk) {
        cell.k = key.ck * size - 1 + static_cast<std::int32_t>(pk);
        Block const base = planet::blockAt(world, level, cell.k);
        Block const block = edits.at(cell).value_or(base);
        std::size_t const at = (static_cast<std::size_t>(pk) * planet::paddedCells + pj) * planet::paddedCells + pi;
        chunk.blocks[at] = block;
        uniform = uniform && block == chunk.blocks[0];
      }
    }
  }
  chunk.kind = planet::ChunkKind::Mixed;
  if (uniform && (chunk.blocks[0] == planet::blocks::air || chunk.blocks[0] == planet::blocks::water)) {
    chunk.kind = planet::ChunkKind::Empty;
    chunk.blocks.clear();
  } else if (uniform && chunk.blocks[0] == planet::blocks::stone) {
    chunk.kind = planet::ChunkKind::Solid;
    chunk.blocks.clear();
  }
  return chunk;
}

} // namespace

TEST_CASE("planet_edits_a_chunk_with_edits_is_what_a_cell_by_cell_reading_gives_at_a_cubes_corners_and_edges_and_far_edits_change_nothing") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  for (double const radius : {20.0, 40.0}) {
    planet::VoxelWorld const world = smallWorld(testPlanet, radius);
    REQUIRE(planet::checkVoxelWorld(world) == std::nullopt);
    auto const chunks = static_cast<std::int32_t>(world.lattice.cells / planet::chunkCells);
    math::Stream stream(79 + static_cast<std::uint64_t>(radius));
    std::size_t kinds[3] = {0, 0, 0};
    std::size_t unedited[3] = {0, 0, 0};
    std::size_t withEdits = 0;
    for (unsigned face = 0; face < 6; ++face) {
      for (std::int32_t ci = 0; ci < chunks; ++ci) {
        for (std::int32_t cj = 0; cj < chunks; ++cj) {
          for (std::int32_t ck = -3; ck <= 1; ++ck) {
            ChunkKey const key{static_cast<std::uint8_t>(face), ci, cj, ck};
            // The heights of the padded columns, made up: a few metres of variation, so that the surface runs through the layers below and above the sea.
            std::vector<float> heights(planet::surfaceCount);
            for (float &height : heights) {
              height = static_cast<float>(stream.nextDouble() * 24.0 - 12.0);
            }
            planet::EditOverlay overlay(world.lattice);
            // Edits all around the chunk: in it, in its padding, a step beyond the padding, across the faces' edges (the neighbour is found by `neighbour`), and at random.
            std::vector<CellEdit> batch;
            Cell const origin = planet::firstCellOf(key);
            for (int n = 0; n < 60; ++n) {
              Cell cell = origin;
              cell.i += static_cast<std::int32_t>(stream.below(38u)) - 3;
              cell.j += static_cast<std::int32_t>(stream.below(38u)) - 3;
              cell.k += static_cast<std::int32_t>(stream.below(38u)) - 3;
              if (cell.i < 0 || cell.j < 0 || cell.i >= static_cast<std::int32_t>(world.lattice.cells) || cell.j >= static_cast<std::int32_t>(world.lattice.cells)) {
                // Past the face's edge: the cell the fold gives for the padded column.
                Cell const column = planet::paddedColumn(world.lattice, face, std::clamp<std::int64_t>(cell.i, -1, world.lattice.cells), std::clamp<std::int64_t>(cell.j, -1, world.lattice.cells));
                cell = Cell{column.face, column.i, column.j, cell.k};
              }
              batch.push_back({cell, static_cast<Block>(stream.below(7u))});
            }
            for (int n = 0; n < 4; ++n) { // a block of one kind all along a line through the chunk: fills and digs of whole layers are what changes a kind
              CellEdit edit{origin, static_cast<Block>(stream.below(7u))};
              edit.cell.i += static_cast<std::int32_t>(stream.below(32u));
              edit.cell.j += static_cast<std::int32_t>(stream.below(32u));
              edit.cell.k += static_cast<std::int32_t>(stream.below(32u));
              batch.push_back(edit);
            }
            REQUIRE(overlay.setMany(batch).has_value());
            auto const snapshot = overlay.snapshot();
            planet::ChunkBlocks const got = planet::fillChunk(world, key, heights, snapshot.get());
            planet::ChunkBlocks const expected = bruteForceChunk(world, key, heights, *snapshot);
            REQUIRE(got.kind == expected.kind);
            REQUIRE(got.blocks == expected.blocks);
            ++kinds[static_cast<std::size_t>(got.kind)];
            // The edits outside the padded block change nothing: the chunk with only those is the base's.
            planet::ChunkBlocks const base = planet::fillChunk(world, key, heights);
            planet::EditOverlay far(world.lattice);
            Cell farCell = origin;
            farCell.k += 40; // a layer beyond the padding's reach, above
            REQUIRE(far.set(farCell, planet::blocks::stone).has_value());
            planet::ChunkBlocks const same = planet::fillChunk(world, key, heights, far.snapshot().get());
            CHECK(same.kind == base.kind);
            CHECK(same.blocks == base.blocks);
            ++unedited[static_cast<std::size_t>(base.kind)];
            withEdits += 1;
          }
        }
      }
    }
    CHECK(withEdits > 0);
    MESSAGE("radius ", radius, ": kinds Empty/Solid/Mixed ", kinds[0], "/", kinds[1], "/", kinds[2]);
    CHECK(kinds[2] > 0); // some chunks came out mixed (the point of most)
    CHECK(unedited[0] > 0); // and the chunks with no edit in reach were of every kind, so that the far-edit comparison is not made of one
    CHECK(unedited[1] > 0);
    CHECK(unedited[2] > 0);
  }
}

TEST_CASE("planet_edits_a_chunk_dug_out_of_rock_is_mixed_and_filled_in_again_is_solid_and_a_sky_chunk_with_one_block_is_mixed_and_empty_again") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.lattice = planet::makeLattice(world.shape.radius);
  ChunkKey const column{0, 1000, 1000, 0};
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, column, heights);
  std::int32_t const level = planet::surfaceLevel(world, heights[17 * planet::paddedCells + 17]);
  std::int32_t const surfaceLayer = math::floorDiv<std::int32_t>(level, 32);
  ChunkKey const deep{0, 1000, 1000, surfaceLayer - 3};
  ChunkKey const sky{0, 1000, 1000, surfaceLayer + 3};
  REQUIRE(planet::fillChunk(world, deep, heights).kind == planet::ChunkKind::Solid);
  REQUIRE(planet::fillChunk(world, sky, heights).kind == planet::ChunkKind::Empty);

  planet::EditOverlay overlay(world.lattice);
  Cell const inDeep{0, 1000 * 32 + 10, 1000 * 32 + 10, (surfaceLayer - 3) * 32 + 10};
  REQUIRE(overlay.set(inDeep, planet::blocks::air).has_value());
  planet::ChunkBlocks dug = planet::fillChunk(world, deep, heights, overlay.snapshot().get());
  REQUIRE(dug.kind == planet::ChunkKind::Mixed);
  CHECK(std::count(dug.blocks.begin(), dug.blocks.end(), planet::blocks::air) == 1);
  CHECK(std::count(dug.blocks.begin(), dug.blocks.end(), planet::blocks::stone) == static_cast<std::ptrdiff_t>(planet::paddedCount) - 1);
  REQUIRE(overlay.set(inDeep, planet::blocks::stone).has_value()); // filled in with the very block the base has
  planet::ChunkBlocks const filled = planet::fillChunk(world, deep, heights, overlay.snapshot().get());
  CHECK(filled.kind == planet::ChunkKind::Solid);
  CHECK(filled.blocks.empty());

  Cell const inSky{0, 1000 * 32 + 3, 1000 * 32 + 4, (surfaceLayer + 3) * 32 + 5};
  REQUIRE(overlay.set(inSky, planet::blocks::stone).has_value());
  planet::ChunkBlocks const built = planet::fillChunk(world, sky, heights, overlay.snapshot().get());
  REQUIRE(built.kind == planet::ChunkKind::Mixed);
  CHECK(std::count(built.blocks.begin(), built.blocks.end(), planet::blocks::stone) == 1);
  REQUIRE(overlay.set(inSky, planet::blocks::air).has_value());
  CHECK(planet::fillChunk(world, sky, heights, overlay.snapshot().get()).kind == planet::ChunkKind::Empty);

  // An edit in the diagonal padding alone (a corner cell of the next chunk over) makes the chunk mixed too: its blocks are a function of its padded block.
  planet::EditOverlay diagonal(world.lattice);
  REQUIRE(diagonal.set(Cell{0, 1000 * 32 + 32, 1000 * 32 + 32, (surfaceLayer + 3) * 32 + 32}, planet::blocks::stone).has_value());
  planet::ChunkBlocks const corner = planet::fillChunk(world, sky, heights, diagonal.snapshot().get());
  CHECK(corner.kind == planet::ChunkKind::Mixed);
  CHECK(std::count(corner.blocks.begin(), corner.blocks.end(), planet::blocks::stone) == 1);
  // An empty snapshot, and a null one, are the base.
  planet::EditOverlay none(world.lattice);
  CHECK(planet::fillChunk(world, deep, heights, none.snapshot().get()).kind == planet::ChunkKind::Solid);
  CHECK(planet::fillChunk(world, deep, heights, nullptr).kind == planet::ChunkKind::Solid);
}

namespace {

// The first value (2026-11-27): the test planet's blocks with `aColony`'s pit and tower over a block of 5 x 5 x 3 chunks. A change needs a stated reason.
constexpr std::uint64_t goldenEditedChunksHash = 0x8965b02218dc91efull;

std::vector<CellEdit> aColony(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world) {
  ChunkKey const column{0, 2000, 3000, 0};
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, column, heights);
  std::int32_t const level = planet::surfaceLevel(world, heights[17 * planet::paddedCells + 17]);
  std::vector<CellEdit> edits;
  // A pit of 10 x 10 x 6 on a chunk border and a tower of 4 x 4 x 12 beside it.
  for (std::int32_t i = 0; i < 10; ++i) {
    for (std::int32_t j = 0; j < 10; ++j) {
      for (std::int32_t d = 0; d < 6; ++d) {
        edits.push_back({Cell{0, 2000 * 32 + 28 + i, 3000 * 32 + 27 + j, level - d}, planet::blocks::air});
      }
    }
  }
  for (std::int32_t i = 0; i < 4; ++i) {
    for (std::int32_t j = 0; j < 4; ++j) {
      for (std::int32_t h = 1; h <= 12; ++h) {
        edits.push_back({Cell{0, 2000 * 32 + 10 + i, 3000 * 32 + 8 + j, level + h}, planet::blocks::stone});
      }
    }
  }
  return edits;
}

} // namespace

TEST_CASE("planet_edits_chunks_made_with_a_snapshot_are_the_same_blocks_at_any_number_of_workers_and_the_base_where_no_edit_reaches") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld world;
  world.shape = testPlanet.shape;
  world.lattice = planet::makeLattice(world.shape.radius);
  planet::EditOverlay overlay(world.lattice);
  REQUIRE(overlay.setMany(aColony(testPlanet, world)).has_value());
  auto const snapshot = overlay.snapshot();
  std::vector<float> heights(planet::surfaceCount);
  planet::sampleSurface(testPlanet.program, testPlanet.height, world, ChunkKey{0, 2000, 3000, 0}, heights);
  std::int32_t const layer = math::floorDiv<std::int32_t>(planet::surfaceLevel(world, heights[17 * planet::paddedCells + 17]), 32);
  std::vector<ChunkKey> keys;
  for (std::int32_t ci = 1998; ci <= 2002; ++ci) {
    for (std::int32_t cj = 2998; cj <= 3002; ++cj) {
      for (std::int32_t ck = layer - 1; ck <= layer + 1; ++ck) {
        keys.push_back(ChunkKey{0, ci, cj, ck});
      }
    }
  }
  auto const combine = [](std::vector<std::uint64_t> const &parts) {
    math::Hasher64 total;
    for (std::uint64_t const part : parts) {
      total.add(part);
    }
    return total.digest();
  };
  std::vector<std::uint64_t> reference(keys.size());
  std::size_t changedChunks = 0;
  for (std::size_t n = 0; n < keys.size(); ++n) {
    planet::ChunkBlocks const edited = planet::generateChunk(testPlanet.program, testPlanet.height, world, keys[n], memory::threadScratch(), snapshot.get());
    planet::ChunkBlocks const base = planet::generateChunk(testPlanet.program, testPlanet.height, world, keys[n]);
    reference[n] = blocksHash(edited);
    changedChunks += blocksHash(base) != reference[n] ? 1 : 0;
    // A chunk is the base's wherever `chunksChangedBy` of every edit does not list it.
    bool listed = false;
    for (CellEdit const &edit : aColony(testPlanet, world)) {
      auto const changed = planet::chunksChangedBy(world.lattice, edit.cell);
      listed = listed || std::binary_search(changed.begin(), changed.end(), keys[n]);
    }
    if (!listed) {
      CHECK(blocksHash(base) == reference[n]);
    }
  }
  CHECK(changedChunks >= 4);
  CHECK(changedChunks < keys.size());
  std::uint64_t const expected = combine(reference);
  CHECK(expected == goldenEditedChunksHash);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    std::vector<std::uint64_t> parts(keys.size());
    pool.parallelFor(keys.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
      for (std::size_t n = first; n < last; ++n) {
        parts[n] = blocksHash(planet::generateChunk(testPlanet.program, testPlanet.height, world, keys[n], memory::threadScratch(), snapshot.get()));
      }
    });
    CHECK(combine(parts) == expected);
  }
}
