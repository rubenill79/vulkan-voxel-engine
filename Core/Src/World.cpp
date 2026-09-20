#include "Engine/World.hpp"

#include <algorithm>
#include <array>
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

// Save format of a chunk's blocks: either raw, or as runs of one block (a 16-bit length and the block).
constexpr uint8_t ENCODING_RAW = 0;
constexpr uint8_t ENCODING_RUNS = 1;

bool isEmpty(std::span<BlockId const> blocks) {
  return std::ranges::all_of(blocks, [](BlockId id) { return id == BLOCK_AIR; });
}

std::vector<uint8_t> encodeRuns(std::span<BlockId const> blocks) {
  std::vector<uint8_t> runs;
  std::size_t i = 0;
  while (i < blocks.size()) {
    std::size_t length = 1;
    while (i + length < blocks.size() && blocks[i + length] == blocks[i] && length < 0xFFFF) {
      ++length;
    }
    runs.push_back(static_cast<uint8_t>(length));
    runs.push_back(static_cast<uint8_t>(length >> 8));
    runs.push_back(blocks[i]);
    i += length;
  }
  return runs;
}

Chunk decodeChunk(uint8_t encoding, std::span<uint8_t const> data) {
  std::array<BlockId, CHUNK_VOLUME> blocks;
  if (encoding == ENCODING_RAW) {
    if (data.size() != blocks.size()) {
      throw std::runtime_error("a saved chunk has the wrong size!");
    }
    std::copy(data.begin(), data.end(), blocks.begin());
  } else if (encoding == ENCODING_RUNS) {
    if (data.size() % 3 != 0) {
      throw std::runtime_error("a saved chunk is damaged!");
    }
    std::size_t position = 0;
    for (std::size_t i = 0; i < data.size(); i += 3) {
      std::size_t length = std::size_t{data[i]} | (std::size_t{data[i + 1]} << 8);
      if (position + length > blocks.size()) {
        throw std::runtime_error("a saved chunk is damaged!");
      }
      std::fill_n(blocks.begin() + static_cast<std::ptrdiff_t>(position), length, data[i + 2]);
      position += length;
    }
    if (position != blocks.size()) {
      throw std::runtime_error("a saved chunk is damaged!");
    }
  } else {
    throw std::runtime_error("a saved chunk uses an unknown encoding!");
  }
  Chunk chunk;
  chunk.setBlocks(blocks);
  return chunk;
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
  minChunk = glm::ivec3(std::numeric_limits<int>::max());
  maxChunk = glm::ivec3(std::numeric_limits<int>::min());
}

void World::save(BinaryWriter &out) const {
  // Chunks with nothing in them are the same as missing ones, so they aren't written. In a fixed order, so that
  // saving the same world twice gives the same bytes.
  std::vector<glm::ivec3> coords;
  for (auto const &[coord, entry] : chunks) {
    if (!isEmpty(entry.chunk.getBlocks())) {
      coords.push_back(coord);
    }
  }
  std::ranges::sort(coords, [](glm::ivec3 const &a, glm::ivec3 const &b) {
    return std::tie(a.z, a.y, a.x) < std::tie(b.z, b.y, b.x);
  });

  out.writeU32(static_cast<uint32_t>(coords.size()));
  for (glm::ivec3 const &coord : coords) {
    std::span<BlockId const> blocks = chunks.at(coord).chunk.getBlocks();
    out.writeI32(coord.x);
    out.writeI32(coord.y);
    out.writeI32(coord.z);

    std::vector<uint8_t> runs = encodeRuns(blocks);
    if (runs.size() < blocks.size()) {
      out.writeU8(ENCODING_RUNS);
      out.writeU32(static_cast<uint32_t>(runs.size()));
      out.writeBytes(runs);
    } else {
      out.writeU8(ENCODING_RAW);
      out.writeU32(static_cast<uint32_t>(blocks.size()));
      out.writeBytes(blocks);
    }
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
    uint8_t encoding = in.readU8();
    uint32_t size = in.readU32();
    loaded.emplace_back(coord, decodeChunk(encoding, in.readBytes(size)));
  }

  clear();
  for (auto &[coord, chunk] : loaded) {
    setChunk(coord, std::move(chunk));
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
  workers.submit([this, coord, version = entry.version, epoch = epoch, blocks = PaddedBlocks(entry.chunk, neighbours),
                  types = blockTypes] {
    ChunkMeshes meshes = meshPadded(blocks, *types);
    std::lock_guard lock(resultsMutex);
    finished.push_back(MeshResult{coord, version, epoch, std::move(meshes)});
  });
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
