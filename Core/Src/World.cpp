#include "Engine/World.hpp"

#include <algorithm>
#include <cassert>
#include <bit>
#include <cstdlib>
#include <iostream>
#include <array>
#include <atomic>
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

#include "Engine/CasterRegion.hpp"
#include "Engine/ChunkCodec.hpp"
#include "Engine/ChunkMesher.hpp"
#include "Engine/FaceDirections.hpp"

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
    ++columnMeshes[glm::ivec2(coord)].chunks;
  } else {
    // Keep the old mesh, so the chunk doesn't vanish while it waits to be rebuilt.
    it->second.chunk = std::move(chunk);
  }
  it->second.modified = modified;
  it->second.regions = ChunkRegions::unknown();
  visibility.setChunk(coord, it->second.regions);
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
  setMeshes(coord, entry, ChunkBounds{}, 0, RenderableMeshes{}); // drops its meshes and its place in the draw order
  setEntryState(entry, false, false);
  if (auto const column = columnMeshes.find(glm::ivec2(coord)); column != columnMeshes.end()) {
    --column->second.chunks;
    column->second.meshed = static_cast<uint16_t>(column->second.meshed - (entry.meshed ? 1 : 0));
    if (column->second.chunks == 0) {
      columnMeshes.erase(column);
    }
  }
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
  visibilityRadius = radius;
  if (!visibility.configure(radius, layers)) {
    return;
  }
  // The grid was rebuilt empty: put back what the world holds.
  for (auto const &[coord, entry] : chunks) {
    visibility.setChunk(coord, entry.regions);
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

bool World::chunksMeshedOver(glm::vec2 low, glm::vec2 high) const {
  if (!streaming) {
    return false;
  }
  int const firstX = static_cast<int>(std::floor(low.x / CHUNK_SIZE));
  int const firstY = static_cast<int>(std::floor(low.y / CHUNK_SIZE));
  int const lastX = static_cast<int>(std::ceil(high.x / CHUNK_SIZE)) - 1;
  int const lastY = static_cast<int>(std::ceil(high.y / CHUNK_SIZE)) - 1;
  bool covered = true;
  for (int y = firstY; y <= lastY && covered; ++y) {
    for (int x = firstX; x <= lastX && covered; ++x) {
      if (!loadedColumns.contains({x, y})) {
        covered = false;
        break;
      }
      auto const column = columnMeshes.find({x, y});
      if (column != columnMeshes.end() && column->second.meshed != column->second.chunks) {
        covered = false;
      }
    }
  }
#ifndef NDEBUG
  // The counts above against the chunks themselves.
  bool counted = true;
  for (int y = firstY; y <= lastY && counted; ++y) {
    for (int x = firstX; x <= lastX && counted; ++x) {
      counted = loadedColumns.contains({x, y});
      for (int z = seenMinZ; z <= seenMaxZ && counted; ++z) {
        auto const found = chunks.find({x, y, z});
        counted = found == chunks.end() || found->second.meshed;
      }
    }
  }
  assert(counted == covered);
#endif
  return covered;
}

std::optional<std::pair<glm::vec3, glm::vec3>> World::getBounds() const {
  if (renderables.empty()) {
    return std::nullopt;
  }
  if (boundsDirty) {
    glm::vec3 lowest(std::numeric_limits<float>::max());
    glm::vec3 highest(std::numeric_limits<float>::lowest());
    for (Renderable const &renderable : renderables) {
      lowest = glm::min(lowest, renderable.origin());
      highest = glm::max(highest, renderable.origin());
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
  renderableMeshes.clear();
  waterChunks.clear();
  waterPlace.clear();
  if (gpuDraws) {
    gpuDraws->clear();
  }
  dirtyQueue.clear();
  urgentQueue.clear();
  pendingCount = 0;
  meshVertices = 0;
  meshIndices = 0;
  boundsDirty = true;
  seenMinZ = 0;
  seenMaxZ = 0;
  loadedColumns.clear();
  columnMeshes.clear();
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

void World::setGpuDraws(GpuDraws *draws) {
  if (gpuDraws && gpuDraws != draws) {
    for (RenderableMeshes &meshes : renderableMeshes) {
      meshes.gpuSlots.clear();
      meshes.gpuCovered = false;
    }
    gpuDraws->clear();
  }
  gpuDraws = draws;
  gpuEntriesKept = false;
}

// Puts the meshes of every chunk in the GPU's table, or takes them all out of it (when the GPU's drawing is switched on or off).
void World::syncGpuEntries() {
  if (gpuDraws) {
    gpuDraws->setEnabled(gpuCulling);
  }
  bool const wanted = gpuDraws && gpuDraws->isEnabled();
  visibility.setGpuTracking(wanted);
  if (wanted == gpuEntriesKept) {
    return;
  }
  gpuEntriesKept = wanted;
  if (wanted) {
    for (std::size_t i = 0; i < renderables.size(); ++i) {
      addGpuEntries(renderables[i].coord, renderables[i].bounds, renderableMeshes[i]);
    }
  } else if (gpuDraws) {
    for (RenderableMeshes &meshes : renderableMeshes) {
      meshes.gpuSlots.clear();
      meshes.gpuCovered = false;
    }
    gpuDraws->clear();
  }
}

void World::releaseGpuEntries(RenderableMeshes &meshes) {
  if (gpuDraws) {
    for (uint32_t slot : meshes.gpuSlots) {
      gpuDraws->remove(slot);
    }
  }
  meshes.gpuSlots.clear();
  meshes.gpuCovered = false;
}

void World::addGpuEntries(glm::ivec3 const &coord, ChunkBounds const &bounds, RenderableMeshes &meshes) {
  releaseGpuEntries(meshes);
  if (!gpuDraws || !gpuEntriesKept) {
    return;
  }
  uint32_t const coordXY = static_cast<uint32_t>(static_cast<uint16_t>(coord.x)) | (static_cast<uint32_t>(static_cast<uint16_t>(coord.y)) << 16);
  uint32_t const chunkZ = static_cast<uint32_t>(static_cast<uint16_t>(coord.z)) << 16;
  glm::vec3 const origin(coord * CHUNK_SIZE);
  bool const hasShadowMesh = meshes.shadowRange.indexCount > 0;
  auto make = [&](MeshRange const &range, uint32_t flags) {
    GpuDrawable drawable;
    drawable.origin[0] = origin.x;
    drawable.origin[1] = origin.y;
    drawable.origin[2] = origin.z;
    drawable.boundsLow = static_cast<uint32_t>(bounds.min[0]) | (static_cast<uint32_t>(bounds.min[1]) << 8) | (static_cast<uint32_t>(bounds.min[2]) << 16);
    drawable.boundsHigh = static_cast<uint32_t>(bounds.max[0]) | (static_cast<uint32_t>(bounds.max[1]) << 8) | (static_cast<uint32_t>(bounds.max[2]) << 16);
    drawable.coordXY = coordXY;
    drawable.flags = flags | chunkZ | (hasShadowMesh ? GpuDrawable::HAS_SHADOW_MESH : 0u);
    drawable.firstIndex = range.firstIndex;
    drawable.vertexOffset = range.vertexOffset;
    drawable.indexCount = range.indexCount;
    drawable.page = range.page;
    for (std::size_t i = 0; i < 3; ++i) {
      drawable.groups[i] = static_cast<uint32_t>(range.faceGroups[2 * i]) | (static_cast<uint32_t>(range.faceGroups[2 * i + 1]) << 16);
    }
    drawable.scale = range.scale;
    return drawable;
  };
  bool all = true;
  bool first = true;
  auto add = [&](GpuDrawable drawable) {
    if (first) {
      drawable.flags |= GpuDrawable::PRIMARY;
      first = false;
    }
    uint32_t const slot = gpuDraws->add(drawable);
    if (slot == GpuDraws::NO_SLOT) {
      all = false;
    } else {
      meshes.gpuSlots.push_back(slot);
    }
  };
  if (meshes.opaqueRange.indexCount > 0) {
    add(make(meshes.opaqueRange, 0));
  }
  for (std::size_t region = 0; region < meshes.parts.size() && region < 8; ++region) {
    if (meshes.parts[region].range.indexCount > 0) {
      add(make(meshes.parts[region].range, GpuDrawable::PART | (static_cast<uint32_t>(region) << 4)));
    }
  }
  if (hasShadowMesh) {
    add(make(meshes.shadowRange, GpuDrawable::SHADOW_MESH));
  }
  if (!all || meshes.parts.size() > 8) {
    // (Not all of it fits: the CPU draws this chunk's opaque meshes.)
    releaseGpuEntries(meshes);
    return;
  }
  meshes.gpuCovered = true;
}

void World::update(std::size_t maxChunksToApply, float budgetMs) {
  using Clock = std::chrono::steady_clock;
  auto elapsedMs = [](Clock::time_point since) {
    return std::chrono::duration<float, std::milli>(Clock::now() - since).count();
  };
  syncGpuEntries();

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
    ++columnMeshes[glm::ivec2(coord)].chunks;
  }
  if (it->second.chunk.getBlock(local) == id) {
    return false;
  }
  it->second.chunk.setBlock(local, id);
  it->second.modified = true;
  it->second.regions = ChunkRegions::unknown(); // until it is meshed again, it may have been opened up
  visibility.setChunk(coord, it->second.regions);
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

void World::setLandTint(LandTintSampler sampler) {
  landTint = sampler ? std::make_shared<LandTintSampler const>(std::move(sampler)) : nullptr;
  std::vector<glm::ivec3> coords;
  coords.reserve(chunks.size());
  for (auto const &[coord, entry] : chunks) {
    coords.push_back(coord);
  }
  for (glm::ivec3 const &coord : coords) {
    markDirty(coord);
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
                  types = blockTypes, tint = landTint] {
    ChunkMeshes meshes = meshPadded(blocks, *types, tint.get(), glm::ivec2(coord.x, coord.y) * CHUNK_SIZE);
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
  entry.regions = result.meshes.regions;
  if (!entry.meshed) {
    entry.meshed = true;
    ++columnMeshes[glm::ivec2(result.coord)].meshed;
  }
  visibility.setChunk(result.coord, entry.regions);

  // Creating a mesh copies its data into the staging buffer; the GPU copy is recorded with the next frame.
  RenderableMeshes meshes;
  auto make = [this](MeshData const &data) {
    return data.indices.empty() ? std::shared_ptr<Mesh const>() : std::make_shared<Mesh const>(meshPool, data);
  };
  meshes.opaque = make(result.meshes.opaque);
  meshes.translucent = make(result.meshes.translucent);
  meshes.plants = make(result.meshes.plants);
  meshes.shadow = make(result.meshes.shadow);
  meshes.shadowGroups = result.meshes.shadowGroups;
  meshes.opaqueGroups = result.meshes.opaqueGroups;
  for (OpaquePart const &part : result.meshes.regionParts) {
    RegionPart held;
    held.mesh = make(part.mesh);
    held.groups = part.groups;
    meshes.parts.push_back(std::move(held)); // (also an empty one: the parts are numbered like the regions)
  }
  setMeshes(result.coord, entry, result.meshes.bounds, result.meshes.waterLevels, std::move(meshes));
}

void World::setMeshes(glm::ivec3 const &coord, ChunkEntry &entry, ChunkBounds const &bounds, uint32_t waterLevels,
                      RenderableMeshes meshes) {
  // A chunk that changes within the reach of the list of traced meshes makes it out of date (a farther one, such as what streams in at the edge of the world, does not).
  // One that has nothing to draw and had nothing before (most of the chunks that stream in over the terrain are air) changes nothing the list holds.
  bool const changesList =
      entry.renderable != NO_RENDERABLE || meshes.opaque || meshes.translucent || meshes.plants ||
      std::ranges::any_of(meshes.parts, [](RegionPart const &part) { return static_cast<bool>(part.mesh); });
  if (confirmedKey.valid && changesList) {
    glm::vec3 const low = glm::vec3(coord) * static_cast<float>(CHUNK_SIZE);
    glm::vec3 const middle = (glm::vec3(confirmedKey.cell) + 0.5f) * static_cast<float>(CHUNK_SIZE);
    float const reach = std::max(confirmedKey.distance, confirmedKey.shadowReach) + 0.87f * static_cast<float>(CHUNK_SIZE) + 1.0f;
    if (glm::distance(middle, glm::clamp(middle, low, low + static_cast<float>(CHUNK_SIZE))) <= reach) {
      // (When the list was cut to the nearest instances that fit, a chunk beyond the farthest of them is not in it, and would not be in it if it were made again.)
      glm::vec3 const offset = glm::clamp(confirmedListEye, low, low + static_cast<float>(CHUNK_SIZE)) - confirmedListEye;
      if (glm::dot(offset, offset) <= confirmedListReach2) {
        // A chunk far from the eye (across the ground) that comes or goes is the world's edge streaming by under a moving camera, a few a frame: making the list again for
        // each of them was most of the frames of a flight. It waits a little (a rays' structure that lacks a chunk 100 blocks away or more for a tenth of a second shows
        // nothing, and one that still holds a chunk that went is a ray that hits what is no longer there), and the list is made again once it has waited that long.
        constexpr float FAR_ACROSS = 8.0f * static_cast<float>(CHUNK_SIZE);
        static bool const lazy = std::getenv("GAME_NO_RT_LAZY") == nullptr; // (to compare: every change makes the list out of date at once)
        glm::vec2 const across = glm::vec2(glm::clamp(middle, low, low + static_cast<float>(CHUNK_SIZE))) - glm::vec2(middle);
        if (lazy && glm::dot(across, across) > FAR_ACROSS * FAR_ACROSS) {
          if (!staleList) {
            staleList = true;
            staleSince = std::chrono::steady_clock::now();
          }
        } else {
          confirmedKey.valid = false;
        }
      }
    }
  }
  auto count = [this](RenderableMeshes const &held, bool add) {
    auto countMesh = [&](std::shared_ptr<Mesh const> const &mesh) {
      if (mesh) {
        std::size_t vertices = mesh->getVertexCount();
        std::size_t indices = mesh->getIndexCount();
        meshVertices = add ? meshVertices + vertices : meshVertices - vertices;
        meshIndices = add ? meshIndices + indices : meshIndices - indices;
      }
    };
    for (std::shared_ptr<Mesh const> const &mesh : {held.opaque, held.translucent, held.plants, held.shadow}) {
      countMesh(mesh);
    }
    for (RegionPart const &part : held.parts) {
      countMesh(part.mesh);
    }
  };
  // Where the meshes are, kept beside them.
  auto locate = [](RenderableMeshes &held) {
    held.opaqueRange = held.opaque ? held.opaque->getRange() : MeshRange{};
    held.translucentRange = held.translucent ? held.translucent->getRange() : MeshRange{};
    held.plantRange = held.plants ? held.plants->getRange() : MeshRange{};
    held.shadowRange = held.shadow ? held.shadow->getRange() : MeshRange{};
    uint32_t shadowGrouped = 0;
    for (uint16_t size : held.shadowGroups) {
      shadowGrouped += size;
    }
    if (held.shadow && shadowGrouped == held.shadowRange.indexCount) {
      held.shadowRange.faceGroups = held.shadowGroups;
    }
    // The groups of faces, if they account for all of the mesh's indices (else it is drawn whole).
    uint32_t grouped = 0;
    for (uint16_t size : held.opaqueGroups) {
      grouped += size;
    }
    if (held.opaque && grouped == held.opaqueRange.indexCount) {
      held.opaqueRange.faceGroups = held.opaqueGroups;
    }
    for (RegionPart &part : held.parts) {
      part.range = part.mesh ? part.mesh->getRange() : MeshRange{};
      uint32_t partGrouped = 0;
      for (uint16_t size : part.groups) {
        partGrouped += size;
      }
      if (part.mesh && partGrouped == part.range.indexCount) {
        part.range.faceGroups = part.groups;
      }
    }
  };
  bool const drawable = meshes.opaque || meshes.translucent || meshes.plants ||
                        std::ranges::any_of(meshes.parts, [](RegionPart const &part) { return static_cast<bool>(part.mesh); });

  if (entry.renderable != NO_RENDERABLE) {
    count(renderableMeshes[entry.renderable], false);
    releaseGpuEntries(renderableMeshes[entry.renderable]);

    if (!drawable) {
      // Remove it by moving the last renderable into its place, and tell that renderable's chunk.
      uint32_t index = entry.renderable;
      entry.renderable = NO_RENDERABLE;
      // (The bounds only have to be worked out again if the chunk that goes was on their edge.)
      {
        glm::vec3 const gone = renderables[index].origin();
        glm::vec3 const &low = cachedBounds.first;
        glm::vec3 const &high = cachedBounds.second;
        float const size = static_cast<float>(CHUNK_SIZE);
        if (gone.x <= low.x || gone.y <= low.y || gone.z <= low.z || gone.x + size >= high.x || gone.y + size >= high.y || gone.z + size >= high.z) {
          boundsDirty = true;
        }
      }
      if (index != renderables.size() - 1) {
        renderables[index] = std::move(renderables.back());
        renderableMeshes[index] = std::move(renderableMeshes.back());
        chunks.find(renderables[index].coord)->second.renderable = index;
      }
      renderables.pop_back();
      renderableMeshes.pop_back();
      noteWater(coord, ChunkBounds{}, 0);
      return;
    }
    locate(meshes);
    Renderable &renderable = renderables[entry.renderable];
    renderable.bounds = bounds;
    renderable.waterLevels = waterLevels;
    renderableMeshes[entry.renderable] = std::move(meshes);
    noteWater(coord, bounds, waterLevels);
    addGpuEntries(coord, bounds, renderableMeshes[entry.renderable]);
  } else if (drawable) {
    // (A chunk that comes inside the bounds changes nothing; one outside them makes them larger.)
    if (!boundsDirty) {
      glm::vec3 const origin = glm::vec3(coord) * static_cast<float>(CHUNK_SIZE);
      cachedBounds.first = glm::min(cachedBounds.first, origin);
      cachedBounds.second = glm::max(cachedBounds.second, origin + glm::vec3(static_cast<float>(CHUNK_SIZE)));
    }
    entry.renderable = static_cast<uint32_t>(renderables.size());
    locate(meshes);
    renderables.push_back(Renderable{coord, bounds, waterLevels});
    renderableMeshes.push_back(std::move(meshes));
    noteWater(coord, bounds, waterLevels);
    addGpuEntries(coord, bounds, renderableMeshes.back());
  } else {
    return;
  }

  count(renderableMeshes[entry.renderable], true);
}

void World::noteWater(glm::ivec3 const &coord, ChunkBounds const &bounds, uint32_t levels) {
  auto const found = waterPlace.find(coord);
  if (levels == 0) {
    if (found == waterPlace.end()) {
      return;
    }
    uint32_t const index = found->second;
    waterPlace.erase(found);
    if (index != waterChunks.size() - 1) {
      waterChunks[index] = waterChunks.back();
      waterPlace[waterChunks[index].coord] = index;
    }
    waterChunks.pop_back();
    return;
  }
  if (found != waterPlace.end()) {
    waterChunks[found->second] = WaterChunk{coord, bounds, levels};
  } else {
    waterPlace[coord] = static_cast<uint32_t>(waterChunks.size());
    waterChunks.push_back(WaterChunk{coord, bounds, levels});
  }
}

void World::addWaterSurfaces(WaterScreen &screen, Frustum const &frustum) const {
  for (WaterChunk const &water : waterChunks) {
    if (screen.isWhole()) {
      return; // (a sea that fills the screen: nothing more can change it)
    }
    glm::ivec3 const &coord = water.coord;
    glm::vec3 const origin(coord * CHUNK_SIZE);
    glm::vec3 const boxMin = origin + glm::vec3(water.bounds.min[0], water.bounds.min[1], water.bounds.min[2]);
    glm::vec3 const boxMax = origin + glm::vec3(water.bounds.max[0], water.bounds.max[1], water.bounds.max[2]);
    if (!frustum.intersectsBox(boxMin, boxMax)) {
      continue;
    }
    // (A surface is a horizontal rectangle, as big as the chunk's box is across.)
    glm::vec2 const low(boxMin.x, boxMin.y);
    glm::vec2 const high(boxMax.x, boxMax.y);
    for (int bit = 0; bit < CHUNK_SIZE; ++bit) {
      if (water.levels & (1u << bit)) {
        screen.addSurface(origin.z + static_cast<float>(bit) + WATER_SURFACE_HEIGHT, low, high);
      }
      if (water.levels & (1u << (16 + bit))) {
        screen.addSurface(origin.z + static_cast<float>(bit) + 1.0f, low, high); // ice: at the top of its block
      }
    }
  }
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

// Everything a thread needs to cull a range of the renderables: what the frame sees, and the rest of the arguments of
// appendDrawItems(), worked out once.
struct World::CullContext {
  Frustum const *cameraFrustum = nullptr;
  Frustum const *sunFrustum = nullptr;
  bool directions = false; // leave out the faces that look away from whoever draws them (see setDirectionCulling())
  std::optional<glm::vec3> eye;
  uint8_t shadowDirections = ALL_FACE_DIRECTIONS;
  uint32_t runGap = 0;
  SunShadow const *sunShadow = nullptr; // the outline of what is seen, that casters have to be inside (see SunShadow::hullEdges)
  ChunkFade const *fade = nullptr; // where the chunks dissolve into the far terrain, if they do
  float plantDistance = 0.0f; // how far from the eye the plants are drawn
  bool nearestFirst = false; // put each chunk in a ring by its distance from the eye (see DrawItem::depthBucket)
  float ringScale = 0.0f;    // one over the width of a ring, in blocks
  int layers = 0;
  bool cullHidden = false;
  bool testOcclusion = false;
  OcclusionBuffer const *occlusion = nullptr;
  int occlusionMargin = 1;
  bool testShadowOcclusion = false;
  OcclusionBuffer const *shadowOcclusion = nullptr;
  int shadowOcclusionMargin = 1;
  int mirrorCount = 0;
  MirrorCulling const *mirror = nullptr;
  std::vector<Frustum> mirrorFrustums;
  bool collectWater = false;
  std::optional<glm::vec3> traceEye; // where reflection rays start from, and how far they go (zero: none: see DrawItem::traced)
  float traceDistance = 0.0f;
  Material const *drawMaterial = nullptr;
  ChunkVisibility const *visibility = nullptr;
  // The GPU culls and draws the opaque meshes that are in its table (the draw list has the rest), or only does that to be checked (the CPU draws them
  // all, and notes what the GPU should make of them).
  bool gpuOpaque = false;
  bool gpuCheck = false;
  // While rays are traced, what the GPU draws on its own still has to be given to the structures they are traced against: the chunks within `rayReach`
  // of the eye get an item that is not drawn (DrawItem::rayOnly), for the sun's shadows (`rayShadows`) and for what other rays hit (`traceDistance`).
  bool rayItems = false;
  bool rayShadows = false;
  float rayReach = 0.0f;
  // The meshes only for the rays' structures go in a list of their own (RayItem) rather than the draw list (as DrawItems with `rayOnly`).
  bool rayList = false;
  // The sun's shadows traced from a list that holds for frames in which the camera moves a little (see CasterRegion): what casts is what the region admits, and the
  // reach is measured from where the list is made for (`rayCenter`, the middle of the eye's cell; the reach is longer by the half diagonal of a cell).
  CasterRegion const *casterRegion = nullptr;
  glm::vec3 rayCenter{0.0f};
  // A chunk the GPU draws that has nothing else to draw is only asked what the rays' structures need of it (see cullRange()); false goes through all of the work.
  bool fastRays = std::getenv("GAME_NO_CULL_FAST") == nullptr;
};

// What culling one range of renderables made: their draw items, and what it counted along the way.
struct World::CullSlice {
  std::vector<DrawItem> items;
  std::vector<RayItem> rays;
  bool uncovered = false; // a chunk with opaque faces that the GPU's table does not hold was met (the CPU draws it: its shadows come with the draw items)
  ChunkDrawCounts counts;
  WaterLevels waterLevels;
  // For the check of the GPU's culling: the commands each pass of a chunk in the GPU's table comes to (see GpuDraws::expect()).
  std::array<std::vector<std::array<uint32_t, 4>>, GpuDraws::PASS_LISTS> expected;
};

// A frame's culling as a job that any number of threads share (see appendDrawItems()). It is owned by shared pointer, and by the
// threads that were asked to help as well as by the caller, because a helper can start after the caller is done: it then finds no
// range left to take, and touches nothing but the job.
struct World::CullJob {
  World const *world = nullptr;
  CullContext const *context = nullptr; // only used to work on a range that was taken, which the caller waits for
  CullSlice *slices = nullptr; // the caller's, which it keeps from frame to frame (the lists keep their room); only used for a range that was taken
  std::size_t sliceCount = 0;
  std::size_t rangeSize = 0;
  std::size_t total = 0;
  std::atomic<std::size_t> next{0};
  std::atomic<std::size_t> done{0};

  void work() {
    while (true) {
      std::size_t range = next.fetch_add(1, std::memory_order_relaxed);
      if (range >= sliceCount) {
        return;
      }
      std::size_t first = range * rangeSize;
      world->cullRange(*context, first, std::min(total, first + rangeSize), slices[range]);
      done.fetch_add(1, std::memory_order_release);
    }
  }
};

void World::cullRange(CullContext const &context, std::size_t first, std::size_t last, CullSlice &out) const {
  Frustum const *cameraFrustum = context.cameraFrustum;
  Frustum const *sunFrustum = context.sunFrustum;
  ChunkDrawCounts &cpuCounts = out.counts;
  ChunkDrawCounts gpuCounts; // (what the GPU culls it counts itself)
  out.items.reserve((last - first) / 2);
  // A mesh that only the rays' structures take: a record of its own in the list for them, or (without one) a draw item that is not drawn.
  auto addRayMesh = [&](MeshRange const &range, glm::vec3 const &origin, bool traced, bool casts) {
    if (context.rayList) {
      out.rays.push_back(RayItem{range, origin, static_cast<uint8_t>((traced ? RAY_ITEM_TRACED : 0) | (casts ? RAY_ITEM_CASTS : 0))});
      return;
    }
    glm::mat4 model(1.0f);
    model[3] = glm::vec4(origin, 1.0f);
    DrawItem item{model, context.drawMaterial, range, static_cast<uint8_t>(casts ? DRAW_SHADOW : 0)};
    item.traced = traced;
    item.rayOnly = true;
    out.items.push_back(item);
  };
  for (std::size_t index = first; index < last; ++index) {
    Renderable const &renderable = renderables[index];
    // What the GPU makes of the opaque meshes (see setGpuDraws()) is left out of the draw list; a chunk with nothing else to draw is left alone.
    bool const gpuMade = context.gpuOpaque && renderableMeshes[index].gpuCovered;
    ChunkDrawCounts &counts = gpuMade ? gpuCounts : cpuCounts;
    glm::vec3 const origin = renderable.origin();

    // The box around the chunk's geometry, not the whole chunk: a cave's mesh is only as tall as the cave.
    glm::vec3 const boxMin = origin + glm::vec3(renderable.bounds.min[0], renderable.bounds.min[1], renderable.bounds.min[2]);
    glm::vec3 const boxMax = origin + glm::vec3(renderable.bounds.max[0], renderable.bounds.max[1], renderable.bounds.max[2]);
    if (gpuMade && renderableMeshes[index].translucentRange.indexCount == 0 && renderableMeshes[index].plantRange.indexCount == 0 &&
        renderable.waterLevels == 0) {
      // Nothing is left to draw: only the rays' structures may want it, if it is within their reach (the sun's shadows', from the eye; the other rays', from
      // where the list of them is made for).
      bool wanted = false;
      if (context.rayItems && context.eye) {
        glm::vec3 const rayFrom = context.casterRegion ? context.rayCenter : *context.eye;
        wanted = context.rayShadows && glm::distance(rayFrom, glm::clamp(rayFrom, boxMin, boxMax)) <= context.rayReach;
        if (!wanted && context.traceDistance > 0.0f && context.traceEye) {
          wanted = glm::distance(*context.traceEye, glm::clamp(*context.traceEye, boxMin, boxMax)) <= context.traceDistance;
        }
      }
      if (!wanted) {
        continue;
      }
      if (context.fastRays) { // (the full path below makes the same items: GAME_CHECK_ITEMS=1 compares them)
        // What is left of such a chunk is what the rays' structures take of it, and that needs two answers only: whether it casts a shadow into them, and whether
        // other rays hit it. Nothing about what the camera sees of it matters (the GPU draws it): the rest of the work of a chunk (the camera's frustum, the caves'
        // search, the occlusion picture, the mirrors, the fading, the water) is not done, and the items are the ones the full path below makes.
        bool casts = false;
        if (context.rayShadows && context.casterRegion) {
          casts = context.casterRegion->admits(boxMin, boxMax);
        } else {
          casts = context.rayShadows && context.sunFrustum && context.sunFrustum->intersectsBox(boxMin, boxMax);
          if (casts && context.sunShadow && !insideShadowHull(*context.sunShadow, boxMin, boxMax)) {
            casts = false; // nothing that is seen can be under it, seen from the sun
          }
          if (casts && context.testShadowOcclusion && context.shadowOcclusion->isOccluded(boxMin, boxMax, context.shadowOcclusionMargin)) {
            casts = false; // the sun sees something nearer wherever this is: it can't change the shadow map
          }
        }
        bool const tracedByRays =
            context.traceDistance > 0.0f && context.traceEye && glm::distance(*context.traceEye, glm::clamp(*context.traceEye, boxMin, boxMax)) <= context.traceDistance;
        if (!casts && !tracedByRays) {
          continue;
        }
        RenderableMeshes const &rayMeshes = renderableMeshes[index];
        bool const hasShadowRange = rayMeshes.shadowRange.indexCount > 0;
        auto addForRays = [&](MeshRange const &range) {
          if (range.indexCount == 0) {
            return;
          }
          bool const castsIntoRays = casts && !hasShadowRange;
          if (castsIntoRays || tracedByRays) {
            addRayMesh(range, origin, tracedByRays, castsIntoRays);
          }
        };
        addForRays(rayMeshes.opaqueRange);
        for (std::size_t region = 0; region < rayMeshes.parts.size(); ++region) {
          addForRays(rayMeshes.parts[region].range);
        }
        if (casts && hasShadowRange) {
          addRayMesh(rayMeshes.shadowRange, origin, false, true);
        }
        continue;
      }
    }
    bool const gpuChecked = context.gpuCheck && renderableMeshes[index].gpuCovered;
    bool seen = !cameraFrustum || cameraFrustum->intersectsBox(boxMin, boxMax);
    // Whether the search for what can be seen (the caves' culling) went over the chunk: only a chunk in the camera's view is searched, and
    // only one that it knows is left out (`reachable` is false): what it says of the chunk is nothing to go by for one out of the view.
    bool const searched = seen && context.cullHidden && renderable.coord.z >= 0 && renderable.coord.z < context.layers;
    bool const reachable = !searched || context.visibility->isVisible(renderable.coord);
    if (searched && !reachable) {
      seen = false; // in view, but closed off from the camera: it may still cast a shadow
      ++counts.hidden;
    }
    if (seen && context.testOcclusion && context.occlusion->isOccluded(boxMin, boxMax, context.occlusionMargin)) {
      seen = false; // in view, but behind nearer surfaces (the ground over it): it may still cast a shadow
      ++counts.occluded;
    }
    bool casts = sunFrustum && sunFrustum->intersectsBox(boxMin, boxMax);
    if (casts && context.sunShadow && !insideShadowHull(*context.sunShadow, boxMin, boxMax)) {
      casts = false; // nothing that is seen can be under it, seen from the sun
    }
    if (casts && context.testShadowOcclusion &&
        context.shadowOcclusion->isOccluded(boxMin, boxMax, context.shadowOcclusionMargin)) {
      casts = false; // the sun sees something nearer wherever this is: it can't change the shadow map
      ++counts.shadowOccluded;
    }
    if (context.rayShadows && context.casterRegion) {
      casts = context.casterRegion->admits(boxMin, boxMax); // (traced shadows: the list is made from the region)
    }
    if (context.gpuOpaque && !renderableMeshes[index].gpuCovered && renderableMeshes[index].opaqueRange.indexCount > 0) {
      out.uncovered = true;
    }
    // The mirrors see chunks that are above their plane, near the point details are wanted around, and in their view. They
    // do their own culling: what is hidden from the camera (a cave, the ground under a hill) can be in view of a mirror.
    uint8_t mirrored = 0;
    if (context.mirrorCount > 0) {
      glm::vec3 const middle = 0.5f * (boxMin + boxMax);
      glm::vec3 const half = 0.5f * (boxMax - boxMin);
      if (std::abs(middle.x - context.mirror->center.x) <= context.mirror->radius + half.x &&
          std::abs(middle.y - context.mirror->center.y) <= context.mirror->radius + half.y) {
        for (int i = 0; i < context.mirrorCount; ++i) {
          if (boxMax.z > context.mirror->views[static_cast<std::size_t>(i)].height &&
              context.mirrorFrustums[static_cast<std::size_t>(i)].intersectsBox(boxMin, boxMax)) {
            mirrored = static_cast<uint8_t>(mirrored | (1u << i));
          }
        }
      }
    }
    // A chunk in the camera's view that nothing can see into (the ground over a cave, the inside of a hill) is not in the reflections either:
    // what the mirror shows of the world is what the camera would see of it.
    if (searched && !reachable) {
      mirrored = 0;
    }
    // The faces that reflection rays can hit: all the chunks within their reach, whether the camera sees them or not.
    bool traced = false;
    if (context.traceDistance > 0.0f && context.traceEye) {
      traced = glm::distance(*context.traceEye, glm::clamp(*context.traceEye, boxMin, boxMax)) <= context.traceDistance;
    }
    // Where the water the camera sees is, to choose the next frame's mirrors from.
    if (seen && context.collectWater && renderable.waterLevels != 0) {
      for (int bit = 0; bit < CHUNK_SIZE; ++bit) {
        if (renderable.waterLevels & (1u << bit)) {
          out.waterLevels.add(origin.z + static_cast<float>(bit) + WATER_SURFACE_HEIGHT, 1.0f);
        }
        if (renderable.waterLevels & (1u << (16 + bit))) {
          out.waterLevels.add(origin.z + static_cast<float>(bit) + 1.0f, 1.0f); // ice: at the top of its block
        }
      }
    }
    if (!seen && !casts && !mirrored && !traced) {
      continue;
    }
    // At the edge of the loaded world the chunks dissolve into the far terrain: a chunk with some of itself in the dissolving is
    // drawn with the pipeline that does it, and one that is all beyond it is not drawn in the main pass. (It still casts a shadow, and
    // is in the reflections.)
    bool fading = false;
    bool gone = false;
    if (seen && context.fade) {
      glm::vec2 const low(boxMin.x, boxMin.y);
      glm::vec2 const high(boxMax.x, boxMax.y);
      glm::vec2 const center = context.fade->center;
      if (glm::distance(center, glm::clamp(center, low, high)) >= context.fade->end) {
        gone = true;
      } else {
        glm::vec2 const farthest(std::abs(center.x - low.x) > std::abs(center.x - high.x) ? low.x : high.x,
                                 std::abs(center.y - low.y) > std::abs(center.y - high.y) ? low.y : high.y);
        fading = glm::distance(center, farthest) > context.fade->start;
      }
    }
    bool const drawnByCamera = seen && !gone;
    // A translation by the chunk's origin, built directly rather than through glm::translate.
    glm::mat4 model(1.0f);
    model[3] = glm::vec4(origin, 1.0f);
    RenderableMeshes const &meshes = renderableMeshes[index];
    // The faces of opaque blocks: what looks out of the chunk, and the parts that look into a region of its see-through space, which are
    // drawn only if the search for what can be seen reached the region (`partSeen`: the ones of a cave that nothing can see into are left out
    // of the picture and of the reflections; the shadows have them all, since what is out of the view can cast a shadow into it). The shadow
    // map has its own mesh of them (merged for it), so they are in its pass only for a chunk that has none.
    bool const hasShadowMesh = meshes.shadowRange.indexCount > 0;
    auto addOpaque = [&](MeshRange const &opaqueRange, bool partSeen) {
      if (opaqueRange.indexCount == 0) {
        return;
      }
      if (gpuMade) {
        // The GPU draws this mesh; what is left is what the rays' structures take of it.
        bool const castsIntoRays = context.rayShadows && casts && !hasShadowMesh;
        if (castsIntoRays || traced) {
          addRayMesh(opaqueRange, origin, traced, castsIntoRays);
        }
        return;
      }
      bool drawMain = drawnByCamera && partSeen;
      bool drawShadow = casts && !hasShadowMesh;
      uint8_t drawMirrors = partSeen ? mirrored : 0;
      DrawItem item{model, context.drawMaterial, opaqueRange, 0};
      FaceGroups const &groups = opaqueRange.faceGroups;
      if (context.directions && faceGroupIndices(groups, ALL_FACE_DIRECTIONS) == opaqueRange.indexCount) {
        // A face that looks away from whoever draws the chunk is culled by the pipeline after its corners have gone through the
        // vertex shader: better not to draw it. Each pass keeps the groups of faces that look toward it, and a pass with
        // none of them has nothing to draw.
        auto choose = [&](uint8_t wanted) { return joinSmallGaps(wanted, groups, context.runGap); };
        if (drawMain && context.eye) {
          item.mainDirections = choose(directionsFacing(*context.eye, boxMin, boxMax));
          drawMain = faceGroupIndices(groups, item.mainDirections) > 0;
        }
        if (drawShadow) {
          item.shadowDirections = choose(context.shadowDirections);
          drawShadow = faceGroupIndices(groups, item.shadowDirections) > 0;
        }
        for (int i = 0; i < context.mirrorCount; ++i) {
          if (drawMirrors & (1u << i)) {
            uint8_t const directions = choose(directionsFacing(context.mirror->views[static_cast<std::size_t>(i)].eye, boxMin, boxMax));
            item.mirrorDirections[static_cast<std::size_t>(i)] = directions;
            if (faceGroupIndices(groups, directions) == 0) {
              drawMirrors = static_cast<uint8_t>(drawMirrors & ~(1u << i));
            }
          }
        }
      }
      item.passes = static_cast<uint8_t>((drawMain ? (fading ? DRAW_MAIN_FADE : DRAW_MAIN) : 0) | (drawShadow ? DRAW_SHADOW : 0) |
                                         (drawMirrors ? DRAW_MIRROR_OPAQUE : 0));
      if (drawMain && context.nearestFirst) {
        // How far the box is from the eye (the nearest point of it, which is what would hide what is behind it).
        glm::vec3 const away = glm::max(glm::max(boxMin - *context.eye, *context.eye - boxMax), glm::vec3(0.0f));
        item.depthBucket = static_cast<uint8_t>(std::min(static_cast<int>(glm::length(away) * context.ringScale), DEPTH_BUCKETS - 1));
      }
      item.mirrors = drawMirrors;
      item.traced = traced;
      if (gpuChecked) {
        // What the GPU is to make of this mesh, in the commands each pass comes to.
        auto expect = [&](std::size_t list, uint8_t directions) {
          std::array<IndexRun, MAX_INDEX_RUNS> runs;
          int const runCount = faceRuns(item.mesh.faceGroups, item.mesh.indexCount, directions, runs);
          for (int run = 0; run < runCount; ++run) {
            out.expected[list].push_back({runs[static_cast<std::size_t>(run)].count, item.mesh.firstIndex + runs[static_cast<std::size_t>(run)].first,
                                          static_cast<uint32_t>(item.mesh.vertexOffset), item.mesh.page});
          }
        };
        if (item.passes & DRAW_MAIN) {
          expect(0, item.mainDirections);
        }
        if (item.passes & DRAW_MAIN_FADE) {
          expect(1, item.mainDirections);
        }
        if (item.passes & DRAW_SHADOW) {
          expect(2, item.shadowDirections);
        }
        if (item.passes & DRAW_MIRROR_OPAQUE) {
          for (int i = 0; i < context.mirrorCount; ++i) {
            if (item.mirrors & (1u << i)) {
              expect(3 + static_cast<std::size_t>(i), item.mirrorDirections[static_cast<std::size_t>(i)]);
            }
          }
        }
      }
      if (item.passes != 0 || traced) {
        out.items.push_back(item);
      }
      counts.shadowCasters += drawShadow;
    };
    addOpaque(meshes.opaqueRange, true);
    if (!meshes.parts.empty()) {
      uint8_t reached = 0xFF;
      if (searched && reachable && !gpuMade) {
        reached = context.visibility->reachedRegions(renderable.coord);
      }
      for (std::size_t region = 0; region < meshes.parts.size(); ++region) {
        addOpaque(meshes.parts[region].range, ((reached >> region) & 1u) != 0);
      }
    }
    // The sun's shadow map draws the merged faces of the chunk, whole chunks of them at once.
    if (casts && hasShadowMesh && gpuMade) {
      if (context.rayShadows) {
        addRayMesh(meshes.shadowRange, origin, false, true);
      }
    } else if (casts && hasShadowMesh) {
      MeshRange const &shadowRange = meshes.shadowRange;
      DrawItem item{model, context.drawMaterial, shadowRange, DRAW_SHADOW};
      bool drawShadow = true;
      FaceGroups const &groups = shadowRange.faceGroups;
      if (context.directions && faceGroupIndices(groups, ALL_FACE_DIRECTIONS) == shadowRange.indexCount) {
        item.shadowDirections = joinSmallGaps(context.shadowDirections, groups, context.runGap);
        drawShadow = faceGroupIndices(groups, item.shadowDirections) > 0;
      }
      if (drawShadow) {
        if (gpuChecked) {
          std::array<IndexRun, MAX_INDEX_RUNS> runs;
          int const runCount = faceRuns(item.mesh.faceGroups, item.mesh.indexCount, item.shadowDirections, runs);
          for (int run = 0; run < runCount; ++run) {
            out.expected[2].push_back({runs[static_cast<std::size_t>(run)].count, item.mesh.firstIndex + runs[static_cast<std::size_t>(run)].first,
                                       static_cast<uint32_t>(item.mesh.vertexOffset), item.mesh.page});
          }
        }
        out.items.push_back(item);
        ++counts.shadowCasters;
      }
    }
    // The plants are seen, out to a distance, and cast no shadow and are not in the reflections.
    MeshRange const &plantRange = meshes.plantRange;
    if (plantRange.indexCount > 0 && drawnByCamera &&
        (!context.eye || glm::distance(*context.eye, origin + glm::vec3(0.5f * CHUNK_SIZE)) <= context.plantDistance + CHUNK_SIZE)) {
      DrawItem item{model, context.drawMaterial, plantRange, static_cast<uint8_t>(fading ? DRAW_MAIN_FADE : DRAW_MAIN)};
      if (context.nearestFirst && context.eye) {
        glm::vec3 const away = glm::max(glm::max(boxMin - *context.eye, *context.eye - boxMax), glm::vec3(0.0f));
        item.depthBucket = static_cast<uint8_t>(std::min(static_cast<int>(glm::length(away) * context.ringScale), DEPTH_BUCKETS - 1));
      }
      out.items.push_back(item);
    }
    // Water and glass are seen, but cast no shadow.
    MeshRange const &translucentRange = meshes.translucentRange;
    if (translucentRange.indexCount > 0 && (drawnByCamera || mirrored)) {
      DrawItem item{model, context.drawMaterial, translucentRange,
                    static_cast<uint8_t>((drawnByCamera ? DRAW_TRANSLUCENT : 0) | (mirrored ? DRAW_MIRROR_TRANSLUCENT : 0))};
      item.mirrors = mirrored;
      // From the middle of the chunk's place, not of the geometry in it: the boxes of two neighbours differ in height (the sea floor
      // under them), which would put them in the wrong order for a camera above them.
      glm::vec3 const middle = origin + glm::vec3(0.5f * CHUNK_SIZE);
      if (context.eye) {
        item.eyeDistance = glm::distance(*context.eye, middle);
      }
      for (int i = 0; i < context.mirrorCount; ++i) {
        if (mirrored & (1u << i)) {
          item.mirrorEyeDistance[static_cast<std::size_t>(i)] = glm::distance(context.mirror->views[static_cast<std::size_t>(i)].eye, middle);
        }
      }
      out.items.push_back(item);
    }
    counts.seen += drawnByCamera;
  }
}

ChunkDrawCounts World::appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *cameraFrustum,
                                       Frustum const *sunFrustum, std::optional<glm::vec3> const &eye,
                                       OcclusionBuffer const *occlusion, int occlusionMargin,
                                       OcclusionBuffer const *shadowOcclusion, int shadowOcclusionMargin,
                                       MirrorCulling const *mirror, WaterLevels *waterLevels, uint8_t shadowDirections,
                                       SunShadow const *sunShadow, float traceDistance, std::vector<RayItem> *rayItems) const {
  if (!material) {
    return {};
  }

  CullContext context;
  context.cameraFrustum = cameraFrustum;
  context.sunFrustum = sunFrustum;
  context.directions = directionCulling;
  if (cameraFrustum) {
    context.eye = eye; // (without culling, everything is drawn whole)
  }
  context.shadowDirections = shadowDirections;
  context.sunShadow = sunFrustum && shadowOutlineCulling ? sunShadow : nullptr;
  context.fade = chunkFade.enabled && cameraFrustum ? &chunkFade : nullptr;
  context.runGap = directionRunGap;
  // The rings that the chunks are drawn in, nearest first, reach as far as chunks are loaded (at least 32 blocks wide each).
  context.nearestFirst = nearestFirst && context.eye && visibilityRadius > 0;
  context.plantDistance = plantDistance;
  context.ringScale = 1.0f / std::max(32.0f, static_cast<float>(visibilityRadius * CHUNK_SIZE) / static_cast<float>(DEPTH_BUCKETS));
  context.visibility = &visibility;
  context.drawMaterial = material.get();
  context.layers = visibility.getLayers();
  context.occlusion = occlusion;
  context.occlusionMargin = occlusionMargin;
  context.shadowOcclusion = shadowOcclusion;
  context.shadowOcclusionMargin = shadowOcclusionMargin;
  context.collectWater = waterLevels != nullptr;
  context.traceEye = eye;
  context.traceDistance = eye ? traceDistance : 0.0f;
  // The faces that reflection rays hit are the chunks within their reach of the eye: the same list from frame to frame while the eye stays in one cell of the world
  // and the meshes stay as they are, so the structures keep the list and the chunks are not gone through to make it again (see isTracedSetKept()). The list is made for
  // the cell's middle and a reach longer by the half diagonal of a cell, which holds for any eye in the cell.
  // The sun's shadows' casters are kept in the same way, with a margin that the camera and the sun may move by (see CasterRegion): the list is made from the chunks
  // that the region admits, and goes on holding while what the sun's frustum and outline let through stays inside it.
  tracedKept = false;
  pendingKey.valid = false;
  bool keptShadows = false;
  bool const gpuDrawsHere = gpuDraws && gpuDraws->isEnabled() && gpuEntriesKept && gpuAllowed && cameraFrustum && gpuDraws->fits() && !gpuCheck;
  bool const shadowCasters = rayShadowReach > 0.0f && sunFrustum != nullptr && sunShadow != nullptr && eye && gpuDrawsHere && rayKeepAllowed;
  bool const reflections = context.traceDistance > 0.0f;
  if ((reflections || shadowCasters) && eye && (rayShadowReach == 0.0f || shadowCasters)) {
    constexpr float CASTER_MARGIN = 24.0f; // blocks
    float const cellSlack = 0.87f * static_cast<float>(CHUNK_SIZE);
    glm::vec3 const cell = glm::floor(*eye / static_cast<float>(CHUNK_SIZE));
    pendingKey = TracedKey{glm::ivec3(cell), context.traceDistance, shadowCasters ? rayShadowReach : 0.0f, rayTracedConfig, epoch, true};
    context.traceEye = (cell + 0.5f) * static_cast<float>(CHUNK_SIZE);
    context.traceDistance += reflections ? cellSlack : 0.0f;
    bool const outline = shadowOutlineCulling;
    constexpr std::chrono::milliseconds STALE_FOR{100};
    if (staleList && confirmedKey.valid && std::chrono::steady_clock::now() - staleSince >= STALE_FOR) {
      confirmedKey.valid = false;
      staleList = false;
    }
    if (pendingKey == confirmedKey && (!shadowCasters || confirmedRegion.holds(*sunShadow, outline, 0.5f * static_cast<float>(CHUNK_SIZE)))) {
      tracedKept = true;
      keptShadows = shadowCasters;
      context.traceDistance = 0.0f; // (nothing is marked: the structures have them)
    } else if (shadowCasters) {
      pendingRegion = CasterRegion(*sunShadow, CASTER_MARGIN, outline);
      context.casterRegion = &pendingRegion;
      context.rayCenter = context.traceEye ? *context.traceEye : *eye;
    }
  } else if (confirmedKey.valid) {
    confirmedKey.valid = false; // (the structures may be told something else in this frame: what they hold is not the list for a key)
  }

  // What each mirror sees: the same cull as the camera's, from where the mirrored camera is.
  context.mirrorCount = mirror ? mirror->count : 0;
  context.mirror = mirror;
  for (int i = 0; i < context.mirrorCount; ++i) {
    context.mirrorFrustums.emplace_back(mirror->views[static_cast<std::size_t>(i)].cullMatrix);
  }

  // Which chunks can be seen into from the camera: found by searching outwards from the chunk it is in (or from the
  // sky layer, if it is above the terrain). If that can't be done (the chunk isn't loaded), nothing is skipped.
  uint8_t searchKind = 0;
  if (streaming && caveCulling && cameraFrustum && eye && context.layers > 0) {
    // The search is made for the camera's frustum with its planes moved out a little, and kept for as long as the camera's is inside that (a camera that moves, or turns,
    // a little in each frame is then searched for once in a few frames: it was the largest part of a frame's culling), and what streams in is added to what it found.
    // Chunks are still tested against the camera's own frustum when they are drawn. GAME_SEARCH_MARGIN=0 searches for the exact frustum, to compare.
    static float const margin = [] {
      char const *text = std::getenv("GAME_SEARCH_MARGIN");
      return text ? static_cast<float>(std::atof(text)) : 16.0f;
    }();
    context.cullHidden = visibility.search(chunkCoordOf(glm::ivec3(glm::floor(*eye))), *cameraFrustum, true, margin);
    ChunkVisibility::SearchCounts const searched = visibility.takeSearchCounts();
    searchKind = searched.full > 0 ? 1 : (searched.extended > 0 ? 2 : (searched.reused > 0 ? 3 : 0));
  }
  context.testOcclusion = occlusionCulling && cameraFrustum && occlusion && occlusion->isValid();
  context.testShadowOcclusion = shadowOcclusionCulling && sunFrustum && shadowOcclusion && shadowOcclusion->isValid();

  // The GPU culls the opaque meshes of the chunks that are in its table (and draws them), told what this frame sees.
  if (gpuDraws && gpuDraws->isEnabled() && gpuEntriesKept && gpuAllowed && cameraFrustum && gpuDraws->fits()) {
    GpuCullParams &params = gpuDraws->beginFrame();
    uint32_t flags = GpuCullParams::FLAG_CULLING;
    auto copyPlanes = [&](Frustum const &frustum, std::size_t first) {
      for (std::size_t i = 0; i < 6; ++i) {
        params.planes[first + i] = frustum.getPlanes()[i];
      }
    };
    copyPlanes(*cameraFrustum, 0);
    if (context.cullHidden) {
      flags |= GpuCullParams::FLAG_CAVES;
    }
    if (context.eye) {
      flags |= GpuCullParams::FLAG_EYE;
      params.eye = glm::vec4(*context.eye, 1.0f);
    }
    if (context.directions) {
      flags |= GpuCullParams::FLAG_DIRECTIONS;
    }
    if (sunFrustum) {
      flags |= GpuCullParams::FLAG_SUN;
      copyPlanes(*sunFrustum, 6);
    }
    if (context.sunShadow) {
      // (The outline of what is seen, in the sun's clip space, and the matrix that takes a point there.)
      flags |= GpuCullParams::FLAG_HULL;
      for (std::size_t i = 0; i < 4; ++i) {
        params.sunColumns[i] = context.sunShadow->viewProjection[static_cast<glm::length_t>(i)];
      }
      params.margins.z = static_cast<int>(context.sunShadow->hullEdgeCount);
      for (uint32_t i = 0; i < context.sunShadow->hullEdgeCount; ++i) {
        SunShadow::HullEdge const &edge = context.sunShadow->hullEdges[i];
        params.hullEdges[i] = glm::vec4(edge.normal, edge.offset, 0.0f);
      }
    }
    if (context.testOcclusion) {
      flags |= GpuCullParams::FLAG_OCCLUSION;
      for (std::size_t i = 0; i < 4; ++i) {
        params.occlusionColumns[i] = occlusion->getViewProjection()[static_cast<glm::length_t>(i)];
      }
      params.occlusionEye = glm::vec4(occlusion->getEye(), occlusion->isEyeKnown() ? 1.0f : 0.0f);
      params.occlusionInfo = glm::vec4(static_cast<float>(occlusion->getWidth()), static_cast<float>(occlusion->getHeight()), 0.0f, 0.0f);
      params.margins.x = occlusionMargin;
    }
    if (context.testShadowOcclusion) {
      flags |= GpuCullParams::FLAG_SHADOW_OCCLUSION;
      for (std::size_t i = 0; i < 4; ++i) {
        params.shadowColumns[i] = shadowOcclusion->getViewProjection()[static_cast<glm::length_t>(i)];
      }
      params.shadowInfo = glm::vec4(static_cast<float>(shadowOcclusion->getWidth()), static_cast<float>(shadowOcclusion->getHeight()),
                                    shadowOcclusion->getDepthPerUnit(), shadowOcclusion->getDepthGradient().z);
      params.margins.y = shadowOcclusionMargin;
    }
    if (context.fade) {
      flags |= GpuCullParams::FLAG_FADE;
      params.fade = glm::vec4(context.fade->center, context.fade->start, context.fade->end);
    }
    params.margins.w = context.mirrorCount;
    if (context.mirrorCount > 0) {
      params.mirrorArea = glm::vec4(mirror->center, mirror->radius, 0.0f);
      for (int i = 0; i < context.mirrorCount; ++i) {
        auto const index = static_cast<std::size_t>(i);
        copyPlanes(context.mirrorFrustums[index], 12 + 6 * index);
        params.mirrorEye[index] = glm::vec4(mirror->views[index].eye, mirror->views[index].height);
      }
    }
    params.counts.y = flags;
    params.counts.z = static_cast<uint32_t>(visibility.getDimension());
    params.counts.w = visibility.getStamp();
    params.grid = glm::uvec4(static_cast<uint32_t>(std::max(visibility.getDimension() - 1, 0)), static_cast<uint32_t>(context.layers),
                             context.runGap, context.shadowDirections);
    gpuDraws->setPictures(context.testOcclusion ? occlusion : nullptr, context.testShadowOcclusion ? shadowOcclusion : nullptr, material.get());
    std::vector<GpuCellUpdate> cellUpdates;
    bool const reset = visibility.takeGpuUpdates(cellUpdates);
    gpuDraws->setCells(cellUpdates, reset, static_cast<uint32_t>(visibility.getDimension()), static_cast<uint32_t>(context.layers));
    // (When only checking, the CPU draws everything.)
    gpuDraws->setReadback(gpuCheck);
    context.gpuOpaque = !gpuCheck;
    context.gpuCheck = gpuCheck;
    // (While the shadows are traced the shadow map is not drawn: its commands are not made. The check wants them all.)
    if (shadowMapOff && !gpuCheck) {
      params.counts.y |= GpuCullParams::FLAG_NO_SHADOW_PASS;
    }
    // What the rays' structures take of the chunks the GPU draws on its own: the CPU gives it as items that are not drawn.
    context.rayShadows = rayShadowReach > 0.0f && sunFrustum != nullptr && !keptShadows;
    context.rayItems = context.gpuOpaque && eye && (context.rayShadows || context.traceDistance > 0.0f);
    context.rayReach = context.rayShadows ? rayShadowReach + (context.casterRegion ? 0.87f * static_cast<float>(CHUNK_SIZE) : 0.0f) : 0.0f;
    context.rayList = rayItems != nullptr;
  }

  // The chunks are culled in ranges that the calling thread and the workers take one after another (an atomic counter hands them
  // out), each making its draw items in a slice of its own, which are put together in order afterwards: the list comes out as it
  // would from one thread. A job that starts late finds nothing left to take; the caller waits for the ranges that were taken.
  constexpr std::size_t RANGE_SIZE = 2048;
  std::size_t const total = renderables.size();
  std::size_t const rangeCount = (total + RANGE_SIZE - 1) / RANGE_SIZE;
  // The slices are kept from frame to frame, with the room their lists grew to: a frame makes tens of thousands of items, and getting memory for them anew every time
  // (and giving it back, a page at a time) was a part of the frame.
  static std::vector<CullSlice> slicePool;
  if (slicePool.size() < rangeCount) {
    slicePool.resize(rangeCount);
  }
  for (std::size_t i = 0; i < rangeCount; ++i) {
    CullSlice &slice = slicePool[i];
    slice.items.clear();
    slice.rays.clear();
    slice.uncovered = false;
    slice.counts = ChunkDrawCounts{};
    slice.waterLevels = WaterLevels{};
    for (auto &list : slice.expected) {
      list.clear();
    }
  }
  auto job = std::make_shared<CullJob>();
  job->world = this;
  job->context = &context;
  job->slices = slicePool.data();
  job->sliceCount = rangeCount;
  job->rangeSize = RANGE_SIZE;
  job->total = total;
  if (rangeCount > 1) {
    std::size_t helpers = std::min<std::size_t>(rangeCount - 1, workers.getThreadCount());
    for (std::size_t i = 0; i < helpers; ++i) {
      workers.submit([job] { job->work(); }, JobPriority::Immediate, "cull chunks");
    }
  }
  job->work();
  while (job->done.load(std::memory_order_acquire) < rangeCount) {
    std::this_thread::yield();
  }

  ChunkDrawCounts counts;
  counts.search = searchKind;
  bool uncovered = false;
  for (std::size_t i = 0; i < rangeCount; ++i) {
    uncovered = uncovered || slicePool[i].uncovered;
  }
  if (uncovered && context.casterRegion) {
    pendingKey.valid = false; // (what that chunk casts comes with the draw items, which a frame that keeps the list does not give)
  }
  std::size_t const listStart = drawList.size();
  std::size_t itemCount = drawList.size();
  std::size_t rayCount = rayItems ? rayItems->size() : 0;
  for (std::size_t i = 0; i < rangeCount; ++i) {
    itemCount += slicePool[i].items.size();
    rayCount += slicePool[i].rays.size();
  }
  drawList.reserve(itemCount);
  if (rayItems) {
    rayItems->reserve(rayCount);
  }
  for (std::size_t i = 0; i < rangeCount; ++i) {
    CullSlice &slice = slicePool[i];
    drawList.insert(drawList.end(), slice.items.begin(), slice.items.end());
    if (rayItems) {
      rayItems->insert(rayItems->end(), slice.rays.begin(), slice.rays.end());
    }
    counts.seen += slice.counts.seen;
    counts.shadowCasters += slice.counts.shadowCasters;
    counts.hidden += slice.counts.hidden;
    counts.occluded += slice.counts.occluded;
    counts.shadowOccluded += slice.counts.shadowOccluded;
    if (context.gpuCheck) {
      for (std::size_t list = 0; list < slice.expected.size(); ++list) {
        gpuDraws->expect(list, slice.expected[list]);
      }
    }
    if (waterLevels) {
      for (int i = 0; i < slice.waterLevels.size(); ++i) {
        waterLevels->add(slice.waterLevels[i].height, slice.waterLevels[i].weight);
      }
    }
  }
  // GAME_CHECK_ITEMS=1: the chunks are gone through again by the full path and the items are compared with the ones just made (the same, field by field and in
  // order); what the list came to is printed now and then.
  static bool const checkItems = std::getenv("GAME_CHECK_ITEMS") != nullptr;
  if (checkItems) {
    static uint32_t calls = 0;
    // A frame that keeps the sun's casters (CasterRegion): every chunk that the exact test (the frustum and the outline of this frame, from the eye) lets through must
    // be one that the kept list holds (what the region admits, within the reach from the middle of the cell).
    static uint32_t keptFrames = 0;
    static uint32_t builtFrames = 0;
    if (keptShadows && eye && sunFrustum && sunShadow) {
      ++keptFrames;
      std::size_t exact = 0;
      std::size_t missing = 0;
      glm::vec3 const middle = (glm::vec3(confirmedKey.cell) + 0.5f) * static_cast<float>(CHUNK_SIZE);
      float const keptReach = rayShadowReach + 0.87f * static_cast<float>(CHUNK_SIZE);
      for (std::size_t index = 0; index < renderables.size(); ++index) {
        Renderable const &renderable = renderables[index];
        glm::vec3 const origin = renderable.origin();
        glm::vec3 const low = origin + glm::vec3(renderable.bounds.min[0], renderable.bounds.min[1], renderable.bounds.min[2]);
        glm::vec3 const high = origin + glm::vec3(renderable.bounds.max[0], renderable.bounds.max[1], renderable.bounds.max[2]);
        bool const withinReach = glm::distance(*eye, glm::clamp(*eye, low, high)) <= rayShadowReach;
        bool casts = withinReach && sunFrustum->intersectsBox(low, high);
        if (casts && shadowOutlineCulling && !insideShadowHull(*sunShadow, low, high)) {
          casts = false;
        }
        if (!casts) {
          continue;
        }
        ++exact;
        bool const held = confirmedRegion.admits(low, high) && glm::distance(middle, glm::clamp(middle, low, high)) <= keptReach;
        missing += held ? 0 : 1;
      }
      if (missing > 0 || keptFrames % 60 == 0) {
        std::cerr << "CASTERS kept frame " << keptFrames << " (" << builtFrames << " made): " << exact << " casters of this frame, " << missing << " not in the kept list" << std::endl;
      }
    } else if (context.casterRegion) {
      ++builtFrames;
    }
    if (++calls % 120 == 0) {
      CullContext reference = context;
      reference.fastRays = false;
      std::size_t differing = 0;
      std::size_t compared = 0;
      for (std::size_t range = 0; range < rangeCount; ++range) {
        CullSlice other;
        std::size_t const first = range * RANGE_SIZE;
        cullRange(reference, first, std::min(total, first + RANGE_SIZE), other);
        std::vector<DrawItem> const &mine = slicePool[range].items;
        std::vector<RayItem> const &mineRays = slicePool[range].rays;
        if (mineRays.size() != other.rays.size()) {
          ++differing;
        } else {
          for (std::size_t i = 0; i < mineRays.size(); ++i) {
            RayItem const &a = mineRays[i];
            RayItem const &b = other.rays[i];
            ++compared;
            bool const same = a.position == b.position && a.flags == b.flags && a.mesh.serial == b.mesh.serial && a.mesh.indexCount == b.mesh.indexCount &&
                              a.mesh.firstIndex == b.mesh.firstIndex && a.mesh.scale == b.mesh.scale;
            differing += same ? 0 : 1;
          }
        }
        if (mine.size() != other.items.size()) {
          ++differing;
          continue;
        }
        for (std::size_t i = 0; i < mine.size(); ++i) {
          DrawItem const &a = mine[i];
          DrawItem const &b = other.items[i];
          ++compared;
          bool const same = a.model == b.model && a.material == b.material && a.mesh.serial == b.mesh.serial && a.mesh.indexCount == b.mesh.indexCount &&
                            a.mesh.firstIndex == b.mesh.firstIndex && a.passes == b.passes && a.traced == b.traced && a.rayOnly == b.rayOnly &&
                            a.mainDirections == b.mainDirections && a.shadowDirections == b.shadowDirections && a.mirrors == b.mirrors &&
                            a.depthBucket == b.depthBucket;
          differing += same ? 0 : 1;
        }
      }
      std::cerr << "ITEMS check call " << calls << ": " << compared << " items compared, " << differing << " differ" << std::endl;
      // The search that is kept while the camera stays inside its margin, and added to as chunks stream in, against a search made now from nothing for a frustum a little
      // smaller than the camera's (so that the chunks only the corners of the box tests let in are not asked about): everything the exact one reaches must be reached.
      if (context.cullHidden && cameraFrustum && eye) {
        ChunkVisibility exact = visibility;
        exact.search(chunkCoordOf(glm::ivec3(glm::floor(*eye))), cameraFrustum->widened(-3.0f), false, 0.0f);
        std::size_t reachedByExact = 0;
        std::size_t lacking = 0;
        for (Renderable const &renderable : renderables) {
          if (renderable.coord.z < 0 || renderable.coord.z >= context.layers || !exact.isVisible(renderable.coord)) {
            continue;
          }
          ++reachedByExact;
          if (!visibility.isVisible(renderable.coord) || (exact.reachedRegions(renderable.coord) & ~visibility.reachedRegions(renderable.coord)) != 0) {
            ++lacking;
          }
        }
        std::cerr << "SEARCH check call " << calls << ": " << reachedByExact << " chunks reached by a search made now, " << lacking << " not reached by the kept one" << std::endl;
      }
    }
    if (calls % 240 == 0) {
      uint64_t sum = 0;
      std::size_t rayOnly = 0;
      for (std::size_t i = listStart; i < drawList.size(); ++i) {
        DrawItem const &item = drawList[i];
        uint64_t h = 1469598103934665603ull;
        auto mix = [&h](uint64_t value) { h = (h ^ value) * 1099511628211ull; };
        mix(std::bit_cast<uint32_t>(item.model[3].x));
        mix(std::bit_cast<uint32_t>(item.model[3].y));
        mix(std::bit_cast<uint32_t>(item.model[3].z));
        mix(item.mesh.indexCount); // (where a mesh is in the pool depends on the order the chunks were meshed in: not part of what is compared)
        mix(item.passes);
        mix(item.traced ? 1 : 0);
        mix(item.rayOnly ? 1 : 0);
        mix(item.mainDirections);
        mix(item.shadowDirections);
        sum += h;
        rayOnly += item.rayOnly ? 1 : 0;
      }
      std::cerr << "ITEMS call " << calls << ": " << (drawList.size() - listStart) << " items (" << rayOnly << " for rays), hash " << sum << std::endl;
    }
  }
  return counts;
}
