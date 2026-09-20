#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <glm/glm.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/Mesh.hpp"

/**
 * @brief The chunk-coordinate offsets of the 26 chunks around a chunk: every offset from (-1, -1, -1) to
 * (1, 1, 1) except (0, 0, 0).
 */
inline const std::array<glm::ivec3, 26> CHUNK_NEIGHBOUR_OFFSETS = [] {
  std::array<glm::ivec3, 26> offsets;
  std::size_t count = 0;
  for (int z = -1; z <= 1; ++z) {
    for (int y = -1; y <= 1; ++y) {
      for (int x = -1; x <= 1; ++x) {
        if (x != 0 || y != 0 || z != 0) {
          offsets[count++] = {x, y, z};
        }
      }
    }
  }
  return offsets;
}();

/**
 * @brief Get where a neighbouring chunk is in ChunkNeighbours.
 * @param offset The neighbour's chunk coordinate minus the chunk's own, each component -1, 0 or 1.
 * @return The index.
 */
inline std::size_t chunkNeighbourIndex(glm::ivec3 const &offset) {
  return static_cast<std::size_t>((offset.x + 1) + 3 * (offset.y + 1) + 9 * (offset.z + 1));
}

/**
 * @brief The chunks around a chunk, as a 3x3x3 block indexed by chunkNeighbourIndex(); null where there is
 * no chunk. The slot in the middle (the chunk itself) is not used.
 */
using ChunkNeighbours = std::array<Chunk const *, 27>;

/**
 * @brief A chunk's geometry, split by how it is drawn.
 */
struct ChunkMeshes {
  /** @brief The faces of opaque blocks. */
  MeshData opaque;
  /** @brief The faces of translucent blocks (water, glass), which are drawn blended after the opaque ones. */
  MeshData translucent;
};

/**
 * @brief Build a chunk's meshes, emitting a quad only for block faces that can be seen.
 *
 * Positions are in chunk-local block coordinates. An opaque block's face is hidden by an opaque block next
 * to it; a translucent block's face is hidden by an opaque block or by a block of the same kind (so a lake is
 * one surface, not a stack of cubes). A face on the chunk's border is hidden by a block in the neighbouring
 * chunk the same way; a missing neighbour counts as air, so that face is emitted.
 *
 * Every vertex carries its face normal and a baked ambient occlusion factor (corners and creases between
 * blocks are darker), which the shader uses for lighting. The occlusion of a corner on the chunk's edge
 * depends on blocks in the chunks diagonally around it, so all 26 neighbours matter.
 * @param chunk The chunk to mesh.
 * @param blockTypes How each BlockId looks, indexed by BlockId. Unknown ids are drawn magenta.
 * @param neighbours The chunks around this chunk, if loaded.
 * @return The mesh geometry; each part is empty if the chunk has no visible faces of that kind.
 */
ChunkMeshes meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours = {});
