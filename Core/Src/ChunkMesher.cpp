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
};

const std::array<Face, 6> FACES = {{
    {{1, 0, 0}, {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}}},   // +X
    {{-1, 0, 0}, {{{0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 1, 1}}}},  // -X
    {{0, 1, 0}, {{{1, 1, 0}, {0, 1, 0}, {0, 1, 1}, {1, 1, 1}}}},   // +Y
    {{0, -1, 0}, {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}}},  // -Y
    {{0, 0, 1}, {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}}},   // +Z (top)
    {{0, 0, -1}, {{{0, 1, 0}, {1, 1, 0}, {1, 0, 0}, {0, 0, 0}}}},  // -Z (bottom)
}};

// One texture-tile UV per corner: v = 1 at the bottom of a side face, v = 0 at the top.
const std::array<glm::vec2, 4> CORNER_UVS = {{{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}}};

// How much light reaches a face corner, by its occlusion level: 0 when solid blocks close in on it from
// both sides, up to 3 when nothing is next to it.
constexpr std::array<float, 4> CORNER_BRIGHTNESS = {0.45f, 0.65f, 0.82f, 1.0f};

// Blocks whose id has no entry in the block type table are drawn magenta, with the first tile.
const BlockType UNKNOWN_BLOCK = {.tint = {1.0f, 0.0f, 1.0f}};

// Which of a block type's tiles a face shows. Z is up.
uint32_t tileFor(BlockType const &type, glm::ivec3 const &normal) {
  return normal.z > 0 ? type.topTile : normal.z < 0 ? type.bottomTile : type.sideTile;
}

// The blocks of a chunk plus a one-block border copied from the chunks around it, so that the neighbours of
// any block (and the blocks diagonal to those) can be looked up without asking which chunk they are in.
class PaddedBlocks {
public:
  PaddedBlocks(Chunk const &chunk, ChunkNeighbours const &neighbours) {
    auto side = [](int coordinate) { return coordinate < 0 ? -1 : coordinate >= CHUNK_SIZE ? 1 : 0; };
    auto wrap = [](int coordinate) { return (coordinate + CHUNK_SIZE) % CHUNK_SIZE; };
    for (int z = -1; z <= CHUNK_SIZE; ++z) {
      for (int y = -1; y <= CHUNK_SIZE; ++y) {
        for (int x = -1; x <= CHUNK_SIZE; ++x) {
          glm::ivec3 offset{side(x), side(y), side(z)};
          Chunk const *source = offset == glm::ivec3(0) ? &chunk : neighbours[chunkNeighbourIndex(offset)];
          blocks[index({x, y, z})] = source ? source->getBlock(wrap(x), wrap(y), wrap(z)) : BLOCK_AIR;
        }
      }
    }
  }

  // The block at a position with every coordinate from -1 to CHUNK_SIZE.
  BlockId at(glm::ivec3 const &position) const { return blocks[index(position)]; }

private:
  static constexpr int SIZE = CHUNK_SIZE + 2;
  std::array<BlockId, SIZE * SIZE * SIZE> blocks;

  static std::size_t index(glm::ivec3 const &position) {
    return static_cast<std::size_t>((position.x + 1) + SIZE * ((position.y + 1) + SIZE * (position.z + 1)));
  }
};

} // namespace

ChunkMeshes meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours) {
  PaddedBlocks blocks(chunk, neighbours);
  ChunkMeshes meshes;

  // What each block id is: opaque blocks hide whatever is behind them, translucent ones let it show.
  std::array<bool, 256> translucent{};
  std::array<bool, 256> opaque{};
  for (std::size_t id = 1; id < 256; ++id) {
    translucent[id] = id < blockTypes.size() && blockTypes[id].translucent;
    opaque[id] = !translucent[id];
  }

  for (int z = 0; z < CHUNK_SIZE; ++z) {
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (int x = 0; x < CHUNK_SIZE; ++x) {
        glm::ivec3 position{x, y, z};
        BlockId id = blocks.at(position);
        if (id == BLOCK_AIR) {
          continue;
        }
        BlockType const &type = id < blockTypes.size() ? blockTypes[id] : UNKNOWN_BLOCK;
        MeshData &mesh = translucent[id] ? meshes.translucent : meshes.opaque;

        for (Face const &face : FACES) {
          glm::ivec3 front = position + face.normal;
          BlockId neighbour = blocks.at(front);
          bool visible = translucent[id] ? neighbour == BLOCK_AIR || (translucent[neighbour] && neighbour != id)
                                         : !opaque[neighbour];
          if (!visible) {
            continue;
          }

          // Ambient occlusion: how many of the three blocks touching each corner of the face, in the layer
          // in front of it, are opaque.
          int axis = face.normal.x != 0 ? 0 : face.normal.y != 0 ? 1 : 2;
          int u = (axis + 1) % 3;
          int v = (axis + 2) % 3;
          std::array<int, 4> occlusion;
          for (std::size_t corner = 0; corner < 4; ++corner) {
            glm::ivec3 stepU(0);
            glm::ivec3 stepV(0);
            stepU[u] = face.corners[corner][u] > 0.5f ? 1 : -1;
            stepV[v] = face.corners[corner][v] > 0.5f ? 1 : -1;
            bool sideU = opaque[blocks.at(front + stepU)];
            bool sideV = opaque[blocks.at(front + stepV)];
            bool diagonal = opaque[blocks.at(front + stepU + stepV)];
            occlusion[corner] = sideU && sideV ? 0 : 3 - (sideU + sideV + diagonal);
          }

          uint32_t tile = tileFor(type, face.normal);
          auto base = static_cast<uint32_t>(mesh.vertices.size());
          for (std::size_t corner = 0; corner < 4; ++corner) {
            mesh.vertices.push_back(Vertex{
                .pos = glm::vec3(position) + face.corners[corner],
                .color = type.tint,
                .texCoord = CORNER_UVS[corner],
                .textureLayer = tile,
                .lighting = Vertex::packLighting(glm::vec3(face.normal), CORNER_BRIGHTNESS[occlusion[corner]])});
          }

          // The quad is two triangles; split it along the diagonal that joins its two brighter corners, so
          // that a dark corner doesn't smear a dark line across a bright diagonal.
          if (occlusion[0] + occlusion[2] >= occlusion[1] + occlusion[3]) {
            for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u}) {
              mesh.indices.push_back(base + offset);
            }
          } else {
            for (uint32_t offset : {1u, 2u, 3u, 1u, 3u, 0u}) {
              mesh.indices.push_back(base + offset);
            }
          }
        }
      }
    }
  }

  return meshes;
}
