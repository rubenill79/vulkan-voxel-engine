// Verbatim from vibe-coded 1af5ab2 (Core/Include/Engine/ChunkMesher.hpp), a vendored reference for spike S3.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <glm/glm.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/ChunkConnectivity.hpp"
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
 * @brief The blocks of a chunk plus a one-block border copied from the chunks around it, so that the
 * neighbours of any block (and the blocks diagonal to those) can be looked up without asking which chunk
 * they are in.
 *
 * It is a small self-contained copy (about 6 KB), so a chunk can be meshed later, or on another thread,
 * while the chunk itself keeps changing.
 */
class PaddedBlocks {
public:
  /**
   * @brief Copy a chunk's blocks and the border blocks of its neighbours.
   * @param chunk The chunk.
   * @param neighbours The chunks around it, if loaded; a missing one counts as air.
   */
  PaddedBlocks(Chunk const &chunk, ChunkNeighbours const &neighbours);

  /**
   * @brief Get a block.
   * @param position The position relative to the chunk, each coordinate from -1 to CHUNK_SIZE.
   * @return The block.
   */
  BlockId at(glm::ivec3 const &position) const { return blocks[index(position)]; }

  /**
   * @brief Get all the blocks, in the order of at(): x fastest, then y, then z, each from -1 to CHUNK_SIZE.
   * @return The (CHUNK_SIZE + 2)^3 blocks.
   */
  std::span<BlockId const> all() const { return blocks; }

private:
  static constexpr int SIZE = CHUNK_SIZE + 2;
  std::array<BlockId, SIZE * SIZE * SIZE> blocks;

  static std::size_t index(glm::ivec3 const &position) {
    return static_cast<std::size_t>((position.x + 1) + SIZE * ((position.y + 1) + SIZE * (position.z + 1)));
  }
};

/**
 * @brief The most blocks along an edge that one merged quad may span. Neighbouring faces of the same block are merged
 * into a single quad to save triangles. What varies across a quad is worked out per pixel where it isn't smooth (the clouds'
 * shadows, in scene.slang), so the only limit is that a vertex holds its texture coordinates up to 15 tiles (Vertex::texCoord).
 */
constexpr int MAX_QUAD_SPAN = 15;

/**
 * @brief The box around a chunk's geometry, in blocks from the chunk's minimum corner. Culling tests use it instead of the
 * whole chunk: a cave's mesh is only as tall as the cave.
 */
struct ChunkBounds {
  /** @brief The minimum corner, each coordinate from 0 to CHUNK_SIZE. */
  std::array<uint8_t, 3> min = {0, 0, 0};
  /** @brief The maximum corner, each coordinate from 0 to CHUNK_SIZE. */
  std::array<uint8_t, 3> max = {CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE};
};

/**
 * @brief A chunk's geometry, split by how it is drawn.
 */
/**
 * @brief The faces of opaque blocks that look into one region of the see-through space of a chunk (see ChunkMeshes::regionParts).
 */
struct OpaquePart {
  /** @brief The faces, grouped by the direction they look (see groups). */
  MeshData mesh;
  /** @brief How many of the mesh's indices belong to the faces of each direction, in FaceDirection order (see ChunkMeshes::opaqueGroups). */
  FaceGroups groups{};
};

struct ChunkMeshes {
  /** @brief The faces of opaque blocks, grouped by the direction they look (see opaqueGroups). */
  MeshData opaque;
  /**
   * @brief How many of the opaque mesh's indices belong to the faces of each direction, in FaceDirection order: the
   * mesh's indices are those of the first direction, then the second, and so on. A draw that leaves out the directions
   * that look away from the viewer draws less (see MeshRange::faceGroups).
   */
  FaceGroups opaqueGroups{};
  /** @brief The faces of translucent blocks (water, glass), which are drawn blended after the opaque ones. */
  MeshData translucent;
  /**
   * @brief The plants (BlockType::plant): two crossed pictures each, drawn like the opaque faces, whole and from both sides, with
   * their see-through pixels cut out; a mesh of their own because they cast no shadow and are not in the reflections.
   */
  MeshData plants;
  /**
   * @brief The faces of the opaque blocks that look into a region of the chunk's see-through space, a part of the opaque mesh for each
   * region (in the order of `regions`), when the chunk has more than one region; empty if it has one or none, and all of its opaque
   * faces are in `opaque`. Then `opaque` has only the faces that look out of the chunk, into the chunk beside it (and the few that
   * look into no region). The world draws a part if the region it looks into can be seen from the camera, so the faces of a cave that
   * nothing can see into are left out even when the chunk is drawn.
   */
  std::vector<OpaquePart> regionParts;
  /**
   * @brief The faces of the opaque blocks again, for the sun's shadow map: only where they are, so that faces of any block that lie side by
   * side in a plane are merged into one quad whatever the blocks are and however their corners are shaded (up to a chunk's width), with
   * none of the texture, color or lighting of the faces (the vertices have a position only). It covers exactly what `opaque` and
   * `regionParts` do together, with fewer triangles. The shadow map's pass draws this instead of those. Grouped by the direction the faces
   * look, like `opaque` (see shadowGroups).
   */
  MeshData shadow;
  /** @brief How many of the shadow mesh's indices belong to the faces of each direction, in FaceDirection order (see opaqueGroups). */
  FaceGroups shadowGroups{};
  /**
   * @brief The see-through space of the chunk (air, water, glass, plants, a layer of snow) in regions, and which tiles of the faces of
   * the chunk each touches; see ChunkRegions. The world searches through it for what can be seen from the camera, and skips the
   * chunks and the regions that no line of sight can reach, such as caves that are closed off.
   */
  ChunkRegions regions;
  /** @brief The box around all three meshes' vertices, rounded out to whole blocks (the whole chunk if there are none). */
  ChunkBounds bounds;
  /**
   * @brief The heights at which the chunk has a surface that mirrors the world: in the low 16 bits, the top of water (bit i is set if
   * there is one in the block i blocks above the chunk's floor, WATER_SURFACE_HEIGHT into it); in the high 16, the top of a glossy block
   * (ice), where bit 16 + i is set if there is one in that block, at the top of it. The reflections are drawn for the heights that are seen.
   */
  uint32_t waterLevels = 0;
};

/**
 * @brief Tells the colors of the land at a block column of the world (its x and y, in blocks), for the blocks that follow them
 * (BlockType::landTint). Called from the threads that mesh chunks, so it has to be safe to call from any of them.
 */
using LandTintSampler = std::function<LandTints(int x, int y)>;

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
 *
 * Faces that lie side by side in one plane are merged into one quad (up to MAX_QUAD_SPAN blocks along each edge) when
 * they are the same block and all four of their corners are equally occluded, so that flat ground is a few big quads
 * rather than one per block. A merged quad's texture coordinates run past 1 so that the tile repeats across it: the
 * material's sampler has to use repeat addressing.
 * @param chunk The chunk to mesh.
 * @param blockTypes How each BlockId looks, indexed by BlockId. Unknown ids are drawn magenta.
 * @param neighbours The chunks around this chunk, if loaded.
 * @param landTint The colors of the land for the blocks that follow them; null leaves them as their tiles are.
 * @param origin The world x and y of the chunk's first block (for landTint).
 * @return The mesh geometry (each part is empty if the chunk has no visible faces of that kind), and how the chunk's
 * faces are connected through it.
 */
ChunkMeshes meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours = {},
                      LandTintSampler const *landTint = nullptr, glm::ivec2 origin = glm::ivec2(0));

/**
 * @brief Build the meshes for a chunk whose blocks (and its neighbours' border blocks) were copied already.
 *
 * The same as meshChunk(), but it only reads its arguments, so it can run on any thread.
 * @param blocks The chunk's blocks and its border.
 * @param blockTypes How each BlockId looks, indexed by BlockId.
 * @param landTint The colors of the land for the blocks that follow them; null leaves them as their tiles are.
 * @param origin The world x and y of the chunk's first block (for landTint).
 * @return The mesh geometry.
 */
ChunkMeshes meshPadded(PaddedBlocks const &blocks, std::span<BlockType const> blockTypes, LandTintSampler const *landTint = nullptr,
                       glm::ivec2 origin = glm::ivec2(0));
