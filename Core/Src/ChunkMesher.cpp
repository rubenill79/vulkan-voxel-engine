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

const glm::vec3 UNKNOWN_BLOCK_COLOR = {1.0f, 0.0f, 1.0f};

} // namespace

MeshData meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes) {
  MeshData mesh;

  for (int z = 0; z < CHUNK_SIZE; ++z) {
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (int x = 0; x < CHUNK_SIZE; ++x) {
        BlockId id = chunk.getBlock(x, y, z);
        if (id == BLOCK_AIR) {
          continue;
        }
        glm::vec3 color = id < blockTypes.size() ? blockTypes[id].color : UNKNOWN_BLOCK_COLOR;
        glm::ivec3 position{x, y, z};

        for (Face const &face : FACES) {
          glm::ivec3 neighbour = position + face.normal;
          if (chunk.getBlock(neighbour.x, neighbour.y, neighbour.z) != BLOCK_AIR) {
            continue;
          }

          auto base = static_cast<uint32_t>(mesh.vertices.size());
          for (size_t corner = 0; corner < 4; ++corner) {
            mesh.vertices.push_back(Vertex{.pos = glm::vec3(position) + face.corners[corner],
                                           .color = color * face.shade,
                                           .texCoord = CORNER_UVS[corner]});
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
