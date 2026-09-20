#include "Engine/Mesh.hpp"

Mesh::Mesh(Device const &device, std::span<Vertex const> vertices, std::span<uint32_t const> indices)
    : vertexBuffer(Buffer::createDeviceLocal(device, vertices, vk::BufferUsageFlagBits::eVertexBuffer)),
      indexBuffer(Buffer::createDeviceLocal(device, indices, vk::BufferUsageFlagBits::eIndexBuffer)),
      indexCount(static_cast<uint32_t>(indices.size())) {}
