#include "Gen/Tile.hpp"

#include <cmath>
#include <format>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"

namespace gen {

std::optional<std::string> checkTile(TileRequest const &request) {
  if (request.count < 2 || request.count > maxTileSamples) {
    return std::format("a tile has {} samples along a side, not from 2 to {}", request.count, maxTileSamples);
  }
  if (!std::isfinite(request.spacing) || request.spacing <= 0.0) {
    return std::format("a tile's spacing is {}, not a finite number above 0", request.spacing);
  }
  if (!std::isfinite(request.originX) || !std::isfinite(request.originY)) {
    return "a tile's origin is not a finite place";
  }
  // The last sample must still be a finite place.
  double const far = static_cast<double>(request.count - 1) * request.spacing;
  if (!std::isfinite(request.originX + far) || !std::isfinite(request.originY + far)) {
    return "a tile reaches past the largest number the world can name";
  }
  return std::nullopt;
}

void sampleTileRows(Generator const &generator, TileRequest const &request, std::size_t firstRow, std::size_t lastRow, std::span<float> out,
                    memory::Arena &arena) noexcept {
  ENGINE_ASSERT(firstRow <= lastRow && lastRow <= request.count, "the rows are in the tile");
  std::size_t const columns = request.count;
  std::size_t const points = (lastRow - firstRow) * columns;
  ENGINE_ASSERT(out.size() == points, "the output holds one float for each sample of the rows");
  if (points == 0 || out.size() != points) {
    return;
  }
  memory::ScratchScope const scope(arena);
  double *const xs = detail::take<double>(arena, points);
  double *const ys = detail::take<double>(arena, points);
  double *const zs = detail::take<double>(arena, points);
  for (std::size_t row = firstRow; row < lastRow; ++row) {
    double const y = request.originY + static_cast<double>(row) * request.spacing;
    std::size_t const base = (row - firstRow) * columns;
    for (std::size_t column = 0; column < columns; ++column) {
      xs[base + column] = request.originX + static_cast<double>(column) * request.spacing;
      ys[base + column] = y;
      zs[base + column] = 0.0;
    }
  }
  Batch batch;
  batch.count = points;
  batch.x = xs;
  batch.y = ys;
  batch.z = zs;
  batch.seed = request.seed;
  evaluate(generator.program, generator.surfaceEntry, batch, out, arena);
}

TileSamples sampleTile(Generator const &generator, TileRequest const &request, memory::Arena &arena) {
  ENGINE_CHECK(!checkTile(request), "the request passes checkTile");
  TileSamples tile;
  tile.request = request;
  tile.heights.resize(static_cast<std::size_t>(request.count) * request.count);
  sampleTileRows(generator, request, 0, request.count, tile.heights, arena);
  return tile;
}

float shownHeight(Generator const &generator, float field) noexcept {
  auto const lowest = static_cast<float>(generator.surfaceLowest);
  auto const highest = static_cast<float>(generator.surfaceHighest);
  float shown = field;
  if (!(shown > lowest)) {
    shown = lowest; // below it, and a NaN
  } else if (shown > highest) {
    shown = highest;
  }
  if (generator.hasSea) {
    auto const sea = static_cast<float>(generator.seaLevel);
    if (shown < sea) {
      shown = sea;
    }
  }
  return shown;
}

} // namespace gen
