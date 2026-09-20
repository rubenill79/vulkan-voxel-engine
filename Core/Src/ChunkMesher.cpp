#include "Engine/ChunkMesher.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <glm/glm.hpp>

namespace {

struct Face {
  glm::ivec3 normal;
  // The quad's corners, counter-clockwise when seen from outside the block.
  std::array<glm::vec3, 4> corners;
  // Baked into the vertex color so the faces of a cube read as a cube without any lighting.
  float shade;
};

const std::array<Face, 6> FACES = {{
    {{1, 0, 0}, {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}}, 0.8f},   // +X
    {{-1, 0, 0}, {{{0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 1, 1}}}, 0.8f},  // -X
    {{0, 1, 0}, {{{1, 1, 0}, {0, 1, 0}, {0, 1, 1}, {1, 1, 1}}}, 0.65f},  // +Y
    {{0, -1, 0}, {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}}, 0.65f}, // -Y
    {{0, 0, 1}, {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}}, 1.0f},   // +Z (top)
    {{0, 0, -1}, {{{0, 1, 0}, {1, 1, 0}, {1, 0, 0}, {0, 0, 0}}}, 0.5f},  // -Z (bottom)
}};

// One texture-tile UV per corner: v = 1 at the bottom of a side face, v = 0 at the top.
const std::array<glm::vec2, 4> CORNER_UVS = {{{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}}};

// Blocks whose id has no entry in the block type table are drawn magenta, with the first tile.
const BlockType UNKNOWN_BLOCK = {.tint = {1.0f, 0.0f, 1.0f}};

// Which of a block type's tiles a face shows. Z is up.
uint32_t tileFor(BlockType const &type, glm::ivec3 const &normal) {
  return normal.z > 0 ? type.topTile : normal.z < 0 ? type.bottomTile : type.sideTile;
}

// The block at a position one step from a block of `chunk`. Inside the chunk that is a plain lookup;
// outside it, exactly one coordinate has stepped past the edge, so wrap it into the chunk on that
// side (`across`), or report air if that chunk isn't loaded.
BlockId blockAt(Chunk const &chunk, Chunk const *across, glm::ivec3 position) {
  bool inside = position.x >= 0 && position.x < CHUNK_SIZE && position.y >= 0 && position.y < CHUNK_SIZE &&
                position.z >= 0 && position.z < CHUNK_SIZE;
  if (inside) {
    return chunk.getBlock(position.x, position.y, position.z);
  }
  if (!across) {
    return BLOCK_AIR;
  }
  auto wrap = [](int v) { return (v + CHUNK_SIZE) % CHUNK_SIZE; };
  return across->getBlock(wrap(position.x), wrap(position.y), wrap(position.z));
}

} // namespace

MeshData meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours) {
  MeshData mesh;

  for (int z = 0; z < CHUNK_SIZE; ++z) {
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (int x = 0; x < CHUNK_SIZE; ++x) {
        BlockId id = chunk.getBlock(x, y, z);
        if (id == BLOCK_AIR) {
          continue;
        }
        BlockType const &type = id < blockTypes.size() ? blockTypes[id] : UNKNOWN_BLOCK;
        glm::ivec3 position{x, y, z};

        // FACES is in the same order as ChunkNeighbours, so neighbours[f] is the chunk across face f.
        for (size_t f = 0; f < FACES.size(); ++f) {
          Face const &face = FACES[f];
          if (blockAt(chunk, neighbours[f], position + face.normal) != BLOCK_AIR) {
            continue;
          }

          uint32_t tile = tileFor(type, face.normal);
          auto base = static_cast<uint32_t>(mesh.vertices.size());
          for (size_t corner = 0; corner < 4; ++corner) {
            mesh.vertices.push_back(Vertex{.pos = glm::vec3(position) + face.corners[corner],
                                           .color = type.tint * face.shade,
                                           .texCoord = CORNER_UVS[corner],
                                           .textureLayer = tile});
          }
          for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u}) {
            mesh.indices.push_back(base + offset);
          }
        }
      }
    }
  }

  return mesh;
}
