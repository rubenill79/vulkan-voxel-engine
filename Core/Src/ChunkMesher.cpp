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

// The mesh's position unit: a face is a whole number of eighths of a block up (a layer of snow is 2 sixteenths tall, water 14).
constexpr int POSITION_UNIT = 8;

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
  // In sixteenths of a block. A side face reaches from `low` up to `high` of its block (whole, unless the block is not a whole block
  // tall, or the one beside it is part of the way up); a top face lies at `high`.
  uint8_t low = 0;
  uint8_t high = 16;
  // Whether the top of water mirrors the sky: not where a see-through block (ice) lies over it, which does the mirroring.
  bool mirror = true;
  // Which part of the opaque mesh it goes in: 0 for the faces that look out of the chunk, else the region it looks into, plus one
  // (see ChunkMeshes::regionParts).
  uint8_t part = 0;
};

bool canMerge(PendingFace const &a, PendingFace const &b) {
  return a.id == b.id && a.uniform && b.uniform && a.occlusion[0] == b.occlusion[0] && a.low == b.low && a.high == b.high &&
         a.mirror == b.mirror &&
         a.part == b.part;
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

// The colors of the land at the corners of a chunk's faces. The game is asked at a few places on a grid (every LandTintGrid::STEP blocks,
// from the chunk's first block to the far edge of it) the first time a face wants one, and what lies between them is interpolated: the
// colors are smooth, so that is enough, and it is the same at a place whichever chunk it is worked out in (the grid's places are
// multiples of the step in the world, and a chunk's origin is one), so faces on both sides of a chunk's border agree.
class LandTintGrid {
public:
  static constexpr int STEP = 4;
  static constexpr int POINTS = CHUNK_SIZE / STEP + 1;
  static_assert(CHUNK_SIZE % STEP == 0, "the grid has to fit the chunk");

  LandTintGrid(LandTintSampler const *sampler, glm::ivec2 origin) : sampler(sampler), origin(origin) {}

  // The color `channel` (from 1) of the land at a place, in blocks from the chunk's first block (0 to CHUNK_SIZE).
  glm::vec3 at(int channel, float x, float y) {
    if (!sampler || channel < 1 || channel > MAX_LAND_TINTS) {
      return glm::vec3(1.0f);
    }
    if (!filled) {
      for (int j = 0; j < POINTS; ++j) {
        for (int i = 0; i < POINTS; ++i) {
          points[static_cast<std::size_t>(i + POINTS * j)] = (*sampler)(origin.x + i * STEP, origin.y + j * STEP);
        }
      }
      filled = true;
    }
    float const gridX = std::clamp(x / static_cast<float>(STEP), 0.0f, static_cast<float>(POINTS - 1));
    float const gridY = std::clamp(y / static_cast<float>(STEP), 0.0f, static_cast<float>(POINTS - 1));
    int const i = std::min(static_cast<int>(gridX), POINTS - 2);
    int const j = std::min(static_cast<int>(gridY), POINTS - 2);
    float const fx = gridX - static_cast<float>(i);
    float const fy = gridY - static_cast<float>(j);
    auto point = [&](int pi, int pj) {
      return points[static_cast<std::size_t>(pi + POINTS * pj)][static_cast<std::size_t>(channel - 1)];
    };
    return glm::mix(glm::mix(point(i, j), point(i + 1, j), fx), glm::mix(point(i, j + 1), point(i + 1, j + 1), fx), fy);
  }

private:
  LandTintSampler const *sampler;
  glm::ivec2 origin;
  bool filled = false;
  std::array<LandTints, POINTS * POINTS> points;
};

// Add one quad: the face of the block at `origin` that points along `face`, stretched over `width` blocks along `u` and
// `height` blocks along `v` (see meshPadded()); a face that is only part of a block tall (the sides of a layer of snow, the top
// of water) is as tall as `pending` says.
void emitQuad(MeshData &mesh, Face const &face, int axis, int u, int v, glm::ivec3 const &origin, int width, int height,
              BlockType const &type, PendingFace const &pending, LandTintGrid &landTints) {
  // How far the quad reaches along u and v, in blocks, and where from: whole blocks, except up the side of a block that is not a
  // whole block tall (which is one block wide up it).
  float const bottom = static_cast<float>(pending.low) / 16.0f;
  float const top = static_cast<float>(pending.high) / 16.0f;
  float extentU = static_cast<float>(width);
  float extentV = static_cast<float>(height);
  float startU = 0.0f;
  float startV = 0.0f;
  if (axis != 2) {
    // (Up a side that is not a whole block tall there is one block; up a whole one, as many as the quad has.)
    if (u == 2) {
      extentU = (top - bottom) * static_cast<float>(width);
      startU = bottom;
    } else if (v == 2) {
      extentV = (top - bottom) * static_cast<float>(height);
      startV = bottom;
    }
  }

  // The texture tile runs along the quad's first two edges; it repeats once per block.
  int textureAxisX = edgeAxis(face.corners[0], face.corners[1]);
  int textureAxisY = edgeAxis(face.corners[1], face.corners[2]);
  float textureSpanX = textureAxisX == u ? extentU : extentV;
  float textureSpanY = textureAxisY == u ? extentU : extentV;

  uint32_t tile = tileFor(type, face.normal);
  auto base = static_cast<uint32_t>(mesh.vertices.size());
  for (std::size_t corner = 0; corner < 4; ++corner) {
    glm::vec3 position(origin);
    if (axis == 2) {
      position.z += face.corners[corner].z > 0.5f ? top : 0.0f; // the top face lies at the block's height
    } else {
      position[axis] += face.corners[corner][axis];
    }
    position[u] += startU + face.corners[corner][u] * extentU;
    position[v] += startV + face.corners[corner][v] * extentV;
    // The corners are whole numbers of eighths of a block, so they are exact in the vertex (the mesh's position unit is 8).
    // A block that follows the land takes the color of the place at each corner (the same place has the same color in the next quad
    // and the next chunk, so the colors run on from face to face without a step).
    glm::vec3 const color = type.landTint != 0 ? type.tint * landTints.at(type.landTint, position.x, position.y) : type.tint;
    mesh.vertices.push_back(Vertex::make(
        position, mesh.positionUnit, color,
        {CORNER_UVS[corner].x * textureSpanX, CORNER_UVS[corner].y * textureSpanY}, tile,
        Vertex::packLighting(glm::vec3(face.normal), CORNER_BRIGHTNESS[pending.occlusion[corner]]),
        type.reflective && pending.mirror, type.glossy));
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

// Add a plant: two pictures of its tile crossed through the middle of its space, corner to corner and a little in from the corners, each
// drawn from both sides (the pipeline draws only what faces the viewer, so each side has triangles of its own, on corners that are
// shared). The tile is cut out where its alpha is low (Vertex::CUTOUT_LAYER_BIT). It is lit as if it faced up, and a little darker at the
// foot.
void emitPlant(MeshData &mesh, glm::ivec3 const &origin, BlockType const &type, LandTintGrid &landTints) {
  constexpr float INSET = 0.125f;
  glm::vec2 const planes[2][2] = {{{INSET, INSET}, {1.0f - INSET, 1.0f - INSET}}, {{1.0f - INSET, INSET}, {INSET, 1.0f - INSET}}};
  for (glm::vec2 const (&plane)[2] : planes) {
    auto const base = static_cast<uint32_t>(mesh.vertices.size());
    for (std::size_t corner = 0; corner < 4; ++corner) {
      // The foot of the picture's first edge and of its second, then the top of the second and of the first.
      glm::vec2 const xy = (corner == 0 || corner == 3) ? plane[0] : plane[1];
      bool const top = corner >= 2;
      glm::vec3 const position = glm::vec3(origin) + glm::vec3(xy, top ? 1.0f : 0.0f);
      glm::vec3 const color = type.landTint != 0 ? type.tint * landTints.at(type.landTint, position.x, position.y) : type.tint;
      mesh.vertices.push_back(Vertex::make(position, mesh.positionUnit, color, CORNER_UVS[corner], type.topTile,
                                           Vertex::packLighting(glm::vec3(0.0f, 0.0f, 1.0f), CORNER_BRIGHTNESS[top ? 3 : 2]), false,
                                           false, true));
    }
    for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u}) {
      mesh.indices.push_back(base + offset);
    }
  }
}

// The see-through space of a chunk in regions: flood the blocks that don't fill their whole space (see `full`) region by region, then
// put the regions in order of size and note which tiles of the chunk's faces each touches. `label` says which region each block is in
// (-1: none; it fills its space).
struct RegionMap {
  std::array<int8_t, CHUNK_VOLUME> label;
  ChunkRegions regions;
  // How many blocks each region has (the ones counted as the last, together).
  std::array<uint32_t, MAX_CHUNK_REGIONS> cells{};
};

// A region of see-through space that has fewer blocks than this is too small for its faces to be worth a draw of their own: they are
// drawn with the chunk's (whenever the chunk is), which is never wrong, only a little more than needed.
constexpr uint32_t MIN_PART_CELLS = 64;

RegionMap chunkRegions(PaddedBlocks const &blocks, std::array<bool, 256> const &full) {
  constexpr int SIZE = CHUNK_SIZE;
  constexpr std::size_t VOLUME = CHUNK_VOLUME;
  static_assert(VOLUME <= 65536, "the flood fill's cell numbers are 16 bits");

  RegionMap map;
  map.label.fill(-1);
  std::array<bool, VOLUME> passable;
  std::size_t passableCount = 0;
  for (int z = 0; z < SIZE; ++z) {
    for (int y = 0; y < SIZE; ++y) {
      for (int x = 0; x < SIZE; ++x) {
        bool passes = !full[blocks.at({x, y, z})];
        passable[static_cast<std::size_t>(x + SIZE * (y + SIZE * z))] = passes;
        passableCount += passes;
      }
    }
  }
  if (passableCount == 0) {
    return map; // solid rock: nothing can be seen through it
  }

  // Number the regions as they are found (raster order), and count their blocks.
  std::array<int16_t, VOLUME> found;
  found.fill(-1);
  std::vector<uint32_t> sizes;
  std::array<uint16_t, VOLUME> stack;
  for (std::size_t start = 0; start < VOLUME; ++start) {
    if (!passable[start] || found[start] >= 0) {
      continue;
    }
    auto const number = static_cast<int16_t>(sizes.size());
    uint32_t size = 0;
    std::size_t depth = 0;
    stack[depth++] = static_cast<uint16_t>(start);
    found[start] = number;
    auto visit = [&](std::size_t cell) {
      if (passable[cell] && found[cell] < 0) {
        found[cell] = number;
        stack[depth++] = static_cast<uint16_t>(cell);
      }
    };
    while (depth > 0) {
      std::size_t cell = stack[--depth];
      ++size;
      int x = static_cast<int>(cell % SIZE);
      int y = static_cast<int>(cell / SIZE % SIZE);
      int z = static_cast<int>(cell / (SIZE * SIZE));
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
    sizes.push_back(size);
  }

  // The biggest first (a tie goes to the one found first); those past the last one that is told apart are counted as it.
  std::vector<int> order(sizes.size());
  for (std::size_t i = 0; i < order.size(); ++i) {
    order[i] = static_cast<int>(i);
  }
  std::ranges::stable_sort(order, [&](int a, int b) { return sizes[static_cast<std::size_t>(a)] > sizes[static_cast<std::size_t>(b)]; });
  std::vector<int8_t> rank(sizes.size());
  for (std::size_t i = 0; i < order.size(); ++i) {
    rank[static_cast<std::size_t>(order[i])] = static_cast<int8_t>(std::min<std::size_t>(i, MAX_CHUNK_REGIONS - 1));
  }
  map.regions.count = static_cast<uint8_t>(std::min<std::size_t>(sizes.size(), MAX_CHUNK_REGIONS));
  for (int z = 0; z < SIZE; ++z) {
    for (int y = 0; y < SIZE; ++y) {
      for (int x = 0; x < SIZE; ++x) {
        auto cell = static_cast<std::size_t>(x + SIZE * (y + SIZE * z));
        if (found[cell] < 0) {
          continue;
        }
        int8_t region = rank[static_cast<std::size_t>(found[cell])];
        map.label[cell] = region;
        ++map.cells[static_cast<std::size_t>(region)];
        for (int face = 0; face < 6; ++face) {
          if (blockOnFace(face, x, y, z)) {
            map.regions.faceTiles[static_cast<std::size_t>(region)][static_cast<std::size_t>(face)] |= uint64_t{1} << faceTile(face, x, y, z);
          }
        }
      }
    }
  }
  return map;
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

ChunkMeshes meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours,
                      LandTintSampler const *landTint, glm::ivec2 origin) {
  return meshPadded(PaddedBlocks(chunk, neighbours), blockTypes, landTint, origin);
}

ChunkMeshes meshPadded(PaddedBlocks const &blocks, std::span<BlockType const> blockTypes, LandTintSampler const *landTint,
                       glm::ivec2 origin) {
  static_assert(CHUNK_SIZE <= 16, "ChunkMeshes::waterLevels has a bit for each height in the chunk");
  ChunkMeshes meshes;
  LandTintGrid landTints(landTint, origin);
  // The heights of faces are whole eighths of a block (a layer of snow, the surface of water).
  meshes.opaque.positionUnit = POSITION_UNIT;
  meshes.translucent.positionUnit = POSITION_UNIT;
  meshes.plants.positionUnit = POSITION_UNIT;

  // What each block id is: opaque blocks hide whatever is behind them, translucent ones let it show; a block that is not a whole
  // block tall (BlockType::height) hides only what its own height covers, so `full` is the blocks that hide all of what is beside them.
  std::array<bool, 256> translucent{};
  std::array<bool, 256> opaque{};
  std::array<bool, 256> full{};
  std::array<bool, 256> fluid{};
  std::array<bool, 256> reflective{};
  std::array<bool, 256> plant{};
  std::array<int, 256> height{};
  for (std::size_t id = 1; id < 256; ++id) {
    bool known = id < blockTypes.size();
    translucent[id] = known && blockTypes[id].translucent;
    plant[id] = known && blockTypes[id].plant;
    opaque[id] = !translucent[id] && !plant[id]; // (a plant hides nothing)
    fluid[id] = known && blockTypes[id].fluid;
    reflective[id] = known && blockTypes[id].reflective;
    height[id] = known ? blockTypes[id].height : 16;
    full[id] = opaque[id] && height[id] >= 16;
  }
  // How tall the block `id` is when `above` is the block above it, in sixteenths: a fluid fills its space when any block is above it
  // (there is nothing for its surface to be lower than), and is as tall as its height otherwise.
  auto heightOf = [&](BlockId id, BlockId above) {
    if (id == BLOCK_AIR) {
      return 0;
    }
    return fluid[id] && above != BLOCK_AIR ? 16 : height[id];
  };

  // A byte for each block of the chunk and of the border around it, to leave out most of the faces that are not seen without going through
  // the block types for each one: whether the block has faces to draw at all (it is not air or a plant), whether it fills its whole space (and so
  // hides the faces next to it), and whether it is opaque but not a whole block tall (the top of one can be seen under a block above it).
  constexpr uint8_t DRAWN = 1;
  constexpr uint8_t FILLS = 2;
  constexpr uint8_t PARTIAL = 4;
  constexpr int PADDED = CHUNK_SIZE + 2;
  auto const paddedIndex = [](glm::ivec3 const &position) {
    return static_cast<std::ptrdiff_t>((position.x + 1) + PADDED * ((position.y + 1) + PADDED * (position.z + 1)));
  };
  auto const strideOf = [](int axis) { return static_cast<std::ptrdiff_t>(axis == 0 ? 1 : axis == 1 ? PADDED : PADDED * PADDED); };
  std::array<uint8_t, static_cast<std::size_t>(PADDED) * PADDED * PADDED> kinds;
  for (int z = -1; z <= CHUNK_SIZE; ++z) {
    for (int y = -1; y <= CHUNK_SIZE; ++y) {
      for (int x = -1; x <= CHUNK_SIZE; ++x) {
        BlockId const id = blocks.at({x, y, z});
        kinds[static_cast<std::size_t>(paddedIndex({x, y, z}))] = static_cast<uint8_t>(
            (id != BLOCK_AIR && !plant[id] ? DRAWN : 0) | (full[id] ? FILLS : 0) | (!translucent[id] && (fluid[id] || height[id] < 16) ? PARTIAL : 0));
      }
    }
  }

  // The see-through space in regions; a chunk with more than one gets the faces of its opaque blocks divided among parts by the region
  // they look into, so that the ones of a region that can't be seen are left out (see ChunkMeshes::regionParts).
  RegionMap const regionMap = chunkRegions(blocks, full);
  meshes.regions = regionMap.regions;
  std::array<uint8_t, MAX_CHUNK_REGIONS> partOfRegion{}; // (0: its faces are with the chunk's)
  int bigRegions = 0;
  for (int region = 0; region < regionMap.regions.count; ++region) {
    if (regionMap.cells[static_cast<std::size_t>(region)] >= MIN_PART_CELLS) {
      partOfRegion[static_cast<std::size_t>(region)] = static_cast<uint8_t>(region + 1);
      ++bigRegions;
    }
  }
  bool const divided = regionMap.regions.count > 1 && bigRegions > 0;
  if (divided) {
    meshes.regionParts.resize(regionMap.regions.count);
    for (OpaquePart &part : meshes.regionParts) {
      part.mesh.positionUnit = POSITION_UNIT;
    }
  }
  auto opaquePart = [&](std::size_t part) -> MeshData & { return part == 0 ? meshes.opaque : meshes.regionParts[part - 1].mesh; };

  // One face direction at a time, one slice of blocks at a time (a slice is the blocks that are the same distance along the
  // face's axis, so their faces all lie in one plane): note which faces are visible in a 2D grid, then cover the grid with
  // as few quads as it takes, growing each from its first free face along u and then along v.
  for (std::size_t direction = 0; direction < FACES.size(); ++direction) {
    Face const &face = FACES[direction];
    std::array<std::size_t, MAX_CHUNK_REGIONS + 1> partIndicesBefore{};
    for (std::size_t part = 0; part <= meshes.regionParts.size(); ++part) {
      partIndicesBefore[part] = opaquePart(part).indices.size();
    }
    int axis = face.normal.x != 0 ? 0 : face.normal.y != 0 ? 1 : 2;
    int u = (axis + 1) % 3;
    int v = (axis + 2) % 3;
    std::ptrdiff_t const toFront = paddedIndex(face.normal + glm::ivec3(-1)) - paddedIndex(glm::ivec3(-1)); // (the block in front of a face, as a distance in `kinds`)

    // The faces of a slice wait here to be merged. Every one that is noted is taken in the merging below (its id goes back to BLOCK_AIR), so the
    // grid is empty again for the next slice: there is no need to clear it (the rest of a face is only read where there is one).
    std::array<PendingFace, CHUNK_SIZE * CHUNK_SIZE> pending{};
    for (int slice = 0; slice < CHUNK_SIZE; ++slice) {
      bool anyFace = false;

      for (int j = 0; j < CHUNK_SIZE; ++j) {
        for (int i = 0; i < CHUNK_SIZE; ++i) {
          glm::ivec3 position(0);
          position[axis] = slice;
          position[u] = i;
          position[v] = j;
          // (What cannot be seen is left out here before the block types are looked at: no faces for air and plants, and none that a block that
          // fills its space is against, except for the top of a block that is not a whole block tall.)
          std::ptrdiff_t const here = paddedIndex(position);
          if ((kinds[static_cast<std::size_t>(here)] & DRAWN) == 0 ||
              ((kinds[static_cast<std::size_t>(here + toFront)] & FILLS) != 0 &&
               (face.normal.z <= 0 || (kinds[static_cast<std::size_t>(here)] & PARTIAL) == 0))) {
            continue;
          }
          BlockId id = blocks.at(position);
          if (id == BLOCK_AIR || plant[id]) {
            continue; // (a plant is made below)
          }
          glm::ivec3 const up(0, 0, 1);
          glm::ivec3 front = position + face.normal;
          BlockId neighbour = blocks.at(front);
          if (plant[neighbour]) {
            neighbour = BLOCK_AIR; // (what is next to a plant is next to air)
          }
          int const ownHeight = fluid[id] || height[id] < 16 ? heightOf(id, blocks.at(position + up)) : 16;
          int low = 0;
          int high = 16;
          bool visible;
          if (face.normal.z > 0) {
            // The top lies at the block's height. A block above hides it (even a layer of snow, which covers all of it from above),
            // unless this block is not a whole block tall: there is a gap between them, which can be seen into from the sides.
            high = ownHeight;
            visible = translucent[id]   ? neighbour == BLOCK_AIR || (translucent[neighbour] && neighbour != id)
                      : ownHeight < 16 ? true
                                       : !opaque[neighbour];
          } else if (face.normal.z < 0) {
            // The bottom: only a block that fills its whole space hides it.
            visible = translucent[id]
                          ? neighbour == BLOCK_AIR || (translucent[neighbour] && neighbour != id) || (opaque[neighbour] && !full[neighbour])
                          : !full[neighbour];
          } else {
            // A side reaches up to the block's height, and starts where what is beside it stops: a block beside it that is only part
            // of the way up (a layer of snow, water that is a bit lower) covers the lower part.
            high = ownHeight;
            if (full[neighbour]) {
              visible = false;
            } else if (opaque[neighbour]) {
              low = heightOf(neighbour, blocks.at(front + up));
              visible = high > low;
            } else if (neighbour == id && translucent[id]) {
              low = heightOf(neighbour, blocks.at(front + up));
              visible = high > low;
            } else {
              visible = translucent[id] ? neighbour == BLOCK_AIR || translucent[neighbour] : true;
            }
          }
          if (!visible) {
            continue;
          }

          // Ambient occlusion: how many of the three blocks touching each corner of the face, in the layer
          // in front of it, are opaque.
          PendingFace &cell = pending[static_cast<std::size_t>(i + CHUNK_SIZE * j)];
          cell.id = id;
          std::ptrdiff_t const inFront = here + toFront;
          for (std::size_t corner = 0; corner < 4; ++corner) {
            std::ptrdiff_t const stepU = (face.corners[corner][u] > 0.5f ? 1 : -1) * strideOf(u);
            std::ptrdiff_t const stepV = (face.corners[corner][v] > 0.5f ? 1 : -1) * strideOf(v);
            bool sideU = (kinds[static_cast<std::size_t>(inFront + stepU)] & FILLS) != 0;
            bool sideV = (kinds[static_cast<std::size_t>(inFront + stepV)] & FILLS) != 0;
            bool diagonal = (kinds[static_cast<std::size_t>(inFront + stepU + stepV)] & FILLS) != 0;
            cell.occlusion[corner] = static_cast<uint8_t>(sideU && sideV ? 0 : 3 - (sideU + sideV + diagonal));
          }
          cell.uniform = cell.occlusion[0] == cell.occlusion[1] && cell.occlusion[1] == cell.occlusion[2] &&
                         cell.occlusion[2] == cell.occlusion[3];
          cell.low = static_cast<uint8_t>(low);
          cell.high = static_cast<uint8_t>(high);
          cell.mirror = !(reflective[id] && face.normal.z > 0 && neighbour != BLOCK_AIR);
          // The part of the opaque mesh: the region the face looks into, if it is one inside this chunk.
          cell.part = 0;
          if (divided && !translucent[id] && front.x >= 0 && front.y >= 0 && front.z >= 0 && front.x < CHUNK_SIZE && front.y < CHUNK_SIZE &&
              front.z < CHUNK_SIZE) {
            int8_t region = regionMap.label[static_cast<std::size_t>(front.x + CHUNK_SIZE * (front.y + CHUNK_SIZE * front.z))];
            cell.part = region >= 0 ? partOfRegion[static_cast<std::size_t>(region)] : uint8_t{0};
          }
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
          // Up the side of a block that is not a whole block tall a quad is one block tall (its faces are not whole blocks).
          bool const partialSide = axis != 2 && (first.low != 0 || first.high != 16);
          int const maxWidth = partialSide && u == 2 ? 1 : MAX_QUAD_SPAN;
          int const maxHeight = partialSide && v == 2 ? 1 : MAX_QUAD_SPAN;
          if (first.uniform) {
            while (width < maxWidth && i + width < CHUNK_SIZE &&
                   canMerge(first, pending[static_cast<std::size_t>(i + width + CHUNK_SIZE * j)])) {
              ++width;
            }
            bool rowJoins = true;
            while (rowJoins && height < maxHeight && j + height < CHUNK_SIZE) {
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
          emitQuad(translucent[first.id] ? meshes.translucent : opaquePart(first.part), face, axis, u, v, origin, width, height,
                   type, first, landTints);
          if (type.reflective && face.normal.z > 0 && first.mirror) {
            meshes.waterLevels |= 1u << slice; // the top of the water in the block at `slice`
          }
          if (type.glossy && face.normal.z > 0) {
            meshes.waterLevels |= 1u << (16 + slice); // the top of the ice
          }
          i += width;
        }
      }
    }
    meshes.opaqueGroups[direction] = static_cast<uint16_t>(meshes.opaque.indices.size() - partIndicesBefore[0]);
    for (std::size_t part = 0; part < meshes.regionParts.size(); ++part) {
      meshes.regionParts[part].groups[direction] =
          static_cast<uint16_t>(meshes.regionParts[part].mesh.indices.size() - partIndicesBefore[part + 1]);
    }
  }

  // The plants, in a mesh of their own.
  for (int z = 0; z < CHUNK_SIZE; ++z) {
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (int x = 0; x < CHUNK_SIZE; ++x) {
        BlockId const id = blocks.at({x, y, z});
        if (id != BLOCK_AIR && plant[id]) {
          emitPlant(meshes.plants, {x, y, z}, blockTypes[id], landTints);
        }
      }
    }
  }

  // The box around what was made, rounded out to whole blocks.
  std::vector<MeshData const *> all = {&meshes.opaque, &meshes.translucent, &meshes.plants};
  for (OpaquePart const &part : meshes.regionParts) {
    all.push_back(&part.mesh);
  }
  if (std::ranges::any_of(all, [](MeshData const *mesh) { return !mesh->vertices.empty(); })) {
    std::array<int, 3> lowest = {CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE};
    std::array<int, 3> highest = {0, 0, 0};
    for (MeshData const *mesh : all) {
      for (Vertex const &vertex : mesh->vertices) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
          int const position = vertex.position[axis];
          lowest[axis] = std::min(lowest[axis], position / POSITION_UNIT);                            // (positions are not negative)
          highest[axis] = std::max(highest[axis], (position + POSITION_UNIT - 1) / POSITION_UNIT);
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
