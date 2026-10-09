#include "Engine/World.hpp"

#include <algorithm>
#include <cassert>
#include <cstdlib>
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

    if (!drawable) {
      // Remove it by moving the last renderable into its place, and tell that renderable's chunk.
      uint32_t index = entry.renderable;
      entry.renderable = NO_RENDERABLE;
      if (index != renderables.size() - 1) {
        renderables[index] = std::move(renderables.back());
        renderableMeshes[index] = std::move(renderableMeshes.back());
        chunks.find(renderables[index].coord)->second.renderable = index;
      }
      renderables.pop_back();
      renderableMeshes.pop_back();
      boundsDirty = true;
      return;
    }
    locate(meshes);
    Renderable &renderable = renderables[entry.renderable];
    renderable.bounds = bounds;
    renderable.waterLevels = waterLevels;
    renderableMeshes[entry.renderable] = std::move(meshes);
  } else if (drawable) {
    boundsDirty = true;
    entry.renderable = static_cast<uint32_t>(renderables.size());
    locate(meshes);
    renderables.push_back(Renderable{coord, bounds, waterLevels});
    renderableMeshes.push_back(std::move(meshes));
  } else {
    return;
  }

  count(renderableMeshes[entry.renderable], true);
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
};

// What culling one range of renderables made: their draw items, and what it counted along the way.
struct World::CullSlice {
  std::vector<DrawItem> items;
  ChunkDrawCounts counts;
  WaterLevels waterLevels;
};

// A frame's culling as a job that any number of threads share (see appendDrawItems()). It is owned by shared pointer, and by the
// threads that were asked to help as well as by the caller, because a helper can start after the caller is done: it then finds no
// range left to take, and touches nothing but the job.
struct World::CullJob {
  World const *world = nullptr;
  CullContext const *context = nullptr; // only used to work on a range that was taken, which the caller waits for
  std::vector<CullSlice> slices;
  std::size_t rangeSize = 0;
  std::size_t total = 0;
  std::atomic<std::size_t> next{0};
  std::atomic<std::size_t> done{0};

  void work() {
    while (true) {
      std::size_t range = next.fetch_add(1, std::memory_order_relaxed);
      if (range >= slices.size()) {
        return;
      }
      std::size_t first = range * rangeSize;
      world->cullRange(*context, first, std::min(total, first + rangeSize), slices[range]);
      done.fetch_add(1, std::memory_order_release);
    }
  }
};

// Whether a box, seen from the sun (the map's clip space), touches the outline of what is seen: if it lies outside one of the
// polygon's edges, it does not.
static bool insideShadowHull(SunShadow const &shadow, glm::vec3 const &boxMin, glm::vec3 const &boxMax) {
  if (shadow.hullEdgeCount == 0) {
    return true;
  }
  glm::mat4 const &m = shadow.viewProjection;
  glm::vec3 const middle = 0.5f * (boxMin + boxMax);
  glm::vec3 const half = 0.5f * (boxMax - boxMin);
  glm::vec2 const center(m[0][0] * middle.x + m[1][0] * middle.y + m[2][0] * middle.z + m[3][0],
                         m[0][1] * middle.x + m[1][1] * middle.y + m[2][1] * middle.z + m[3][1]);
  glm::vec2 const reach(std::abs(m[0][0]) * half.x + std::abs(m[1][0]) * half.y + std::abs(m[2][0]) * half.z,
                        std::abs(m[0][1]) * half.x + std::abs(m[1][1]) * half.y + std::abs(m[2][1]) * half.z);
  for (uint32_t i = 0; i < shadow.hullEdgeCount; ++i) {
    SunShadow::HullEdge const &edge = shadow.hullEdges[i];
    // The nearest the box's outline comes to the inside of the edge.
    if (glm::dot(edge.normal, center) - (std::abs(edge.normal.x) * reach.x + std::abs(edge.normal.y) * reach.y) > edge.offset) {
      return false;
    }
  }
  return true;
}

void World::cullRange(CullContext const &context, std::size_t first, std::size_t last, CullSlice &out) const {
  Frustum const *cameraFrustum = context.cameraFrustum;
  Frustum const *sunFrustum = context.sunFrustum;
  ChunkDrawCounts &counts = out.counts;
  out.items.reserve((last - first) / 2);
  for (std::size_t index = first; index < last; ++index) {
    Renderable const &renderable = renderables[index];
    glm::vec3 const origin = renderable.origin();

    // The box around the chunk's geometry, not the whole chunk: a cave's mesh is only as tall as the cave.
    glm::vec3 const boxMin = origin + glm::vec3(renderable.bounds.min[0], renderable.bounds.min[1], renderable.bounds.min[2]);
    glm::vec3 const boxMax = origin + glm::vec3(renderable.bounds.max[0], renderable.bounds.max[1], renderable.bounds.max[2]);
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
      if (item.passes != 0 || traced) {
        out.items.push_back(item);
      }
      counts.shadowCasters += drawShadow;
    };
    addOpaque(meshes.opaqueRange, true);
    if (!meshes.parts.empty()) {
      uint8_t reached = 0xFF;
      if (searched && reachable) {
        reached = context.visibility->reachedRegions(renderable.coord);
      }
      for (std::size_t region = 0; region < meshes.parts.size(); ++region) {
        addOpaque(meshes.parts[region].range, ((reached >> region) & 1u) != 0);
      }
    }
    // The sun's shadow map draws the merged faces of the chunk, whole chunks of them at once.
    if (casts && hasShadowMesh) {
      MeshRange const &shadowRange = meshes.shadowRange;
      DrawItem item{model, context.drawMaterial, shadowRange, DRAW_SHADOW};
      bool drawShadow = true;
      FaceGroups const &groups = shadowRange.faceGroups;
      if (context.directions && faceGroupIndices(groups, ALL_FACE_DIRECTIONS) == shadowRange.indexCount) {
        item.shadowDirections = joinSmallGaps(context.shadowDirections, groups, context.runGap);
        drawShadow = faceGroupIndices(groups, item.shadowDirections) > 0;
      }
      if (drawShadow) {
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
                                       SunShadow const *sunShadow, float traceDistance) const {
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

  // What each mirror sees: the same cull as the camera's, from where the mirrored camera is.
  context.mirrorCount = mirror ? mirror->count : 0;
  context.mirror = mirror;
  for (int i = 0; i < context.mirrorCount; ++i) {
    context.mirrorFrustums.emplace_back(mirror->views[static_cast<std::size_t>(i)].proj *
                                        mirror->views[static_cast<std::size_t>(i)].view);
  }

  // Which chunks can be seen into from the camera: found by searching outwards from the chunk it is in (or from the
  // sky layer, if it is above the terrain). If that can't be done (the chunk isn't loaded), nothing is skipped.
  if (streaming && caveCulling && cameraFrustum && eye && context.layers > 0) {
    context.cullHidden = visibility.search(chunkCoordOf(glm::ivec3(glm::floor(*eye))), *cameraFrustum);
  }
  context.testOcclusion = occlusionCulling && cameraFrustum && occlusion && occlusion->isValid();
  context.testShadowOcclusion = shadowOcclusionCulling && sunFrustum && shadowOcclusion && shadowOcclusion->isValid();

  // The chunks are culled in ranges that the calling thread and the workers take one after another (an atomic counter hands them
  // out), each making its draw items in a slice of its own, which are put together in order afterwards: the list comes out as it
  // would from one thread. A job that starts late finds nothing left to take; the caller waits for the ranges that were taken.
  constexpr std::size_t RANGE_SIZE = 2048;
  std::size_t const total = renderables.size();
  std::size_t const rangeCount = (total + RANGE_SIZE - 1) / RANGE_SIZE;
  auto job = std::make_shared<CullJob>();
  job->world = this;
  job->context = &context;
  job->slices.resize(rangeCount);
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
  std::size_t itemCount = drawList.size();
  for (CullSlice const &slice : job->slices) {
    itemCount += slice.items.size();
  }
  drawList.reserve(itemCount);
  for (CullSlice &slice : job->slices) {
    drawList.insert(drawList.end(), slice.items.begin(), slice.items.end());
    counts.seen += slice.counts.seen;
    counts.shadowCasters += slice.counts.shadowCasters;
    counts.hidden += slice.counts.hidden;
    counts.occluded += slice.counts.occluded;
    counts.shadowOccluded += slice.counts.shadowOccluded;
    if (waterLevels) {
      for (int i = 0; i < slice.waterLevels.size(); ++i) {
        waterLevels->add(slice.waterLevels[i].height, slice.waterLevels[i].weight);
      }
    }
  }
  return counts;
}
