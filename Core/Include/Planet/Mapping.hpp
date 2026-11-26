#pragma once

#include <compare>
#include <cstdint>
#include <string>

#include <glm/glm.hpp>

/**
 * @file
 * A planet's surface as six quadtrees (Docs/adr/015-far-terrain-on-a-sphere.md, section A): the keys of the tiles, the lattice of sample points inside a tile and
 * the mapping from a point of a cube's face to a direction from the planet's centre. Pure: numbers only, no graphics, no jobs.
 *
 * **The sample point is made from integers.** The face coordinate of sample `a` of the tile `i` at `level` is `s = -1 + 2 (i cells + a) / (cells 2^level)`, a ratio of
 * integers by a power of two, **exact in a `double`**, so two tiles that share a sample compute the very same `s`, not two roundings of one number. The cube's point
 * is `(1, tan(pi s / 4), tan(pi t / 4))` on the face's own axes (the tangent, or equiangular, mapping: the largest cell is 1.414 times the smallest, against 5.196
 * for the plain cube), made by **selecting** the face's components (nothing is multiplied by a zero), and its length is the sum of squares in **one fixed global
 * order (x, then y, then z)** whatever the face, so every face does the same arithmetic on the same numbers: **a point on a cube's edge or corner, which two or three
 * faces hold, comes out the same bits from each**. The tangent is odd by construction and exactly 1 at `s = 1`, so the sign of a face's axis cannot matter.
 *
 * **The axes** are chosen so that `u x v` points outwards on all six faces (u is the direction of `s`, v of `t`): a mesh whose triangles are counter-clockwise in
 * (s, t) is counter-clockwise seen from outside, the engine's front face, on every face.
 */
namespace planet {

inline constexpr unsigned faceCount = 6;
/** @brief The deepest level a key may have: `face` takes 3 bits, `level` 5 and `i` and `j` 28 each, so a key packs into 64 bits. A cell is 0.0006 m there on an Earth. */
inline constexpr unsigned maxLevel = 28;
/** @brief Cells along a tile's side, to start with (a tile has `cells + 1` samples a side): 64, a constant to measure against 32 (ADR 015, question 1). */
inline constexpr std::uint32_t defaultCells = 64;
inline constexpr std::uint32_t minCells = 2;
inline constexpr std::uint32_t maxCells = 1024;

/** @brief Whether `cells` is a power of two from `minCells` to `maxCells`: the face coordinate is exact only then. */
constexpr bool validCells(std::uint32_t cells) noexcept { return cells >= minCells && cells <= maxCells && (cells & (cells - 1)) == 0; }

/**
 * @brief A tile: one square of a face's quadtree. `level` 0 is the whole face; `i` runs along the face's `s` axis and `j` along its `t`, both from 0 to
 * `2^level - 1`. Ordered by (face, level, i, j), which is a total order the tests and the cache can rely on.
 */
struct TileKey {
  std::uint8_t face = 0;
  std::uint8_t level = 0;
  std::uint32_t i = 0;
  std::uint32_t j = 0;

  friend constexpr bool operator==(TileKey const &, TileKey const &) noexcept = default;
  friend constexpr auto operator<=>(TileKey const &, TileKey const &) noexcept = default;
};

/** @brief Whether the key names a tile: a face from 0 to 5, a level up to `maxLevel`, and `i` and `j` inside the face's `2^level` tiles a side. */
constexpr bool isValid(TileKey key) noexcept {
  if (key.face >= faceCount || key.level > maxLevel) {
    return false;
  }
  std::uint32_t const tiles = std::uint32_t{1} << key.level;
  return key.i < tiles && key.j < tiles;
}

/** @brief The key as 64 bits (face, level, i, j from the top), for a hash or a sort that does not want the struct. A valid key only. */
constexpr std::uint64_t pack(TileKey key) noexcept {
  return (static_cast<std::uint64_t>(key.face) << 61) | (static_cast<std::uint64_t>(key.level) << 56) | (static_cast<std::uint64_t>(key.i) << 28) |
         static_cast<std::uint64_t>(key.j);
}

/** @brief The inverse of `pack`. */
constexpr TileKey unpack(std::uint64_t bits) noexcept {
  TileKey key;
  key.face = static_cast<std::uint8_t>(bits >> 61);
  key.level = static_cast<std::uint8_t>((bits >> 56) & 31u);
  key.i = static_cast<std::uint32_t>((bits >> 28) & 0x0FFFFFFFu);
  key.j = static_cast<std::uint32_t>(bits & 0x0FFFFFFFu);
  return key;
}

/** @brief The tile that holds this one, one level up. The key must be valid and not of level 0 (`ENGINE_ASSERT`; level 0 gives itself). */
TileKey parentOf(TileKey key) noexcept;

/** @brief One of the four tiles inside this one: quadrant 0 to 3 is `(i, j)`, `(i + 1, j)`, `(i, j + 1)`, `(i + 1, j + 1)` of the level below, doubled. A level below `maxLevel` only. */
TileKey childOf(TileKey key, unsigned quadrant) noexcept;

/** @brief The key in words (`face 2 level 5 (3, 12)`), for the log and for a failed check. */
std::string describe(TileKey key);

/**
 * @brief The face coordinate, from -1 to 1 across the face, of sample `sample` of the tile `tile` along one axis at `level`, where `cells` is a power of two:
 * `-1 + 2 (tile cells + sample) / (cells 2^level)`, **exact**. `sample` may be -1 or `cells + 1` (the apron, past the tile's own samples) and a result beyond
 * -1 or 1 is a point past the face's edge, on the neighbouring face's side of the cube.
 */
double faceCoordinate(std::uint32_t tile, std::int32_t sample, unsigned level, std::uint32_t cells) noexcept;

/**
 * @brief `tan(pi s / 4)`: the cube's coordinate that the face coordinate `s` stands for. Odd (`f(-s)` is `-f(s)` to the bit), 0 at 0 and **exactly +-1 at +-1**, so
 * that the two faces of a cube's edge name the edge's points with the same numbers; made from `math::sincos`, so the same on every machine.
 */
double tangentCoordinate(double s) noexcept;

/** @brief The point of face `face` at the cube coordinates (a, b), before it is normalised: one component is +-1 and the other two are `a` and `b`, selected and not computed. */
glm::dvec3 cubePoint(unsigned face, double a, double b) noexcept;

/** @brief The unit vector of a cube point: its length is `sqrt(x x + y y + z z)` summed in that order, whatever the face. */
glm::dvec3 normalizedDirection(glm::dvec3 const &point) noexcept;

/** @brief The direction from the planet's centre of the point of the face's coordinates (s, t), `normalizedDirection(cubePoint(face, tan(pi s/4), tan(pi t/4)))`. */
glm::dvec3 faceDirection(unsigned face, double s, double t) noexcept;

/**
 * @brief The direction of sample `(a, b)` of a tile (`a` along `i`, `b` along `j`; -1 and `cells + 1` are the apron), from the integers of the key and the
 * sample's own numbers.
 */
glm::dvec3 sampleDirection(TileKey key, std::int32_t a, std::int32_t b, std::uint32_t cells) noexcept;

/** @brief The direction of the middle of the tile (sample `cells / 2` both ways): the point a tile's mesh is placed by. */
glm::dvec3 tileCentreDirection(TileKey key, std::uint32_t cells) noexcept;

/** @brief Where a direction is on the cube: the face that holds it and the face coordinates (s, t), each from -1 to 1. */
struct FacePoint {
  unsigned face = 0;
  double s = 0.0;
  double t = 0.0;
};

/**
 * @brief The inverse mapping, for a camera and for tests: the face a direction points at (the largest component by size; a tie goes to the lower axis, and to the
 * positive side) and the face coordinates, with `s = (4 / pi) atan(a)`. A lookup, never an input to a hash. A direction of length zero or not finite gives face 0 at
 * (0, 0).
 */
FacePoint facePointOf(glm::dvec3 const &direction) noexcept;

/** @brief The tile of `level` that holds a direction: `facePointOf`, then the tile index by floor, clamped to the face (a point on a tile's edge belongs to the tile after it). */
TileKey keyAt(glm::dvec3 const &direction, unsigned level) noexcept;

/** @brief Which components of a cube point a face fixes and which carry `a` and `b`: for tests of the table and for the mapping's inverse. */
struct FaceAxes {
  /** The axis (0 x, 1 y, 2 z) that is +-1 on the face, and its sign. */
  unsigned normalAxis;
  int normalSign;
  /** The axis that carries `a` (the direction of `s`) and the one that carries `b` (`t`). */
  unsigned aAxis;
  unsigned bAxis;
};

FaceAxes faceAxes(unsigned face) noexcept;

} // namespace planet
