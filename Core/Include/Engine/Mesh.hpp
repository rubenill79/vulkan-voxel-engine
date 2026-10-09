#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

/**
 * @brief Round a number to the nearest whole number, halves away from zero: the same as std::lround (also for numbers too big for an int,
 * which come out huge, and for NaN), without the call to the library: the meshers make vertices by the million, with a dozen roundings each.
 * @param value The number.
 * @return The whole number nearest to it.
 */
inline int roundHalfAway(float value) {
  if (!(value > -1.0e9f && value < 1.0e9f)) {
    return value > 0.0f ? 1000000000 : value < 0.0f ? -1000000000 : std::numeric_limits<int>::min();
  }
  int const whole = static_cast<int>(value);                  // (toward zero)
  float const fraction = value - static_cast<float>(whole); // (exact)
  return value >= 0.0f ? whole + (fraction >= 0.5f ? 1 : 0) : whole - (fraction <= -0.5f ? 1 : 0);
}

/**
 * @brief A single mesh vertex, 16 bytes.
 *
 * Every vertex of every mesh in view is read by the GPU each frame (twice with shadows), so it is kept small: the position
 * and texture coordinates are small whole numbers and the color is bytes. Build one with make().
 *
 * The position is in units of 1 / MeshData::positionUnit blocks; the renderer turns it back into blocks with the draw's
 * model matrix (see MeshRange::scale), so a mesh's coordinates can be exact whole numbers however it is scaled.
 */
struct Vertex {
  /** @brief The position, in the mesh's position units (see MeshData::positionUnit). */
  std::array<int16_t, 3> position = {0, 0, 0};
  /**
   * @brief The texture coordinates: two 7-bit numbers in eighths of a texture tile (so from 0 to 15 and seven eighths), the
   * first (u) in the low bits and the second (v) above it. A repeated tile (a merged quad of blocks) counts up past 1.
   * REFLECTIVE_BIT, above them, marks a vertex of a surface that mirrors the sky (water), and GLOSSY_BIT one of a surface that has a
   * sheen of it (ice).
   */
  uint16_t texCoord = 0;
  /** @brief The bit of texCoord that says the surface is reflective (see Water). */
  static constexpr uint16_t REFLECTIVE_BIT = 1u << 14;
  /** @brief The bit of texCoord that says the surface is glossy: the sky shows over it a little (ice). */
  static constexpr uint16_t GLOSSY_BIT = 1u << 15;
  /**
   * @brief The surface normal (xyz) and ambient occlusion factor (w, 1 = fully lit) as four signed
   * normalized bytes; see packLighting(). All zero, the default, means the vertex is unlit: it is drawn at
   * full brightness, as outlines and other things that shouldn't be shaded are.
   */
  std::array<int8_t, 4> lighting = {0, 0, 0, 0};
  /**
   * @brief The color's red, green and blue (each stored as its square root, which spends the bytes' precision where dark
   * colors need it), and the layer of the material's texture array to sample (0 for an ordinary single-layer texture; up to 127: the
   * top bit, CUTOUT_LAYER_BIT, says that the pixels of the layer whose alpha is under one half are left out).
   */
  std::array<uint8_t, 4> colorLayer = {0, 0, 0, 0};
  /** @brief The bit of the layer byte that says the surface is cut out where its tile is see-through (a plant). */
  static constexpr uint8_t CUTOUT_LAYER_BIT = 0x80;

  /**
   * @brief Pack a surface normal and an ambient occlusion factor into a vertex's lighting attribute.
   * @param normal The unit surface normal, in the mesh's own space (it is rotated with the mesh).
   * @param occlusion How much light reaches the vertex, from 0 (none) to 1 (all).
   * @return The packed value.
   */
  static std::array<int8_t, 4> packLighting(glm::vec3 const &normal, float occlusion) {
    auto toByte = [](float value) { return static_cast<int8_t>(roundHalfAway(glm::clamp(value, -1.0f, 1.0f) * 127.0f)); };
    return {toByte(normal.x), toByte(normal.y), toByte(normal.z), toByte(occlusion)};
  }

  /**
   * @brief Make a vertex from full-precision values, rounding them to what a vertex holds.
   * @param position Where it is, in blocks; rounded to a whole number of 1 / positionUnit blocks and limited to about
   * 32000 units either way.
   * @param positionUnit How many position units make a block (MeshData::positionUnit).
   * @param color The color, in linear RGB from 0 to 1.
   * @param texCoord The texture coordinates, from 0 to 15.875; rounded to eighths of a tile.
   * @param textureLayer The layer of the material's texture array to sample, up to 127.
   * @param lighting The packed normal and occlusion (see packLighting()); all zero for an unlit vertex.
   * @param reflective Whether the surface mirrors the sky (water); only its faces that point up do.
   * @param glossy Whether the surface has a sheen of the sky (ice); only its faces that point up do.
   * @param cutout Whether the pixels of the tile that are under half opaque are left out (a plant).
   * @return The vertex.
   */
  static Vertex make(glm::vec3 const &position, float positionUnit, glm::vec3 const &color, glm::vec2 const &texCoord,
                     uint32_t textureLayer, std::array<int8_t, 4> const &lighting = {0, 0, 0, 0},
                     bool reflective = false, bool glossy = false, bool cutout = false) {
    return fromPacked({packPosition(position.x, positionUnit), packPosition(position.y, positionUnit), packPosition(position.z, positionUnit)},
                      packTexCoord(texCoord.x), packTexCoord(texCoord.y), packColor(color), textureLayer, lighting, reflective, glossy,
                      cutout);
  }

  /**
   * @brief Round a coordinate to what a vertex's position holds (see make()).
   * @param value The coordinate, in blocks.
   * @param positionUnit How many position units make a block.
   * @return The coordinate in position units.
   */
  static int16_t packPosition(float value, float positionUnit) {
    return static_cast<int16_t>(std::clamp(roundHalfAway(value * positionUnit), -32767, 32767));
  }

  /**
   * @brief Round a texture coordinate to what a vertex holds (see make()).
   * @param value The coordinate, in tiles.
   * @return The coordinate in eighths of a tile, from 0 to 127.
   */
  static uint16_t packTexCoord(float value) {
    return static_cast<uint16_t>(std::clamp(roundHalfAway(value * 8.0f), 0, 127));
  }

  /**
   * @brief Turn a color into what a vertex holds (see make()).
   * @param color The color, in linear RGB from 0 to 1.
   * @return Its red, green and blue, each as its square root in a byte.
   */
  static std::array<uint8_t, 3> packColor(glm::vec3 const &color) {
    auto toColor = [](float value) {
      return static_cast<uint8_t>(roundHalfAway(std::sqrt(glm::clamp(value, 0.0f, 1.0f)) * 255.0f));
    };
    return {toColor(color.r), toColor(color.g), toColor(color.b)};
  }

  /**
   * @brief Make a vertex from values that are already rounded to what it holds: for a mesher that makes the four vertices of a quad, whose
   * colors, lighting and most coordinates are shared, and so rounds each only once. make() is this after the rounding.
   * @param position The position, in position units (see packPosition()).
   * @param texU The first texture coordinate (see packTexCoord()).
   * @param texV The second texture coordinate.
   * @param color The color (see packColor()).
   * @param textureLayer The layer of the material's texture array to sample, up to 127.
   * @param lighting The packed normal and occlusion (see packLighting()).
   * @param reflective Whether the surface mirrors the sky (water).
   * @param glossy Whether the surface has a sheen of the sky (ice).
   * @param cutout Whether the pixels of the tile that are under half opaque are left out (a plant).
   * @return The vertex.
   */
  static Vertex fromPacked(std::array<int16_t, 3> const &position, uint16_t texU, uint16_t texV, std::array<uint8_t, 3> const &color,
                           uint32_t textureLayer, std::array<int8_t, 4> const &lighting, bool reflective, bool glossy, bool cutout) {
    Vertex vertex;
    vertex.position = position;
    vertex.texCoord = static_cast<uint16_t>(texU | (texV << 7) | (reflective ? REFLECTIVE_BIT : 0) | (glossy ? GLOSSY_BIT : 0));
    vertex.lighting = lighting;
    vertex.colorLayer = {color[0], color[1], color[2], static_cast<uint8_t>(std::min(textureLayer, 127u) | (cutout ? CUTOUT_LAYER_BIT : 0))};
    return vertex;
  }

  /**
   * @brief Describe how the vertex buffer is laid out for the pipeline's vertex input state.
   * @return The binding description.
   */
  static vk::VertexInputBindingDescription getBindingDescription() {
    return {.binding = 0, .stride = sizeof(Vertex), .inputRate = vk::VertexInputRate::eVertex};
  }

  /**
   * @brief Describe the vertex attributes for the pipeline's vertex input state: the position (with the texture
   * coordinates in its fourth number) at location 0, the color and layer at 1 and the lighting at 4 (locations 5 to 8 are
   * the draw's model matrix).
   * @return The attribute descriptions.
   */
  static std::array<vk::VertexInputAttributeDescription, 3> getAttributeDescriptions() {
    return {{{.location = 0,
              .binding = 0,
              .format = vk::Format::eR16G16B16A16Sint,
              .offset = offsetof(Vertex, position)},
             {.location = 1,
              .binding = 0,
              .format = vk::Format::eR8G8B8A8Unorm,
              .offset = offsetof(Vertex, colorLayer)},
             {.location = 4,
              .binding = 0,
              .format = vk::Format::eR8G8B8A8Snorm,
              .offset = offsetof(Vertex, lighting)}}};
  }

  bool operator==(Vertex const &other) const = default;
};
static_assert(sizeof(Vertex) == 16, "the vertex input state and the shaders expect 16-byte vertices");

/**
 * @brief CPU-side mesh geometry, as produced by a model loader or a mesher.
 */
struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  /**
   * @brief How many position units make a block: the vertices' positions are whole numbers of 1 / positionUnit blocks,
   * from about -32000 to 32000. Chunk meshes use 1 (all their corners are whole blocks); a mesh with fine detail or a
   * long reach needs a larger unit for the first and a smaller one for the second.
   */
  float positionUnit = 1.0f;
};

/**
 * @brief The six directions a block's face can look, in the order a chunk's opaque mesh keeps its faces: all the faces of
 * one direction are one run of the mesh's indices. The order nests the axes (+X, +Y, +Z, -Z, -Y, -X), so that the three
 * directions a viewer can see, one along each axis, are two runs of indices on the average rather than three.
 */
enum FaceDirection : int {
  FACE_POS_X = 0,
  FACE_POS_Y = 1,
  FACE_POS_Z = 2,
  FACE_NEG_Z = 3,
  FACE_NEG_Y = 4,
  FACE_NEG_X = 5,
};

/** @brief How many face directions there are. */
constexpr int FACE_DIRECTION_COUNT = 6;

/** @brief A set of face directions: bit i is FaceDirection i. */
constexpr uint8_t ALL_FACE_DIRECTIONS = 0x3F;

/** @brief How many indices each face direction's run has, in FaceDirection order (see MeshRange::faceGroups). */
using FaceGroups = std::array<uint16_t, FACE_DIRECTION_COUNT>;

class MeshPool;

/**
 * @brief Where a mesh is in its pool, as plain data: everything a draw needs, copied around without touching
 * the Mesh (and without reference counting).
 *
 * It stays valid while the Mesh it came from exists, and for the few frames the pool keeps a destroyed mesh's
 * memory afterwards (see MeshPool), so a frame that was built with it can still be drawn.
 */
struct MeshRange {
  /** @brief Which page of the pool the mesh is in. */
  uint32_t page = 0;
  /** @brief The index of the mesh's first vertex in the page; the draw's vertex offset. */
  int32_t vertexOffset = 0;
  /** @brief The index of the mesh's first index in the page. */
  uint32_t firstIndex = 0;
  /** @brief How many indices to draw; zero means there is no mesh. */
  uint32_t indexCount = 0;
  /**
   * @brief What the mesh's stored positions are multiplied by to get blocks (1 / MeshData::positionUnit). The renderer
   * folds it into the draw's model matrix.
   */
  float scale = 1.0f;
  /**
   * @brief For a mesh whose triangles are grouped by the direction their faces look (a chunk's opaque mesh): how many
   * indices each direction has, in FaceDirection order, one group after the other from the first index. A draw can then
   * leave out the groups that look away from the viewer. All zero: the mesh is not grouped, and is always drawn whole.
   */
  FaceGroups faceGroups{};
  /** @brief How many vertices the mesh has (an acceleration structure is built from them). */
  uint32_t vertexCount = 0;
  /** @brief A number no other mesh that has existed in the pool has had: where the mesh's memory is is reused by another mesh later, this is not. */
  uint32_t serial = 0;
};

/**
 * @brief A mesh on the GPU: a range of vertices and a range of indices inside a MeshPool page.
 *
 * Owns its ranges and gives them back to the pool when destroyed (a few frames later, so a frame the GPU is
 * still drawing can't have them overwritten), so it can be shared (shared_ptr) between whatever holds it
 * without any lookup table. It must not outlive the pool it was created in.
 */
class Mesh {
public:
  /**
   * @brief Copy vertices and indices into the pool's GPU buffers (waiting for the copy to finish).
   * @param pool The pool to create the mesh in.
   * @param vertices The vertices.
   * @param indices The triangle-list indices into the vertices (0 is this mesh's first vertex).
   * @param positionUnit How many position units make a block (see MeshData::positionUnit).
   */
  Mesh(MeshPool &pool, std::span<Vertex const> vertices, std::span<uint32_t const> indices, float positionUnit = 1.0f);

  /**
   * @brief Copy the geometry in a MeshData into the pool's GPU buffers.
   * @param pool The pool to create the mesh in.
   * @param data The mesh geometry.
   */
  Mesh(MeshPool &pool, MeshData const &data) : Mesh(pool, data.vertices, data.indices, data.positionUnit) {}

  ~Mesh();

  Mesh(Mesh const &) = delete;
  Mesh &operator=(Mesh const &) = delete;

  /**
   * @brief Get which page of the pool the mesh is in (see MeshPool::getVertexBuffer()).
   * @return The page index.
   */
  uint32_t getPage() const { return page; }

  /**
   * @brief Get where the mesh's vertices start in its page's vertex buffer.
   * @return The index of the first vertex; add it to every index when drawing (the draw's vertex offset).
   */
  uint32_t getFirstVertex() const { return firstVertex; }

  /**
   * @brief Get where the mesh's indices start in its page's index buffer.
   * @return The index of the first index.
   */
  uint32_t getFirstIndex() const { return firstIndex; }

  /**
   * @brief Get the number of indices to draw.
   * @return The index count.
   */
  uint32_t getIndexCount() const { return indexCount; }

  /**
   * @brief Get the number of vertices.
   * @return The vertex count.
   */
  uint32_t getVertexCount() const { return vertexCount; }

  /**
   * @brief Get where the mesh is, as plain data for a draw item.
   * @return The range.
   */
  MeshRange getRange() const {
    return {page, static_cast<int32_t>(firstVertex), firstIndex, indexCount, 1.0f / positionUnit, {}, vertexCount, serial};
  }

private:
  MeshPool &pool;
  uint32_t page = 0;
  uint32_t firstVertex = 0;
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
  uint32_t vertexCount = 0;
  uint32_t serial = 0;
  float positionUnit = 1.0f;
};
