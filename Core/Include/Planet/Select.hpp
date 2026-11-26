#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Planet/Bounds.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Planet.hpp"

/**
 * @file
 * Which tiles to draw (Docs/adr/015-far-terrain-on-a-sphere.md, section E): **a pure function of the camera**, with no jobs and no graphics, run once a frame on the owner
 * thread and tested without a GPU.
 *
 * A tile is split while its cells, seen from the nearest point of its bounding sphere, are wider than a number of pixels; tiles that lie behind the planet's horizon or
 * outside the view are dropped, with the same sphere; the planet's finest level ends the splitting. The sphere's radius holds the tile's **relief**, which is the number that
 * decides the cost: it comes from the tile's own samples when they are known, else from the nearest ancestor's, each widened by the slope times that ancestor's cell, else from
 * the planet's whole range (`Bounds.hpp`). **The leaves partition the sphere**: with no culling they cover every point of every face exactly once (their areas add up to six
 * faces and none holds another), and culling only ever removes a whole leaf. A tile that is wanted and not ready is drawn as its finest ready ancestor (`coverWithReady`), so a
 * descent shows a coarser picture for a few frames and never a hole.
 */
namespace planet {

/** @brief The view, in the body frame (metres from the planet's centre, the body's axes). `forward` and `up` are unit vectors, at right angles. */
struct SelectionCamera {
  glm::dvec3 position{0.0, 0.0, 7.0e6};
  glm::dvec3 forward{0.0, 0.0, -1.0};
  glm::dvec3 up{0.0, 1.0, 0.0};
  /** The vertical field of view, in radians, and the width over the height. */
  double verticalFov = 1.0471975511965976;
  double aspect = 16.0 / 9.0;
  /** The height of the picture in pixels: what a cell's pixels are counted in. */
  double viewportHeight = 1440.0;
};

struct SelectionOptions {
  /** A tile is split while one of its cells is wider than this many pixels. 4 to start (ADR 015 question 1: a constant to measure). */
  double pixelsPerCell = 4.0;
  /** A tile that was split in the previous selection stays split until its cells are narrower than `pixelsPerCell` times this, so a camera that hovers at a threshold does not flicker. 1 is none. */
  double hysteresis = 0.8;
  bool cullHorizon = true;
  bool cullFrustum = true;
  /** At most this many leaves (a mistake in the options or a huge picture cannot ask for millions): the splitting stops when the next level would pass it. */
  std::size_t maxTiles = 20000;
};

struct SelectionStats {
  /** Tiles looked at, tiles dropped for the horizon and for the view, leaves chosen, and whether `maxTiles` stopped the splitting. */
  std::size_t visited = 0;
  std::size_t culledHorizon = 0;
  std::size_t culledFrustum = 0;
  std::size_t leaves = 0;
  bool capped = false;
  /** Leaves at each level. */
  std::array<std::size_t, maxLevel + 1> perLevel{};
};

struct Selection {
  /** The leaves, sorted by key (face, level, i, j): a fixed order for the same input. */
  std::vector<TileKey> leaves;
  SelectionStats stats;
};

/** @brief What is known of a tile's own samples (their range as the graph gave them, before any widening), if its samples exist. */
using ReliefLookup = std::function<std::optional<Relief>(TileKey)>;

/**
 * @brief The relief a tile's bounding sphere must hold: from the tile's own samples if `known` has them, else from the nearest ancestor that has them (widened by that
 * ancestor's cell), else the planet's whole range. Always shown heights.
 */
Relief reliefBound(Shape const &shape, TileKey key, ReliefLookup const &known);

/**
 * @brief Choose the leaves for this camera. `known` says what is known of a tile's samples (it may be empty: the planet's whole range then holds every tile); `previous` is
 * the last selection's leaves, for the hysteresis. The shape must pass `checkShape` and the camera's vectors be unit (`ENGINE_ASSERT`; a camera inside the planet's core is
 * not culled for the horizon).
 */
Selection selectTiles(Shape const &shape, SelectionCamera const &camera, SelectionOptions const &options, ReliefLookup const &known = {}, std::span<TileKey const> previous = {});

/** @brief Whether the whole sphere is below the horizon of a camera at `cameraPosition`, hidden by the planet's core (radius + the planet's lowest shown height). Conservative: never true for a sphere that holds a visible point. */
bool belowHorizon(Shape const &shape, glm::dvec3 const &cameraPosition, BoundingSphere const &sphere);

/** @brief Whether the whole sphere is outside the view's four side planes (the far plane is at infinity, and the near plane is not used). Conservative likewise. */
bool outsideFrustum(SelectionCamera const &camera, BoundingSphere const &sphere);

/** @brief What to draw this frame given the wanted leaves and which tiles are ready: see `coverWithReady`. */
struct Cover {
  /** The tiles to draw: a partition of the wanted area that has something ready under every part of it, sorted by key. */
  std::vector<TileKey> draw;
  /** How many wanted leaves are drawn as an ancestor (a coarser picture for now), and how many have nothing ready above them (a hole). */
  std::size_t standIns = 0;
  std::size_t holes = 0;
};

/**
 * @brief The tiles to draw while some of the wanted ones are not ready: a wanted leaf that is ready is drawn; one that is not is drawn as its finest ready ancestor, **and
 * then nothing under that ancestor is drawn**, so no area is drawn twice and a parent is replaced by its children only when every wanted leaf under it is ready. A wanted
 * leaf with nothing ready above it leaves a hole (counted). `wanted` must be leaves of one selection (none holds another).
 */
Cover coverWithReady(std::span<TileKey const> wanted, std::function<bool(TileKey)> const &ready);

/**
 * @brief Every tile worth having made for a selection, in the order to make them: the leaves; `ancestorLevels` levels of ancestors above each leaf (what stands in for a
 * leaf while it is made, and whose samples bound the relief of the leaves under them); and the base set, every tile of the levels 0 to `baseLevels` (what a hole would be
 * covered with). Coarsest level first and, within a level, the nearest to `position` (the tile's middle on the sphere, in the body frame) first; ties by key. No tile twice.
 * Pure: the same arguments give the same list.
 */
std::vector<TileKey> wantedTiles(Shape const &shape, std::span<TileKey const> leaves, unsigned ancestorLevels, std::uint8_t baseLevels, glm::dvec3 const &position);

} // namespace planet
