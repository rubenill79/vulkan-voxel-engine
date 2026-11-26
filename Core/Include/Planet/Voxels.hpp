#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "Gen/Program.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Planet.hpp"

/**
 * @file
 * The voxel chunks of a planet and the blocks in them (Docs/adr/016-voxels-on-a-sphere.md, sections C, E and G): a chunk is `32 x 32 x 32` cells of the lattice (`Lattice.hpp`),
 * a cell's block is **a pure function of the cell** (the planet's graph at the column's centre, `floor`, a small fixed set of rules), and a chunk's blocks carry **one cell of
 * padding** on every side, made and not fetched, so that a mesher sees what lies across a chunk's edge and across a cube's edge exactly as the neighbouring chunk's own cells.
 *
 * The rules that say what the ground is made of are a **placeholder** for this piece (ADR 016, question 3): stone, soil, a top chosen by the height, water up to the sea. The planet
 * document's `columns` (ADR 014's rules, with caves and covers) read for a planet is the next record's.
 *
 * Pure: the same blocks at any number of workers and in any order of chunks, since a block depends on its own cell and the seed only.
 */
namespace planet {

class EditSnapshot;

/** @brief A block's id in this piece's placeholder set. */
using Block = std::uint8_t;

namespace blocks {
inline constexpr Block air = 0;
inline constexpr Block stone = 1;
inline constexpr Block soil = 2;
inline constexpr Block grass = 3;
inline constexpr Block sand = 4;
inline constexpr Block snow = 5;
inline constexpr Block water = 6;
} // namespace blocks

/** @brief Whether a block is opaque ground: not air, not water. */
constexpr bool isSolid(Block block) noexcept { return block != blocks::air && block != blocks::water; }

/** @brief A chunk: a face and its position, in chunks, along the face's `i` and `j` and along the layers (`k`, negative below the base radius). The cells are `32 c ... 32 c + 31` in each. */
struct ChunkKey {
  std::uint8_t face = 0;
  std::int32_t ci = 0;
  std::int32_t cj = 0;
  std::int32_t ck = 0;

  /** Orders by face, then `ci`, `cj` and `ck` (and so declares `==`, which a defaulted `<=>` brings with it). */
  friend constexpr auto operator<=>(ChunkKey const &, ChunkKey const &) = default;
};

/** @brief A column of chunks: one 32 x 32 patch of a face and every layer over it. */
struct ColumnKey {
  std::uint8_t face = 0;
  std::int32_t ci = 0;
  std::int32_t cj = 0;

  friend constexpr auto operator<=>(ColumnKey const &, ColumnKey const &) = default;
};

constexpr ColumnKey columnOf(ChunkKey const &key) noexcept { return ColumnKey{key.face, key.ci, key.cj}; }

/** @brief The chunk that holds a cell (`floor` division, so the layers below the base radius belong to the chunks below). */
ChunkKey chunkOf(Cell const &cell) noexcept;

/** @brief The first cell of a chunk (its lowest `i`, `j` and `k`). */
constexpr Cell firstCellOf(ChunkKey const &key) noexcept {
  return Cell{key.face, key.ci * static_cast<std::int32_t>(chunkCells), key.cj * static_cast<std::int32_t>(chunkCells), key.ck * static_cast<std::int32_t>(chunkCells)};
}

/** @brief Whether the chunk is one of the lattice's: a valid face, `ci` and `cj` inside the face's `cells / 32` chunks. Any `ck` is a chunk. */
constexpr bool isValid(Lattice const &lattice, ChunkKey const &key) noexcept {
  std::int32_t const chunks = static_cast<std::int32_t>(lattice.cells / chunkCells);
  return key.face < faceCount && key.ci >= 0 && key.cj >= 0 && key.ci < chunks && key.cj < chunks;
}

/** @brief The position of the chunk's origin: its lowest corner `(32 ci, 32 cj, 32 ck)`, in metres from the planet's centre in the body's frame. What a chunk's mesh is relative to. */
glm::dvec3 chunkOrigin(Lattice const &lattice, ChunkKey const &key) noexcept;

/**
 * @brief The chunks that hold every cell within `radius` metres of `position` (the point's own chunk among them) **and no chunk much farther than the radius plus a chunk's
 * diagonal**, sorted and unique (`ChunkKey`'s order). It samples the tangent plane around the point every 8 m, as far as `radius + 16 m`, and takes the chunks of the layers the sphere of
 * that radius spans: a sample that crosses a face's edge lands in the other face, so an edge and a corner have no case of their own. A radius that is not finite and positive gives no chunks.
 */
std::vector<ChunkKey> chunksAround(Lattice const &lattice, glm::dvec3 const &position, double radius);

/** @brief The numbers that choose a column's blocks, a placeholder for this piece (ADR 016, question 3). */
struct VoxelRules {
  /** Layers of soil under the top: the surface layer is the top, the `soilDepth - 1` below it soil, then stone. */
  std::int32_t soilDepth = 4;
  /** A surface within this many layers above the sea level is sand (a beach); below the sea it is sand too. */
  std::int32_t beach = 2;
  /** From this surface level up the top is stone, and from `snowLine` up it is snow. */
  std::int32_t rockLine = 2200;
  std::int32_t snowLine = 3200;
};

/** @brief Everything a block depends on, besides the graph: the lattice, the planet's numbers and the rules. Read-only, shared by every job. */
struct VoxelWorld {
  Lattice lattice;
  Shape shape;
  VoxelRules rules;
};

/** @brief What is wrong with the world for generating voxels, in a sentence, or nothing: the lattice, the shape, a rule out of range, a lattice that is not for the shape's radius. */
std::optional<std::string> checkVoxelWorld(VoxelWorld const &world);

/** @brief The layer of the terrain's top for a height in metres: `floor(h)`, a NaN or less than the planet's lowest height is the lowest's floor, more than the highest the highest's. A layer is solid up to it. */
std::int32_t surfaceLevel(VoxelWorld const &world, float height) noexcept;

/** @brief The block of layer `k` in a column whose surface level is `surface`: water above the surface up to the sea (`floor(seaLevel)`), air above that, the top at the surface, soil, then stone. */
Block blockAt(VoxelWorld const &world, std::int32_t surface, std::int32_t k) noexcept;

/** @brief Cells along a padded chunk's side: `chunkCells + 2`. */
inline constexpr std::uint32_t paddedCells = chunkCells + 2;
inline constexpr std::size_t paddedCount = static_cast<std::size_t>(paddedCells) * paddedCells * paddedCells;

/** @brief What a chunk is made of, as far as the mesher needs to know without looking. */
enum class ChunkKind : std::uint8_t {
  /** Nothing to mesh and no blocks kept: every padded cell is air (a chunk wholly in the sky) or every one is water (a chunk wholly under the sea, with no air to meet). */
  Empty,
  /** Every padded cell is stone: no face to mesh (a chunk wholly in the ground, its neighbours' padding included). */
  Solid,
  /** Anything else: the blocks are all made. */
  Mixed,
};

/** @brief A chunk's blocks with one cell of padding on every side (`paddedCells^3`), `(pk * paddedCells + pj) * paddedCells + pi` with `p = c + 1` for the chunk's own cell `c`. An empty or solid chunk keeps no blocks. */
struct ChunkBlocks {
  ChunkKey key;
  ChunkKind kind = ChunkKind::Empty;
  /** The lowest and highest surface level of the padded columns. */
  std::int32_t lowestSurface = 0;
  std::int32_t highestSurface = 0;
  /** `paddedCount` blocks when `kind` is `Mixed`, none otherwise. */
  std::vector<Block> blocks;

  Block at(std::uint32_t pi, std::uint32_t pj, std::uint32_t pk) const { return blocks[(static_cast<std::size_t>(pk) * paddedCells + pj) * paddedCells + pi]; }
};

/**
 * @brief The cell of the padded column `(i, j)` of a face, `i` and `j` from -1 to `cells` (one past either end): a column on the face as it is, and one past the edge **the column on the neighbouring face
 * that the fold gives** (`neighbour`); a column past two edges at once (a corner's diagonal: no cell is there) is the fold in `i` with `j` held inside. `k` is 0. The one rule that makes a chunk's
 * padding the neighbour's own cells.
 */
Cell paddedColumn(Lattice const &lattice, unsigned face, std::int64_t i, std::int64_t j) noexcept;

/** @brief What is wrong with asking for this chunk of this world, in a sentence, or nothing. */
std::optional<std::string> checkChunkRequest(VoxelWorld const &world, ChunkKey key);

/** @brief The number of floats a chunk's surface needs: `paddedCells^2`. */
inline constexpr std::size_t surfaceCount = static_cast<std::size_t>(paddedCells) * paddedCells;

/**
 * @brief The planet's height, in metres, at the centre of every padded column of the chunk (`paddedCells^2` floats, `pj * paddedCells + pi`): the graph evaluated at `shape.radius * direction`, the
 * very point the far tiles sample at, for the column's centre direction. `entry` is the program's output.
 */
void sampleSurface(gen::Program const &program, std::size_t entry, VoxelWorld const &world, ChunkKey key, std::span<float> heights, memory::Arena &arena = memory::threadScratch()) noexcept;

/**
 * @brief The chunk's blocks from its surface heights (`sampleSurface`'s output). A function of the heights and the rules alone, **and of the edits** if a snapshot is given
 * (`Edits.hpp`, ADR 018): a padded cell whose canonical cell has an edit holds the edit's block, a chunk the base made `Empty` or `Solid` with an edit in its padded region is made `Mixed`
 * and its kind is decided again from the blocks. With no snapshot, an empty one or one with nothing in the padded region, the result is bit for bit the base's.
 */
ChunkBlocks fillChunk(VoxelWorld const &world, ChunkKey key, std::span<float const> heights, EditSnapshot const *edits = nullptr);

/** @brief `sampleSurface` and `fillChunk`: a whole chunk, on the calling thread. The request must pass `checkChunkRequest` (`ENGINE_CHECK`). */
ChunkBlocks generateChunk(gen::Program const &program, std::size_t entry, VoxelWorld const &world, ChunkKey key, memory::Arena &arena = memory::threadScratch(),
                          EditSnapshot const *edits = nullptr);

} // namespace planet
