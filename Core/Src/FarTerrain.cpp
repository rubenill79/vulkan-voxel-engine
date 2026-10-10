#include "Engine/FarTerrain.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>

#include "Engine/Chunk.hpp"

namespace {

constexpr int GRID = FarTerrain::CELLS + 1;   // the corners along one edge of a tile
constexpr int PADDED = FarTerrain::CELLS + 3; // the heights along an edge: the corners and a ring around them

// Ring `level` has tiles this big, in blocks.
int tileSize(int level) {
  return FarTerrain::BASE_TILE_SIZE << level;
}

// A ring's tiles are wanted out to this distance from the focus; the next ring takes over from there. Each ring
// reaches twice as far as the one inside it, like its tiles are twice as big.
float outerRadius(int level) {
  return static_cast<float>((FarTerrain::BASE_TILE_SIZE * 4) << level);
}

// The ring is wanted from this distance on: where the ring inside it ends.
float innerBoundary(int level) {
  return level == 0 ? 0.0f : outerRadius(level) * 0.5f;
}

} // namespace

FarTerrain::FarTerrain(MeshPool &meshPool, ThreadPool &workers)
    : meshPool(meshPool), maxInFlight(std::max(4u, workers.getThreadCount() * 2u)), workers(workers) {}

void FarTerrain::setSampler(Sampler newSampler, uint32_t newPlainTile) {
  sampler = newSampler ? std::make_shared<Sampler const>(std::move(newSampler)) : nullptr;
  plainTile = newPlainTile;
  clear();
}

void FarTerrain::forgetCover() {
  for (auto &[key, tile] : tiles) {
    tile.covered = false;
    tile.coverAsked = false;
  }
}

void FarTerrain::clear() {
  tiles.clear();
  {
    std::lock_guard lock(resultsMutex);
    inFlight -= finished.size();
    finished.clear();
  }
  inFlight -= ready.size();
  ready.clear();
  ++epoch; // jobs still running hand back a result of the old epoch, which is dropped when it comes
  backlog = true;
  scannedRadius = -1.0f;
}

FarTerrainStats FarTerrain::getStats() const {
  FarTerrainStats stats;
  for (auto const &[key, tile] : tiles) {
    if (tile.state == State::Ready) {
      ++stats.tiles;
      stats.triangles += tile.range.indexCount / 3;
    } else {
      ++stats.building;
    }
  }
  return stats;
}

bool FarTerrain::isWanted(int level, glm::ivec2 coord, glm::vec2 focus, float margin) const {
  float size = static_cast<float>(tileSize(level));
  glm::vec2 low = glm::vec2(coord) * size;
  glm::vec2 high = low + size;
  float nearest = glm::distance(focus, glm::clamp(focus, low, high));
  glm::vec2 farthestPoint(std::abs(focus.x - low.x) > std::abs(focus.x - high.x) ? low.x : high.x,
                          std::abs(focus.y - low.y) > std::abs(focus.y - high.y) ? low.y : high.y);
  float farthest = glm::distance(focus, farthestPoint);
  // Wanted if any of it lies in the ring, and beyond where the chunks are drawn.
  return nearest < outerRadius(level) + margin && farthest > std::max(innerBoundary(level), innerRadius) - margin;
}

FarTerrain::BuiltTile FarTerrain::buildTile(Sampler const &sample, uint32_t plainTile, int level, glm::ivec2 coord) {
  int size = tileSize(level);
  int cell = size / CELLS;
  glm::ivec2 origin = coord * size;

  // The terrain at every corner of the tile's grid, and the heights at a ring of corners around it as well, so that
  // the slopes at the tile's edges are worked out from the same points as its neighbours' are.
  std::array<float, PADDED * PADDED> heights;
  std::array<glm::vec3, GRID * GRID> colors;
  std::array<bool, GRID * GRID> reflective;
  for (int j = -1; j <= CELLS + 1; ++j) {
    for (int i = -1; i <= CELLS + 1; ++i) {
      FarTerrainSample terrain = sample(origin.x + i * cell, origin.y + j * cell);
      heights[static_cast<std::size_t>((j + 1) * PADDED + (i + 1))] = terrain.height;
      if (i >= 0 && i <= CELLS && j >= 0 && j <= CELLS) {
        colors[static_cast<std::size_t>(j * GRID + i)] = terrain.color;
        reflective[static_cast<std::size_t>(j * GRID + i)] = terrain.reflective;
      }
    }
  }
  auto heightAt = [&](int i, int j) { return heights[static_cast<std::size_t>((j + 1) * PADDED + (i + 1))]; };

  BuiltTile built;
  // A tile reaches up to 1024 blocks and its heights are fractions of blocks: sixteenths of a block, at most 2048 of them.
  built.mesh.positionUnit = 16.0f;
  built.minHeight = std::numeric_limits<float>::max();
  built.maxHeight = std::numeric_limits<float>::lowest();
  built.mesh.vertices.reserve(static_cast<std::size_t>(GRID * GRID));
  glm::vec2 waterLow(1e30f);
  glm::vec2 waterHigh(-1e30f);
  for (int j = 0; j <= CELLS; ++j) {
    for (int i = 0; i <= CELLS; ++i) {
      float height = heightAt(i, j);
      float slopeX = (heightAt(i + 1, j) - heightAt(i - 1, j)) / static_cast<float>(2 * cell);
      float slopeY = (heightAt(i, j + 1) - heightAt(i, j - 1)) / static_cast<float>(2 * cell);
      glm::vec3 normal = glm::normalize(glm::vec3(-slopeX, -slopeY, 1.0f));
      // The tile's model matrix puts its corner at its place in the world, so positions are relative to it. The
      // texture coordinates point at the middle of the plain tile, well away from its edges.
      built.mesh.vertices.push_back(Vertex::make({static_cast<float>(i * cell), static_cast<float>(j * cell), height},
                                                 built.mesh.positionUnit, colors[static_cast<std::size_t>(j * GRID + i)],
                                                 {0.5f, 0.5f}, plainTile, Vertex::packLighting(normal, 1.0f),
                                                 reflective[static_cast<std::size_t>(j * GRID + i)]));
      built.minHeight = std::min(built.minHeight, height);
      built.maxHeight = std::max(built.maxHeight, height);
      if (reflective[static_cast<std::size_t>(j * GRID + i)]) {
        built.waterHeight = std::max(built.waterHeight, height);
        // (A corner with water has it in the four cells that meet there.)
        waterLow = glm::min(waterLow, glm::vec2(static_cast<float>(std::max(i - 1, 0) * cell), static_cast<float>(std::max(j - 1, 0) * cell)));
        waterHigh = glm::max(waterHigh, glm::vec2(static_cast<float>(std::min(i + 1, CELLS) * cell), static_cast<float>(std::min(j + 1, CELLS) * cell)));
      }
    }
  }

  built.waterLow = waterLow;
  built.waterHigh = waterHigh;

  // Two triangles a cell, counter-clockwise seen from above.
  built.mesh.indices.reserve(static_cast<std::size_t>(CELLS * CELLS * 6));
  for (int j = 0; j < CELLS; ++j) {
    for (int i = 0; i < CELLS; ++i) {
      auto corner = [](int x, int y) { return static_cast<uint32_t>(y * GRID + x); };
      uint32_t a = corner(i, j);
      uint32_t b = corner(i + 1, j);
      uint32_t c = corner(i + 1, j + 1);
      uint32_t d = corner(i, j + 1);
      for (uint32_t index : {a, b, c, a, c, d}) {
        built.mesh.indices.push_back(index);
      }
    }
  }
  return built;
}

void FarTerrain::update(glm::vec3 const &focus, float budgetMs) {
  if (!sampler) {
    return;
  }
  if (!enabled) {
    if (!tiles.empty() || inFlight > 0) {
      clear();
    }
    return;
  }
  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  auto overBudget = [&] { return std::chrono::duration<float, std::milli>(Clock::now() - start).count() >= budgetMs; };
  glm::vec2 focusPoint(focus.x, focus.y);

  // Put the tiles the workers finished on the GPU, as many as the budget allows.
  {
    std::lock_guard lock(resultsMutex);
    for (Result &result : finished) {
      ready.push_back(std::move(result));
    }
    finished.clear();
  }
  std::size_t added = 0;
  while (!ready.empty() && (added == 0 || !overBudget())) {
    Result result = std::move(ready.front());
    ready.pop_front();
    --inFlight;
    if (result.epoch != epoch) {
      continue;
    }
    auto found = tiles.find(result.key);
    if (found == tiles.end() || found->second.state != State::Requested) {
      continue;
    }
    if (result.tile.mesh.indices.empty()) {
      tiles.erase(found);
      continue;
    }
    Tile &tile = found->second;
    tile.mesh = std::make_shared<Mesh const>(meshPool, result.tile.mesh);
    tile.range = tile.mesh->getRange();
    float size = static_cast<float>(tileSize(result.key.z));
    glm::vec2 origin = glm::vec2(result.key.x, result.key.y) * size;
    tile.boxMin = {origin.x, origin.y, result.tile.minHeight};
    tile.boxMax = {origin.x + size, origin.y + size, result.tile.maxHeight};
    tile.waterHeight = result.tile.waterHeight;
    tile.waterLow = origin + result.tile.waterLow;
    tile.waterHigh = origin + result.tile.waterHigh;
    tile.state = State::Ready;
    ++added;
  }

  // Look for tiles to build and tiles to drop, but only when the focus has moved to another cell or the inner radius
  // changed (or the last look was cut short): there are a few hundred tiles to check.
  glm::ivec2 focusCell(static_cast<int>(std::floor(focusPoint.x / 32.0f)),
                       static_cast<int>(std::floor(focusPoint.y / 32.0f)));
  if (focusCell != scannedFocus || innerRadius != scannedRadius) {
    scannedFocus = focusCell;
    scannedRadius = innerRadius;
    backlog = true;
  }
  if (!backlog) {
    return;
  }
  backlog = false;

  struct Candidate {
    glm::ivec3 key;
    float distance;
  };
  std::vector<Candidate> wanted;
  for (int level = 0; level < LEVELS; ++level) {
    float size = static_cast<float>(tileSize(level));
    float reach = outerRadius(level);
    int firstX = static_cast<int>(std::floor((focusPoint.x - reach) / size));
    int lastX = static_cast<int>(std::floor((focusPoint.x + reach) / size));
    int firstY = static_cast<int>(std::floor((focusPoint.y - reach) / size));
    int lastY = static_cast<int>(std::floor((focusPoint.y + reach) / size));
    for (int y = firstY; y <= lastY; ++y) {
      for (int x = firstX; x <= lastX; ++x) {
        glm::ivec3 key(x, y, level);
        if (tiles.contains(key) || !isWanted(level, {x, y}, focusPoint, 0.0f)) {
          continue;
        }
        glm::vec2 center = (glm::vec2(x, y) + 0.5f) * size;
        wanted.push_back({key, glm::distance(focusPoint, center)});
      }
    }
  }
  // The nearest first, so that what is close is built before what is far.
  std::ranges::sort(wanted, [](Candidate const &a, Candidate const &b) { return a.distance < b.distance; });
  for (Candidate const &candidate : wanted) {
    if (inFlight >= maxInFlight) {
      backlog = true;
      break;
    }
    tiles.emplace(candidate.key, Tile{});
    ++inFlight;
    workers.submit(
        [this, key = candidate.key, epoch = epoch, sampler = sampler, plainTile = plainTile] {
          BuiltTile built = buildTile(*sampler, plainTile, key.z, glm::ivec2(key.x, key.y));
          std::lock_guard lock(resultsMutex);
          finished.push_back(Result{key, epoch, std::move(built)});
        },
        // The tiles near the focus are what shows where the chunks aren't ready yet, so they go before generating chunks.
        candidate.key.z <= 1 ? JobPriority::Normal : JobPriority::Background, "far terrain tile");
  }

  // Drop the tiles that are no longer needed, with a margin of a tile so that they aren't dropped and built again
  // when the focus hovers at an edge. One still being built stays listed until its result comes.
  for (auto it = tiles.begin(); it != tiles.end();) {
    int level = it->first.z;
    if (it->second.state == State::Ready &&
        !isWanted(level, {it->first.x, it->first.y}, focusPoint, static_cast<float>(tileSize(level)))) {
      it = tiles.erase(it);
    } else {
      ++it;
    }
  }
}

void FarTerrain::addWaterSurfaces(WaterScreen &screen, Frustum const &frustum) const {
  if (!enabled) {
    return;
  }
  for (auto const &[key, tile] : tiles) {
    if (screen.isWhole()) {
      return;
    }
    if (tile.state != State::Ready || tile.range.indexCount == 0 || !(tile.waterHeight > NO_WATER)) {
      continue;
    }
    if (frustum.intersectsBox(tile.boxMin, tile.boxMax)) {
      // (Only the cells that have water: a tile of land with a lake is a small rectangle.)
      screen.addSurface(tile.waterHeight, tile.waterLow, tile.waterHigh);
    }
  }
}

void FarTerrain::appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *frustum, MirrorCulling const *mirror,
                                 WaterLevels *waterLevels, ChunkFade const *fade) const {
  if (!enabled || !material) {
    return;
  }
  // How many draw lists since a tile's chunks were asked about, at most, before they are asked again (a covered tile may stop being covered when
  // the camera comes back to where chunks were unloaded); the tiles are asked at different times.
  constexpr uint32_t COVER_REFRESH = 16;
  ++drawCount;
  int const mirrorCount = mirror ? mirror->count : 0;
  std::vector<Frustum> mirrorFrustums;
  for (int i = 0; i < mirrorCount; ++i) {
    mirrorFrustums.emplace_back(mirror->views[static_cast<std::size_t>(i)].cullMatrix);
  }
  Material const *drawMaterial = material.get();
  for (auto const &[key, tile] : tiles) {
    if (tile.state != State::Ready || tile.range.indexCount == 0) {
      continue;
    }
    bool const seen = !frustum || frustum->intersectsBox(tile.boxMin, tile.boxMax);
    // The reflections show every tile that is in view of a mirror, above its plane; the fine detail near the camera is
    // added by the chunks, over these.
    uint8_t mirrored = 0;
    for (int i = 0; i < mirrorCount; ++i) {
      if (tile.boxMax.z > mirror->views[static_cast<std::size_t>(i)].height &&
          mirrorFrustums[static_cast<std::size_t>(i)].intersectsBox(tile.boxMin, tile.boxMax)) {
        mirrored = static_cast<uint8_t>(mirrored | (1u << i));
      }
    }
    if (seen && waterLevels && tile.waterHeight > NO_WATER) {
      // A tile is as much water as it is ground, in chunk-sized units.
      float const size = tile.boxMax.x - tile.boxMin.x;
      waterLevels->add(tile.waterHeight, size * size / static_cast<float>(CHUNK_SIZE * CHUNK_SIZE));
    }
    // The chunks are drawn over the tile, so nothing of it is seen where they cover all of the ground under it: leave it out of the camera's picture
    // (the water it has is still counted above: that is the choice of the mirrors).
    bool coveredByChunks = false;
    if (seen && cover && skipCovered) {
      // (Where the chunks dissolve into the tile, they only partly cover it: the tile has to reach no farther than where they start to.)
      bool inside = true;
      if (fade && fade->enabled) {
        glm::vec2 const low(tile.boxMin.x, tile.boxMin.y);
        glm::vec2 const high(tile.boxMax.x, tile.boxMax.y);
        glm::vec2 const farthestPoint(std::abs(fade->center.x - low.x) > std::abs(fade->center.x - high.x) ? low.x : high.x,
                                      std::abs(fade->center.y - low.y) > std::abs(fade->center.y - high.y) ? low.y : high.y);
        inside = glm::distance(fade->center, farthestPoint) <= fade->start;
      }
      if (inside) {
        auto const phase = static_cast<uint32_t>((key.x * 7 + key.y * 13 + key.z * 3) & 0xFFFF);
        if (!tile.coverAsked || (drawCount + phase) % COVER_REFRESH == 0) {
          tile.covered = cover(glm::vec2(tile.boxMin.x, tile.boxMin.y), glm::vec2(tile.boxMax.x, tile.boxMax.y));
          tile.coverAsked = true;
        }
        coveredByChunks = tile.covered;
      }
    }
    bool const drawn = seen && !coveredByChunks;
    if (!drawn && !mirrored) {
      continue;
    }
    glm::mat4 model(1.0f);
    model[3] = glm::vec4(tile.boxMin.x, tile.boxMin.y, 0.0f, 1.0f);
    DrawItem item{model, drawMaterial, tile.range,
                  static_cast<uint8_t>((drawn ? DRAW_BACKDROP : 0) | (mirrored ? DRAW_MIRROR_BACKDROP : 0)),
                  static_cast<uint8_t>(key.z)};
    item.mirrors = mirrored;
    drawList.push_back(item);
  }
}
