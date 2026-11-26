#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Gen/Program.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Planet.hpp"

/**
 * @file
 * A tile's samples (Docs/adr/015-far-terrain-on-a-sphere.md, sections B and C): the planet's graph evaluated at `radius * direction` for the `cells + 1` samples a side
 * of a tile **and the one-sample apron** around them, `cells + 3` a side, so that a vertex's normal can be made from the sphere's own geometry with a central difference
 * on every vertex, and **a shared vertex has the same normal in both tiles to the bit**: it is the same function of the same samples. The graph's output is the height
 * in metres above the reference radius.
 *
 * Pure: the same bits at any number of workers and in any order of tiles, since each sample is a function of its own point and the seed (the evaluator's rule), and the
 * point is made from the key's integers (`Mapping.hpp`). The pieces of a tile's rows can be made by different jobs: `sampleRows` writes the rows it is given.
 */
namespace planet {

/** @brief The samples of one tile, with its apron. Sample `(a, b)` for `a` and `b` from -1 to `cells + 1` is `heights[(b + 1) * side + (a + 1)]`. */
struct TileSamples {
  TileKey key;
  std::uint32_t cells = 0;
  /** `cells + 3`. */
  std::uint32_t side = 0;
  std::vector<float> heights;
  /** The lowest and the highest of the tile's own samples (`a` and `b` from 0 to `cells`, not the apron), as the graph gave them (not clamped to the planet's range). */
  float lowest = 0.0f;
  float highest = 0.0f;

  float at(std::int32_t a, std::int32_t b) const { return heights[static_cast<std::size_t>(b + 1) * side + static_cast<std::size_t>(a + 1)]; }
};

/**
 * @brief What the edits of the voxels do to a tile (Docs/adr/018-edits-overlay-and-far-summary.md, section E): for every sample of the tile **with its apron** (the same grid as `TileSamples::heights`) a
 * change of height in metres and a mark, the built-up fraction less the dug-out one, from -1 to 1. `sink` is how much further than the hand-over's `drop` the tile must sink under the chunks so
 * that it never shows through a crater: the largest rise of its own samples (at least 0) plus the deepest dig of any column that can reach it (the tile is a smoothed surface, the voxels are not).
 */
struct TileEdits {
  std::vector<float> delta;
  std::vector<float> mark;
  float sink = 0.0f;
};

/** @brief What is wrong with asking for this tile of this planet, or nothing: a shape `checkShape` refuses, a key that is not valid, a level beyond the planet's finest. */
std::optional<std::string> checkTileRequest(Shape const &shape, TileKey key);

/** @brief The number of floats a tile's samples take: `(cells + 3)^2`. */
constexpr std::size_t sampleCount(Shape const &shape) noexcept { return static_cast<std::size_t>(shape.cells + 3) * (shape.cells + 3); }

/**
 * @brief Evaluate rows `firstRow` to `lastRow` (a row is `b + 1`, so 0 to `cells + 3`) of the tile's samples into `out`, which holds exactly those rows (`side` floats each).
 * `entry` is the program's output (an index into `program.entries`). The request must pass `checkTileRequest` (`ENGINE_ASSERT`). Scratch from `arena`, given back.
 */
void sampleRows(gen::Program const &program, std::size_t entry, Shape const &shape, TileKey key, std::size_t firstRow, std::size_t lastRow, std::span<float> out,
                memory::Arena &arena = memory::threadScratch()) noexcept;

/** @brief Set `lowest` and `highest` from the tile's own samples once all the rows are in. A NaN sample is left out; a tile of NaNs has 0 and 0. */
void finishRange(TileSamples &samples) noexcept;

/** @brief Add the edits' change of height to every sample (the apron too) and set the range again: the tile's relief is the edited terrain's. `edits` must be a tile's (`ENGINE_ASSERT` on the size). */
void applyTileEdits(TileSamples &samples, TileEdits const &edits) noexcept;

/** @brief The whole tile, on the calling thread: the rows, then the range. */
TileSamples sampleTile(gen::Program const &program, std::size_t entry, Shape const &shape, TileKey key, memory::Arena &arena = memory::threadScratch());

} // namespace planet
