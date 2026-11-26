#include "Planet/EditTools.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>

#include "Math/Integer.hpp"

namespace planet {

namespace {

/** The ground's level of any column of one face, a column of chunks sampled once. */
class Ground {
public:
  Ground(gen::Program const &program, std::size_t entry, VoxelWorld const &world) : program_(program), entry_(entry), world_(world) {}

  std::int32_t levelAt(std::uint8_t face, std::int32_t i, std::int32_t j) {
    ColumnKey const column{face, math::floorDiv<std::int32_t>(i, static_cast<std::int32_t>(chunkCells)), math::floorDiv<std::int32_t>(j, static_cast<std::int32_t>(chunkCells))};
    auto at = columns_.find(column);
    if (at == columns_.end()) {
      std::vector<float> heights(surfaceCount);
      sampleSurface(program_, entry_, world_, ChunkKey{column.face, column.ci, column.cj, 0}, heights);
      at = columns_.emplace(column, std::move(heights)).first;
    }
    auto const pi = static_cast<std::size_t>(math::floorMod<std::int32_t>(i, static_cast<std::int32_t>(chunkCells)) + 1);
    auto const pj = static_cast<std::size_t>(math::floorMod<std::int32_t>(j, static_cast<std::int32_t>(chunkCells)) + 1);
    return surfaceLevel(world_, at->second[pj * paddedCells + pi]);
  }

private:
  gen::Program const &program_;
  std::size_t entry_;
  VoxelWorld const &world_;
  std::map<ColumnKey, std::vector<float>> columns_;
};

std::expected<void, std::string> checkFootprint(VoxelWorld const &world, Cell centre, std::int32_t reach) {
  if (std::optional<std::string> problem = checkVoxelWorld(world)) {
    return std::unexpected(*problem);
  }
  if (!isValid(world.lattice, centre)) {
    return std::unexpected(std::format("the cell (face {}, i {}, j {}) is not one of the lattice's", static_cast<unsigned>(centre.face), centre.i, centre.j));
  }
  auto const cells = static_cast<std::int64_t>(world.lattice.cells);
  if (static_cast<std::int64_t>(centre.i) - reach < 0 || static_cast<std::int64_t>(centre.j) - reach < 0 || static_cast<std::int64_t>(centre.i) + reach >= cells ||
      static_cast<std::int64_t>(centre.j) + reach >= cells) {
    return std::unexpected(std::format("a footprint of {} cells around ({}, {}) crosses the edge of face {}: these tools do not cross a cube's edge", reach, centre.i, centre.j,
                                       static_cast<unsigned>(centre.face)));
  }
  return {};
}

} // namespace

std::expected<std::vector<CellEdit>, std::string> craterEdits(gen::Program const &program, std::size_t entry, VoxelWorld const &world, Cell centre, std::int32_t radius) {
  if (radius < 1 || radius > maxToolRadius) {
    return std::unexpected(std::format("a crater's radius is from 1 to {} cells, not {}", maxToolRadius, radius));
  }
  if (std::expected<void, std::string> const footprint = checkFootprint(world, centre, radius); !footprint) {
    return std::unexpected(footprint.error());
  }
  Ground ground(program, entry, world);
  std::vector<CellEdit> edits;
  for (std::int32_t dj = -radius; dj <= radius; ++dj) {
    for (std::int32_t di = -radius; di <= radius; ++di) {
      std::int64_t const squared = static_cast<std::int64_t>(di) * di + static_cast<std::int64_t>(dj) * dj;
      std::int64_t const room = static_cast<std::int64_t>(radius) * radius - squared;
      if (room < 0) {
        continue;
      }
      auto const depth = static_cast<std::int32_t>(std::floor(std::sqrt(static_cast<double>(room))));
      std::int32_t const surface = ground.levelAt(centre.face, centre.i + di, centre.j + dj);
      for (std::int32_t k = surface; k >= surface - depth; --k) {
        edits.push_back(CellEdit{Cell{centre.face, centre.i + di, centre.j + dj, k}, blocks::air});
      }
    }
  }
  return edits;
}

std::expected<std::vector<CellEdit>, std::string> towerEdits(gen::Program const &program, std::size_t entry, VoxelWorld const &world, Cell centre, std::int32_t halfWidth, std::int32_t height) {
  if (halfWidth < 0 || halfWidth > maxToolRadius) {
    return std::unexpected(std::format("a tower's half width is from 0 to {} cells, not {}", maxToolRadius, halfWidth));
  }
  if (height < 1 || height > maxTowerHeight) {
    return std::unexpected(std::format("a tower's height is from 1 to {} cells, not {}", maxTowerHeight, height));
  }
  if (std::expected<void, std::string> const footprint = checkFootprint(world, centre, halfWidth); !footprint) {
    return std::unexpected(footprint.error());
  }
  Ground ground(program, entry, world);
  std::vector<CellEdit> edits;
  for (std::int32_t dj = -halfWidth; dj <= halfWidth; ++dj) {
    for (std::int32_t di = -halfWidth; di <= halfWidth; ++di) {
      std::int32_t const surface = ground.levelAt(centre.face, centre.i + di, centre.j + dj);
      for (std::int32_t h = 1; h <= height; ++h) {
        edits.push_back(CellEdit{Cell{centre.face, centre.i + di, centre.j + dj, surface + h}, blocks::stone});
      }
    }
  }
  return edits;
}

} // namespace planet
