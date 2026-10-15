#include "Engine/ChunkVisibility.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>

#include "Engine/Chunk.hpp"

bool ChunkVisibility::configure(int radius, int newLayers) {
  newLayers = std::max(newLayers, 1);
  int newDimension = std::max(16, static_cast<int>(std::bit_ceil(static_cast<unsigned>(2 * (radius + 2) + 1))));
  if (!cells.empty() && newDimension == dimension && newLayers == layers) {
    return false;
  }
  layers = newLayers;
  dimension = newDimension;
  mask = newDimension - 1;
  cells.assign(static_cast<std::size_t>(dimension) * static_cast<std::size_t>(dimension) *
                   static_cast<std::size_t>(layers + 1),
               Cell{});
  pool.clear();
  freePool.clear();
  gpuResend = gpuTracking;
  gpuUpdates.clear();
  searchHolds = false;
  return true;
}

void ChunkVisibility::clear() {
  searchHolds = false;
  std::ranges::fill(cells, Cell{});
  pool.clear();
  freePool.clear();
  gpuResend = gpuTracking;
  gpuUpdates.clear();
}

void ChunkVisibility::setGpuTracking(bool enabled) {
  if (enabled == gpuTracking) {
    return;
  }
  gpuTracking = enabled;
  gpuUpdates.clear();
  gpuResend = enabled; // (the GPU's copy knows nothing yet)
}

GpuCellUpdate ChunkVisibility::describe(std::size_t index) const {
  Cell const &cell = cells[index];
  GpuCellUpdate update;
  update.index = static_cast<uint32_t>(index);
  update.identity = static_cast<uint32_t>(static_cast<uint16_t>(cell.x)) | (static_cast<uint32_t>(static_cast<uint16_t>(cell.y)) << 16);
  update.stamp = cell.stamp;
  update.state = (cell.entered & 0x7u) | (static_cast<uint32_t>(cell.reached) << GpuCellUpdate::STATE_REACHED_SHIFT) |
                 (cell.known ? GpuCellUpdate::STATE_KNOWN : 0u) | (cell.kind != Kind::Unknown ? GpuCellUpdate::STATE_HOLDS : 0u);
  return update;
}

void ChunkVisibility::noteCell(std::size_t index) {
  if (!gpuTracking || gpuResend) {
    return;
  }
  gpuUpdates.push_back(describe(index));
  if (gpuUpdates.size() > cells.size()) {
    // More changes than there are cells: sending every cell once is less than sending these.
    gpuUpdates.clear();
    gpuResend = true;
  }
}

bool ChunkVisibility::takeGpuUpdates(std::vector<GpuCellUpdate> &updates) {
  updates.clear();
  if (!gpuTracking) {
    return false;
  }
  if (gpuResend) {
    gpuResend = false;
    gpuUpdates.clear();
    for (std::size_t index = 0; index < cells.size(); ++index) {
      Cell const &cell = cells[index];
      if (cell.kind != Kind::Unknown || cell.stamp != 0) {
        updates.push_back(describe(index));
      }
    }
    return true;
  }
  updates.swap(gpuUpdates);
  return false;
}

ChunkVisibility::Cell *ChunkVisibility::slot(int x, int y, int z) {
  if (cells.empty() || z < 0 || z > layers) {
    return nullptr;
  }
  auto plane = static_cast<std::size_t>(dimension) * static_cast<std::size_t>(dimension);
  return &cells[static_cast<std::size_t>(x & mask) + static_cast<std::size_t>(y & mask) * static_cast<std::size_t>(dimension) +
                static_cast<std::size_t>(z) * plane];
}

ChunkVisibility::Cell const *ChunkVisibility::find(int x, int y, int z) const {
  if (cells.empty() || z < 0 || z > layers) {
    return nullptr;
  }
  auto plane = static_cast<std::size_t>(dimension) * static_cast<std::size_t>(dimension);
  Cell const &cell = cells[static_cast<std::size_t>(x & mask) +
                           static_cast<std::size_t>(y & mask) * static_cast<std::size_t>(dimension) +
                           static_cast<std::size_t>(z) * plane];
  return holds(cell, x, y) ? &cell : nullptr;
}

void ChunkVisibility::release(Cell &cell) {
  noteChange(static_cast<std::size_t>(&cell - cells.data()), false, false);
  if (cell.regions != NO_REGIONS) {
    freePool.push_back(cell.regions);
  }
  cell = Cell{};
  noteCell(static_cast<std::size_t>(&cell - cells.data()));
}

ChunkVisibility::Cell *ChunkVisibility::claim(glm::ivec3 const &coord, bool allowSky) {
  if (coord.z > (allowSky ? layers : layers - 1)) {
    return nullptr;
  }
  Cell *cell = slot(coord.x, coord.y, coord.z);
  if (!cell) {
    return nullptr;
  }
  if (!holds(*cell, coord.x, coord.y)) {
    // Empty, or holding a chunk that has been unloaded or is far away: the new one takes the place.
    release(*cell);
    cell->x = static_cast<int16_t>(coord.x);
    cell->y = static_cast<int16_t>(coord.y);
  }
  return cell;
}

void ChunkVisibility::setChunk(glm::ivec3 const &coord, ChunkRegions const &regions) {
  Cell *cell = claim(coord, false);
  if (!cell) {
    return;
  }
  // A chunk that isn't known is one region that touches everything; asking for it needs no pool entry.
  bool const known = !(regions.count == 1 && std::ranges::all_of(regions.faceTiles[0], [](uint64_t tiles) { return tiles == ~uint64_t{0}; }));
  // The same regions as it has (a chunk is meshed again for many reasons that leave its regions as they were): nothing changes, nothing is told.
  if (cell->kind == Kind::Chunk && cell->count == regions.count && cell->known == known) {
    bool same = true;
    if (known && regions.count > 0) {
      same = cell->regions != NO_REGIONS;
      for (int region = 0; same && region < regions.count; ++region) {
        same = pool[cell->regions].faceTiles[static_cast<std::size_t>(region)] == regions.faceTiles[static_cast<std::size_t>(region)];
      }
    }
    if (same) {
      return;
    }
  }
  bool const refinement = cell->kind == Kind::Chunk && !cell->known && known;
  std::size_t const index = static_cast<std::size_t>(cell - cells.data());
  noteChange(index, true, refinement);
  // (A chunk the search went into, whose regions were not known, and now are: what it reached beyond it can only be less than the search found, which is kept (more is
  // drawn for a while, never less), and it is reached in all its regions, since their numbers are not the ones they had.)
  bool const refineReached = refinement && searchHolds && cell->stamp == stamp && (cell->entered & (ENTERED_BIT | START_BIT)) != 0;
  bool const isStart = (cell->entered & START_BIT) != 0;
  cell->kind = Kind::Chunk;
  cell->count = regions.count;
  cell->known = known;
  if (refineReached) {
    cell->reached = static_cast<uint8_t>((1u << (isStart ? std::max<int>(regions.count, 1) : regions.count)) - 1u);
    refinedSince = true;
  }
  if (known && regions.count > 0) {
    if (cell->regions == NO_REGIONS) {
      if (!freePool.empty()) {
        cell->regions = freePool.back();
        freePool.pop_back();
      } else {
        cell->regions = static_cast<uint32_t>(pool.size());
        pool.emplace_back();
      }
    }
    pool[cell->regions] = regions;
  } else if (cell->regions != NO_REGIONS) {
    freePool.push_back(cell->regions);
    cell->regions = NO_REGIONS;
  }
  if (regions.count == 0) {
    cell->known = true; // a chunk with no see-through space at all: known, and nothing in it to reach
  }
  noteCell(static_cast<std::size_t>(cell - cells.data()));
}

void ChunkVisibility::setOpen(glm::ivec3 const &coord) {
  if (Cell *cell = claim(coord, true)) {
    if (cell->kind == Kind::Open) {
      return; // (open air that was open already)
    }
    noteChange(static_cast<std::size_t>(cell - cells.data()), true, false);
    if (cell->regions != NO_REGIONS) {
      freePool.push_back(cell->regions);
      cell->regions = NO_REGIONS;
    }
    cell->kind = Kind::Open;
    cell->count = 1;
    cell->known = false;
    noteCell(static_cast<std::size_t>(cell - cells.data()));
  }
}

void ChunkVisibility::remove(glm::ivec3 const &coord) {
  Cell *cell = slot(coord.x, coord.y, coord.z);
  if (cell && holds(*cell, coord.x, coord.y)) {
    release(*cell);
  }
}

void ChunkVisibility::noteChange(std::size_t index, bool seed, bool refinement) {
  if (!searchHolds || redoNeeded) {
    return;
  }
  Cell const &cell = cells[index];
  // A chunk the last search was in or went into that changes may change what it reached beyond it: the search is made again. One it found outside the view (or did not
  // look at) cannot take anything away; a new one that has a neighbor the search went into may add to what it reached, which is found without starting over.
  if (cell.stamp == stamp && (cell.entered & (ENTERED_BIT | START_BIT)) != 0) {
    redoNeeded = redoNeeded || !refinement;
  } else if (seed && cell.stamp != stamp) {
    if (changedCells.size() < MAX_CHANGED) {
      changedCells.push_back(static_cast<uint32_t>(index));
    } else {
      redoNeeded = true;
    }
  }
}

bool ChunkVisibility::search(glm::ivec3 const &eye, Frustum const &frustum, bool allowReuse, float margin) {
  // Above the terrain the viewer is over the sky layer, whose chunk under it is only where the viewer's own column is.
  bool const above = eye.z > layers;
  glm::ivec3 const start(eye.x, eye.y, above ? layers : eye.z);
  Cell *first = slot(start.x, start.y, start.z);
  if (!first || !holds(*first, start.x, start.y)) {
    searchHolds = false;
    return false;
  }
  // The same chunk, and the camera's frustum inside the one the last search was made with (which was the camera's then, moved out by the margin: a camera that moves a
  // little, or turns, is still inside it): what the search left in the cells holds (their stamps are the current one), and the GPU's copy has it. A chunk that came
  // or changed since is searched into from the chunks next to it that the search was in, and added to what was found: the result is what a search made now with
  // the same frustum would find. Without a margin the planes have to be the same ones.
  bool const sameCamera = searchHolds && searchedEye == eye && searchedAbove == above && searchedMargin == margin &&
                          (margin > 0.0f ? searchedFrustum->contains(frustum, 0.75f * static_cast<float>(dimension * CHUNK_SIZE))
                                         : searchedFrustum->getPlanes() == frustum.getPlanes());
  if (allowReuse && sameCamera && !redoNeeded) {
    ++callsSinceWhole;
    // (A chunk that was refined since keeps more of the view than the exact search finds: the search is made whole again, once, when the camera has been still a while.
    // GAME_NO_SEARCH_SETTLE=1 keeps the superset for ever, as it was, to compare.)
    static bool const noSettle = std::getenv("GAME_NO_SEARCH_SETTLE") != nullptr;
    if (!refinedSince || noSettle || callsSinceWhole < REFINE_REDO_AFTER) {
      if (changedCells.empty()) {
        ++searchCounts.reused;
        return true;
      }
      extend(start);
      ++searchCounts.extended;
      return true;
    }
  }
  refinedSince = false;
  callsSinceWhole = 0;
  ++searchCounts.full;
  if (++stamp == 0) {
    for (Cell &cell : cells) {
      cell.stamp = 0;
    }
    stamp = 1;
    gpuResend = gpuTracking;
  }
  queue.clear();
  touched.clear();
  changedCells.clear();
  redoNeeded = false;
  Frustum const wide = margin > 0.0f ? frustum.widened(margin) : frustum;

  glm::vec3 const chunkSize(static_cast<float>(CHUNK_SIZE));
  Cell *const grid = cells.data();
  auto const stride = static_cast<std::size_t>(dimension);
  std::size_t const plane = stride * stride;
  int const topLayer = layers;

  if (!above) {
    // The viewer's own chunk: everything in it is a place the viewer might be in, so all its regions are reached.
    first->stamp = stamp;
    touched.push_back(static_cast<uint32_t>(first - grid));
    first->entered = START_BIT;
    first->reached = static_cast<uint8_t>((1u << std::max<int>(first->count, 1)) - 1u);
    for (int region = 0; region < std::max<int>(first->count, 1); ++region) {
      queue.push_back(Step{start.x, start.y, start.z, region});
    }
  } else {
    // A line of sight from up there comes down into the sky layer somewhere in view, not necessarily under the viewer
    // (and the chunks between the two are not searched through, since the viewer's chunk isn't in the grid), so
    // every sky chunk that is in view is a place to start from. They are entered from above.
    Cell *sky = grid + plane * static_cast<std::size_t>(topLayer);
    auto const startX = static_cast<int16_t>(start.x);
    auto const startY = static_cast<int16_t>(start.y);
    for (std::size_t i = 0; i < plane; ++i) {
      Cell &cell = sky[i];
      if (cell.kind == Kind::Unknown) {
        continue;
      }
      // The cell remembers its chunk's low 16 bits, which is enough to tell how far it is from the viewer.
      int x = start.x + static_cast<int16_t>(cell.x - startX);
      int y = start.y + static_cast<int16_t>(cell.y - startY);
      glm::vec3 low(static_cast<float>(x * CHUNK_SIZE), static_cast<float>(y * CHUNK_SIZE),
                    static_cast<float>(topLayer * CHUNK_SIZE));
      cell.stamp = stamp;
      touched.push_back(static_cast<uint32_t>(&cell - grid));
      cell.reached = 0;
      if (wide.intersectsBox(low, low + chunkSize)) {
        cell.entered = START_BIT;
        cell.reached = 1;
        queue.push_back(Step{x, y, topLayer, 0});
      } else {
        cell.entered = OUTSIDE_BIT;
      }
    }
  }

  flood(start, wide, false);
  searchedFrustum = wide;
  searchedEye = eye;
  searchedAbove = above;
  searchedMargin = margin;
  searchHolds = true;
  return true;
}

void ChunkVisibility::extend(glm::ivec3 const &start) {
  Cell *const grid = cells.data();
  auto const stride = static_cast<std::size_t>(dimension);
  std::size_t const plane = stride * stride;
  int const cellMask = mask;
  queue.clear();
  touched.clear();
  // Every chunk that came since: where it is relative to the viewer, and from each of its six neighbors that the search was in, the regions it reached are gone from
  // again (stepping from a region that was already done changes nothing there, so only the way into the new chunk is new).
  glm::vec3 const chunkSize(static_cast<float>(CHUNK_SIZE));
  for (uint32_t const index : changedCells) {
    Cell &cell = grid[index];
    if (cell.kind == Kind::Unknown || cell.stamp == stamp) {
      continue; // (gone again, or already looked at by a search that went on from another chunk next to it)
    }
    std::size_t const layer = index / plane;
    auto const cellX = static_cast<int16_t>(cell.x);
    auto const cellY = static_cast<int16_t>(cell.y);
    int const x = start.x + static_cast<int16_t>(cellX - static_cast<int16_t>(start.x));
    int const y = start.y + static_cast<int16_t>(cellY - static_cast<int16_t>(start.y));
    int const z = static_cast<int>(layer);
    if (searchedAbove && z == layers) {
      // Above the terrain every sky chunk that is in view is a place to start from, as the search began.
      cell.stamp = stamp;
      touched.push_back(index);
      cell.reached = 0;
      glm::vec3 const low(static_cast<float>(x * CHUNK_SIZE), static_cast<float>(y * CHUNK_SIZE), static_cast<float>(layers * CHUNK_SIZE));
      if (searchedFrustum->intersectsBox(low, low + chunkSize)) {
        cell.entered = START_BIT;
        cell.reached = 1;
        queue.push_back(Step{x, y, layers, 0});
      } else {
        cell.entered = OUTSIDE_BIT;
      }
      continue;
    }
    for (int face = 0; face < 6; ++face) {
      glm::ivec3 const &direction = FACE_DIRECTIONS[static_cast<std::size_t>(face)];
      int const nx = x + direction.x;
      int const ny = y + direction.y;
      int const nz = z + direction.z;
      if (nz < 0 || nz > layers) {
        continue;
      }
      Cell const &neighbor = grid[static_cast<std::size_t>(nx & cellMask) + static_cast<std::size_t>(ny & cellMask) * stride + static_cast<std::size_t>(nz) * plane];
      if (!holds(neighbor, nx, ny) || neighbor.stamp != stamp || (neighbor.entered & (ENTERED_BIT | START_BIT)) == 0) {
        continue;
      }
      for (int region = 0; region < 8; ++region) {
        if (neighbor.reached & (1u << region)) {
          queue.push_back(Step{nx, ny, nz, region});
        }
      }
    }
  }
  changedCells.clear();
  flood(start, *searchedFrustum, true);
}

void ChunkVisibility::flood(glm::ivec3 const &start, Frustum const &frustum, bool tracking) {
  glm::vec3 const chunkSize(static_cast<float>(CHUNK_SIZE));
  Cell *const grid = cells.data();
  auto const stride = static_cast<std::size_t>(dimension);
  std::size_t const plane = stride * stride;
  int const cellMask = mask;
  int const topLayer = layers;

  // Breadth first: each step is a region of a chunk that the search has reached. From there it goes on through the faces of the chunk
  // that the region touches, into the regions of the chunk beyond that touch the same tiles of the face between them.
  //
  // A line of sight from the viewer only ever moves away from it along each axis, so a step toward the viewer's chunk
  // (or back the way the line came) can't be part of one: those are never taken. That keeps the search from winding
  // back around through tunnels, and it is exact, not a shortcut, since it depends only on where the chunk is. (Above
  // the terrain, `start` is the sky layer over the viewer: lines of sight only go down from there.)
  for (std::size_t head = 0; head < queue.size(); ++head) {
    Step const step = queue[head];
    Cell const &current = grid[static_cast<std::size_t>(step.x & cellMask) +
                               static_cast<std::size_t>(step.y & cellMask) * stride +
                               static_cast<std::size_t>(step.z) * plane];
    unsigned outward = (step.x >= start.x ? 1u : 0u) | (step.x <= start.x ? 2u : 0u) | (step.y >= start.y ? 4u : 0u) |
                       (step.y <= start.y ? 8u : 0u) | (step.z >= start.z ? 16u : 0u) | (step.z <= start.z ? 32u : 0u);
    for (int face = 0; face < 6; ++face) {
      if (!(outward >> face & 1u)) {
        continue;
      }
      uint64_t const mine = tiles(current, step.region, face);
      if (mine == 0) {
        continue; // the region doesn't touch that face of the chunk
      }
      glm::ivec3 const &direction = FACE_DIRECTIONS[static_cast<std::size_t>(face)];
      int nx = step.x + direction.x;
      int ny = step.y + direction.y;
      int nz = step.z + direction.z;
      if (nz < 0 || nz > topLayer) {
        continue;
      }
      Cell &next = grid[static_cast<std::size_t>(nx & cellMask) + static_cast<std::size_t>(ny & cellMask) * stride +
                        static_cast<std::size_t>(nz) * plane];
      if (!holds(next, nx, ny)) {
        continue; // nothing is known there (its column isn't loaded), so it isn't searched through
      }
      if (next.stamp != stamp) {
        next.stamp = stamp;
        touched.push_back(static_cast<uint32_t>(&next - grid));
        next.reached = 0;
        glm::vec3 low(static_cast<float>(nx * CHUNK_SIZE), static_cast<float>(ny * CHUNK_SIZE),
                      static_cast<float>(nz * CHUNK_SIZE));
        if (!frustum.intersectsBox(low, low + chunkSize)) {
          next.entered = OUTSIDE_BIT;
          continue;
        }
        next.entered = 0;
      } else if (next.entered & (OUTSIDE_BIT | START_BIT)) {
        continue;
      }
      // (The chunk is gone into, even if it has nothing to see through there: it is drawn for the faces it has toward this one.)
      if (tracking && (next.entered & ENTERED_BIT) == 0) {
        touched.push_back(static_cast<uint32_t>(&next - grid)); // (a chunk that was looked at before: what it holds changes)
      }
      next.entered = static_cast<uint8_t>(next.entered | ENTERED_BIT);
      int const opposite = oppositeFace(face);
      int const regionCount = std::max<int>(next.count, next.kind == Kind::Chunk && next.known ? 0 : 1);
      for (int region = 0; region < regionCount; ++region) {
        auto const bit = static_cast<uint8_t>(1u << region);
        if ((next.reached & bit) != 0 || (mine & tiles(next, region, opposite)) == 0) {
          continue;
        }
        next.reached = static_cast<uint8_t>(next.reached | bit);
        if (tracking) {
          touched.push_back(static_cast<uint32_t>(&next - grid));
        }
        queue.push_back(Step{nx, ny, nz, region});
      }
    }
  }
  if (gpuTracking) {
    for (uint32_t const index : touched) {
      noteCell(index);
    }
  }
}

bool ChunkVisibility::isVisible(glm::ivec3 const &coord) const {
  Cell const *cell = find(coord.x, coord.y, coord.z);
  if (!cell) {
    return true;
  }
  return cell->stamp == stamp && (cell->entered & (ENTERED_BIT | START_BIT)) != 0;
}

uint8_t ChunkVisibility::reachedRegions(glm::ivec3 const &coord) const {
  Cell const *cell = find(coord.x, coord.y, coord.z);
  if (!cell || !cell->known || cell->stamp != stamp) {
    return 0xFF;
  }
  return cell->reached;
}
