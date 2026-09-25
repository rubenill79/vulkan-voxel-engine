#include "Engine/ChunkMesher.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <glm/glm.hpp>

// A merged quad's texture coordinates count up to its size in blocks, and a vertex holds them in eighths of a tile up to 15.
static_assert(MAX_QUAD_SPAN <= 15, "a merged quad's texture coordinates have to fit in a vertex (Vertex::texCoord)");

namespace {

struct Face {
  glm::ivec3 normal;
  // The quad's corners, counter-clockwise when seen from outside the block.
  std::array<glm::vec3, 4> corners;
};

// In FaceDirection order: the faces of a direction are emitted together, and the mesh's groups follow this order.
const std::array<Face, FACE_DIRECTION_COUNT> FACES = {{
    {{1, 0, 0}, {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}}},   // +X
    {{0, 1, 0}, {{{1, 1, 0}, {0, 1, 0}, {0, 1, 1}, {1, 1, 1}}}},   // +Y
    {{0, 0, 1}, {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}}},   // +Z (top)
    {{0, 0, -1}, {{{0, 1, 0}, {1, 1, 0}, {1, 0, 0}, {0, 0, 0}}}},  // -Z (bottom)
    {{0, -1, 0}, {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}}},  // -Y
    {{-1, 0, 0}, {{{0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 1, 1}}}},  // -X
}};

// A direction's group of indices is counted in 16 bits: at most every other block along an axis has a face looking that way.
static_assert(CHUNK_VOLUME / 2 * 6 <= 0xFFFF, "a chunk's faces of one direction must have their indices counted in 16 bits");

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

// A block face that is to be drawn, waiting in its slice's grid to be merged with the faces next to it.
struct PendingFace {
  BlockId id = BLOCK_AIR; // BLOCK_AIR: there is no face here
  std::array<uint8_t, 4> occlusion{};
  // Occlusion is interpolated across a quad, so only faces that are equally occluded at all four corners can be merged.
  bool uniform = false;
};

bool canMerge(PendingFace const &a, PendingFace const &b) {
  return a.id == b.id && a.uniform && b.uniform && a.occlusion[0] == b.occlusion[0];
}

// Which axis a quad's edge between two corners runs along.
int edgeAxis(glm::vec3 const &from, glm::vec3 const &to) {
  for (int axis = 0; axis < 3; ++axis) {
    if (from[axis] != to[axis]) {
      return axis;
    }
  }
  return 0;
}

// Add one quad: the face of the block at `origin` that points along `face`, stretched over `width` blocks along `u` and
// `height` blocks along `v` (see meshPadded()).
void emitQuad(MeshData &mesh, Face const &face, int axis, int u, int v, glm::ivec3 const &origin, int width, int height,
              BlockType const &type, PendingFace const &pending) {
  // The texture tile runs along the quad's first two edges; it repeats once per block.
  int textureAxisX = edgeAxis(face.corners[0], face.corners[1]);
  int textureAxisY = edgeAxis(face.corners[1], face.corners[2]);
  float textureSpanX = static_cast<float>(textureAxisX == u ? width : height);
  float textureSpanY = static_cast<float>(textureAxisY == u ? width : height);

  uint32_t tile = tileFor(type, face.normal);
  auto base = static_cast<uint32_t>(mesh.vertices.size());
  for (std::size_t corner = 0; corner < 4; ++corner) {
    glm::vec3 position(origin);
    position[axis] += face.corners[corner][axis];
    position[u] += face.corners[corner][u] * static_cast<float>(width);
    position[v] += face.corners[corner][v] * static_cast<float>(height);
    // The corners are whole numbers of blocks, so they are exact in the vertex (the mesh's position unit is 1).
    mesh.vertices.push_back(Vertex::make(
        position, mesh.positionUnit, type.tint,
        {CORNER_UVS[corner].x * textureSpanX, CORNER_UVS[corner].y * textureSpanY}, tile,
        Vertex::packLighting(glm::vec3(face.normal), CORNER_BRIGHTNESS[pending.occlusion[corner]]), type.reflective));
  }

  // The quad is two triangles; split it along the diagonal that joins its two brighter corners, so
  // that a dark corner doesn't smear a dark line across a bright diagonal.
  auto const &occlusion = pending.occlusion;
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

// Work out which faces of the chunk can be seen through to which others: flood the chunk's see-through blocks (the ones
// that are not opaque) region by region, and note which faces of the chunk each region touches.
uint16_t chunkConnectivity(PaddedBlocks const &blocks, std::array<bool, 256> const &opaque) {
  constexpr int SIZE = CHUNK_SIZE;
  constexpr std::size_t VOLUME = CHUNK_VOLUME;
  static_assert(VOLUME <= 65536, "the flood fill's cell numbers are 16 bits");

  std::array<bool, VOLUME> passable;
  std::size_t passableCount = 0;
  for (int z = 0; z < SIZE; ++z) {
    for (int y = 0; y < SIZE; ++y) {
      for (int x = 0; x < SIZE; ++x) {
        bool passes = !opaque[blocks.at({x, y, z})];
        passable[static_cast<std::size_t>(x + SIZE * (y + SIZE * z))] = passes;
        passableCount += passes;
      }
    }
  }
  if (passableCount == 0) {
    return 0; // solid rock: nothing can be seen through it
  }
  if (passableCount == VOLUME) {
    return ALL_FACES_CONNECTED;
  }

  std::array<bool, VOLUME> visited{};
  std::array<uint16_t, VOLUME> stack;
  uint16_t connectivity = 0;
  for (std::size_t start = 0; start < VOLUME && connectivity != ALL_FACES_CONNECTED; ++start) {
    if (!passable[start] || visited[start]) {
      continue;
    }
    unsigned touched = 0;
    std::size_t size = 0;
    stack[size++] = static_cast<uint16_t>(start);
    visited[start] = true;
    auto visit = [&](std::size_t cell) {
      if (passable[cell] && !visited[cell]) {
        visited[cell] = true;
        stack[size++] = static_cast<uint16_t>(cell);
      }
    };
    while (size > 0) {
      std::size_t cell = stack[--size];
      int x = static_cast<int>(cell % SIZE);
      int y = static_cast<int>(cell / SIZE % SIZE);
      int z = static_cast<int>(cell / (SIZE * SIZE));
      // The face bits are numbered like FACE_DIRECTIONS: +X, -X, +Y, -Y, +Z, -Z.
      touched |= (x == SIZE - 1 ? 1u : 0u) | (x == 0 ? 2u : 0u) | (y == SIZE - 1 ? 4u : 0u) | (y == 0 ? 8u : 0u) |
                 (z == SIZE - 1 ? 16u : 0u) | (z == 0 ? 32u : 0u);
      if (x < SIZE - 1) {
        visit(cell + 1);
      }
      if (x > 0) {
        visit(cell - 1);
      }
      if (y < SIZE - 1) {
        visit(cell + SIZE);
      }
      if (y > 0) {
        visit(cell - SIZE);
      }
      if (z < SIZE - 1) {
        visit(cell + SIZE * SIZE);
      }
      if (z > 0) {
        visit(cell - SIZE * SIZE);
      }
    }
    connectivity = static_cast<uint16_t>(connectivity | connectivityOfFaces(touched));
  }
  return connectivity;
}

} // namespace

PaddedBlocks::PaddedBlocks(Chunk const &chunk, ChunkNeighbours const &neighbours) {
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

ChunkMeshes meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours) {
  return meshPadded(PaddedBlocks(chunk, neighbours), blockTypes);
}

ChunkMeshes meshPadded(PaddedBlocks const &blocks, std::span<BlockType const> blockTypes) {
  static_assert(CHUNK_SIZE <= 16, "ChunkMeshes::waterLevels has a bit for each height in the chunk");
  ChunkMeshes meshes;

  // What each block id is: opaque blocks hide whatever is behind them, translucent ones let it show.
  std::array<bool, 256> translucent{};
  std::array<bool, 256> opaque{};
  for (std::size_t id = 1; id < 256; ++id) {
    translucent[id] = id < blockTypes.size() && blockTypes[id].translucent;
    opaque[id] = !translucent[id];
  }

  // One face direction at a time, one slice of blocks at a time (a slice is the blocks that are the same distance along the
  // face's axis, so their faces all lie in one plane): note which faces are visible in a 2D grid, then cover the grid with
  // as few quads as it takes, growing each from its first free face along u and then along v.
  for (std::size_t direction = 0; direction < FACES.size(); ++direction) {
    Face const &face = FACES[direction];
    std::size_t const opaqueIndicesBefore = meshes.opaque.indices.size();
    int axis = face.normal.x != 0 ? 0 : face.normal.y != 0 ? 1 : 2;
    int u = (axis + 1) % 3;
    int v = (axis + 2) % 3;

    for (int slice = 0; slice < CHUNK_SIZE; ++slice) {
      std::array<PendingFace, CHUNK_SIZE * CHUNK_SIZE> pending{};
      bool anyFace = false;

      for (int j = 0; j < CHUNK_SIZE; ++j) {
        for (int i = 0; i < CHUNK_SIZE; ++i) {
          glm::ivec3 position(0);
          position[axis] = slice;
          position[u] = i;
          position[v] = j;
          BlockId id = blocks.at(position);
          if (id == BLOCK_AIR) {
            continue;
          }
          glm::ivec3 front = position + face.normal;
          BlockId neighbour = blocks.at(front);
          bool visible = translucent[id] ? neighbour == BLOCK_AIR || (translucent[neighbour] && neighbour != id)
                                         : !opaque[neighbour];
          if (!visible) {
            continue;
          }

          // Ambient occlusion: how many of the three blocks touching each corner of the face, in the layer
          // in front of it, are opaque.
          PendingFace &cell = pending[static_cast<std::size_t>(i + CHUNK_SIZE * j)];
          cell.id = id;
          for (std::size_t corner = 0; corner < 4; ++corner) {
            glm::ivec3 stepU(0);
            glm::ivec3 stepV(0);
            stepU[u] = face.corners[corner][u] > 0.5f ? 1 : -1;
            stepV[v] = face.corners[corner][v] > 0.5f ? 1 : -1;
            bool sideU = opaque[blocks.at(front + stepU)];
            bool sideV = opaque[blocks.at(front + stepV)];
            bool diagonal = opaque[blocks.at(front + stepU + stepV)];
            cell.occlusion[corner] = static_cast<uint8_t>(sideU && sideV ? 0 : 3 - (sideU + sideV + diagonal));
          }
          cell.uniform = cell.occlusion[0] == cell.occlusion[1] && cell.occlusion[1] == cell.occlusion[2] &&
                         cell.occlusion[2] == cell.occlusion[3];
          anyFace = true;
        }
      }
      if (!anyFace) {
        continue;
      }

      for (int j = 0; j < CHUNK_SIZE; ++j) {
        for (int i = 0; i < CHUNK_SIZE;) {
          PendingFace const first = pending[static_cast<std::size_t>(i + CHUNK_SIZE * j)];
          if (first.id == BLOCK_AIR) {
            ++i;
            continue;
          }

          int width = 1;
          int height = 1;
          if (first.uniform) {
            while (width < MAX_QUAD_SPAN && i + width < CHUNK_SIZE &&
                   canMerge(first, pending[static_cast<std::size_t>(i + width + CHUNK_SIZE * j)])) {
              ++width;
            }
            bool rowJoins = true;
            while (rowJoins && height < MAX_QUAD_SPAN && j + height < CHUNK_SIZE) {
              for (int k = 0; k < width; ++k) {
                if (!canMerge(first, pending[static_cast<std::size_t>(i + k + CHUNK_SIZE * (j + height))])) {
                  rowJoins = false;
                  break;
                }
              }
              if (rowJoins) {
                ++height;
              }
            }
          }
          for (int dj = 0; dj < height; ++dj) {
            for (int di = 0; di < width; ++di) {
              pending[static_cast<std::size_t>(i + di + CHUNK_SIZE * (j + dj))].id = BLOCK_AIR; // taken
            }
          }

          glm::ivec3 origin(0);
          origin[axis] = slice;
          origin[u] = i;
          origin[v] = j;
          BlockType const &type = first.id < blockTypes.size() ? blockTypes[first.id] : UNKNOWN_BLOCK;
          emitQuad(translucent[first.id] ? meshes.translucent : meshes.opaque, face, axis, u, v, origin, width, height,
                   type, first);
          if (type.reflective && face.normal.z > 0) {
            meshes.waterLevels = static_cast<uint16_t>(meshes.waterLevels | (1u << slice)); // the top of the block at `slice`
          }
          i += width;
        }
      }
    }
    meshes.opaqueGroups[direction] = static_cast<uint16_t>(meshes.opaque.indices.size() - opaqueIndicesBefore);
  }

  meshes.connectivity = chunkConnectivity(blocks, opaque);

  // The box around what was made: the positions are whole numbers of blocks (the mesh's position unit is 1).
  if (!meshes.opaque.vertices.empty() || !meshes.translucent.vertices.empty()) {
    std::array<int, 3> lowest = {CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE};
    std::array<int, 3> highest = {0, 0, 0};
    for (MeshData const *mesh : {&meshes.opaque, &meshes.translucent}) {
      for (Vertex const &vertex : mesh->vertices) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
          lowest[axis] = std::min(lowest[axis], static_cast<int>(vertex.position[axis]));
          highest[axis] = std::max(highest[axis], static_cast<int>(vertex.position[axis]));
        }
      }
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
      meshes.bounds.min[axis] = static_cast<uint8_t>(std::clamp(lowest[axis], 0, static_cast<int>(CHUNK_SIZE)));
      meshes.bounds.max[axis] = static_cast<uint8_t>(std::clamp(highest[axis], 0, static_cast<int>(CHUNK_SIZE)));
    }
  }
  return meshes;
}
