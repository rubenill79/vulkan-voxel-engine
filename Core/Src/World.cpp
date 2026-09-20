#include "Engine/World.hpp"

#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/ChunkMesher.hpp"

namespace {

// The lowest layer of chunks (chunk z == 0) rests on solid ground: nothing under the world is ever
// visible, so faces pointing down at it are never worth meshing. The mesher gets this full chunk as
// the missing -Z neighbour of that layer.
constexpr int FLOOR_CHUNK_Z = 0;
constexpr std::size_t NEGATIVE_Z_NEIGHBOUR = 5; // index into CHUNK_NEIGHBOUR_OFFSETS / ChunkNeighbours
constexpr BlockId BEDROCK = 1;                  // any block that isn't BLOCK_AIR

Chunk const &bedrockChunk() {
  static Chunk const chunk = [] {
    Chunk solid;
    solid.fill(BEDROCK);
    return solid;
  }();
  return chunk;
}

} // namespace

void World::setChunk(glm::ivec3 const &coord, Chunk chunk) {
  auto it = chunks.find(coord);
  if (it == chunks.end()) {
    chunks.emplace(coord, ChunkEntry{std::move(chunk)});
  } else {
    // Keep the old mesh, so the chunk doesn't vanish while it waits to be rebuilt.
    it->second.chunk = std::move(chunk);
  }

  // The neighbours' border faces depend on this chunk's blocks, so they need rebuilding too.
  markDirty(coord);
  for (glm::ivec3 const &offset : CHUNK_NEIGHBOUR_OFFSETS) {
    markDirty(coord + offset);
  }
}

void World::markDirty(glm::ivec3 const &coord) {
  auto it = chunks.find(coord);
  if (it != chunks.end() && !it->second.dirty) {
    it->second.dirty = true;
    dirtyQueue.push_back(coord);
  }
}

void World::update(std::size_t maxChunksToMesh) {
  std::size_t meshed = 0;
  while (meshed < maxChunksToMesh && !dirtyQueue.empty()) {
    glm::ivec3 coord = dirtyQueue.front();
    dirtyQueue.pop_front();

    auto it = chunks.find(coord);
    if (it == chunks.end() || !it->second.dirty) {
      continue;
    }
    it->second.dirty = false;
    rebuildMesh(coord, it->second);
    ++meshed;
  }
}

void World::rebuildMesh(glm::ivec3 const &coord, ChunkEntry &entry) {
  ChunkNeighbours neighbours{};
  for (std::size_t i = 0; i < neighbours.size(); ++i) {
    neighbours[i] = getChunk(coord + CHUNK_NEIGHBOUR_OFFSETS[i]);
  }
  if (coord.z == FLOOR_CHUNK_Z && !neighbours[NEGATIVE_Z_NEIGHBOUR]) {
    neighbours[NEGATIVE_Z_NEIGHBOUR] = &bedrockChunk();
  }

  MeshData meshData = meshChunk(entry.chunk, blockTypes, neighbours);
  std::shared_ptr<Mesh const> mesh;
  if (!meshData.indices.empty()) {
    mesh = std::make_shared<Mesh const>(meshPool, meshData);
  }

  setMesh(coord, entry, std::move(mesh));
}

void World::setMesh(glm::ivec3 const &coord, ChunkEntry &entry, std::shared_ptr<Mesh const> mesh) {
  if (entry.renderable != NO_RENDERABLE) {
    Mesh const &old = *renderables[entry.renderable].mesh;
    --meshCount;
    meshVertices -= old.getVertexCount();
    meshIndices -= old.getIndexCount();

    if (!mesh) {
      // Remove it by moving the last renderable into its place, and tell that renderable's chunk.
      uint32_t index = entry.renderable;
      entry.renderable = NO_RENDERABLE;
      if (index != renderables.size() - 1) {
        renderables[index] = std::move(renderables.back());
        chunks.find(renderables[index].coord)->second.renderable = index;
      }
      renderables.pop_back();
      return;
    }
    renderables[entry.renderable].mesh = std::move(mesh);
  } else if (mesh) {
    entry.renderable = static_cast<uint32_t>(renderables.size());
    renderables.push_back(Renderable{coord, glm::vec3(coord * CHUNK_SIZE), std::move(mesh)});
  } else {
    return;
  }

  Mesh const &added = *renderables[entry.renderable].mesh;
  ++meshCount;
  meshVertices += added.getVertexCount();
  meshIndices += added.getIndexCount();
}

WorldStats World::getStats() const {
  return WorldStats{.chunks = chunks.size(),
                    .meshedChunks = meshCount,
                    .pendingChunks = dirtyQueue.size(),
                    .vertices = meshVertices,
                    .indices = meshIndices,
                    .meshBytes = meshVertices * sizeof(Vertex) + meshIndices * sizeof(uint32_t)};
}

Chunk const *World::getChunk(glm::ivec3 const &coord) const {
  auto it = chunks.find(coord);
  return it != chunks.end() ? &it->second.chunk : nullptr;
}

std::size_t World::appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *frustum) const {
  if (!material) {
    return 0;
  }
  drawList.reserve(drawList.size() + renderables.size());

  std::size_t appended = 0;
  glm::vec3 const chunkSize(CHUNK_SIZE);
  for (Renderable const &renderable : renderables) {
    if (frustum && !frustum->intersectsBox(renderable.origin, renderable.origin + chunkSize)) {
      continue;
    }
    // A translation by the chunk's origin, built directly rather than through glm::translate.
    glm::mat4 model(1.0f);
    model[3] = glm::vec4(renderable.origin, 1.0f);
    drawList.push_back(DrawItem{renderable.mesh, material, model});
    ++appended;
  }
  return appended;
}
