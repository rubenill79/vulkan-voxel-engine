#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

/**
 * @brief The six faces of a chunk, in the order the mesher and the visibility search number them: +X, -X, +Y, -Y, +Z, -Z.
 * A face's opposite is that number with its lowest bit flipped (see oppositeFace()).
 */
inline const std::array<glm::ivec3, 6> FACE_DIRECTIONS = {{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};

/**
 * @brief The connectivity of a chunk that can be seen through from any face to any other face, or that isn't known yet.
 *
 * A chunk's connectivity has one bit for each pair of its six faces (15 in all): the bit is set if a path of see-through
 * blocks (air, water, glass) inside the chunk leads from one face to the other. See facePairIndex().
 */
constexpr uint16_t ALL_FACES_CONNECTED = 0x7FFF;

/**
 * @brief Get the face on the other side of a chunk.
 * @param face A face, 0 to 5.
 * @return The opposite face.
 */
constexpr int oppositeFace(int face) { return face ^ 1; }

/**
 * @brief Get which bit of a chunk's connectivity belongs to a pair of faces.
 * @param a One face, 0 to 5.
 * @param b The other face, 0 to 5, and not the same one.
 * @return The bit's number, 0 to 14.
 */
constexpr int facePairIndex(int a, int b) {
  if (a > b) {
    int swap = a;
    a = b;
    b = swap;
  }
  return a * (11 - a) / 2 + (b - a - 1);
}

/**
 * @brief Check whether a chunk can be seen through from one face to another.
 * @param connectivity The chunk's connectivity.
 * @param a One face, 0 to 5.
 * @param b The other face, 0 to 5, and not the same one.
 * @return True if a path of see-through blocks joins them.
 */
constexpr bool facesConnected(uint16_t connectivity, int a, int b) {
  return (connectivity >> facePairIndex(a, b)) & 1;
}

/**
 * @brief Get the connectivity of a see-through region that touches some faces of a chunk: all of those faces are
 * connected to each other.
 * @param faceMask The faces the region touches, one bit each (bit n is face n).
 * @return The connectivity bits that the region sets.
 */
constexpr uint16_t connectivityOfFaces(unsigned faceMask) {
  uint16_t bits = 0;
  for (int a = 0; a < 6; ++a) {
    for (int b = a + 1; b < 6; ++b) {
      if ((faceMask >> a & 1) && (faceMask >> b & 1)) {
        bits = static_cast<uint16_t>(bits | 1u << facePairIndex(a, b));
      }
    }
  }
  return bits;
}
