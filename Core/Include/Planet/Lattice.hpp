#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Planet/Mapping.hpp"

/**
 * @file
 * The voxels' grid on a sphere (Docs/adr/016-voxels-on-a-sphere.md, sections A, B and D): **a cube-sphere lattice with the tangent mapping of ADR 015, turned by a
 * quaternion**, in which a block is `{face, i, j, k}` and is a cube of 1 m near the centre of a face and a parallelepiped far from it (the ADR's table: within 1,100 km of a face's
 * centre the cells are cubes to 1.5% in size and 0.9 degree in angle).
 *
 * A face has `N x N` columns; `N` is a multiple of `chunkCells`, so that a chunk never straddles a face's edge. The vertex `(i, j)` of a face has the face coordinates
 * `s = (2 i - N) / N` and `t = (2 j - N) / N`, **exact ratios of integers**, so a vertex on a cube's edge or corner is the same bits from every face that holds it; its direction is
 * `faceDirection` of ADR 015, then the lattice's orientation. A layer `k` spans the radii `baseRadius + k` to `baseRadius + k + 1`: exactly 1 m, so a block is as tall as a cube
 * whatever the column (a column tapers inward as `(R + k) / R`). `(i, j, k)` is right-handed on all six faces (the face's `a x b` is its outward normal).
 *
 * Pure: value types and functions, no graphics and no jobs, **the same bits on every machine** (exact operations and `math::sincos` only).
 */
namespace planet {

/** @brief Cells along a chunk's side, in every direction: a chunk is `chunkCells^3` cells (ADR 016, decision 5). */
constexpr std::uint32_t chunkCells = 32;

/** @brief The most cells along a face's side: 2^28, a body of about 1.7e5 km of radius at 1 m a cell. An index then fits an `int32` with room to spare for a neighbour's step. */
constexpr std::uint32_t maxLatticeCells = 1u << 28;

/** @brief The lattice of a planet's voxels: where layer 0 starts, how many cells a face's side holds and how the lattice is turned in the body's frame. */
struct Lattice {
  /** The radius, from the planet's centre, at which layer 0 starts. `makeLattice` sets it half a layer below the planet's reference radius (ADR 016, section B). */
  double baseRadius = 6370999.5;
  /** Cells along a face's side (`N`): a multiple of `chunkCells` from `chunkCells` to `maxLatticeCells`. */
  std::uint32_t cells = 10007552;
  /** The lattice frame's turn in the body's frame: a unit quaternion, `x y z w` as glm's `dquat` keeps them. The identity is the unturned cube. */
  glm::dquat orientation = glm::dquat(1.0, 0.0, 0.0, 0.0);
};

/** @brief A block of the planet: a face from 0 to 5, `i` and `j` from 0 to `N - 1` along the face's `a` and `b` axes, `k` the layer outward from `baseRadius`, negative below it. */
struct Cell {
  std::uint8_t face = 0;
  std::int32_t i = 0;
  std::int32_t j = 0;
  std::int32_t k = 0;

  /** Orders by face, then `i`, `j` and `k` (and so declares `==`, which a defaulted `<=>` brings with it). */
  friend constexpr auto operator<=>(Cell const &, Cell const &) = default;
};

/** @brief The four lateral neighbours of a cell: one more or one less along `i`, and along `j`. The layer above and below are `k +- 1`. */
enum class Side : unsigned { PlusI = 0, MinusI = 1, PlusJ = 2, MinusJ = 3 };

/**
 * @brief The number of cells along a face's side for a planet of this radius: the multiple of `chunkCells` nearest `radius pi / 2` (a face's side in metres, so the cell at a face's
 * centre is 1.000 m, to the rounding of that multiple), at least `chunkCells` and at most `maxLatticeCells`. A radius that is not finite and positive gives `chunkCells`.
 */
std::uint32_t cellsAcross(double radius) noexcept;

/** @brief The lattice of a planet: `cellsAcross(radius)` cells, layer 0 starting at `radius - 0.5`, the given orientation (normalised: a quaternion that is not finite or has no length is the identity). */
Lattice makeLattice(double radius, glm::dquat const &orientation = glm::dquat(1.0, 0.0, 0.0, 0.0)) noexcept;

/**
 * @brief The turn that puts `home` (a direction in the body's frame, of any length) at the centre of face 0, so that the cells there are cubes to 1.5% (ADR 016, section B): the shortest rotation from
 * that face's outward axis to the direction, a unit quaternion for `makeLattice`. A `home` that is not finite or has no length gives the identity, and the direction opposite to the axis a half turn about
 * a perpendicular one. Exact operations only: the same bits on every machine.
 */
glm::dquat turnHomeToFaceCentre(glm::dvec3 const &home) noexcept;

/** @brief What is wrong with a lattice, in a sentence, or nothing: a `cells` that is not a multiple of `chunkCells` in range, a base radius that is not finite and positive, an orientation that is not a unit quaternion (to 1e-9). */
std::optional<std::string> checkLattice(Lattice const &lattice);

/** @brief Whether the cell is one of the lattice's: a face from 0 to 5, `i` and `j` inside the face. Any `k` is a cell (a layer deep enough or high enough to be a mistake is the caller's to refuse). */
constexpr bool isValid(Lattice const &lattice, Cell const &cell) noexcept {
  return cell.face < faceCount && cell.i >= 0 && cell.j >= 0 && static_cast<std::uint32_t>(cell.i) < lattice.cells && static_cast<std::uint32_t>(cell.j) < lattice.cells;
}

/**
 * @brief The face coordinate of the lattice line `numerator / 2` of a face of `cells` columns: `(numerator - cells) / cells`, **a quotient of two integers**, so a line is the same
 * number whichever face and chunk asked for it. A vertex `i` is `numerator = 2 i`, a cell's centre `2 i + 1`.
 */
double latticeCoordinate(std::int64_t numerator, std::uint32_t cells) noexcept;

/** @brief The direction, in the body's frame, of the lattice vertex `(i, j)` of a face (`i` and `j` from 0 to `cells`: the vertices of the cells are `i` and `i + 1`). */
glm::dvec3 vertexDirection(Lattice const &lattice, unsigned face, std::int64_t i, std::int64_t j) noexcept;

/** @brief The position, in metres from the planet's centre in the body's frame, of the lattice vertex `(i, j, k)`: `(baseRadius + k) * vertexDirection`. */
glm::dvec3 vertexPosition(Lattice const &lattice, unsigned face, std::int64_t i, std::int64_t j, std::int64_t k) noexcept;

/** @brief The direction of a cell's column's centre: the lattice line `2 i + 1` both ways. */
glm::dvec3 cellCentreDirection(Lattice const &lattice, Cell const &cell) noexcept;

/** @brief The position of a cell's centre: `(baseRadius + k + 0.5) * cellCentreDirection`. */
glm::dvec3 cellCentre(Lattice const &lattice, Cell const &cell) noexcept;

/**
 * @brief The cell that holds a point (metres from the planet's centre, in the body's frame): the inverse of the lattice, a lookup (never an input to a hash). A point on a
 * cell's edge is in the cell after it, up to the rounding of the inverse; a point at the centre is the face 0 cell `(N/2, N/2)` of layer 0 or beyond whatever the numbers give. `i` and `j` are clamped to the face and
 * `k` to the `int32`.
 */
Cell cellAt(Lattice const &lattice, glm::dvec3 const &position) noexcept;

/** @brief A point of the lattice in continuous coordinates: the face, and `x` and `y` in the lattice's vertex units, so that vertex `i` is at `x = i`, cell `i` spans `[i, i + 1)` and a column of `chunkCells` cells `[chunkCells ci, chunkCells (ci + 1))`. */
struct LatticePoint {
  unsigned face = 0;
  double x = 0.0;
  double y = 0.0;
};

/**
 * @brief Where a direction (in the body's frame, of any length) is on the lattice: the body's turn undone and `facePointOf`'s coordinates (`math::atan2`, the same bits on every machine) scaled to the lattice's
 * `cells` a side, `(s + 1) cells / 2`. The continuous form of `cellAt`'s lookup, which the far field's summary of the edits (ADR 018) is spread with.
 */
LatticePoint latticePointOf(Lattice const &lattice, glm::dvec3 const &direction) noexcept;

/**
 * @brief The cell beside this one on a side, **across the cube's edge when the side leaves the face**: in the doubled integer coordinates of the cube a cell's centre is `(c_a, c_b, +-N)` with
 * `c = 2 i + 1 - N`, and a step off the face (to `N + 1`) folds the cell around the edge, an exact integer exchange of the step's coordinate and the old normal's. A cell at the face's corner has a
 * neighbour on each of two sides and none diagonally (three cells meet at a cube's corner). `cells` must be a lattice's `cells`, the cell valid in it (`ENGINE_ASSERT`).
 */
Cell neighbour(std::uint32_t cells, Cell const &cell, Side side) noexcept;

/** @brief The side that faces back: the neighbour of `neighbour(cells, c, s)` on `facing(cells, c, s)` is `c`. A step that stays on the face is the opposite side; one that folds is a side of the other face that this function finds by trying the four. */
Side facing(std::uint32_t cells, Cell const &cell, Side side) noexcept;

} // namespace planet
