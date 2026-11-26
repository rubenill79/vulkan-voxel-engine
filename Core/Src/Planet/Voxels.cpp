#include "Planet/Voxels.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"
#include "Math/Integer.hpp"
#include "Planet/Edits.hpp"

namespace planet {

namespace {

template <class T>
T *take(memory::Arena &arena, std::size_t count) noexcept {
  return static_cast<T *>(arena.allocate(count * sizeof(T), 32));
}

/** The sea's layer: the highest layer that is water, `floor(seaLevel)`. */
std::int32_t seaLayer(VoxelWorld const &world) noexcept { return static_cast<std::int32_t>(std::floor(world.shape.seaLevel)); }

/** An edit that falls inside a chunk's padded block: where, and what. */
struct Application {
  std::size_t at;
  Block block;
};

/**
 * The edits that fall inside the padded block of a chunk (ADR 018, section B). The padded cells of the chunk's own face are the cells of the chunks around it on that face (the 27 of them, their
 * lists walked once), and the padded columns past a face's edge are another face's cells, found one cell at a time (`paddedColumn`'s fold): only a chunk at a face's border has any.
 */
void collectEdits(VoxelWorld const &world, ChunkKey key, EditSnapshot const &edits, std::vector<Application> &out) {
  constexpr auto size = static_cast<std::int32_t>(chunkCells);
  auto const chunks = static_cast<std::int32_t>(world.lattice.cells / chunkCells);
  std::int64_t const firstI = static_cast<std::int64_t>(key.ci) * size - 1;
  std::int64_t const firstJ = static_cast<std::int64_t>(key.cj) * size - 1;
  std::int64_t const k0 = static_cast<std::int64_t>(key.ck) * size - 1;
  for (std::int32_t dk = -1; dk <= 1; ++dk) {
    for (std::int32_t dj = -1; dj <= 1; ++dj) {
      for (std::int32_t di = -1; di <= 1; ++di) {
        ChunkKey const other{key.face, key.ci + di, key.cj + dj, key.ck + dk};
        if (other.ci < 0 || other.cj < 0 || other.ci >= chunks || other.cj >= chunks) {
          continue;
        }
        ChunkEdits const *const list = edits.find(other);
        if (list == nullptr) {
          continue;
        }
        for (std::size_t n = 0; n < list->size(); ++n) {
          Cell const cell = cellOfLocal(other, list->cells[n]);
          std::int64_t const pi = cell.i - firstI;
          std::int64_t const pj = cell.j - firstJ;
          std::int64_t const pk = cell.k - k0;
          if (pi < 0 || pj < 0 || pk < 0 || pi >= paddedCells || pj >= paddedCells || pk >= paddedCells) {
            continue;
          }
          out.push_back({(static_cast<std::size_t>(pk) * paddedCells + static_cast<std::size_t>(pj)) * paddedCells + static_cast<std::size_t>(pi), list->blocks[n]});
        }
      }
    }
  }
  auto const n = static_cast<std::int64_t>(world.lattice.cells);
  if (key.ci != 0 && key.cj != 0 && key.ci != chunks - 1 && key.cj != chunks - 1) {
    return;
  }
  for (std::uint32_t pj = 0; pj < paddedCells; ++pj) {
    for (std::uint32_t pi = 0; pi < paddedCells; ++pi) {
      std::int64_t const i = firstI + pi;
      std::int64_t const j = firstJ + pj;
      if (i >= 0 && i < n && j >= 0 && j < n) {
        continue; // the same face's own cell: the walk above had it
      }
      Cell cell = paddedColumn(world.lattice, key.face, i, j);
      for (std::uint32_t pk = 0; pk < paddedCells; ++pk) {
        cell.k = static_cast<std::int32_t>(k0 + pk);
        if (std::optional<Block> const block = edits.at(cell)) {
          out.push_back({(static_cast<std::size_t>(pk) * paddedCells + pj) * paddedCells + pi, *block});
        }
      }
    }
  }
}

} // namespace

ChunkKey chunkOf(Cell const &cell) noexcept {
  constexpr auto size = static_cast<std::int32_t>(chunkCells);
  ChunkKey key;
  key.face = cell.face;
  key.ci = math::floorDiv<std::int32_t>(cell.i, size);
  key.cj = math::floorDiv<std::int32_t>(cell.j, size);
  key.ck = math::floorDiv<std::int32_t>(cell.k, size);
  return key;
}

glm::dvec3 chunkOrigin(Lattice const &lattice, ChunkKey const &key) noexcept {
  constexpr std::int64_t size = chunkCells;
  return vertexPosition(lattice, key.face, key.ci * size, key.cj * size, key.ck * size);
}

std::vector<ChunkKey> chunksAround(Lattice const &lattice, glm::dvec3 const &position, double radius) {
  std::vector<ChunkKey> keys;
  double const lengthSquared = position.x * position.x + position.y * position.y + position.z * position.z;
  double const length = std::sqrt(lengthSquared);
  if (!(radius > 0.0) || !std::isfinite(radius) || !std::isfinite(length) || !(length > 0.0)) {
    return keys;
  }
  constexpr double spacing = 8.0;
  // A chunk that holds a point of the ball is at least 22 m across, so it holds a sample within 8 m * sqrt(2) of that point: a reach of one more spacing and a half is enough, and two is safe.
  double const reach = radius + 2.0 * spacing;
  auto const steps = static_cast<std::int64_t>(std::ceil(reach / spacing));

  // A tangent basis at the point: any two unit vectors across the radial one will do, and the lattice finds the cells of what they reach.
  glm::dvec3 const up = position / length;
  glm::dvec3 const helper = std::fabs(up.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
  glm::dvec3 const e1 = glm::normalize(glm::cross(helper, up));
  glm::dvec3 const e2 = glm::cross(up, e1);

  std::vector<ChunkKey> columns;
  for (std::int64_t b = -steps; b <= steps; ++b) {
    for (std::int64_t a = -steps; a <= steps; ++a) {
      double const x = static_cast<double>(a) * spacing;
      double const y = static_cast<double>(b) * spacing;
      if (x * x + y * y > reach * reach) {
        continue;
      }
      Cell const cell = cellAt(lattice, position + x * e1 + y * e2);
      ChunkKey key = chunkOf(cell);
      key.ck = 0;
      columns.push_back(key);
    }
  }
  std::stable_sort(columns.begin(), columns.end());
  columns.erase(std::unique(columns.begin(), columns.end()), columns.end());

  // The layers the sphere of the radius spans.
  auto const layerOf = [&](double r) { return static_cast<std::int32_t>(std::clamp(std::floor(r - lattice.baseRadius), -1e9, 1e9)); };
  std::int32_t const lowest = math::floorDiv<std::int32_t>(layerOf(length - radius), static_cast<std::int32_t>(chunkCells));
  std::int32_t const highest = math::floorDiv<std::int32_t>(layerOf(length + radius), static_cast<std::int32_t>(chunkCells));
  for (ChunkKey const &column : columns) {
    for (std::int32_t ck = lowest; ck <= highest; ++ck) {
      ChunkKey key = column;
      key.ck = ck;
      keys.push_back(key);
    }
  }
  // Sorted and unique already: the columns are, `ck` runs up inside each and is the last member of the key.
  return keys;
}

std::optional<std::string> checkVoxelWorld(VoxelWorld const &world) {
  if (std::optional<std::string> problem = checkLattice(world.lattice)) {
    return problem;
  }
  if (std::optional<std::string> problem = checkShape(world.shape)) {
    return problem;
  }
  if (world.lattice.baseRadius != world.shape.radius - 0.5) {
    return std::format("the lattice's base radius ({}) must be half a layer below the planet's radius ({} - 0.5), so that a layer's centre is at an integer height above the sea", world.lattice.baseRadius,
                       world.shape.radius);
  }
  VoxelRules const &rules = world.rules;
  if (rules.soilDepth < 1 || rules.soilDepth > 4096) {
    return std::format("the soil depth must be from 1 to 4096 layers (it is {})", rules.soilDepth);
  }
  if (rules.beach < 0 || rules.beach > 4096) {
    return std::format("the beach must be from 0 to 4096 layers (it is {})", rules.beach);
  }
  if (rules.rockLine > rules.snowLine) {
    return std::format("the rock line ({}) must not be above the snow line ({})", rules.rockLine, rules.snowLine);
  }
  return std::nullopt;
}

std::int32_t surfaceLevel(VoxelWorld const &world, float height) noexcept {
  double const lowest = std::floor(world.shape.lowestHeight);
  double const highest = std::floor(world.shape.highestHeight);
  if (!(height == height)) {
    return static_cast<std::int32_t>(lowest);
  }
  return static_cast<std::int32_t>(std::clamp(std::floor(static_cast<double>(height)), lowest, highest));
}

Block blockAt(VoxelWorld const &world, std::int32_t surface, std::int32_t k) noexcept {
  VoxelRules const &rules = world.rules;
  if (k > surface) {
    return world.shape.hasSea && k <= seaLayer(world) ? blocks::water : blocks::air;
  }
  if (k == surface) {
    if (world.shape.hasSea && surface <= seaLayer(world) + rules.beach) {
      return blocks::sand;
    }
    if (surface >= rules.snowLine) {
      return blocks::snow;
    }
    if (surface >= rules.rockLine) {
      return blocks::stone;
    }
    return blocks::grass;
  }
  // soilDepth - 1 layers of soil under the top (k > surface - soilDepth), computed in 64 bits so that a surface at the int32's edge cannot wrap.
  if (static_cast<std::int64_t>(k) > static_cast<std::int64_t>(surface) - rules.soilDepth) {
    return blocks::soil;
  }
  return blocks::stone;
}

Cell paddedColumn(Lattice const &lattice, unsigned face, std::int64_t i, std::int64_t j) noexcept {
  std::int64_t const n = lattice.cells;
  ENGINE_ASSERT(face < faceCount && i >= -1 && j >= -1 && i <= n && j <= n, "a column within one of the face");
  bool const outsideI = i < 0 || i >= n;
  bool const outsideJ = j < 0 || j >= n;
  if (!outsideI && !outsideJ) {
    return Cell{static_cast<std::uint8_t>(face), static_cast<std::int32_t>(i), static_cast<std::int32_t>(j), 0};
  }
  if (outsideI) {
    Cell const inside{static_cast<std::uint8_t>(face), static_cast<std::int32_t>(std::clamp<std::int64_t>(i, 0, n - 1)), static_cast<std::int32_t>(std::clamp<std::int64_t>(j, 0, n - 1)), 0};
    return neighbour(lattice.cells, inside, i < 0 ? Side::MinusI : Side::PlusI);
  }
  Cell const inside{static_cast<std::uint8_t>(face), static_cast<std::int32_t>(i), static_cast<std::int32_t>(std::clamp<std::int64_t>(j, 0, n - 1)), 0};
  return neighbour(lattice.cells, inside, j < 0 ? Side::MinusJ : Side::PlusJ);
}

std::optional<std::string> checkChunkRequest(VoxelWorld const &world, ChunkKey key) {
  if (std::optional<std::string> problem = checkVoxelWorld(world)) {
    return problem;
  }
  if (!isValid(world.lattice, key)) {
    return std::format("chunk face {} ({}, {}, {}) is not a chunk of the lattice (faces 0 to 5, {} chunks a side)", static_cast<unsigned>(key.face), key.ci, key.cj, key.ck, world.lattice.cells / chunkCells);
  }
  constexpr std::int32_t limit = 1 << 26;
  if (key.ck < -limit || key.ck >= limit) { // a layer index is an int32: the chunk at +limit would start at 32 * 2^26 = 2^31
    return std::format("chunk layer {} is beyond the {} chunks that a layer index holds", key.ck, limit);
  }
  return std::nullopt;
}

void sampleSurface(gen::Program const &program, std::size_t entry, VoxelWorld const &world, ChunkKey key, std::span<float> heights, memory::Arena &arena) noexcept {
  ENGINE_ASSERT(!checkChunkRequest(world, key), "the request passes checkChunkRequest");
  ENGINE_ASSERT(heights.size() == surfaceCount, "one float for each padded column");
  if (heights.size() != surfaceCount) {
    return;
  }
  memory::ScratchScope const scope(arena);
  double *const xs = take<double>(arena, surfaceCount);
  double *const ys = take<double>(arena, surfaceCount);
  double *const zs = take<double>(arena, surfaceCount);
  std::int64_t const firstI = static_cast<std::int64_t>(key.ci) * chunkCells - 1;
  std::int64_t const firstJ = static_cast<std::int64_t>(key.cj) * chunkCells - 1;
  for (std::uint32_t pj = 0; pj < paddedCells; ++pj) {
    for (std::uint32_t pi = 0; pi < paddedCells; ++pi) {
      Cell const column = paddedColumn(world.lattice, key.face, firstI + pi, firstJ + pj);
      glm::dvec3 const direction = cellCentreDirection(world.lattice, column);
      std::size_t const at = static_cast<std::size_t>(pj) * paddedCells + pi;
      xs[at] = world.shape.radius * direction.x;
      ys[at] = world.shape.radius * direction.y;
      zs[at] = world.shape.radius * direction.z;
    }
  }
  gen::Batch batch;
  batch.count = surfaceCount;
  batch.x = xs;
  batch.y = ys;
  batch.z = zs;
  batch.seed = world.shape.seed;
  gen::evaluate(program, entry, batch, heights, arena);
}

ChunkBlocks fillChunk(VoxelWorld const &world, ChunkKey key, std::span<float const> heights, EditSnapshot const *edits) {
  ENGINE_ASSERT(heights.size() == surfaceCount, "one height for each padded column");
  ChunkBlocks chunk;
  chunk.key = key;
  if (heights.size() != surfaceCount) {
    return chunk;
  }
  std::array<std::int32_t, surfaceCount> levels{};
  std::int32_t lowest = std::numeric_limits<std::int32_t>::max();
  std::int32_t highest = std::numeric_limits<std::int32_t>::min();
  for (std::size_t n = 0; n < surfaceCount; ++n) {
    levels[n] = surfaceLevel(world, heights[n]);
    lowest = std::min(lowest, levels[n]);
    highest = std::max(highest, levels[n]);
  }
  chunk.lowestSurface = lowest;
  chunk.highestSurface = highest;

  // The edits that fall in the padded block: with none the chunk is the base's, bit for bit.
  std::vector<Application> applications;
  if (edits != nullptr && !edits->empty()) {
    collectEdits(world, key, *edits, applications);
  }
  bool const edited = !applications.empty();

  // The padded layers are `k0` to `k0 + 33`. A cell is solid up to its column's surface level, and stone below the soil.
  std::int64_t const k0 = static_cast<std::int64_t>(key.ck) * chunkCells - 1;
  std::int64_t const k1 = k0 + paddedCells - 1;
  if (!edited && k0 > highest) {
    // No cell of the padded block is solid: all of it is air, or all of it is water (no face either way), or the sea's surface runs through it.
    bool const wet = world.shape.hasSea && k0 <= seaLayer(world);
    if (!wet || k1 <= seaLayer(world)) {
      chunk.kind = ChunkKind::Empty;
      return chunk;
    }
  }
  if (!edited && k1 <= static_cast<std::int64_t>(lowest) - world.rules.soilDepth) {
    chunk.kind = ChunkKind::Solid; // every cell is stone
    return chunk;
  }
  chunk.kind = ChunkKind::Mixed;
  chunk.blocks.resize(paddedCount);
  for (std::uint32_t pk = 0; pk < paddedCells; ++pk) {
    auto const k = static_cast<std::int32_t>(k0 + pk);
    for (std::uint32_t pj = 0; pj < paddedCells; ++pj) {
      for (std::uint32_t pi = 0; pi < paddedCells; ++pi) {
        chunk.blocks[(static_cast<std::size_t>(pk) * paddedCells + pj) * paddedCells + pi] = blockAt(world, levels[static_cast<std::size_t>(pj) * paddedCells + pi], k);
      }
    }
  }
  if (edited) {
    for (Application const &application : applications) {
      chunk.blocks[application.at] = application.block;
    }
    // The kind again, from the blocks: a chunk dug out of solid rock is mixed, one filled in is solid again.
    Block const first = chunk.blocks.front();
    bool const uniform = std::all_of(chunk.blocks.begin(), chunk.blocks.end(), [first](Block block) { return block == first; });
    if (uniform && (first == blocks::air || first == blocks::water)) {
      chunk.kind = ChunkKind::Empty;
      chunk.blocks.clear();
    } else if (uniform && first == blocks::stone) {
      chunk.kind = ChunkKind::Solid;
      chunk.blocks.clear();
    }
  }
  return chunk;
}

ChunkBlocks generateChunk(gen::Program const &program, std::size_t entry, VoxelWorld const &world, ChunkKey key, memory::Arena &arena, EditSnapshot const *edits) {
  if (std::optional<std::string> const problem = checkChunkRequest(world, key)) {
    ENGINE_CHECK(false, *problem); // a key from a file or a caller's arithmetic: stop here, or (with a handler that returns) give nothing back and read no cell of a face that is not there
    ChunkBlocks refused;
    refused.key = key;
    return refused;
  }
  memory::ScratchScope const scope(arena);
  float *const heights = take<float>(arena, surfaceCount);
  std::span<float> const surface(heights, surfaceCount);
  sampleSurface(program, entry, world, key, surface, arena);
  return fillChunk(world, key, surface, edits);
}

} // namespace planet
