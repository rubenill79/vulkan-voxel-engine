#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Gen/Program.hpp"
#include "Jobs/JobSystem.hpp"
#include "Planet/Edits.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Planet.hpp"
#include "Planet/Sampler.hpp"
#include "Planet/Voxels.hpp"

/**
 * @file
 * What the far field shows of the edits (Docs/adr/018-edits-overlay-and-far-summary.md, section E): a tile is the generator alone, so a crater, a levelled colony or a tunnel through a hill is in no tile
 * unless the far field is told. It is told **a coarse summary**, one record for each block of 8 x 8 cell columns that has an edit (a chunk's column is 4 x 4 blocks):
 *
 * - For each of the block's 64 cell columns the base surface level `S` and the **top**: the highest solid edited cell above `S` (a built column), else `S` less the run of non-solid edits from `S` down
 *   (a dug column), else `S`.
 * - `BlockSummary{heightDelta, built, dug, deepest}`: **area means** over the 64 columns (the mean of `top - S` and the two fractions) and the deepest dig, so an edit that is one column of 64 weighs 1/64 of
 *   its height: what a coarse tile can honestly show. (A block of 32 x 32 was tried on paper first: a pit of 10 m, the size of a player's dig, is 3% of it and a tile 200 m out would show a dent of
 *   centimetres; at 8 it is a block or two with the full depth.)
 *
 * A tile takes the summary by a **tent kernel in the lattice's own coordinates** (`splatSummary`): each block adds `value * 64 / w^2 * (1 - |dx| / w) * (1 - |dy| / w)` (`dx`, `dy` in cells from the
 * block's middle) to every sample within `w` of it, `w` the larger of a block's width (8 cells) and the tile's sample spacing. With `w` = 8 that is the piecewise-bilinear interpolation of the
 * blocks' values (equal on a block's middle, a partition of unity); with a coarser tile it is an **area-conserving smoothing** (the sum over the tile of `value * area` is the sum over the blocks).
 * The lattice is turned against the tiles' cube (ADR 016), so a sample's lattice coordinates come from its direction (`latticePointOf`) and a block's kernel is aligned with the lattice, not the tile.
 * **A marker for a tile coarser than a block** (ADR 019): a tile whose samples are further apart than a block (`w` > 8) shows the height as a mean and so loses a small colony, but whether anything was built or dug
 * is a presence and not an amount: each block with an edit marks the samples of the tile's own grid that hold at least a quarter of it by bilinear weight (the four corners of the tile's cell that holds the
 * block's middle; their weights sum to 1, so **at least one corner always does, whatever the lattice's turn**), and a marked sample takes **+1 where the blocks that reached it built more than they dug and -1
 * where they dug more** (the sums of their fractions), whatever the fractions: a lone tower of 3 x 3 is a mark as a whole block is. A tile at `w` = 8 or less is bit for bit what ADR 018 made.
 * Exact operations only, in a fixed order (blocks by key, samples row by row): **the same bits at any number of workers and on any machine**; a tile that no block reaches is `nullopt` and is bit for
 * bit the tile it was.
 *
 * **Limits, stated:** the kernel is clipped at a cube's edge (a block's kernel does not cross to the other face, so an edit within `w` of an edge is half there); a mean, not a maximum, so **a colony of a
 * few cells vanishes from a coarse tile** (the table of what each level shows is in the ADR's Result); and a tile that a thousand blocks reach pays a thousand tests for each sample near them (a grid of the
 * blocks is the known follow-up, not written).
 */
namespace planet {

/** @brief A block of the summary is 8 x 8 cell columns, `chunkCells / summaryCells` (4) of them along each side of a chunk's column. */
inline constexpr std::uint32_t summaryCells = 8;
inline constexpr std::uint32_t summaryBlocksAcross = chunkCells / summaryCells;

/** @brief A block of the summary: the face and the block's index along `i` and `j` (a cell's `i` divided by `summaryCells`, rounded down). */
struct SummaryKey {
  std::uint8_t face = 0;
  std::int32_t bi = 0;
  std::int32_t bj = 0;

  friend constexpr auto operator<=>(SummaryKey const &, SummaryKey const &) = default;
};

/** @brief What one block's edits did to its surface, as area means over its 64 cell columns. */
struct BlockSummary {
  /** The mean of `top - S` in metres: positive for a built block, negative for a dug one. */
  float heightDelta = 0.0f;
  /** The fraction of cell columns that are built up (a solid edit above the surface) and the fraction dug into (non-solid edits from the surface down). */
  float built = 0.0f;
  float dug = 0.0f;
  /** The deepest any one cell column was dug, in metres (0 or more): what the tile has to sink by so that the voxels of the crater's floor are never under it. */
  float deepest = 0.0f;

  bool empty() const noexcept { return heightDelta == 0.0f && built == 0.0f && dug == 0.0f && deepest == 0.0f; }
  friend constexpr bool operator==(BlockSummary const &, BlockSummary const &) = default;
};

/** @brief The blocks of one chunk column, `bj * summaryBlocksAcross + bi` for the block `(column.ci * 4 + bi, column.cj * 4 + bj)`. */
using ColumnBlocks = std::array<BlockSummary, summaryBlocksAcross * summaryBlocksAcross>;

/**
 * @brief The summary of a column's edits, block by block: `heights` are the column's 34 x 34 padded surface heights (`sampleSurface`), `column` the column and `edits` the overlay. Pure; the same bits
 * whatever the thread. A block with no edit that changes its surface is all zeros.
 */
ColumnBlocks summarizeColumn(VoxelWorld const &world, std::span<float const> heights, ColumnKey column, EditSnapshot const &edits);

/** @brief The summary of the overlay as it was at one moment: immutable, shared, read by any thread. The blocks that have an edit, by key. */
class EditSummary {
public:
  struct Entry {
    SummaryKey key;
    BlockSummary summary;
    /** The direction of the block's middle in the body's frame (a lookup for deciding which blocks can reach a tile). */
    glm::dvec3 centre{0.0};
  };

  /** @brief The revision of the overlay's snapshot this was made from: 0 for none. */
  std::uint64_t revision() const noexcept { return revision_; }
  bool empty() const noexcept { return entries_.empty(); }
  std::size_t size() const noexcept { return entries_.size(); }
  Lattice const &lattice() const noexcept { return lattice_; }
  /** @brief The blocks, sorted by key. */
  std::span<Entry const> entries() const noexcept { return entries_; }
  /** @brief A block's summary, or null. */
  BlockSummary const *find(SummaryKey key) const noexcept;

private:
  friend class EditSummaryTable;
  Lattice lattice_;
  std::uint64_t revision_ = 0;
  std::vector<Entry> entries_;
};

/**
 * @brief The owner's table of summaries: each change of the overlay recomputes only the columns it touched (one `sampleSurface` each, 0.4 to 0.5 ms, on the job system, in pieces of a column, so the same
 * at any worker count) and makes a new immutable `EditSummary`.
 */
class EditSummaryTable {
public:
  EditSummaryTable(std::shared_ptr<gen::Program const> program, std::size_t entry, VoxelWorld const &world);

  /**
   * @brief The summary of `snapshot`, given the columns whose edits changed since the last call (`EditChange::columns`): their blocks are made again, the others kept, and a block with no edits left is
   * dropped. Waits for the jobs. The result is the current one afterwards.
   */
  std::shared_ptr<EditSummary const> update(jobs::JobSystem &jobs, EditSnapshot const &snapshot, std::span<ColumnKey const> changed);

  /** @brief The summary now: never null (empty before the first `update`). */
  std::shared_ptr<EditSummary const> current() const noexcept { return current_; }

private:
  std::shared_ptr<gen::Program const> program_;
  std::size_t entry_;
  VoxelWorld world_;
  std::shared_ptr<EditSummary const> current_;
};

/** @brief What `splatSummary` may leave out, for a test or a measurement that wants the tile of ADR 018 (the marker of ADR 019 is on by default). */
struct SplatOptions {
  /** Whether a tile coarser than a block gets the presence marker (the module's comment, "A marker for a tile coarser than a block"). */
  bool marker = true;
};

/**
 * @brief The summary's effect on one tile of `shape`: a change of height and a mark for each sample with its apron, or `nullopt` when no block reaches the tile (the tile is then as it was, bit for bit).
 * The kernel's width is the larger of a block (8 cells) and the tile's spacing in lattice cells. Pure, deterministic, any thread.
 */
std::optional<TileEdits> splatSummary(Shape const &shape, TileKey key, EditSummary const &summary, SplatOptions options = {});

/**
 * @brief Whether a change in any of `columns` can reach the tile (a conservative test made of chords, with no trigonometry: it may say yes for a tile no sample of which is moved, never no for one that is).
 * What the streamer asks to find the jobs an edit makes stale and what the view asks to find the tiles to make again.
 */
bool summaryTouchesTile(Shape const &shape, Lattice const &lattice, TileKey key, std::span<ColumnKey const> columns);

} // namespace planet
