#include "Engine/ChunkVisibility.hpp"

#include <algorithm>
#include <array>
#include <bit>

#include "Engine/Chunk.hpp"

namespace {

// Which bit of a chunk's connectivity belongs to each pair of faces, as a table so that the search doesn't have to
// work it out for every step.
constexpr std::array<std::array<uint8_t, 6>, 6> PAIR_BITS = [] {
  std::array<std::array<uint8_t, 6>, 6> table{};
  for (int a = 0; a < 6; ++a) {
    for (int b = 0; b < 6; ++b) {
      table[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] =
          a == b ? uint8_t{0} : static_cast<uint8_t>(facePairIndex(a, b));
    }
  }
  return table;
}();

} // namespace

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
  return true;
}

void ChunkVisibility::clear() { std::ranges::fill(cells, Cell{}); }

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
    *cell = Cell{};
    cell->x = static_cast<int16_t>(coord.x);
    cell->y = static_cast<int16_t>(coord.y);
  }
  return cell;
}

void ChunkVisibility::setChunk(glm::ivec3 const &coord, uint16_t connectivity) {
  if (Cell *cell = claim(coord, false)) {
    cell->kind = Kind::Chunk;
    cell->connectivity = connectivity;
  }
}

void ChunkVisibility::setOpen(glm::ivec3 const &coord) {
  if (Cell *cell = claim(coord, true)) {
    cell->kind = Kind::Open;
    cell->connectivity = ALL_FACES_CONNECTED;
  }
}

void ChunkVisibility::remove(glm::ivec3 const &coord) {
  Cell *cell = slot(coord.x, coord.y, coord.z);
  if (cell && holds(*cell, coord.x, coord.y)) {
    *cell = Cell{};
  }
}

bool ChunkVisibility::search(glm::ivec3 const &eye, Frustum const &frustum) {
  // Above the terrain the viewer is over the sky layer, whose chunk under it is only where the viewer's own column is.
  bool const above = eye.z > layers;
  glm::ivec3 const start(eye.x, eye.y, above ? layers : eye.z);
  Cell *first = slot(start.x, start.y, start.z);
  if (!first || !holds(*first, start.x, start.y)) {
    return false;
  }
  if (++stamp == 0) {
    for (Cell &cell : cells) {
      cell.stamp = 0;
    }
    stamp = 1;
  }
  queue.clear();

  glm::vec3 const chunkSize(static_cast<float>(CHUNK_SIZE));
  Cell *const grid = cells.data();
  auto const stride = static_cast<std::size_t>(dimension);
  std::size_t const plane = stride * stride;
  int const cellMask = mask;
  int const topLayer = layers;

  if (!above) {
    first->stamp = stamp;
    first->entered = START_BIT;
    queue.push_back(Step{start.x, start.y, start.z, -1});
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
      if (frustum.intersectsBox(low, low + chunkSize)) {
        cell.entered = START_BIT;
        queue.push_back(Step{x, y, topLayer, 4});
      } else {
        cell.entered = OUTSIDE_BIT;
      }
    }
  }

  // Breadth first: each step is a chunk and the face it was entered by (a chunk is stepped once per face it can be
  // entered by). From there the search goes on through the faces that the entry face can be seen through to.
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
      if (!(outward >> face & 1u) || face == step.face) {
        continue;
      }
      if (step.face >= 0 && !(current.connectivity >> PAIR_BITS[static_cast<std::size_t>(step.face)][static_cast<std::size_t>(face)] & 1u)) {
        continue;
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
      int entry = oppositeFace(face);
      auto bit = static_cast<uint8_t>(1u << entry);
      if (next.entered & bit) {
        continue;
      }
      next.entered = static_cast<uint8_t>(next.entered | bit);
      queue.push_back(Step{nx, ny, nz, entry});
    }
  }
  return true;
}

bool ChunkVisibility::isVisible(glm::ivec3 const &coord) const {
  Cell const *cell = find(coord.x, coord.y, coord.z);
  if (!cell) {
    return true;
  }
  return cell->stamp == stamp && (cell->entered & (ENTRY_BITS | START_BIT)) != 0;
}
