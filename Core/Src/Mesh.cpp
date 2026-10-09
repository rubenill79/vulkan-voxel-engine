#include "Engine/Mesh.hpp"

#include "Engine/MeshPool.hpp"

Mesh::Mesh(MeshPool &pool, std::span<Vertex const> vertices, std::span<uint32_t const> indices, float positionUnit)
    : pool(pool), indexCount(static_cast<uint32_t>(indices.size())),
      vertexCount(static_cast<uint32_t>(vertices.size())), positionUnit(positionUnit) {
  MeshPool::Allocation allocation = pool.create(vertices, indices);
  page = allocation.page;
  firstVertex = allocation.firstVertex;
  firstIndex = allocation.firstIndex;
  serial = pool.nextSerial++;
}

Mesh::~Mesh() {
  pool.destroy({page, firstVertex, firstIndex}, vertexCount, indexCount);
}
