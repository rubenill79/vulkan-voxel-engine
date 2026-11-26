#include "Planet/Lattice.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

#include "Assert/Assert.hpp"
#include "Planet/Mapping.hpp"
#include "Universe/Pose.hpp"

namespace planet {

namespace {

/** pi / 2 as a `double` (a hexadecimal literal: the same bits on every compiler). */
constexpr double halfPi = 0x1.921fb54442d18p+0;

bool isIdentity(glm::dquat const &q) noexcept { return q.w == 1.0 && q.x == 0.0 && q.y == 0.0 && q.z == 0.0; }

/** The lattice frame's direction in the body's frame. The identity is left alone, so the unturned lattice is `faceDirection`'s own bits. */
glm::dvec3 turned(Lattice const &lattice, glm::dvec3 const &direction) noexcept { return isIdentity(lattice.orientation) ? direction : universe::rotate(lattice.orientation, direction); }

/** The body's direction in the lattice frame. */
glm::dvec3 unturned(Lattice const &lattice, glm::dvec3 const &direction) noexcept {
  return isIdentity(lattice.orientation) ? direction : universe::rotate(glm::conjugate(lattice.orientation), direction);
}

} // namespace

std::uint32_t cellsAcross(double radius) noexcept {
  if (!(radius > 0.0) || !std::isfinite(radius)) {
    return chunkCells;
  }
  double const chunks = std::floor(radius * halfPi / static_cast<double>(chunkCells) + 0.5);
  double const clamped = std::clamp(chunks, 1.0, static_cast<double>(maxLatticeCells / chunkCells));
  return static_cast<std::uint32_t>(clamped) * chunkCells;
}

Lattice makeLattice(double radius, glm::dquat const &orientation) noexcept {
  Lattice lattice;
  lattice.cells = cellsAcross(radius);
  lattice.baseRadius = radius - 0.5;
  double const lengthSquared = orientation.x * orientation.x + orientation.y * orientation.y + orientation.z * orientation.z + orientation.w * orientation.w;
  double const length = std::sqrt(lengthSquared);
  if (std::isfinite(length) && length > 0.0) {
    lattice.orientation = glm::dquat(orientation.w / length, orientation.x / length, orientation.y / length, orientation.z / length);
  }
  return lattice;
}

glm::dquat turnHomeToFaceCentre(glm::dvec3 const &home) noexcept {
  glm::dquat const identity(1.0, 0.0, 0.0, 0.0);
  if (!std::isfinite(home.x) || !std::isfinite(home.y) || !std::isfinite(home.z)) {
    return identity;
  }
  double const length = std::sqrt(home.x * home.x + home.y * home.y + home.z * home.z);
  if (!std::isfinite(length) || !(length > 0.0)) {
    return identity; // a direction of length 0, or one whose square overflows
  }
  glm::dvec3 const to(home.x / length, home.y / length, home.z / length);
  FaceAxes const axes = faceAxes(0);
  double from[3] = {0.0, 0.0, 0.0};
  from[axes.normalAxis] = axes.normalSign > 0 ? 1.0 : -1.0;
  double const cosine = from[0] * to.x + from[1] * to.y + from[2] * to.z;
  if (1.0 + cosine < 1e-12) {
    // The opposite direction: the cross product has no direction, so turn half a revolution about an axis that is perpendicular to the face's.
    double axis[3] = {0.0, 0.0, 0.0};
    axis[(axes.normalAxis + 1) % 3] = 1.0;
    return glm::dquat(0.0, axis[0], axis[1], axis[2]);
  }
  // The quaternion of the shortest turn is (1 + cos, from x to), up to its length.
  double const cx = from[1] * to.z - from[2] * to.y;
  double const cy = from[2] * to.x - from[0] * to.z;
  double const cz = from[0] * to.y - from[1] * to.x;
  double const w = 1.0 + cosine;
  double const size = std::sqrt(w * w + cx * cx + cy * cy + cz * cz);
  return glm::dquat(w / size, cx / size, cy / size, cz / size);
}

std::optional<std::string> checkLattice(Lattice const &lattice) {
  if (lattice.cells < chunkCells || lattice.cells > maxLatticeCells || lattice.cells % chunkCells != 0) {
    return std::format("a lattice's cells must be a multiple of {} from {} to {} (it is {})", chunkCells, chunkCells, maxLatticeCells, lattice.cells);
  }
  if (!std::isfinite(lattice.baseRadius) || !(lattice.baseRadius > 0.0)) {
    return std::format("a lattice's base radius must be a finite positive number (it is {})", lattice.baseRadius);
  }
  glm::dquat const &q = lattice.orientation;
  double const length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (!std::isfinite(length) || std::fabs(length - 1.0) > 1e-9) {
    return std::format("a lattice's orientation must be a unit quaternion (its length is {})", length);
  }
  return std::nullopt;
}

double latticeCoordinate(std::int64_t numerator, std::uint32_t cells) noexcept {
  // Both terms are integers far below 2^53, so the difference is exact, and the quotient is the correctly rounded one of two exact numbers: the same bits for any caller.
  return static_cast<double>(numerator - static_cast<std::int64_t>(cells)) / static_cast<double>(cells);
}

glm::dvec3 vertexDirection(Lattice const &lattice, unsigned face, std::int64_t i, std::int64_t j) noexcept {
  return turned(lattice, faceDirection(face, latticeCoordinate(2 * i, lattice.cells), latticeCoordinate(2 * j, lattice.cells)));
}

glm::dvec3 vertexPosition(Lattice const &lattice, unsigned face, std::int64_t i, std::int64_t j, std::int64_t k) noexcept {
  return (lattice.baseRadius + static_cast<double>(k)) * vertexDirection(lattice, face, i, j);
}

glm::dvec3 cellCentreDirection(Lattice const &lattice, Cell const &cell) noexcept {
  std::int64_t const i = cell.i;
  std::int64_t const j = cell.j;
  return turned(lattice, faceDirection(cell.face, latticeCoordinate(2 * i + 1, lattice.cells), latticeCoordinate(2 * j + 1, lattice.cells)));
}

glm::dvec3 cellCentre(Lattice const &lattice, Cell const &cell) noexcept { return (lattice.baseRadius + static_cast<double>(cell.k) + 0.5) * cellCentreDirection(lattice, cell); }

Cell cellAt(Lattice const &lattice, glm::dvec3 const &position) noexcept {
  Cell cell;
  double const lengthSquared = position.x * position.x + position.y * position.y + position.z * position.z;
  double const length = std::sqrt(lengthSquared);
  if (!std::isfinite(length) || !(length > 0.0)) {
    return cell;
  }
  FacePoint const point = facePointOf(unturned(lattice, position / length));
  auto const cells = static_cast<double>(lattice.cells);
  auto const indexOf = [cells](double coordinate) { return static_cast<std::int32_t>(std::clamp(std::floor((coordinate + 1.0) * 0.5 * cells), 0.0, cells - 1.0)); };
  cell.face = static_cast<std::uint8_t>(point.face);
  cell.i = indexOf(point.s);
  cell.j = indexOf(point.t);
  double const layer = std::floor(length - lattice.baseRadius);
  cell.k = static_cast<std::int32_t>(std::clamp(layer, static_cast<double>(std::numeric_limits<std::int32_t>::min()), static_cast<double>(std::numeric_limits<std::int32_t>::max())));
  return cell;
}

LatticePoint latticePointOf(Lattice const &lattice, glm::dvec3 const &direction) noexcept {
  FacePoint const point = facePointOf(unturned(lattice, direction));
  auto const cells = static_cast<double>(lattice.cells);
  return LatticePoint{point.face, (point.s + 1.0) * 0.5 * cells, (point.t + 1.0) * 0.5 * cells};
}

Cell neighbour(std::uint32_t cells, Cell const &cell, Side side) noexcept {
  std::int64_t const n = cells;
  ENGINE_ASSERT(cell.face < faceCount && cell.i >= 0 && cell.j >= 0 && cell.i < n && cell.j < n, "a cell of the lattice");
  bool const alongI = side == Side::PlusI || side == Side::MinusI;
  std::int64_t const sign = (side == Side::PlusI || side == Side::PlusJ) ? 1 : -1;

  Cell result = cell;
  std::int32_t &coordinate = alongI ? result.i : result.j;
  std::int64_t const stepped = static_cast<std::int64_t>(coordinate) + sign;
  if (stepped >= 0 && stepped < n) {
    coordinate = static_cast<std::int32_t>(stepped);
    return result;
  }

  // The step leaves the face: fold the cell around the edge. In the doubled coordinates of the cube a cell's centre is (c_a, c_b, +-N) with c = 2 i + 1 - N; the cell
  // beside it across the edge has the stepped axis's coordinate at +-N (it is that face's normal) and the old normal's at +-(N - 1) (half a cell from the edge, on the new face).
  // (The stepped axis's own coordinate, +-N, is the new face's normal and is never read again, so it is not made: the face is named by it.)
  FaceAxes const axes = faceAxes(cell.face);
  std::int64_t c[3] = {};
  c[axes.aAxis] = 2 * static_cast<std::int64_t>(cell.i) + 1 - n;
  c[axes.bAxis] = 2 * static_cast<std::int64_t>(cell.j) + 1 - n;
  c[axes.normalAxis] = axes.normalSign * (n - 1);
  unsigned const stepAxis = alongI ? axes.aAxis : axes.bAxis;

  unsigned const face = stepAxis * 2u + (sign < 0 ? 1u : 0u);
  FaceAxes const folded = faceAxes(face);
  result.face = static_cast<std::uint8_t>(face);
  // A doubled coordinate c is odd when it is a cell's centre and +-(N - 1) beside the edge, so (c + N) / 2 is the index (a positive number: the division is a floor).
  result.i = static_cast<std::int32_t>((c[folded.aAxis] + n) / 2);
  result.j = static_cast<std::int32_t>((c[folded.bAxis] + n) / 2);
  return result;
}

Side facing(std::uint32_t cells, Cell const &cell, Side side) noexcept {
  Cell const other = neighbour(cells, cell, side);
  for (unsigned s = 0; s < 4; ++s) {
    if (neighbour(cells, other, static_cast<Side>(s)) == cell) {
      return static_cast<Side>(s);
    }
  }
  ENGINE_ASSERT(false, "the neighbour of a cell has the cell for a neighbour");
  return Side::PlusI;
}

} // namespace planet
