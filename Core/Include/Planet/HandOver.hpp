#pragma once

#include <cmath>
#include <optional>
#include <string>

#include "Math/Scalar.hpp"

/**
 * @file
 * The hand-over between the voxel chunks near the camera and the far tiles under them (Docs/adr/017-streaming-chunks-and-the-hand-over.md, section D): two functions of **the distance from
 * the camera**, with no state and nothing in them that a GPU does not have. The scene shader (`Render/Resources/shaders/scene.slang`) computes the same two, so a picture and a test of these
 * functions can be held against each other.
 *
 * `t = smoothstep(inner, outer, d)`: 0 up to `inner`, 1 from `outer` on.
 * - **A tile's vertex is moved `drop * (1 - t)` metres toward the planet's centre**: inside `inner` the tile is `drop` below the terrain, under every voxel top, and beyond `outer` it is at its own
 *   height. A chunk that is not there yet is a patch of tile `drop` lower, not a hole.
 * - **A chunk's fragment is kept with the probability `1 - t`**: inside `inner` every fragment, beyond `outer` none, and in the ring the share that falls with the distance; which ones is decided
 *   by a noise of the pixel (screen-door dithering), so the scene needs no blending, no sorting and no multisampling.
 */
namespace planet {

/** @brief The cube's edge in metres at home, 32 cells of 1 m: a chunk's diagonal is `32 * sqrt(3)` = 55.4 m, rounded up. */
inline constexpr double chunkDiagonal = 56.0;

struct HandOver {
  /** Up to this distance (m) the chunks are drawn whole and the tiles are `drop` lower. */
  double inner = 108.8;
  /** From this distance the chunks are not drawn and the tiles are at their own height. */
  double outer = 136.0;
  /** How far under the terrain the tiles go, in metres. Two: ADR 016 measured every voxel top within 1 m of the tile's surface, and a slope adds half a cell times its steepness. */
  double drop = 2.0;
};

/** @brief What is wrong with these numbers, in a sentence, or nothing. */
inline std::optional<std::string> checkHandOver(HandOver const &handOver) {
  if (!std::isfinite(handOver.inner) || !std::isfinite(handOver.outer) || handOver.inner < 0.0 || handOver.outer <= handOver.inner) {
    return "the hand-over needs 0 <= inner < outer, in metres";
  }
  if (!std::isfinite(handOver.drop) || handOver.drop < 0.0 || handOver.drop > 64.0) {
    return "the hand-over's drop must be from 0 to 64 metres";
  }
  return std::nullopt;
}

/** @brief The hand-over for chunks that are loaded to `loadRadius` metres: `outer` a chunk's diagonal inside it (but never under half of it), `inner` four fifths of `outer`. */
inline HandOver handOverForLoadRadius(double loadRadius, double drop = 2.0) {
  HandOver result;
  result.outer = math::max(loadRadius - chunkDiagonal, 0.5 * loadRadius);
  result.inner = 0.8 * result.outer;
  result.drop = drop;
  return result;
}

/** @brief `t`: 0 up to `inner`, 1 from `outer`, the smooth cubic between. */
inline double handOverWeight(HandOver const &handOver, double distance) noexcept { return math::smoothstep(handOver.inner, handOver.outer, distance); }

/** @brief How far toward the planet's centre a tile's vertex at `distance` from the camera is moved: `drop` inside `inner`, 0 from `outer`. */
inline double tileDrop(HandOver const &handOver, double distance) noexcept { return handOver.drop * (1.0 - handOverWeight(handOver, distance)); }

/** @brief The probability that a chunk's fragment at `distance` is kept: 1 inside `inner`, 0 from `outer`. */
inline double chunkKeep(HandOver const &handOver, double distance) noexcept { return 1.0 - handOverWeight(handOver, distance); }

/** @brief Whether a fragment at `distance` whose noise is `noise` (from 0 up to, not including, 1) is kept: the shader's `discard` is its negation. */
inline bool chunkFragmentKept(HandOver const &handOver, double distance, double noise) noexcept { return noise < chunkKeep(handOver, distance); }

} // namespace planet
