#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

/**
 * @brief A single mesh vertex.
 */
struct Vertex {
  glm::vec3 pos;
  glm::vec3 color;
  glm::vec2 texCoord;
  /** @brief Which layer of the material's texture array to sample; 0 for an ordinary single-layer texture. */
  uint32_t textureLayer = 0;

  /**
   * @brief Describe how the vertex buffer is laid out for the pipeline's vertex input state.
   * @return The binding description.
   */
  static vk::VertexInputBindingDescription getBindingDescription() {
    return {.binding = 0, .stride = sizeof(Vertex), .inputRate = vk::VertexInputRate::eVertex};
  }

  /**
   * @brief Describe the vertex attributes for the pipeline's vertex input state.
   * @return The attribute descriptions.
   */
  static std::array<vk::VertexInputAttributeDescription, 4> getAttributeDescriptions() {
    return {{{.location = 0,
              .binding = 0,
              .format = vk::Format::eR32G32B32Sfloat,
              .offset = offsetof(Vertex, pos)},
             {.location = 1,
              .binding = 0,
              .format = vk::Format::eR32G32B32Sfloat,
              .offset = offsetof(Vertex, color)},
             {.location = 2,
              .binding = 0,
              .format = vk::Format::eR32G32Sfloat,
              .offset = offsetof(Vertex, texCoord)},
             {.location = 3,
              .binding = 0,
              .format = vk::Format::eR32Uint,
              .offset = offsetof(Vertex, textureLayer)}}};
  }

  bool operator==(const Vertex &other) const {
    return pos == other.pos && color == other.color && texCoord == other.texCoord &&
           textureLayer == other.textureLayer;
  }
};

/**
 * @brief CPU-side mesh geometry, as produced by a model loader or a mesher.
 */
struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
};

class MeshPool;

/**
 * @brief A mesh on the GPU: a range of vertices and a range of indices inside a MeshPool page.
 *
 * Owns its ranges and gives them back to the pool when destroyed, so it can be shared (shared_ptr)
 * between whatever draws it and the renderer's in-flight frames without any lookup table. It must not
 * outlive the pool it was created in.
 */
class Mesh {
public:
  /**
   * @brief Copy vertices and indices into the pool's GPU buffers (waiting for the copy to finish).
   * @param pool The pool to create the mesh in.
   * @param vertices The vertices.
   * @param indices The triangle-list indices into the vertices (0 is this mesh's first vertex).
   */
  Mesh(MeshPool &pool, std::span<Vertex const> vertices, std::span<uint32_t const> indices);

  /**
   * @brief Copy the geometry in a MeshData into the pool's GPU buffers.
   * @param pool The pool to create the mesh in.
   * @param data The mesh geometry.
   */
  Mesh(MeshPool &pool, MeshData const &data) : Mesh(pool, data.vertices, data.indices) {}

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

private:
  MeshPool &pool;
  uint32_t page = 0;
  uint32_t firstVertex = 0;
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
  uint32_t vertexCount = 0;
};
