#include "Engine/World.hpp"

#include <algorithm>
#include <limits>
#include <memory>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/ChunkMesher.hpp"

namespace {

// The lowest layer of chunks (chunk z == 0) rests on solid ground: nothing under the world is ever
// visible, so faces pointing down at it are never worth meshing, and the ground shades the blocks
// above it. The mesher gets this full chunk in place of every missing chunk below that layer.
constexpr int FLOOR_CHUNK_Z = 0;
constexpr BlockId BEDROCK = 1; // any block that isn't BLOCK_AIR

Chunk const &bedrockChunk() {
  static Chunk const chunk = [] {
    Chunk solid;
    solid.fill(BEDROCK);
    return solid;
  }();
  return chunk;
}

} // namespace

namespace {

unsigned chooseWorkerThreads(unsigned requested) {
  if (requested > 0) {
    return requested;
  }
  // Leave a couple of cores for the main thread and the driver.
  unsigned cores = std::thread::hardware_concurrency();
  return std::clamp(cores > 2 ? cores - 2 : 1u, 1u, 8u);
}

} // namespace

World::World(MeshPool &meshPool, unsigned workerThreads)
    : meshPool(meshPool), maxInFlight(std::max(16u, chooseWorkerThreads(workerThreads) * 8u)),
      workers(chooseWorkerThreads(workerThreads)) {}

void World::setChunk(glm::ivec3 const &coord, Chunk chunk) {
  auto it = chunks.find(coord);
  if (it == chunks.end()) {
    chunks.emplace(coord, ChunkEntry{std::move(chunk)});
    addToBounds(coord);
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

void World::addToBounds(glm::ivec3 const &coord) {
  minChunk = glm::min(minChunk, coord);
  maxChunk = glm::max(maxChunk, coord);
}

std::optional<std::pair<glm::vec3, glm::vec3>> World::getBounds() const {
  if (chunks.empty()) {
    return std::nullopt;
  }
  return std::make_pair(glm::vec3(minChunk * CHUNK_SIZE), glm::vec3((maxChunk + 1) * CHUNK_SIZE));
}

void World::setEntryState(ChunkEntry &entry, bool dirty, bool meshing) {
  bool wasPending = entry.dirty || entry.meshing;
  entry.dirty = dirty;
  entry.meshing = meshing;
  bool isPending = dirty || meshing;
  if (isPending && !wasPending) {
    ++pendingCount;
  } else if (!isPending && wasPending) {
    --pendingCount;
  }
}

void World::markDirty(glm::ivec3 const &coord, bool urgent) {
  auto it = chunks.find(coord);
  if (it == chunks.end()) {
    return;
  }
  ChunkEntry &entry = it->second;
  ++entry.version;
  bool wasDirty = entry.dirty;
  setEntryState(entry, true, entry.meshing);
  if (urgent) {
    // Also when it is already waiting in the ordinary queue: whichever entry comes up first meshes it.
    urgentQueue.push_back(coord);
  } else if (!wasDirty) {
    dirtyQueue.push_back(coord);
  }
}

void World::update(std::size_t maxChunksToApply) {
  // Take the meshes the workers have finished, and apply a few of them.
  {
    std::lock_guard lock(resultsMutex);
    for (MeshResult &result : finished) {
      ready.push_back(std::move(result));
    }
    finished.clear();
  }
  std::size_t applied = 0;
  while (!ready.empty() && applied < maxChunksToApply) {
    MeshResult result = std::move(ready.front());
    ready.pop_front();
    --inFlight;
    applyMeshResult(result);
    ++applied;
  }

  // Start meshing more chunks: edited ones first, keeping the workers busy but not far ahead of the main thread.
  for (std::deque<glm::ivec3> *queue : {&urgentQueue, &dirtyQueue}) {
    std::size_t entries = queue->size(); // look at each queued chunk at most once per call
    while (entries-- > 0 && inFlight < maxInFlight) {
      glm::ivec3 coord = queue->front();
      queue->pop_front();

      auto it = chunks.find(coord);
      if (it == chunks.end() || !it->second.dirty) {
        continue;
      }
      if (it->second.meshing) {
        // Its previous mesh is still being built; try again once that one is done.
        queue->push_back(coord);
        continue;
      }
      dispatchMeshing(coord, it->second);
    }
  }
}

BlockId World::getBlock(glm::ivec3 const &position) const {
  Chunk const *chunk = getChunk(chunkCoordOf(position));
  return chunk ? chunk->getBlock(localCoordOf(position)) : BLOCK_AIR;
}

bool World::setBlock(glm::ivec3 const &position, BlockId id) {
  glm::ivec3 coord = chunkCoordOf(position);
  glm::ivec3 local = position - coord * CHUNK_SIZE;

  auto it = chunks.find(coord);
  if (it == chunks.end()) {
    if (id == BLOCK_AIR) {
      return false;
    }
    it = chunks.emplace(coord, ChunkEntry{}).first;
    addToBounds(coord);
  }
  if (it->second.chunk.getBlock(local) == id) {
    return false;
  }
  it->second.chunk.setBlock(local, id);

  // The chunk's own mesh changes. So do the neighbours' whose blocks touch this one, even diagonally (their
  // faces' ambient occlusion depends on it): those the block borders on.
  markDirty(coord, true);
  for (glm::ivec3 const &offset : CHUNK_NEIGHBOUR_OFFSETS) {
    bool touches = true;
    for (int axis = 0; axis < 3; ++axis) {
      int edge = offset[axis] < 0 ? 0 : CHUNK_SIZE - 1;
      touches = touches && (offset[axis] == 0 || local[axis] == edge);
    }
    if (touches) {
      markDirty(coord + offset, true);
    }
  }
  return true;
}

std::optional<BlockHit> World::raycast(Ray const &ray, float maxDistance, bool hitFluids) const {
  // Amanatides & Woo: step from cell to cell along the ray, always crossing the nearest cell boundary.
  constexpr float INFINITE = std::numeric_limits<float>::infinity();
  glm::ivec3 cell(glm::floor(ray.origin));
  glm::ivec3 step(0);
  glm::vec3 nextBoundary(INFINITE); // distance along the ray to the next boundary crossing on each axis
  glm::vec3 boundaryGap(INFINITE);  // distance along the ray between two boundaries on each axis
  for (int axis = 0; axis < 3; ++axis) {
    float direction = ray.direction[axis];
    if (direction > 0.0f) {
      step[axis] = 1;
      boundaryGap[axis] = 1.0f / direction;
      nextBoundary[axis] = (static_cast<float>(cell[axis] + 1) - ray.origin[axis]) / direction;
    } else if (direction < 0.0f) {
      step[axis] = -1;
      boundaryGap[axis] = -1.0f / direction;
      nextBoundary[axis] = (ray.origin[axis] - static_cast<float>(cell[axis])) / -direction;
    }
  }

  // Most steps stay inside one chunk, so remember the last one looked up.
  glm::ivec3 cachedCoord(std::numeric_limits<int>::max());
  Chunk const *cachedChunk = nullptr;
  auto blockAt = [&](glm::ivec3 const &position) {
    glm::ivec3 coord = chunkCoordOf(position);
    if (coord != cachedCoord) {
      cachedCoord = coord;
      cachedChunk = getChunk(coord);
    }
    BlockId id = cachedChunk ? cachedChunk->getBlock(position - coord * CHUNK_SIZE) : BLOCK_AIR;
    return !hitFluids && isFluid(id) ? BLOCK_AIR : id;
  };

  glm::ivec3 normal(0);
  float distance = 0.0f;
  while (true) {
    BlockId id = blockAt(cell);
    if (id != BLOCK_AIR) {
      return BlockHit{cell, normal, id, distance};
    }

    int axis = nextBoundary.x < nextBoundary.y ? (nextBoundary.x < nextBoundary.z ? 0 : 2)
                                               : (nextBoundary.y < nextBoundary.z ? 1 : 2);
    if (nextBoundary[axis] > maxDistance) {
      return std::nullopt;
    }
    distance = nextBoundary[axis];
    cell[axis] += step[axis];
    nextBoundary[axis] += boundaryGap[axis];
    normal = glm::ivec3(0);
    normal[axis] = -step[axis];
  }
}

void World::dispatchMeshing(glm::ivec3 const &coord, ChunkEntry &entry) {
  ChunkNeighbours neighbours{};
  for (glm::ivec3 const &offset : CHUNK_NEIGHBOUR_OFFSETS) {
    Chunk const *neighbour = getChunk(coord + offset);
    if (!neighbour && coord.z == FLOOR_CHUNK_Z && offset.z < 0) {
      neighbour = &bedrockChunk();
    }
    neighbours[chunkNeighbourIndex(offset)] = neighbour;
  }

  // The worker gets its own copy of everything it reads, so the chunk (and its neighbours) can keep changing.
  setEntryState(entry, false, true);
  ++inFlight;
  workers.submit([this, coord, version = entry.version, blocks = PaddedBlocks(entry.chunk, neighbours),
                  types = blockTypes] {
    ChunkMeshes meshes = meshPadded(blocks, *types);
    std::lock_guard lock(resultsMutex);
    finished.push_back(MeshResult{coord, version, std::move(meshes)});
  });
}

void World::applyMeshResult(MeshResult &result) {
  auto it = chunks.find(result.coord);
  if (it == chunks.end()) {
    return;
  }
  ChunkEntry &entry = it->second;
  setEntryState(entry, entry.dirty, false);
  if (entry.version != result.version) {
    // The chunk changed while it was being meshed. It is dirty again and queued, so a new mesh is coming.
    return;
  }

  // Creating a mesh copies its data into the staging buffer; the GPU copy is recorded with the next frame.
  std::shared_ptr<Mesh const> opaque;
  if (!result.meshes.opaque.indices.empty()) {
    opaque = std::make_shared<Mesh const>(meshPool, result.meshes.opaque);
  }
  std::shared_ptr<Mesh const> translucent;
  if (!result.meshes.translucent.indices.empty()) {
    translucent = std::make_shared<Mesh const>(meshPool, result.meshes.translucent);
  }
  setMeshes(result.coord, entry, std::move(opaque), std::move(translucent));
}

void World::setMeshes(glm::ivec3 const &coord, ChunkEntry &entry, std::shared_ptr<Mesh const> opaque,
                      std::shared_ptr<Mesh const> translucent) {
  auto count = [this](Renderable const &renderable, bool add) {
    for (std::shared_ptr<Mesh const> const &mesh : {renderable.mesh, renderable.translucentMesh}) {
      if (mesh) {
        std::size_t vertices = mesh->getVertexCount();
        std::size_t indices = mesh->getIndexCount();
        meshVertices = add ? meshVertices + vertices : meshVertices - vertices;
        meshIndices = add ? meshIndices + indices : meshIndices - indices;
      }
    }
  };

  if (entry.renderable != NO_RENDERABLE) {
    count(renderables[entry.renderable], false);

    if (!opaque && !translucent) {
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
    renderables[entry.renderable].mesh = std::move(opaque);
    renderables[entry.renderable].translucentMesh = std::move(translucent);
  } else if (opaque || translucent) {
    entry.renderable = static_cast<uint32_t>(renderables.size());
    renderables.push_back(Renderable{coord, glm::vec3(coord * CHUNK_SIZE), std::move(opaque), std::move(translucent)});
  } else {
    return;
  }

  count(renderables[entry.renderable], true);
}

WorldStats World::getStats() const {
  return WorldStats{.chunks = chunks.size(),
                    .meshedChunks = renderables.size(),
                    .pendingChunks = pendingCount,
                    .meshesInFlight = inFlight,
                    .vertices = meshVertices,
                    .indices = meshIndices,
                    .meshBytes = meshVertices * sizeof(Vertex) + meshIndices * sizeof(uint32_t)};
}

Chunk const *World::getChunk(glm::ivec3 const &coord) const {
  auto it = chunks.find(coord);
  return it != chunks.end() ? &it->second.chunk : nullptr;
}

ChunkDrawCounts World::appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *cameraFrustum,
                                       Frustum const *sunFrustum) const {
  if (!material) {
    return {};
  }
  drawList.reserve(drawList.size() + renderables.size());

  ChunkDrawCounts counts;
  glm::vec3 const chunkSize(CHUNK_SIZE);
  for (Renderable const &renderable : renderables) {
    glm::vec3 boxMax = renderable.origin + chunkSize;
    bool seen = !cameraFrustum || cameraFrustum->intersectsBox(renderable.origin, boxMax);
    bool casts = sunFrustum && sunFrustum->intersectsBox(renderable.origin, boxMax);
    if (!seen && !casts) {
      continue;
    }
    // A translation by the chunk's origin, built directly rather than through glm::translate.
    glm::mat4 model(1.0f);
    model[3] = glm::vec4(renderable.origin, 1.0f);
    if (renderable.mesh) {
      drawList.push_back(DrawItem{renderable.mesh, material, model,
                                  static_cast<uint8_t>((seen ? DRAW_MAIN : 0) | (casts ? DRAW_SHADOW : 0))});
      counts.shadowCasters += casts;
    }
    // Water and glass are seen, but cast no shadow.
    if (renderable.translucentMesh && seen) {
      drawList.push_back(DrawItem{renderable.translucentMesh, material, model, DRAW_TRANSLUCENT});
    }
    counts.seen += seen;
  }
  return counts;
}
