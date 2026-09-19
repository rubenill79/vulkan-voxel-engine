module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

export module Engine.Mesh;

import Engine.Buffer;
import Engine.Device;

/**
 * @brief A single mesh vertex.
 */
export struct Vertex {
  glm::vec3 pos;
  glm::vec3 color;
  glm::vec2 texCoord;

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
  static std::array<vk::VertexInputAttributeDescription, 3> getAttributeDescriptions() {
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
              .offset = offsetof(Vertex, texCoord)}}};
  }

  bool operator==(const Vertex &other) const {
    return pos == other.pos && color == other.color && texCoord == other.texCoord;
  }
};

/**
 * @brief CPU-side mesh geometry, as produced by a model loader or a mesher.
 */
export struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
};

/**
 * @brief A mesh's vertex and index buffers on the GPU.
 *
 * Owns its buffers, so it can be shared (shared_ptr) between whatever draws it and the renderer's
 * in-flight frames without any lookup table.
 */
export class Mesh {
public:
  /**
   * @brief Upload vertices and indices to device-local buffers.
   * @param device The device to create the buffers on.
   * @param vertices The vertices.
   * @param indices The triangle-list indices into the vertices.
   */
  Mesh(Device const &device, std::span<Vertex const> vertices, std::span<uint32_t const> indices);

  /**
   * @brief Upload the geometry in a MeshData to device-local buffers.
   * @param device The device to create the buffers on.
   * @param data The mesh geometry.
   */
  Mesh(Device const &device, MeshData const &data) : Mesh(device, data.vertices, data.indices) {}

  /**
   * @brief Get the vertex buffer.
   * @return The vertex buffer.
   */
  Buffer const &getVertexBuffer() const { return vertexBuffer; }

  /**
   * @brief Get the index buffer (32-bit indices).
   * @return The index buffer.
   */
  Buffer const &getIndexBuffer() const { return indexBuffer; }

  /**
   * @brief Get the number of indices to draw.
   * @return The index count.
   */
  uint32_t getIndexCount() const { return indexCount; }

private:
  Buffer vertexBuffer;
  Buffer indexBuffer;
  uint32_t indexCount = 0;
};

Mesh::Mesh(Device const &device, std::span<Vertex const> vertices, std::span<uint32_t const> indices)
    : vertexBuffer(Buffer::createDeviceLocal(device, vertices, vk::BufferUsageFlagBits::eVertexBuffer)),
      indexBuffer(Buffer::createDeviceLocal(device, indices, vk::BufferUsageFlagBits::eIndexBuffer)),
      indexCount(static_cast<uint32_t>(indices.size())) {}
