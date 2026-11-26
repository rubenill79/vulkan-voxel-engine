#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Planet/Lattice.hpp"
#include "Planet/Voxels.hpp"

/**
 * @file
 * A sparse overlay of edits over the procedural base (Docs/adr/018-edits-overlay-and-far-summary.md, sections A to D): **an edit is a block at a cell** that wins over what the base function
 * makes there. The base is untouched, so an overlay can be saved and applied to any version of the generator; what a save holds is the overlay alone.
 *
 * - **A cell has one address** (`{face, i, j, k}`, ADR 016: no seam), so an overlay is a map of cells and never needs to know which chunk "owns" a cell on a cube's edge. Edits are kept **per chunk**,
 *   each chunk's list sorted by the cell's index inside the chunk (`(lk * 32 + lj) * 32 + li`) with no duplicates: one block per cell, the last write wins.
 * - **Snapshots are immutable and shared.** `EditOverlay::snapshot()` is a copy of the map of pointers, cached until the next change, and an edit copies one chunk's list (copy on write), so a
 *   job holds the snapshot it was submitted with and reads it with no lock while the owner goes on editing.
 * - **An edit that gives back what the base has is kept** (the overlay is a function of the cell alone and does not know the base): it makes a chunk be made again and no difference to its blocks.
 * - Everything is validated (`checkEdit`) before anything changes; **no edit, from a file or a command, reaches an `ENGINE_CHECK`**.
 *
 * The overlay is the owner thread's (`EditOverlay`); a snapshot is read by any thread.
 */
namespace planet {

/** @brief Cells in a chunk: `32^3`. */
inline constexpr std::uint32_t cellsInChunk = chunkCells * chunkCells * chunkCells;

/** @brief The largest block id this piece knows (water; the numbers of `blocks::` are placeholders): an edit of a bigger id is refused. */
inline constexpr Block mostBlock = blocks::water;

/** @brief The index of a cell inside its chunk, `(lk * 32 + lj) * 32 + li` for the local `l = floorMod(c, 32)`: 0 to 32,767. */
std::uint32_t localIndexOf(Cell const &cell) noexcept;

/** @brief The cell at an index of a chunk. */
Cell cellOfLocal(ChunkKey const &key, std::uint32_t index) noexcept;

/** @brief An edit: a block at a cell. */
struct CellEdit {
  Cell cell;
  Block block = blocks::air;

  friend constexpr bool operator==(CellEdit const &, CellEdit const &) = default;
};

/**
 * @brief What is wrong with this edit, in a sentence, or nothing: a cell off the lattice, a layer beyond what a chunk's layer index holds (ADR 016: 2^25 chunks either way), a block this piece does not know.
 */
std::optional<std::string> checkEdit(Lattice const &lattice, Cell const &cell, Block block);

/** @brief One chunk's edits: sorted by local index, no index twice, a block for each. */
struct ChunkEdits {
  ChunkKey key;
  std::vector<std::uint16_t> cells;
  std::vector<Block> blocks;

  std::size_t size() const noexcept { return cells.size(); }
  /** @brief The block edited at a local index, or none. */
  std::optional<Block> find(std::uint32_t local) const noexcept;
};

/**
 * @brief The chunks whose blocks can differ for an edit of `cell`: **every chunk whose padded block holds the cell**, the cell's own chunk first among them (sorted and unique). A cell at a
 * chunk's border is in the padding of the chunk across it (across a cube's edge, the fold's), one at two borders in its diagonal padding, so an interior cell changes one chunk and a cell
 * at a corner of its chunk up to eight (and the layer above or below counts as a border too). **The list is exact**: the test holds it against `paddedColumn`'s own mapping of every chunk of planets of
 * one and of two chunks a face (every cell of 31 layers: 0 chunks missing and 0 listed that do not hold the cell, a cube's corners included).
 */
std::vector<ChunkKey> chunksChangedBy(Lattice const &lattice, Cell const &cell);

/** @brief An overlay as it was at one moment: immutable, shared, read by any thread. */
class EditSnapshot {
public:
  /** @brief The overlay's revision when this was made: 0 for an overlay that was never edited. */
  std::uint64_t revision() const noexcept { return revision_; }
  /** @brief The edits in all. */
  std::size_t editCount() const noexcept { return editCount_; }
  bool empty() const noexcept { return editCount_ == 0; }
  /** @brief The bytes the lists hold (the cells and the blocks), what a budget would count. */
  std::uint64_t bytes() const noexcept;

  /** @brief A chunk's edits, or null. */
  ChunkEdits const *find(ChunkKey const &key) const noexcept;
  /** @brief The edit at a cell, or none. */
  std::optional<Block> at(Cell const &cell) const noexcept;
  /** @brief The chunks that have edits, by key. */
  std::map<ChunkKey, std::shared_ptr<ChunkEdits const>> const &chunks() const noexcept { return chunks_; }

  /** @brief Call `visit(ChunkEdits const &)` for each chunk with edits in a column, bottom layer first. */
  template <class Visit> void forEachInColumn(ColumnKey const &column, Visit &&visit) const {
    auto const first = chunks_.lower_bound(ChunkKey{column.face, column.ci, column.cj, std::numeric_limits<std::int32_t>::min()});
    for (auto at = first; at != chunks_.end() && columnOf(at->first) == column; ++at) {
      visit(*at->second);
    }
  }

private:
  friend class EditOverlay;
  std::map<ChunkKey, std::shared_ptr<ChunkEdits const>> chunks_;
  std::uint64_t revision_ = 0;
  std::size_t editCount_ = 0;
};

/** @brief What a change did: the chunks that may now differ, the columns that hold a cell that changed and how many cells changed (a cell set to the block it already held changes nothing). */
struct EditChange {
  std::vector<ChunkKey> chunks;
  std::vector<ColumnKey> columns;
  std::size_t cells = 0;

  bool empty() const noexcept { return cells == 0; }
};

/** @brief The overlay of one planet, the owner thread's. */
class EditOverlay {
public:
  explicit EditOverlay(Lattice const &lattice);

  Lattice const &lattice() const noexcept { return lattice_; }

  /** @brief Set one cell. A refused edit (`checkEdit`) is the error and changes nothing. */
  std::expected<EditChange, std::string> set(Cell const &cell, Block block);

  /**
   * @brief Set many cells at once, **all or nothing** (every edit is checked before any is made), **one revision for the whole batch**, the last write of a cell winning. The result lists the
   * chunks and columns of the cells that actually changed.
   */
  std::expected<EditChange, std::string> setMany(std::span<CellEdit const> edits);

  /** @brief Replace every edit with these (a load): all or nothing, **one revision** (when anything changes); the change has the places of the old edits and of the new ones. */
  std::expected<EditChange, std::string> replace(std::span<CellEdit const> edits);

  /** @brief Remove every edit; the change has the places that had one. */
  EditChange clear();

  /** @brief The edit at a cell, or none. */
  std::optional<Block> get(Cell const &cell) const noexcept;

  std::uint64_t revision() const noexcept { return revision_; }
  std::size_t editCount() const noexcept { return editCount_; }

  /** @brief The overlay now, as a snapshot: the same object until the next change. */
  std::shared_ptr<EditSnapshot const> snapshot();

private:
  Lattice lattice_;
  std::map<ChunkKey, std::shared_ptr<ChunkEdits const>> chunks_;
  std::uint64_t revision_ = 0;
  std::size_t editCount_ = 0;
  std::shared_ptr<EditSnapshot const> cached_;
};

} // namespace planet
