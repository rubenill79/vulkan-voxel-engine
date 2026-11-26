#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "Planet/Mapping.hpp"

/**
 * @file
 * The numbers of a planet that the far terrain needs (Docs/adr/015-far-terrain-on-a-sphere.md, sections B and F, and decision 9): its radius, sea, the range of heights
 * the graph can give and the steepest slope it has. They are three fields of a scene entry until bodies are data (phase 4), and every function of the `planet` folder takes
 * them as one value. Pure: no graphics, no jobs.
 */
namespace planet {

/** @brief A planet's far terrain: where the surface is, how far it can stray, how finely it is drawn. All lengths in metres, all heights above `radius`. */
struct Shape {
  /** The reference radius: the sea level when the planet has a sea. A sample point is `radius * direction` and a vertex `(radius + height) * direction`. */
  double radius = 6371000.0;
  /** The height of the sea; a height below it is drawn at it (the sea is the tile itself). Only when `hasSea`. */
  double seaLevel = 0.0;
  bool hasSea = true;
  /** The range the graph's output is held to, and the range that colours the surface (`u` of a vertex's texcoord is the height's place in it). It is also the whole-planet relief bound. */
  double lowestHeight = -9000.0;
  double highestHeight = 9000.0;
  /** The steepest slope of the terrain, metres of height for a metre along the ground: what widens a tile's relief bound beyond its samples, and the skirt's drop. A proposal to check against the graph. */
  double steepestSlope = 0.5;
  /** The world's seed, handed to the graph's noise ops. */
  std::uint32_t seed = 0;
  /** Cells along a tile's side (a power of two): a tile has `cells + 1` samples a side, and `cells + 3` with its apron. */
  std::uint32_t cells = defaultCells;
  /** The deepest level of the quadtree that is ever asked for: a cell is `radius * pi / (2 cells 2^level)` along a face's middle (0.60 m at 18 with 64 cells on an Earth). */
  unsigned finestLevel = 18;
};

/**
 * @brief What is wrong with a shape, in one sentence, or nothing: a radius or range that is not a finite positive number, a lowest height that is not below the
 * highest or that digs past the centre, a sea outside the range, a slope that is not finite and positive, cells that are not a power of two in range, a level a key cannot have.
 */
std::optional<std::string> checkShape(Shape const &shape);

/** @brief The height as it is drawn: a NaN and anything below `lowestHeight` is the lowest, anything above `highestHeight` the highest, and a height under the sea is the sea's. */
float shownHeight(Shape const &shape, float field) noexcept;

/** @brief Where a shown height lies in the planet's range, 0 to 1: the `u` of a vertex's texcoord, a lookup into a ramp image. */
float rampPosition(Shape const &shape, float shown) noexcept;

} // namespace planet
