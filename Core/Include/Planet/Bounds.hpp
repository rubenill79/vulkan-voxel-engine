#pragma once

#include <glm/glm.hpp>

#include "Planet/Mapping.hpp"
#include "Planet/Planet.hpp"

/**
 * @file
 * Where a tile is and how big it is (Docs/adr/015-far-terrain-on-a-sphere.md, sections D and E): the size of its cells in metres, its **bounding sphere** (from the
 * corners and edge middles of its lattice and a bound on its relief), the drop of its skirt. Pure numbers; the selection, the mesh and the tests all read the same
 * ones.
 */
namespace planet {

/** @brief A range of (shown) heights above the reference radius, in metres. */
struct Relief {
  float lowest = 0.0f;
  float highest = 0.0f;
};

/** @brief A sphere in the body frame (from the planet's centre, in the body's axes), in metres. */
struct BoundingSphere {
  glm::dvec3 centre{0.0};
  double radius = 0.0;
};

/** @brief How much ground a cell of this tile covers, in metres: the longest of the tile's four edges, as a chord of the sphere of the reference radius, over the cells. */
double cellSize(Shape const &shape, TileKey key);

/**
 * @brief The sphere that holds every point of the tile whose height is in `relief` (shown heights): centred on the tile's middle at the middle of the range, with the
 * radius `(radius + highest) * widest chord of the tile's boundary from its middle + (highest - lowest) / 2` (the boundary is the lattice's four corners and four edge
 * middles). A point at radius `r` and an angle apart from the middle is at most `r` times the chord of that angle from the middle's axis, and the radial part adds half the range.
 */
BoundingSphere tileBoundingSphere(Shape const &shape, TileKey key, Relief relief);

/**
 * @brief The relief of a tile's area as far as its samples tell, widened for what lies between them: `[lowest - m, highest + m]` with `m = steepestSlope * cellSize` (the
 * terrain is within a cell of a sample, and no steeper than the slope), and then shown (clamped to the planet's range, raised to the sea). `samples` are the **tile's own** (or
 * an ancestor's: the ancestor's `cellSize` is the one to pass, since the margin is its own).
 */
Relief widenedRelief(Shape const &shape, double sourceCellSize, Relief samples);

/** @brief The planet's whole range as a relief (shown): what a tile that nothing is known about has. */
Relief fullRelief(Shape const &shape);

/**
 * @brief How far a tile's skirt hangs below its border, in metres: twice the slope times the cell (a neighbour a level coarser has cells twice as wide, and the terrain
 * between two of its samples is at most half a cell times the slope from their line), never more than the planet's whole range and never zero.
 */
double skirtDrop(Shape const &shape, TileKey key);

} // namespace planet
