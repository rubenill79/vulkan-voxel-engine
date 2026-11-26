#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "Gen/Program.hpp"
#include "Planet/Edits.hpp"
#include "Planet/Voxels.hpp"

/**
 * @file
 * Two ways to make a list of edits from a shape and a place (Docs/adr/018-edits-overlay-and-far-summary.md, section F): a bowl dug into the ground and a tower of stone raised on it. They are what the
 * console's `planet crater` and `planet tower` make, and what a test or a check uses to put something in the overlay that the voxels and the far field then have to show. Each is a pure function of
 * the program, the world and the numbers (the ground's level of each column is `surfaceLevel` of the graph's height at the column's middle, as the voxels' own blocks are), so the same list at any
 * number of workers; they refuse what leaves the face (a footprint that crosses a cube's edge is not made: the lattice's neighbours across an edge are for the voxels, and these are toys).
 */
namespace planet {

/** @brief The most a crater's radius or a tower's half-width, in cells: a footprint of 129 x 129 columns at most. */
inline constexpr std::int32_t maxToolRadius = 64;
/** @brief The tallest a tower may be, in cells. */
inline constexpr std::int32_t maxTowerHeight = 256;

/**
 * @brief A bowl: every column whose middle is within `radius` cells of the middle of `centre`'s column (in `i` and `j`: a cell is a metre near home) loses the cells from its ground level down by
 * `floor(sqrt(radius^2 - d^2))` more (so at least the surface cell, and `radius` at the middle: a half sphere). The cells are air. `centre.k` is not read.
 * @return The edits, columns in `j` then `i` order and each column from the top down; or the reason (a radius outside 1 to `maxToolRadius`, a footprint that crosses a face's edge, a world that fails
 * `checkVoxelWorld`, a cell that is not the lattice's).
 */
std::expected<std::vector<CellEdit>, std::string> craterEdits(gen::Program const &program, std::size_t entry, VoxelWorld const &world, Cell centre, std::int32_t radius);

/** @brief A tower: every column within `halfWidth` cells of `centre`'s (a square of `2 halfWidth + 1` a side) gets `height` cells of stone above its own ground level. Refusals as `craterEdits`' (a height outside 1 to `maxTowerHeight`). */
std::expected<std::vector<CellEdit>, std::string> towerEdits(gen::Program const &program, std::size_t entry, VoxelWorld const &world, Cell centre, std::int32_t halfWidth, std::int32_t height);

} // namespace planet
