// Verbatim from vibe-coded 1af5ab2 (Core/Src/ChunkMesher.cpp), a vendored reference for spike S3.
#include "Engine/ChunkMesher.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <glm/glm.hpp>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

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

// For each direction's face and each of its corners, whether the corner is at the far end (1) or the near end (0) of the block along each
// axis (the corners of FACES are all at 0 or 1).
const std::array<std::array<std::array<uint8_t, 3>, 4>, FACE_DIRECTION_COUNT> CORNER_ENDS = [] {
  std::array<std::array<std::array<uint8_t, 3>, 4>, FACE_DIRECTION_COUNT> table{};
  for (std::size_t direction = 0; direction < FACE_DIRECTION_COUNT; ++direction) {
    for (std::size_t corner = 0; corner < 4; ++corner) {
      for (std::size_t axis = 0; axis < 3; ++axis) {
        table[direction][corner][axis] = FACES[direction].corners[corner][axis] > 0.5f ? 1 : 0;
      }
    }
  }
  return table;
}();

// What a face of each direction has as its lighting at a corner of each occlusion level (see Vertex::packLighting()): the same for every quad,
// so worked out once.
const std::array<std::array<std::array<int8_t, 4>, 4>, FACE_DIRECTION_COUNT> LIGHTING = [] {
  std::array<std::array<std::array<int8_t, 4>, 4>, FACE_DIRECTION_COUNT> table{};
  for (std::size_t direction = 0; direction < FACE_DIRECTION_COUNT; ++direction) {
    for (std::size_t level = 0; level < 4; ++level) {
      table[direction][level] = Vertex::packLighting(glm::vec3(FACES[direction].normal), CORNER_BRIGHTNESS[level]);
    }
  }
  return table;
}();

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
  // How deep the water is under each corner of the top of water that mirrors, in eighths of a block (the vertices carry it in the x of their normals: see
  // emitQuad()). The same for faces that are merged, so that a sea that is deep all over is still a quad a chunk.
  std::array<uint8_t, 4> depth{};
  // For foliage (BlockType::sways): whether each corner is free to move in the wind (no block that does not sway is one of the eight around it). The vertices carry
  // it as a hair of a normal that is off its axis (see emitQuad()), which only the tiles of swaying blocks read. The same for faces that are merged.
  std::array<bool, 4> sways{};
  // Whether the face looks into water (the floor and walls of a lake or the sea): the vertices carry it as the sign of the occlusion byte (see emitQuad()). The same
  // for faces that are merged.
  bool submerged = false;
  // Which part of the opaque mesh it goes in: 0 for the faces that look out of the chunk, else the region it looks into, plus one
  // (see ChunkMeshes::regionParts).
  uint8_t part = 0;
};

bool canMerge(PendingFace const &a, PendingFace const &b) {
  return a.id == b.id && a.uniform && b.uniform && a.occlusion[0] == b.occlusion[0] && a.low == b.low && a.high == b.high &&
         a.mirror == b.mirror && a.depth[0] == b.depth[0] && a.sways[0] == b.sways[0] &&
         a.submerged == b.submerged && a.part == b.part;
}

// A row of the padded blocks' flags (CHUNK_SIZE + 2 bytes, along x) as bits: bit x + 1 of the result says whether the block at x has the flag
// that is bit `Bit` of its byte.
template <int Bit> uint32_t rowFlagBits(uint8_t const *row) {
  static_assert(CHUNK_SIZE == 16, "a row is 18 bytes: two overlapping loads of 16 cover it");
#if defined(__SSE2__)
  __m128i const low = _mm_loadu_si128(reinterpret_cast<__m128i const *>(row));
  __m128i const high = _mm_loadu_si128(reinterpret_cast<__m128i const *>(row + 2));
  // (Shifting each 16-bit lane left by 7 - Bit puts the flag of each of its two bytes in that byte's top bit, which movemask collects.)
  return static_cast<uint32_t>(_mm_movemask_epi8(_mm_slli_epi16(low, 7 - Bit))) |
         (static_cast<uint32_t>(_mm_movemask_epi8(_mm_slli_epi16(high, 7 - Bit))) << 2);
#else
  uint32_t bits = 0;
  for (int x = 0; x < CHUNK_SIZE + 2; ++x) {
    bits |= static_cast<uint32_t>((row[x] >> Bit) & 1u) << x;
  }
  return bits;
#endif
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

// Where a quad is: how far it reaches along u and v, and its corners along each axis.
struct QuadShape {
  float extentU;
  float extentV;
  // Along each axis the corners have one of two coordinates, the near one and the far one (indexed 0 and 1): each in blocks, and rounded to the
  // mesh's position units. The corners are whole numbers of eighths of a block, so they are exact in a vertex (the mesh's position unit is 8).
  std::array<std::array<float, 2>, 3> place;
  std::array<std::array<int16_t, 2>, 3> placeUnits;
};

// Work out where a quad is: the face of the block at `origin` that points along `axis`, with `u` and `v` the other two axes, stretched
// over `width` blocks along `u` and `height` blocks along `v` (see meshPadded()); a face that is only part of a block tall (the sides of a
// layer of snow, the top of water) goes from `low` to `high` sixteenths of its block.
QuadShape shapeOfQuad(int axis, int u, int v, glm::ivec3 const &origin, int width, int height, int low, int high, float positionUnit) {
  // How far the quad reaches along u and v, in blocks, and where from: whole blocks, except up the side of a block that is not a
  // whole block tall (which is one block wide up it).
  float const bottom = static_cast<float>(low) / 16.0f;
  float const top = static_cast<float>(high) / 16.0f;
  QuadShape shape;
  shape.extentU = static_cast<float>(width);
  shape.extentV = static_cast<float>(height);
  float startU = 0.0f;
  float startV = 0.0f;
  if (axis != 2) {
    // (Up a side that is not a whole block tall there is one block; up a whole one, as many as the quad has.)
    if (u == 2) {
      shape.extentU = (top - bottom) * static_cast<float>(width);
      startU = bottom;
    } else if (v == 2) {
      shape.extentV = (top - bottom) * static_cast<float>(height);
      startV = bottom;
    }
  }
  // Each coordinate is worked out (and rounded) once, not for every corner.
  for (int a = 0; a < 3; ++a) {
    for (int end = 0; end < 2; ++end) {
      float value = static_cast<float>(origin[a]);
      float const toward = static_cast<float>(end);
      if (a == axis) {
        value += axis == 2 ? (end ? top : 0.0f) : toward; // (the top face lies at the block's height)
      } else if (a == u) {
        value += startU + toward * shape.extentU;
      } else {
        value += startV + toward * shape.extentV;
      }
      shape.place[static_cast<std::size_t>(a)][static_cast<std::size_t>(end)] = value;
      shape.placeUnits[static_cast<std::size_t>(a)][static_cast<std::size_t>(end)] = Vertex::packPosition(value, positionUnit);
    }
  }
  return shape;
}

// A chunk's mesh has hundreds of vertices: make room for a quad in it, starting with room for the usual and then doubling, rather than growing
// from nothing.
void makeRoomForQuad(MeshData &mesh) {
  if (mesh.vertices.capacity() - mesh.vertices.size() < 4) {
    mesh.vertices.reserve(std::max<std::size_t>(1024, mesh.vertices.capacity() * 2));
  }
  if (mesh.indices.capacity() - mesh.indices.size() < 6) {
    mesh.indices.reserve(std::max<std::size_t>(1536, mesh.indices.capacity() * 2));
  }
}

// Add one quad of a chunk's mesh (see shapeOfQuad() for where it is); a face that is only part of a block tall is as tall as `pending` says.
void emitQuad(MeshData &mesh, Face const &face, int axis, int u, int v, glm::ivec3 const &origin, int width, int height,
              BlockType const &type, PendingFace const &pending, LandTintGrid &landTints) {
  QuadShape const shape = shapeOfQuad(axis, u, v, origin, width, height, pending.low, pending.high, mesh.positionUnit);
  auto const &place = shape.place;
  auto const &placeUnits = shape.placeUnits;

  // The texture tile runs along the quad's first two edges; it repeats once per block. (Its coordinates at the corners are 0 or the span.)
  int textureAxisX = edgeAxis(face.corners[0], face.corners[1]);
  int textureAxisY = edgeAxis(face.corners[1], face.corners[2]);
  float textureSpanX = textureAxisX == u ? shape.extentU : shape.extentV;
  float textureSpanY = textureAxisY == u ? shape.extentU : shape.extentV;
  uint16_t const spanBitsX = Vertex::packTexCoord(textureSpanX);
  uint16_t const spanBitsY = Vertex::packTexCoord(textureSpanY);

  // A block that follows the land takes the color of the place at each corner (the same place has the same color in the next quad
  // and the next chunk, so the colors run on from face to face without a step); the others have one color all over.
  bool const landColored = type.landTint != 0;
  std::array<uint8_t, 3> const ownColor = landColored ? std::array<uint8_t, 3>{} : Vertex::packColor(type.tint);
  uint32_t const tile = tileFor(type, face.normal);
  bool const reflective = type.reflective && pending.mirror;
  auto const &lighting = LIGHTING[static_cast<std::size_t>(&face - FACES.data())];

  makeRoomForQuad(mesh);
  auto const base = static_cast<uint32_t>(mesh.vertices.size());
  auto const &ends = CORNER_ENDS[static_cast<std::size_t>(&face - FACES.data())];
  for (std::size_t corner = 0; corner < 4; ++corner) {
    auto const &end = ends[corner];
    std::array<uint8_t, 3> color = ownColor;
    if (landColored) {
      color = Vertex::packColor(type.tint * landTints.at(type.landTint, place[0][end[0]], place[1][end[1]]));
    }
    std::array<int8_t, 4> lit = lighting[pending.occlusion[corner]];
    if (reflective && face.normal.z > 0) {
      // The top of water: its normal is straight up, so the x of it is where how deep the water is goes (y and z of 1 say that it is there: see scene.slang).
      lit = {static_cast<int8_t>(pending.depth[corner]), 127, 127, lit[3]};
    }
    if (pending.sways[corner]) {
      // A corner of foliage that moves: a face's normal is along an axis, so a 1 (of 127) in a component that is 0 says so without changing the light.
      lit[face.normal.x != 0 ? 1 : 0] = 1;
    }
    if (pending.submerged) {
      // A face under water: the occlusion byte is never negative (it is 57 to 127), so its sign says so.
      lit[3] = static_cast<int8_t>(-lit[3]);
    }
    mesh.vertices.push_back(Vertex::fromPacked({placeUnits[0][end[0]], placeUnits[1][end[1]], placeUnits[2][end[2]]},
                                               CORNER_UVS[corner].x > 0.5f ? spanBitsX : uint16_t{0},
                                               CORNER_UVS[corner].y > 0.5f ? spanBitsY : uint16_t{0}, color, tile, lit, reflective,
                                               type.glossy, false));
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

// Add one quad of a chunk's shadow mesh: only where it is (see shapeOfQuad()), none of the texture, color or lighting, and always the same split into
// two triangles.
void emitShadowQuad(MeshData &mesh, Face const &face, int axis, int u, int v, glm::ivec3 const &origin, int width, int height, int low, int high) {
  QuadShape const shape = shapeOfQuad(axis, u, v, origin, width, height, low, high, mesh.positionUnit);
  makeRoomForQuad(mesh);
  auto const base = static_cast<uint32_t>(mesh.vertices.size());
  auto const &ends = CORNER_ENDS[static_cast<std::size_t>(&face - FACES.data())];
  for (std::size_t corner = 0; corner < 4; ++corner) {
    auto const &end = ends[corner];
    Vertex vertex;
    vertex.position = {shape.placeUnits[0][end[0]], shape.placeUnits[1][end[1]], shape.placeUnits[2][end[2]]};
    mesh.vertices.push_back(vertex);
  }
  for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u}) {
    mesh.indices.push_back(base + offset);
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

// The padded blocks (see PaddedBlocks) are CHUNK_SIZE + 2 blocks along each axis; a row is the blocks along x at one y and z, with the border
// on both ends.
constexpr int PADDED = CHUNK_SIZE + 2;

// Work out the regions of the see-through space of a chunk. `fillRows` says which blocks fill their space (bit x + 1 of the row (y + 1) + PADDED *
// (z + 1) is the block at x, y, z: a block that fills its space has its bit set). The flood fill is done a row of CHUNK_SIZE blocks at a time, in bits.
RegionMap chunkRegions(std::array<uint32_t, PADDED * PADDED> const &fillRows) {
  constexpr int SIZE = CHUNK_SIZE;
  constexpr int ROW_COUNT = SIZE * SIZE; // the rows of the chunk's own blocks, numbered y + SIZE * z (so that the block's number in `label` is x + SIZE * row)
  constexpr uint32_t ROW_BITS = (1u << SIZE) - 1u;

  RegionMap map;
  map.label.fill(-1);
  // The see-through blocks that no region has been found for yet.
  std::array<uint32_t, ROW_COUNT> unvisited;
  uint32_t anySeeThrough = 0;
  for (int z = 0; z < SIZE; ++z) {
    for (int y = 0; y < SIZE; ++y) {
      uint32_t const seeThrough = (~fillRows[static_cast<std::size_t>((y + 1) + PADDED * (z + 1))] >> 1) & ROW_BITS;
      unvisited[static_cast<std::size_t>(y + SIZE * z)] = seeThrough;
      anySeeThrough |= seeThrough;
    }
  }
  if (anySeeThrough == 0) {
    return map; // solid rock: nothing can be seen through it
  }

  // Number the regions as they are found (each starts at the first block of it in raster order: x, then y, then z), and count their blocks. A
  // region is flooded by rows: the blocks of a row that are joined along x to ones reached, then the ones in the rows beside it.
  struct Piece {
    uint16_t row;
    uint16_t bits;      // the blocks of the row that were added to the region together
    uint16_t component; // the region, in the order they were found
  };
  std::vector<Piece> pieces;
  pieces.reserve(256);
  std::vector<uint32_t> sizes;
  std::array<uint32_t, ROW_COUNT> reached{}; // the blocks of a row that were reached but not yet spread along it
  std::array<uint16_t, ROW_COUNT> stack;
  std::array<bool, ROW_COUNT> queued{};
  for (int start = 0; start < ROW_COUNT; ++start) {
    while (unvisited[static_cast<std::size_t>(start)] != 0) {
      auto const component = static_cast<uint16_t>(sizes.size());
      uint32_t size = 0;
      std::size_t depth = 0;
      reached[static_cast<std::size_t>(start)] = unvisited[static_cast<std::size_t>(start)] & (0u - unvisited[static_cast<std::size_t>(start)]);
      stack[depth++] = static_cast<uint16_t>(start);
      queued[static_cast<std::size_t>(start)] = true;
      while (depth > 0) {
        auto const row = static_cast<std::size_t>(stack[--depth]);
        queued[row] = false;
        uint32_t spread = reached[row] & unvisited[row];
        reached[row] = 0;
        if (spread == 0) {
          continue;
        }
        while (true) {
          uint32_t const next = (spread | (spread << 1) | (spread >> 1)) & unvisited[row];
          if (next == spread) {
            break;
          }
          spread = next;
        }
        unvisited[row] &= ~spread;
        size += static_cast<uint32_t>(std::popcount(spread));
        pieces.push_back(Piece{static_cast<uint16_t>(row), static_cast<uint16_t>(spread), component});
        auto const reach = [&](std::size_t neighbour) {
          uint32_t const add = spread & unvisited[neighbour];
          if (add != 0) {
            reached[neighbour] |= add;
            if (!queued[neighbour]) {
              queued[neighbour] = true;
              stack[depth++] = static_cast<uint16_t>(neighbour);
            }
          }
        };
        int const y = static_cast<int>(row) % SIZE;
        int const z = static_cast<int>(row) / SIZE;
        if (y < SIZE - 1) {
          reach(row + 1);
        }
        if (y > 0) {
          reach(row - 1);
        }
        if (z < SIZE - 1) {
          reach(row + SIZE);
        }
        if (z > 0) {
          reach(row - SIZE);
        }
      }
      sizes.push_back(size);
    }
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
  for (Piece const &piece : pieces) {
    auto const region = static_cast<std::size_t>(rank[piece.component]);
    int const y = piece.row % SIZE;
    int const z = piece.row / SIZE;
    int8_t *labels = map.label.data() + static_cast<std::size_t>(piece.row) * SIZE;
    for (uint32_t bits = piece.bits; bits != 0; bits &= bits - 1) {
      labels[std::countr_zero(bits)] = static_cast<int8_t>(region);
    }
    map.cells[region] += static_cast<uint32_t>(std::popcount(static_cast<uint32_t>(piece.bits)));
    // The tiles of the chunk's faces it touches: only the blocks on a face count, which in a row that is not at the edge in y or z are the ones at its ends.
    bool const onEdge = y == 0 || y == SIZE - 1 || z == 0 || z == SIZE - 1;
    uint32_t const outermost = onEdge ? piece.bits : (piece.bits & (1u | (1u << (SIZE - 1))));
    for (uint32_t bits = outermost; bits != 0; bits &= bits - 1) {
      int const x = std::countr_zero(bits);
      for (int face = 0; face < 6; ++face) {
        if (blockOnFace(face, x, y, z)) {
          map.regions.faceTiles[region][static_cast<std::size_t>(face)] |= uint64_t{1} << faceTile(face, x, y, z);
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
  meshes.shadow.positionUnit = POSITION_UNIT;

  // What each block id is: opaque blocks hide whatever is behind them, translucent ones let it show; a block that is not a whole
  // block tall (BlockType::height) hides only what its own height covers, so `full` is the blocks that hide all of what is beside them.
  std::array<bool, 256> translucent{};
  std::array<bool, 256> opaque{};
  std::array<bool, 256> full{};
  std::array<bool, 256> fluid{};
  std::array<bool, 256> reflective{};
  std::array<bool, 256> plant{};
  std::array<bool, 256> sways{};
  std::array<int, 256> height{};
  for (std::size_t id = 1; id < 256; ++id) {
    bool known = id < blockTypes.size();
    translucent[id] = known && blockTypes[id].translucent;
    plant[id] = known && blockTypes[id].plant;
    sways[id] = known && blockTypes[id].sways;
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
  // How deep the water is in the column of the block at (x, y, z), in sixteenths of a block from the surface of its block down to where the water stops (0 if it is
  // not water). The layer of blocks under the chunk is the last that is known: if it is water the water goes on, and it is counted as eight blocks more.
  // (Every corner of the top of the water asks for four columns, and the corners of the cells next to it for the same ones: each column of a layer is gone through once.)
  constexpr int DEPTH_COLUMNS = CHUNK_SIZE + 2;
  std::array<int16_t, DEPTH_COLUMNS * DEPTH_COLUMNS> columnDepths;
  int columnDepthsLayer = std::numeric_limits<int>::min();
  auto const waterDepthAt = [&](int x, int y, int z) -> int {
    if (z != columnDepthsLayer) {
      columnDepths.fill(-1);
      columnDepthsLayer = z;
    }
    int16_t &known = columnDepths[static_cast<std::size_t>((x + 1) + DEPTH_COLUMNS * (y + 1))];
    if (known >= 0) {
      return known;
    }
    int depth = 0;
    BlockId const top = blocks.at({x, y, z});
    if (translucent[top] && reflective[top]) {
      depth = heightOf(top, blocks.at({x, y, z + 1}));
      for (int below = z - 1;; --below) {
        if (below < -1) {
          depth += 8 * 16;
          break;
        }
        BlockId const id = blocks.at({x, y, below});
        if (!translucent[id] || !reflective[id]) {
          break;
        }
        depth += 16;
      }
    }
    known = static_cast<int16_t>(depth);
    return depth;
  };
  // A depth as the vertices carry it, in eighths of a block, kept to few different values so that the top of the water still merges into big quads: in halves of a block
  // down to three blocks, in whole ones to eight and in twos after that.
  auto const depthCode = [](int sixteenths) {
    float const blocksDeep = static_cast<float>(sixteenths) / 16.0f;
    float const kept = blocksDeep <= 3.0f ? std::round(blocksDeep * 2.0f) * 0.5f
                       : blocksDeep <= 8.0f ? std::round(blocksDeep)
                                            : std::round(blocksDeep * 0.5f) * 2.0f;
    return static_cast<uint8_t>(std::min(127, static_cast<int>(kept * 8.0f)));
  };

  // A byte for each block of the chunk and of the border around it, to leave out most of the faces that are not seen without going through
  // the block types for each one: whether the block has faces to draw at all (it is not air or a plant), whether it fills its whole space (and so
  // hides the faces next to it), and whether it is opaque but not a whole block tall (the top of one can be seen under a block above it).
  constexpr int DRAWN_BIT = 0;
  constexpr int FILLS_BIT = 1;
  constexpr int PARTIAL_BIT = 2;
  constexpr int PLANT_BIT = 3;
  constexpr int HOLDS_BIT = 4; // a block that stays where it is when foliage moves in the wind: not air, not a plant, not foliage
  constexpr uint8_t FILLS = 1 << FILLS_BIT;
  constexpr uint8_t HOLDS = 1 << HOLDS_BIT;
  auto const paddedIndex = [](glm::ivec3 const &position) {
    return static_cast<std::ptrdiff_t>((position.x + 1) + PADDED * ((position.y + 1) + PADDED * (position.z + 1)));
  };
  auto const strideOf = [](int axis) { return static_cast<std::ptrdiff_t>(axis == 0 ? 1 : axis == 1 ? PADDED : PADDED * PADDED); };
  std::array<uint8_t, 256> kindOf;
  for (std::size_t id = 0; id < kindOf.size(); ++id) {
    kindOf[id] = static_cast<uint8_t>(((id != BLOCK_AIR && !plant[id] ? 1 : 0) << DRAWN_BIT) | ((full[id] ? 1 : 0) << FILLS_BIT) |
                                      ((!translucent[id] && (fluid[id] || height[id] < 16) ? 1 : 0) << PARTIAL_BIT) | ((plant[id] ? 1 : 0) << PLANT_BIT) |
                                      ((id != BLOCK_AIR && !plant[id] && !sways[id] ? 1 : 0) << HOLDS_BIT));
  }
  std::array<uint8_t, static_cast<std::size_t>(PADDED) * PADDED * PADDED> kinds;
  {
    // (The padded blocks are in the same order as `kinds`.)
    std::span<BlockId const> const padded = blocks.all();
    for (std::size_t i = 0; i < kinds.size(); ++i) {
      kinds[i] = kindOf[padded[i]];
    }
  }
  // The same as bits, a row of blocks along x at a time (the rows are numbered by (y + 1) + PADDED * (z + 1); bit x + 1 is the block at x): the
  // blocks that have faces, the ones that fill their space, and the partial ones.
  constexpr int ROWS = PADDED * PADDED;
  std::array<uint32_t, ROWS> drawnRows;
  std::array<uint32_t, ROWS> fillRows;
  std::array<uint32_t, ROWS> partialRows;
  std::array<uint32_t, ROWS> plantRows;
  constexpr uint32_t INSIDE = ((1u << CHUNK_SIZE) - 1u) << 1; // (the bits of the blocks of the chunk, not of the border)
  for (int row = 0; row < ROWS; ++row) {
    uint8_t const *bytes = kinds.data() + static_cast<std::ptrdiff_t>(row) * PADDED;
    drawnRows[static_cast<std::size_t>(row)] = rowFlagBits<DRAWN_BIT>(bytes);
    fillRows[static_cast<std::size_t>(row)] = rowFlagBits<FILLS_BIT>(bytes);
    partialRows[static_cast<std::size_t>(row)] = rowFlagBits<PARTIAL_BIT>(bytes);
    plantRows[static_cast<std::size_t>(row)] = rowFlagBits<PLANT_BIT>(bytes);
  }

  // The see-through space in regions; a chunk with more than one gets the faces of its opaque blocks divided among parts by the region
  // they look into, so that the ones of a region that can't be seen are left out (see ChunkMeshes::regionParts).
  RegionMap const regionMap = chunkRegions(fillRows);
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
    std::size_t const shadowIndicesBefore = meshes.shadow.indices.size();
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
    std::array<uint32_t, CHUNK_SIZE> occupied{}; // (the bit i of the row j says that the face at i + CHUNK_SIZE * j is there)
    // The same for the shadow mesh: the faces of opaque blocks only, each as the heights it reaches (`low` in the low byte, `high` above it); they
    // are merged whatever the block, if they are the same height.
    std::array<uint16_t, CHUNK_SIZE * CHUNK_SIZE> shadowHeights;
    std::array<uint32_t, CHUNK_SIZE> shadowOccupied{};

    // The blocks that might have a face of this direction, by slice (each as its place `i + CHUNK_SIZE * j` in the slice's grid): what cannot be
    // seen is left out here, before the block types are looked at, a whole row of blocks at a time: no faces for air and plants, and none that a
    // block that fills its space is against, except for the top of a block that is not a whole block tall.
    std::array<std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE>, CHUNK_SIZE> candidates;
    std::array<uint16_t, CHUNK_SIZE> candidateCount{};
    {
      int const rowStep = face.normal.y + PADDED * face.normal.z; // (to the row of the blocks in front, for a face that looks along y or z)
      for (int z = 0; z < CHUNK_SIZE; ++z) {
        for (int y = 0; y < CHUNK_SIZE; ++y) {
          auto const row = static_cast<std::size_t>((y + 1) + PADDED * (z + 1));
          uint32_t const drawn = drawnRows[row];
          uint32_t front;
          if (face.normal.x != 0) {
            front = face.normal.x > 0 ? fillRows[row] >> 1 : fillRows[row] << 1;
          } else {
            front = fillRows[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(row) + rowStep)];
          }
          uint32_t bits = drawn & ~front;
          if (face.normal.z > 0) {
            bits |= drawn & partialRows[row] & front;
          }
          bits &= INSIDE;
          while (bits != 0) {
            int const x = std::countr_zero(bits) - 1;
            bits &= bits - 1;
            std::array<int, 3> const place = {x, y, z};
            auto const sliceOfBlock = static_cast<std::size_t>(place[static_cast<std::size_t>(axis)]);
            candidates[sliceOfBlock][candidateCount[sliceOfBlock]++] =
                static_cast<uint8_t>(place[static_cast<std::size_t>(u)] + CHUNK_SIZE * place[static_cast<std::size_t>(v)]);
          }
        }
      }
    }

    for (int slice = 0; slice < CHUNK_SIZE; ++slice) {
      bool anyFace = false;
      bool anyShadow = false;

      for (std::size_t candidate = 0; candidate < candidateCount[static_cast<std::size_t>(slice)]; ++candidate) {
        int const i = candidates[static_cast<std::size_t>(slice)][candidate] % CHUNK_SIZE;
        int const j = candidates[static_cast<std::size_t>(slice)][candidate] / CHUNK_SIZE;
        glm::ivec3 position(0);
        position[axis] = slice;
        position[u] = i;
        position[v] = j;
        std::ptrdiff_t const here = paddedIndex(position);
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
        occupied[static_cast<std::size_t>(j)] |= 1u << i;
        if (!translucent[id]) {
          shadowHeights[static_cast<std::size_t>(i + CHUNK_SIZE * j)] = static_cast<uint16_t>(low | (high << 8));
          shadowOccupied[static_cast<std::size_t>(j)] |= 1u << i;
          anyShadow = true;
        }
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
        cell.depth = {};
        if (face.normal.z > 0 && translucent[id] && reflective[id] && cell.mirror) {
          // The depth of the water at each corner: the average of the four columns that meet there (a column with no water counts as none, so that the water is
          // shallower toward a shore), as the occlusion is.
          auto const depthAround = [&](int stepU, int stepV) {
            glm::ivec3 place = position;
            place[u] += stepU;
            place[v] += stepV;
            return waterDepthAt(place.x, place.y, place.z);
          };
          int const own = depthAround(0, 0);
          for (std::size_t corner = 0; corner < 4; ++corner) {
            int const stepU = face.corners[corner][u] > 0.5f ? 1 : -1;
            int const stepV = face.corners[corner][v] > 0.5f ? 1 : -1;
            cell.depth[corner] = depthCode((own + depthAround(stepU, 0) + depthAround(0, stepV) + depthAround(stepU, stepV)) / 4);
          }
          cell.uniform = cell.uniform && cell.depth[0] == cell.depth[1] && cell.depth[1] == cell.depth[2] && cell.depth[2] == cell.depth[3];
        }
        cell.sways = {};
        if (sways[id]) {
          // The corners of foliage that are free to move: those where none of the eight blocks that meet is a block that stays (air, other foliage and plants do not
          // hold it). A lattice point is free or not for every face that has it, so the faces move as one.
          std::array<bool, 4> free{};
          for (std::size_t corner = 0; corner < 4; ++corner) {
            std::ptrdiff_t const stepU = (face.corners[corner][u] > 0.5f ? 1 : -1) * strideOf(u);
            std::ptrdiff_t const stepV = (face.corners[corner][v] > 0.5f ? 1 : -1) * strideOf(v);
            // (The block itself is foliage: the seven others.)
            uint8_t const around = kinds[static_cast<std::size_t>(here + stepU)] | kinds[static_cast<std::size_t>(here + stepV)] |
                                   kinds[static_cast<std::size_t>(here + stepU + stepV)] | kinds[static_cast<std::size_t>(inFront)] |
                                   kinds[static_cast<std::size_t>(inFront + stepU)] | kinds[static_cast<std::size_t>(inFront + stepV)] |
                                   kinds[static_cast<std::size_t>(inFront + stepU + stepV)];
            free[corner] = (around & HOLDS) == 0;
          }
          cell.sways = free;
          // A face with a corner that moves is not merged with others: a merged quad's edge is straight between its corners, while the faces beside it that are not
          // merged move each of theirs by the wind's own curve, and the difference would open hairline cracks along the edge.
          cell.uniform = cell.uniform && !(free[0] || free[1] || free[2] || free[3]);
        }
        cell.submerged = !translucent[id] && fluid[neighbour] && translucent[neighbour];
        // The part of the opaque mesh: the region the face looks into, if it is one inside this chunk.
        cell.part = 0;
        if (divided && !translucent[id] && front.x >= 0 && front.y >= 0 && front.z >= 0 && front.x < CHUNK_SIZE && front.y < CHUNK_SIZE &&
            front.z < CHUNK_SIZE) {
          int8_t region = regionMap.label[static_cast<std::size_t>(front.x + CHUNK_SIZE * (front.y + CHUNK_SIZE * front.z))];
          cell.part = region >= 0 ? partOfRegion[static_cast<std::size_t>(region)] : uint8_t{0};
        }
        anyFace = true;
      }
      if (!anyFace) {
        continue;
      }

      for (int j = 0; j < CHUNK_SIZE; ++j) {
        while (occupied[static_cast<std::size_t>(j)] != 0) {
          int const i = std::countr_zero(occupied[static_cast<std::size_t>(j)]);
          PendingFace const first = pending[static_cast<std::size_t>(i + CHUNK_SIZE * j)];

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
          uint32_t const taken = ((1u << width) - 1u) << i;
          for (int dj = 0; dj < height; ++dj) {
            for (int di = 0; di < width; ++di) {
              pending[static_cast<std::size_t>(i + di + CHUNK_SIZE * (j + dj))].id = BLOCK_AIR; // taken
            }
            occupied[static_cast<std::size_t>(j + dj)] &= ~taken;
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
        }
      }

      // The faces for the shadow map: merged as far as they go, whatever the block they are of, up to a chunk's width.
      if (anyShadow) {
        for (int j = 0; j < CHUNK_SIZE; ++j) {
          while (shadowOccupied[static_cast<std::size_t>(j)] != 0) {
            int const i = std::countr_zero(shadowOccupied[static_cast<std::size_t>(j)]);
            uint16_t const heights = shadowHeights[static_cast<std::size_t>(i + CHUNK_SIZE * j)];
            int const low = heights & 0xFF;
            int const high = heights >> 8;
            // (Up the side of a block that is not a whole block tall a quad is one block tall, as in the main mesh.)
            bool const partialSide = axis != 2 && (low != 0 || high != 16);
            int const maxWidth = partialSide && u == 2 ? 1 : CHUNK_SIZE;
            int const maxHeight = partialSide && v == 2 ? 1 : CHUNK_SIZE;
            auto const same = [&](int cellI, int cellJ) {
              return ((shadowOccupied[static_cast<std::size_t>(cellJ)] >> cellI) & 1u) != 0 &&
                     shadowHeights[static_cast<std::size_t>(cellI + CHUNK_SIZE * cellJ)] == heights;
            };
            int width = 1;
            while (width < maxWidth && i + width < CHUNK_SIZE && same(i + width, j)) {
              ++width;
            }
            int height = 1;
            bool rowJoins = true;
            while (rowJoins && height < maxHeight && j + height < CHUNK_SIZE) {
              for (int k = 0; k < width; ++k) {
                if (!same(i + k, j + height)) {
                  rowJoins = false;
                  break;
                }
              }
              if (rowJoins) {
                ++height;
              }
            }
            uint32_t const taken = ((1u << width) - 1u) << i;
            for (int dj = 0; dj < height; ++dj) {
              shadowOccupied[static_cast<std::size_t>(j + dj)] &= ~taken;
            }
            glm::ivec3 origin(0);
            origin[axis] = slice;
            origin[u] = i;
            origin[v] = j;
            emitShadowQuad(meshes.shadow, face, axis, u, v, origin, width, height, low, high);
          }
        }
      }
    }
    meshes.opaqueGroups[direction] = static_cast<uint16_t>(meshes.opaque.indices.size() - partIndicesBefore[0]);
    meshes.shadowGroups[direction] = static_cast<uint16_t>(meshes.shadow.indices.size() - shadowIndicesBefore);
    for (std::size_t part = 0; part < meshes.regionParts.size(); ++part) {
      meshes.regionParts[part].groups[direction] =
          static_cast<uint16_t>(meshes.regionParts[part].mesh.indices.size() - partIndicesBefore[part + 1]);
    }
  }

  // The plants, in a mesh of their own.
  for (int z = 0; z < CHUNK_SIZE; ++z) {
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (uint32_t bits = plantRows[static_cast<std::size_t>((y + 1) + PADDED * (z + 1))] & INSIDE; bits != 0; bits &= bits - 1) {
        int const x = std::countr_zero(bits) - 1;
        emitPlant(meshes.plants, {x, y, z}, blockTypes[blocks.at({x, y, z})], landTints);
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
