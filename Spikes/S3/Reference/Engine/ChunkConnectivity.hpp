// Verbatim from vibe-coded 1af5ab2 (Core/Include/Engine/ChunkConnectivity.hpp), a vendored reference for spike S3.
#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

#include "Engine/Chunk.hpp"

/**
 * @brief The six faces of a chunk, in the order the mesher and the visibility search number them: +X, -X, +Y, -Y, +Z, -Z.
 * A face's opposite is that number with its lowest bit flipped (see oppositeFace()).
 */
inline const std::array<glm::ivec3, 6> FACE_DIRECTIONS = {{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};

/**
 * @brief Get the face on the other side of a chunk.
 * @param face A face, 0 to 5.
 * @return The opposite face.
 */
constexpr int oppositeFace(int face) { return face ^ 1; }

/**
 * @brief How many regions of see-through space a chunk tells apart. A chunk that has more has its smallest ones counted as one.
 */
constexpr int MAX_CHUNK_REGIONS = 4;

static_assert(CHUNK_SIZE == 16, "the tiles of a chunk's face are 8 by 8 cells of 2 by 2 blocks");

/**
 * @brief Get which tile of a chunk's face a block on that face is in: the face is 8 by 8 tiles, each 2 by 2 blocks.
 * @param face The face, 0 to 5.
 * @param x The block's x in the chunk.
 * @param y The block's y in the chunk.
 * @param z The block's z in the chunk.
 * @return The tile's number, 0 to 63 (a bit of ChunkRegions::faceTiles). Two blocks that face each other across the border of two
 * chunks are in the same tile of their faces.
 */
constexpr int faceTile(int face, int x, int y, int z) {
  int const axis = face >> 1;
  int const coordinates[3] = {x, y, z};
  return (coordinates[(axis + 1) % 3] >> 1) + 8 * (coordinates[(axis + 2) % 3] >> 1);
}

/**
 * @brief Check whether a block is on a face of its chunk (the outermost layer of blocks on that side).
 * @param face The face, 0 to 5.
 * @param x The block's x in the chunk.
 * @param y The block's y in the chunk.
 * @param z The block's z in the chunk.
 * @return True if it is.
 */
constexpr bool blockOnFace(int face, int x, int y, int z) {
  int const coordinates[3] = {x, y, z};
  return coordinates[face >> 1] == ((face & 1) != 0 ? 0 : CHUNK_SIZE - 1);
}

/**
 * @brief The see-through space of a chunk (the blocks that don't fill their whole space: air, water, glass, plants, a layer of snow)
 * told apart in regions: stretches of it that are joined to each other inside the chunk. What can be seen from one region can't be
 * seen from another that is not joined to it (through other chunks), which is what the search for what can be seen is made of (see
 * ChunkVisibility): a cave with no way in is a region that nothing reaches, and its faces are left out.
 *
 * For each region, and each of the chunk's faces, it says which tiles of the face the region touches (see faceTile()): the search goes
 * from a region of a chunk into the ones of the chunk next to it that touch the same tiles of the face between them.
 */
struct ChunkRegions {
  /** @brief How many regions the chunk has, biggest first (0: it has no see-through space; at most MAX_CHUNK_REGIONS). */
  uint8_t count = 0;
  /** @brief For each region and each face, one bit for each tile of the face that the region has a block in. */
  std::array<std::array<uint64_t, 6>, MAX_CHUNK_REGIONS> faceTiles{};

  /**
   * @brief The regions of a chunk that isn't known: one that touches everything, so that nothing is left out for its sake.
   * @return The regions.
   */
  static ChunkRegions unknown() {
    ChunkRegions regions;
    regions.count = 1;
    regions.faceTiles[0].fill(~uint64_t{0});
    return regions;
  }
};
