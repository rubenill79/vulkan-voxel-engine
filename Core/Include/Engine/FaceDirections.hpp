#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

#include <glm/glm.hpp>

#include "Engine/Mesh.hpp"

/**
 * @file
 * @brief Leaving out the faces that look away from the viewer.
 *
 * A chunk's opaque mesh keeps its faces grouped by the direction they look (see FaceDirection and MeshRange::faceGroups).
 * A face that looks away from the viewer is never seen (the pipeline culls it after the vertex shader has run for its
 * corners), so a draw can skip whole groups: for a chunk that lies entirely on one side of the viewer along an axis, one of
 * the two directions of that axis. Nothing that would be drawn is left out, so the picture doesn't change; the GPU just
 * handles about half the triangles.
 */

/** @brief The unit vector a face of each direction looks along, indexed by FaceDirection. */
inline const std::array<glm::ivec3, FACE_DIRECTION_COUNT> FACE_DIRECTION_NORMALS = {
    glm::ivec3{1, 0, 0}, glm::ivec3{0, 1, 0}, glm::ivec3{0, 0, 1}, glm::ivec3{0, 0, -1}, glm::ivec3{0, -1, 0},
    glm::ivec3{-1, 0, 0}};

/**
 * @brief Get which directions of a chunk's faces a viewer at a point can see (the faces it is in front of).
 *
 * A face of a block in the chunk lies in a plane along one axis; the viewer sees it if it is on the side the face looks to.
 * The box holds all the chunk's geometry, so the planes of its faces are within it, and a direction is left out only when the
 * viewer is beyond every one of them.
 * @param eye Where the viewer is.
 * @param boxMin The minimum corner of the box around the chunk's geometry.
 * @param boxMax The maximum corner of that box.
 * @return The directions to draw.
 */
inline uint8_t directionsFacing(glm::vec3 const &eye, glm::vec3 const &boxMin, glm::vec3 const &boxMax) {
  unsigned mask = 0;
  mask |= (eye.x > boxMin.x ? 1u : 0u) << FACE_POS_X;
  mask |= (eye.x < boxMax.x ? 1u : 0u) << FACE_NEG_X;
  mask |= (eye.y > boxMin.y ? 1u : 0u) << FACE_POS_Y;
  mask |= (eye.y < boxMax.y ? 1u : 0u) << FACE_NEG_Y;
  mask |= (eye.z > boxMin.z ? 1u : 0u) << FACE_POS_Z;
  mask |= (eye.z < boxMax.z ? 1u : 0u) << FACE_NEG_Z;
  return static_cast<uint8_t>(mask);
}

/**
 * @brief Get which directions of faces a pass draws when it looks along one direction (an orthographic projection, as the
 * sun's shadow map does) and culls the faces that the pipeline calls front or back.
 *
 * The faces are wound counter-clockwise seen from outside the block. This works out on which side of that each direction lands
 * in the picture, the way the rasterizer does, so it holds whatever the handedness of the projection and the viewport.
 * @param viewProjection The pass's projection times its view.
 * @param flippedViewport True if the viewport has a negative height (the scene's does; the shadow map's does not).
 * @param cullFront True if the pass culls front faces.
 * @param cullBack True if the pass culls back faces.
 * @return The directions to draw.
 */
inline uint8_t directionsDrawnAlong(glm::mat4 const &viewProjection, bool flippedViewport, bool cullFront, bool cullBack) {
  unsigned mask = 0;
  for (int direction = 0; direction < FACE_DIRECTION_COUNT; ++direction) {
    glm::ivec3 const normal = FACE_DIRECTION_NORMALS[static_cast<std::size_t>(direction)];
    int const axis = normal.x != 0 ? 0 : normal.y != 0 ? 1 : 2;
    // Two edges of a face, in the order that goes round it counter-clockwise seen from the side the normal points to.
    glm::vec3 first(0.0f);
    glm::vec3 second(0.0f);
    first[(axis + 1) % 3] = 1.0f;
    second[(axis + 2) % 3] = 1.0f;
    if (normal[axis] < 0) {
      std::swap(first, second);
    }
    glm::vec2 const a(viewProjection * glm::vec4(first, 0.0f));
    glm::vec2 const b(viewProjection * glm::vec4(second, 0.0f));
    float const turn = a.x * b.y - a.y * b.x; // positive: counter-clockwise with y up, as clip space is
    // In framebuffer coordinates y points down, so what is counter-clockwise there is clockwise in clip space, unless the
    // viewport is flipped to put y back up.
    bool const front = flippedViewport ? turn > 0.0f : turn < 0.0f;
    bool const edgeOn = std::abs(turn) < 1e-6f;
    bool const culled = !edgeOn && ((cullFront && front) || (cullBack && !front));
    mask |= (culled ? 0u : 1u) << direction;
  }
  return static_cast<uint8_t>(mask);
}

/**
 * @brief How many indices a set of directions covers in a grouped mesh.
 * @param groups The mesh's groups (MeshRange::faceGroups).
 * @param directions The directions.
 * @return The number of indices.
 */
inline uint32_t faceGroupIndices(FaceGroups const &groups, uint8_t directions) {
  uint32_t total = 0;
  for (int direction = 0; direction < FACE_DIRECTION_COUNT; ++direction) {
    if ((directions >> direction) & 1u) {
      total += groups[static_cast<std::size_t>(direction)];
    }
  }
  return total;
}

/**
 * @brief Add the directions that lie between chosen ones and are small, so that fewer runs of indices (each a draw command)
 * cover the ones that are chosen: a few more triangles drawn are cheaper than a draw command.
 * @param directions The chosen directions.
 * @param groups The mesh's groups.
 * @param maxGap A stretch of unchosen groups between two chosen ones is drawn too if it has fewer indices than this.
 * @return The directions to draw.
 */
inline uint8_t joinSmallGaps(uint8_t directions, FaceGroups const &groups, uint32_t maxGap) {
  unsigned result = directions;
  int previous = -1; // the last chosen group
  uint32_t gap = 0;  // the indices of the unchosen groups after it
  for (int direction = 0; direction < FACE_DIRECTION_COUNT; ++direction) {
    if ((directions >> direction) & 1u) {
      if (previous >= 0 && gap > 0 && gap < maxGap) {
        for (int between = previous + 1; between < direction; ++between) {
          result |= 1u << between;
        }
      }
      previous = direction;
      gap = 0;
    } else {
      gap += groups[static_cast<std::size_t>(direction)];
    }
  }
  return static_cast<uint8_t>(result);
}

/** @brief A stretch of a mesh's indices to draw. */
struct IndexRun {
  /** @brief The first index, counted from the mesh's own first index. */
  uint32_t first = 0;
  /** @brief How many indices. */
  uint32_t count = 0;
};

/** @brief The most runs a set of directions can make: the six groups are in a row, and chosen ones next to each other join. */
constexpr int MAX_INDEX_RUNS = 3;

/**
 * @brief Turn a set of directions into the runs of indices to draw: neighbouring groups are one run.
 * @param groups The mesh's groups (MeshRange::faceGroups): all zero, or adding up to the mesh's index count.
 * @param indexCount How many indices the whole mesh has.
 * @param directions The directions to draw. Ignored for a mesh that is not grouped, which is drawn whole.
 * @param runs Where to put the runs.
 * @return How many runs there are (zero if nothing is to be drawn).
 */
inline int faceRuns(FaceGroups const &groups, uint32_t indexCount, uint8_t directions,
                    std::array<IndexRun, MAX_INDEX_RUNS> &runs) {
  uint32_t anyGroup = 0;
  for (uint16_t size : groups) {
    anyGroup |= size;
  }
  if (anyGroup == 0) {
    // Not grouped: the whole mesh.
    runs[0] = IndexRun{0, indexCount};
    return indexCount > 0 ? 1 : 0;
  }
  int count = 0;
  uint32_t offset = 0;
  for (int direction = 0; direction < FACE_DIRECTION_COUNT; ++direction) {
    uint32_t const size = groups[static_cast<std::size_t>(direction)];
    if (size > 0 && ((directions >> direction) & 1u)) {
      if (count > 0 && runs[static_cast<std::size_t>(count - 1)].first + runs[static_cast<std::size_t>(count - 1)].count == offset) {
        runs[static_cast<std::size_t>(count - 1)].count += size;
      } else {
        runs[static_cast<std::size_t>(count++)] = IndexRun{offset, size};
      }
    }
    offset += size;
  }
  return count;
}
