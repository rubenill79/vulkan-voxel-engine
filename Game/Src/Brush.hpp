#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

/** @brief The shapes of a brush's footprint, on the face that is aimed at. */
enum class BrushShape : uint8_t { Square, Round };

/**
 * @brief The blocks a click of the build brush changes: a square or a disc of blocks across the face that is aimed at, and as many layers deep.
 * @param first The block the brush starts from, at the middle of the first layer: the one that is aimed at (to break) or the one in front of the
 * face (to place).
 * @param normal The normal of the face that was aimed at (zero counts as the top).
 * @param outward True to go out from the face (placing), false to go into the ground (breaking).
 * @param width How many blocks across (an even width has one more block on the high side of the middle).
 * @param depth How many layers.
 * @param shape The footprint's shape.
 * @return The positions, layer by layer, the first one at `first`.
 */
inline std::vector<glm::ivec3> brushCells(glm::ivec3 const &first, glm::ivec3 const &normal, bool outward, int width, int depth, BrushShape shape) {
  // The face's axis, and the two others across it.
  int const axis = normal.x != 0 ? 0 : normal.y != 0 ? 1 : 2;
  int const along = normal[axis] < 0 ? -1 : 1; // (a zero normal counts as the top: the axis is z and it points up)
  int const u = (axis + 1) % 3;
  int const v = (axis + 2) % 3;
  int const low = -((width - 1) / 2);
  int const high = low + width - 1;
  float const middle = 0.5f * static_cast<float>(low + high);
  float const reachSquared = 0.25f * static_cast<float>(width * width);
  std::vector<glm::ivec3> cells;
  for (int layer = 0; layer < depth; ++layer) {
    for (int dv = low; dv <= high; ++dv) {
      for (int du = low; du <= high; ++du) {
        if (shape == BrushShape::Round) {
          float const a = static_cast<float>(du) - middle;
          float const b = static_cast<float>(dv) - middle;
          if (a * a + b * b > reachSquared) {
            continue;
          }
        }
        glm::ivec3 cell = first;
        cell[u] += du;
        cell[v] += dv;
        cell[axis] += (outward ? along : -along) * layer;
        cells.push_back(cell);
      }
    }
  }
  return cells;
}
