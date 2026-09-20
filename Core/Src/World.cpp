#include "Engine/World.hpp"

#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/ChunkMesher.hpp"

void World::setChunk(glm::ivec3 const &coord, Chunk chunk) {
  MeshData meshData = meshChunk(chunk, blockTypes);

  std::shared_ptr<Mesh const> mesh;
  if (!meshData.indices.empty()) {
    mesh = std::make_shared<Mesh const>(device, meshData);
  }
  chunks.insert_or_assign(coord, ChunkEntry{std::move(chunk), std::move(mesh)});
}

Chunk const *World::getChunk(glm::ivec3 const &coord) const {
  auto it = chunks.find(coord);
  return it != chunks.end() ? &it->second.chunk : nullptr;
}

void World::appendDrawItems(std::vector<DrawItem> &drawList) const {
  if (!material) {
    return;
  }
  for (auto const &[coord, entry] : chunks) {
    if (!entry.mesh) {
      continue;
    }
    glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(coord * CHUNK_SIZE));
    drawList.push_back(DrawItem{entry.mesh, material, model});
  }
}
