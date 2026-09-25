#include "Engine/World.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/ChunkCodec.hpp"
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

World::World(MeshPool &meshPool, ThreadPool &workers)
    : meshPool(meshPool), maxInFlight(std::max(16u, workers.getThreadCount() * 8u)), workers(workers) {}

void World::setChunk(glm::ivec3 const &coord, Chunk chunk, bool modified) {
  insertChunk(coord, std::move(chunk), modified);
}

void World::insertChunk(glm::ivec3 const &coord, Chunk chunk, bool modified) {
  auto it = chunks.find(coord);
  if (it == chunks.end()) {
    it = chunks.emplace(coord, ChunkEntry{std::move(chunk)}).first;
  } else {
    // Keep the old mesh, so the chunk doesn't vanish while it waits to be rebuilt.
    it->second.chunk = std::move(chunk);
  }
  it->second.modified = modified;
  it->second.connectivity = ALL_FACES_CONNECTED;
  visibility.setChunk(coord, ALL_FACES_CONNECTED);
  seenMinZ = std::min(seenMinZ, coord.z);
  seenMaxZ = std::max(seenMaxZ, coord.z);

  // The neighbours' border faces depend on this chunk's blocks, so they need rebuilding too.
  markDirty(coord);
  for (glm::ivec3 const &offset : CHUNK_NEIGHBOUR_OFFSETS) {
    markDirty(coord + offset);
  }
}

void World::removeChunk(glm::ivec3 const &coord) {
  auto it = chunks.find(coord);
  if (it == chunks.end()) {
    return;
  }
  ChunkEntry &entry = it->second;
  if (entry.modified) {
    // The edits must outlive the chunk being unloaded.
    editedChunks[coord] = std::move(entry.chunk);
  }
  setMeshes(coord, entry, ChunkBounds{}, 0, nullptr, nullptr); // drops its meshes and its place in the draw order
  setEntryState(entry, false, false);
  chunks.erase(it);
  visibility.remove(coord);
}

void World::installColumn(glm::ivec2 const &column, int layers, std::vector<std::optional<Chunk>> generated) {
  // The range of layers includes any that were edited outside the generated terrain (e.g. a tower).
  int lowest = std::min(0, seenMinZ);
  int highest = std::max(layers - 1, seenMaxZ);
  for (int z = lowest; z <= highest; ++z) {
    glm::ivec3 coord{column.x, column.y, z};
    auto existing = chunks.find(coord);
    if (existing != chunks.end() && existing->second.modified) {
      continue; // an edit made before the terrain arrived wins
    }
    auto edited = editedChunks.find(coord);
    if (edited != editedChunks.end()) {
      Chunk chunk = std::move(edited->second);
      editedChunks.erase(edited);
      insertChunk(coord, std::move(chunk), true);
    } else if (z >= 0 && z < layers && static_cast<std::size_t>(z) < generated.size() && generated[static_cast<std::size_t>(z)]) {
      insertChunk(coord, std::move(*generated[static_cast<std::size_t>(z)]), false);
    }
  }
  loadedColumns.insert(column);

  // Where the column has no chunk there is open air, and above its terrain is the sky: the camera's line of sight
  // passes through both (see setCaveCulling()).
  if (visibility.getLayers() == layers) {
    for (int z = 0; z <= layers; ++z) {
      glm::ivec3 coord{column.x, column.y, z};
      if (z == layers || !chunks.contains(coord)) {
        visibility.setOpen(coord);
      }
    }
  }

  // Chunks next to this column may have been waiting for it (see neighbourColumnsLoaded()), even if it has no
  // chunks of its own.
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx != 0 || dy != 0) {
        for (int z = lowest; z <= highest; ++z) {
          markDirty({column.x + dx, column.y + dy, z});
        }
      }
    }
  }
}

void World::removeColumn(glm::ivec2 const &column) {
  for (int z = seenMinZ; z <= seenMaxZ; ++z) {
    removeChunk({column.x, column.y, z});
  }
  for (int z = 0; z <= visibility.getLayers(); ++z) {
    visibility.remove({column.x, column.y, z}); // also the open air that had no chunk
  }
  loadedColumns.erase(column);
}

void World::setVisibilityRange(int radius, int layers) {
  if (!visibility.configure(radius, layers)) {
    return;
  }
  // The grid was rebuilt empty: put back what the world holds.
  for (auto const &[coord, entry] : chunks) {
    visibility.setChunk(coord, entry.connectivity);
  }
  for (glm::ivec2 const &column : loadedColumns) {
    for (int z = 0; z <= layers; ++z) {
      glm::ivec3 coord{column.x, column.y, z};
      if (z == layers || !chunks.contains(coord)) {
        visibility.setOpen(coord);
      }
    }
  }
}

bool World::neighbourColumnsLoaded(glm::ivec3 const &coord) const {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (!loadedColumns.contains(glm::ivec2(coord.x + dx, coord.y + dy))) {
        return false;
      }
    }
  }
  return true;
}

std::optional<std::pair<glm::vec3, glm::vec3>> World::getBounds() const {
  if (renderables.empty()) {
    return std::nullopt;
  }
  if (boundsDirty) {
    glm::vec3 lowest(std::numeric_limits<float>::max());
    glm::vec3 highest(std::numeric_limits<float>::lowest());
    for (Renderable const &renderable : renderables) {
      lowest = glm::min(lowest, renderable.origin);
      highest = glm::max(highest, renderable.origin);
    }
    cachedBounds = {lowest, highest + glm::vec3(CHUNK_SIZE)};
    boundsDirty = false;
  }
  return cachedBounds;
}

void World::clear() {
  // Results that arrived but weren't applied are dropped; jobs still running will hand back a result of the old
  // epoch, which is dropped when it comes.
  {
    std::lock_guard lock(resultsMutex);
    inFlight -= finished.size();
    finished.clear();
  }
  inFlight -= ready.size();
  ready.clear();
  ++epoch;

  chunks.clear();
  renderables.clear();
  dirtyQueue.clear();
  urgentQueue.clear();
  pendingCount = 0;
  meshVertices = 0;
  meshIndices = 0;
  boundsDirty = true;
  seenMinZ = 0;
  seenMaxZ = 0;
  loadedColumns.clear();
  editedChunks.clear();
  visibility.clear();
}

void World::save(BinaryWriter &out) const {
  // The chunks that differ from what the generator makes: edited ones that are loaded, and edited ones that were
  // kept when their column was unloaded. Even an edit that emptied a chunk counts. In a fixed order, so that
  // saving the same world twice gives the same bytes.
  std::vector<std::pair<glm::ivec3, Chunk const *>> modified;
  for (auto const &[coord, entry] : chunks) {
    if (entry.modified) {
      modified.emplace_back(coord, &entry.chunk);
    }
  }
  for (auto const &[coord, chunk] : editedChunks) {
    modified.emplace_back(coord, &chunk);
  }
  std::ranges::sort(modified, [](auto const &a, auto const &b) {
    return std::tie(a.first.z, a.first.y, a.first.x) < std::tie(b.first.z, b.first.y, b.first.x);
  });

  out.writeU32(static_cast<uint32_t>(modified.size()));
  for (auto const &[coord, chunk] : modified) {
    out.writeI32(coord.x);
    out.writeI32(coord.y);
    out.writeI32(coord.z);
    writeChunkBlocks(out, *chunk);
  }
}

void World::load(BinaryReader &in) {
  // Decode everything before touching the world, so damaged data can't leave it half replaced.
  uint32_t count = in.readU32();
  std::vector<std::pair<glm::ivec3, Chunk>> loaded;
  loaded.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    glm::ivec3 coord;
    coord.x = in.readI32();
    coord.y = in.readI32();
    coord.z = in.readI32();
    loaded.emplace_back(coord, readChunkBlocks(in));
  }

  clear();
  for (auto &[coord, chunk] : loaded) {
    if (streaming) {
      // They show up as the columns they are in are installed.
      seenMinZ = std::min(seenMinZ, coord.z);
      seenMaxZ = std::max(seenMaxZ, coord.z);
      editedChunks.emplace(coord, std::move(chunk));
    } else {
      insertChunk(coord, std::move(chunk), true);
    }
  }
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
  entry.version = ++versionCounter;
  bool wasDirty = entry.dirty;
  setEntryState(entry, true, entry.meshing);
  if (urgent) {
    // Also when it is already waiting in the ordinary queue: whichever entry comes up first meshes it.
    urgentQueue.push_back(coord);
  } else if (!wasDirty) {
    dirtyQueue.push_back(coord);
  }
}

void World::update(std::size_t maxChunksToApply, float budgetMs) {
  using Clock = std::chrono::steady_clock;
  auto elapsedMs = [](Clock::time_point since) {
    return std::chrono::duration<float, std::milli>(Clock::now() - since).count();
  };

  // Take the meshes the workers have finished, and apply some of them.
  {
    std::lock_guard lock(resultsMutex);
    for (MeshResult &result : finished) {
      ready.push_back(std::move(result));
    }
    finished.clear();
  }
  auto applyStart = Clock::now();
  std::size_t applied = 0;
  // At least one is applied per call, whatever the budget, so that what is waiting always gets through.
  while (!ready.empty() && applied < maxChunksToApply && (applied == 0 || elapsedMs(applyStart) < budgetMs)) {
    MeshResult result = std::move(ready.front());
    ready.pop_front();
    --inFlight;
    applyMeshResult(result);
    ++applied;
  }

  // Start meshing more chunks: edited ones first, keeping the workers busy but not far ahead of the main thread.
  // Starting one copies the chunk and its neighbours' edges, which costs main thread time, so it has a budget too
  // (though a few are always started, to keep the workers fed).
  constexpr std::size_t MIN_STARTED = 4;
  auto dispatchStart = Clock::now();
  std::size_t started = 0;
  for (std::deque<glm::ivec3> *queue : {&urgentQueue, &dirtyQueue}) {
    std::size_t entries = queue->size(); // look at each queued chunk at most once per call
    while (entries-- > 0 && inFlight < maxInFlight &&
           (started < MIN_STARTED || elapsedMs(dispatchStart) < 0.5f * budgetMs)) {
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
      if (streaming && !neighbourColumnsLoaded(coord)) {
        // Wait for the columns around it. Not dirty any more, so it is queued again when one of them arrives.
        setEntryState(it->second, false, false);
        continue;
      }
      dispatchMeshing(coord, it->second);
      ++started;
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
  }
  if (it->second.chunk.getBlock(local) == id) {
    return false;
  }
  it->second.chunk.setBlock(local, id);
  it->second.modified = true;
  it->second.connectivity = ALL_FACES_CONNECTED; // until it is meshed again, it may have been opened up
  visibility.setChunk(coord, ALL_FACES_CONNECTED);
  seenMinZ = std::min(seenMinZ, coord.z);
  seenMaxZ = std::max(seenMaxZ, coord.z);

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
  entry.jobVersion = entry.version;
  setEntryState(entry, false, true);
  ++inFlight;
  workers.submit([this, coord, version = entry.version, epoch = epoch, blocks = PaddedBlocks(entry.chunk, neighbours),
                  types = blockTypes] {
    ChunkMeshes meshes = meshPadded(blocks, *types);
    std::lock_guard lock(resultsMutex);
    finished.push_back(MeshResult{coord, version, epoch, std::move(meshes)});
  }, JobPriority::Normal, "mesh chunk");
}

void World::applyMeshResult(MeshResult &result) {
  if (result.epoch != epoch) {
    return; // the world was cleared since: these chunks are gone, and any at the same place are new ones
  }
  auto it = chunks.find(result.coord);
  if (it == chunks.end()) {
    return;
  }
  ChunkEntry &entry = it->second;
  if (!entry.meshing || entry.jobVersion != result.version) {
    return; // it is for an earlier chunk at this place (that was removed and loaded again)
  }
  setEntryState(entry, entry.dirty, false);
  if (entry.version != result.version) {
    // The chunk changed while it was being meshed. It is dirty again and queued, so a new mesh is coming.
    return;
  }
  entry.connectivity = result.meshes.connectivity;
  visibility.setChunk(result.coord, entry.connectivity);

  // Creating a mesh copies its data into the staging buffer; the GPU copy is recorded with the next frame.
  std::shared_ptr<Mesh const> opaque;
  if (!result.meshes.opaque.indices.empty()) {
    opaque = std::make_shared<Mesh const>(meshPool, result.meshes.opaque);
  }
  std::shared_ptr<Mesh const> translucent;
  if (!result.meshes.translucent.indices.empty()) {
    translucent = std::make_shared<Mesh const>(meshPool, result.meshes.translucent);
  }
  setMeshes(result.coord, entry, result.meshes.bounds, result.meshes.waterLevels, std::move(opaque),
            std::move(translucent));
}

void World::setMeshes(glm::ivec3 const &coord, ChunkEntry &entry, ChunkBounds const &bounds, uint16_t waterLevels,
                      std::shared_ptr<Mesh const> opaque, std::shared_ptr<Mesh const> translucent) {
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
      boundsDirty = true;
      return;
    }
    Renderable &renderable = renderables[entry.renderable];
    renderable.meshRange = opaque ? opaque->getRange() : MeshRange{};
    renderable.translucentRange = translucent ? translucent->getRange() : MeshRange{};
    renderable.mesh = std::move(opaque);
    renderable.translucentMesh = std::move(translucent);
    renderable.bounds = bounds;
    renderable.waterLevels = waterLevels;
  } else if (opaque || translucent) {
    boundsDirty = true;
    entry.renderable = static_cast<uint32_t>(renderables.size());
    MeshRange opaqueRange = opaque ? opaque->getRange() : MeshRange{};
    MeshRange translucentRange = translucent ? translucent->getRange() : MeshRange{};
    renderables.push_back(Renderable{coord, glm::vec3(coord * CHUNK_SIZE), std::move(opaque), std::move(translucent),
                                     opaqueRange, translucentRange, bounds, waterLevels});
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
                    .loadedColumns = loadedColumns.size(),
                    .editedChunksKept = editedChunks.size(),
                    .vertices = meshVertices,
                    .indices = meshIndices,
                    .meshBytes = meshVertices * sizeof(Vertex) + meshIndices * sizeof(uint32_t)};
}

Chunk const *World::getChunk(glm::ivec3 const &coord) const {
  auto it = chunks.find(coord);
  return it != chunks.end() ? &it->second.chunk : nullptr;
}

ChunkDrawCounts World::appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *cameraFrustum,
                                       Frustum const *sunFrustum, std::optional<glm::vec3> const &eye,
                                       OcclusionBuffer const *occlusion, int occlusionMargin,
                                       OcclusionBuffer const *shadowOcclusion, int shadowOcclusionMargin,
                                       MirrorCulling const *mirror, WaterLevels *waterLevels) const {
  if (!material) {
    return {};
  }
  drawList.reserve(drawList.size() + renderables.size());

  // What each mirror sees: the same cull as the camera's, from where the mirrored camera is.
  int const mirrorCount = mirror ? mirror->count : 0;
  std::vector<Frustum> mirrorFrustums;
  for (int i = 0; i < mirrorCount; ++i) {
    mirrorFrustums.emplace_back(mirror->views[static_cast<std::size_t>(i)].proj *
                                mirror->views[static_cast<std::size_t>(i)].view);
  }

  // Which chunks can be seen into from the camera: found by searching outwards from the chunk it is in (or from the
  // sky layer, if it is above the terrain). If that can't be done (the chunk isn't loaded), nothing is skipped.
  int const layers = visibility.getLayers();
  bool cullHidden = false;
  if (streaming && caveCulling && cameraFrustum && eye && layers > 0) {
    cullHidden = visibility.search(chunkCoordOf(glm::ivec3(glm::floor(*eye))), *cameraFrustum);
  }

  bool const testOcclusion = occlusionCulling && cameraFrustum && occlusion && occlusion->isValid();
  bool const testShadowOcclusion =
      shadowOcclusionCulling && sunFrustum && shadowOcclusion && shadowOcclusion->isValid();

  Material const *drawMaterial = material.get();
  ChunkDrawCounts counts;
  for (Renderable const &renderable : renderables) {
    // The box around the chunk's geometry, not the whole chunk: a cave's mesh is only as tall as the cave.
    glm::vec3 const boxMin = renderable.origin + glm::vec3(renderable.bounds.min[0], renderable.bounds.min[1],
                                                           renderable.bounds.min[2]);
    glm::vec3 const boxMax = renderable.origin + glm::vec3(renderable.bounds.max[0], renderable.bounds.max[1],
                                                           renderable.bounds.max[2]);
    bool seen = !cameraFrustum || cameraFrustum->intersectsBox(boxMin, boxMax);
    if (seen && cullHidden && renderable.coord.z >= 0 && renderable.coord.z < layers &&
        !visibility.isVisible(renderable.coord)) {
      seen = false; // in view, but closed off from the camera: it may still cast a shadow
      ++counts.hidden;
    }
    if (seen && testOcclusion && occlusion->isOccluded(boxMin, boxMax, occlusionMargin)) {
      seen = false; // in view, but behind nearer surfaces (the ground over it): it may still cast a shadow
      ++counts.occluded;
    }
    bool casts = sunFrustum && sunFrustum->intersectsBox(boxMin, boxMax);
    if (casts && testShadowOcclusion && shadowOcclusion->isOccluded(boxMin, boxMax, shadowOcclusionMargin)) {
      casts = false; // the sun sees something nearer wherever this is: it can't change the shadow map
      ++counts.shadowOccluded;
    }
    // The mirrors see chunks that are above their plane, near the point details are wanted around, and in their view. They
    // do their own culling: what is hidden from the camera (a cave, the ground under a hill) can be in view of a mirror.
    uint8_t mirrored = 0;
    if (mirrorCount > 0) {
      glm::vec3 const middle = 0.5f * (boxMin + boxMax);
      glm::vec3 const half = 0.5f * (boxMax - boxMin);
      if (std::abs(middle.x - mirror->center.x) <= mirror->radius + half.x &&
          std::abs(middle.y - mirror->center.y) <= mirror->radius + half.y) {
        for (int i = 0; i < mirrorCount; ++i) {
          if (boxMax.z > mirror->views[static_cast<std::size_t>(i)].height &&
              mirrorFrustums[static_cast<std::size_t>(i)].intersectsBox(boxMin, boxMax)) {
            mirrored = static_cast<uint8_t>(mirrored | (1u << i));
          }
        }
      }
    }
    // Where the water the camera sees is, to choose the next frame's mirrors from.
    if (seen && waterLevels && renderable.waterLevels != 0) {
      for (int bit = 0; bit < CHUNK_SIZE; ++bit) {
        if (renderable.waterLevels & (1u << bit)) {
          waterLevels->add(renderable.origin.z + static_cast<float>(bit + 1), 1.0f);
        }
      }
    }
    if (!seen && !casts && !mirrored) {
      continue;
    }
    // A translation by the chunk's origin, built directly rather than through glm::translate.
    glm::mat4 model(1.0f);
    model[3] = glm::vec4(renderable.origin, 1.0f);
    if (renderable.meshRange.indexCount > 0) {
      DrawItem item{model, drawMaterial, renderable.meshRange,
                    static_cast<uint8_t>((seen ? DRAW_MAIN : 0) | (casts ? DRAW_SHADOW : 0) |
                                         (mirrored ? DRAW_MIRROR_OPAQUE : 0))};
      item.mirrors = mirrored;
      drawList.push_back(item);
      counts.shadowCasters += casts;
    }
    // Water and glass are seen, but cast no shadow.
    if (renderable.translucentRange.indexCount > 0 && (seen || mirrored)) {
      DrawItem item{model, drawMaterial, renderable.translucentRange,
                    static_cast<uint8_t>((seen ? DRAW_TRANSLUCENT : 0) | (mirrored ? DRAW_MIRROR_TRANSLUCENT : 0))};
      item.mirrors = mirrored;
      drawList.push_back(item);
    }
    counts.seen += seen;
  }
  return counts;
}
