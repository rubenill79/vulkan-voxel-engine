#include "Planet/Sampler.hpp"

#include <format>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"

namespace planet {

namespace {

template <class T>
T *take(memory::Arena &arena, std::size_t count) noexcept {
  return static_cast<T *>(arena.allocate(count * sizeof(T), 32));
}

} // namespace

std::optional<std::string> checkTileRequest(Shape const &shape, TileKey key) {
  if (std::optional<std::string> problem = checkShape(shape)) {
    return problem;
  }
  if (!isValid(key)) {
    return std::format("{} is not a tile of a planet", describe(key));
  }
  if (key.level > shape.finestLevel) {
    return std::format("{} is finer than the planet's finest level ({})", describe(key), shape.finestLevel);
  }
  return std::nullopt;
}

void sampleRows(gen::Program const &program, std::size_t entry, Shape const &shape, TileKey key, std::size_t firstRow, std::size_t lastRow, std::span<float> out,
                memory::Arena &arena) noexcept {
  ENGINE_ASSERT(!checkTileRequest(shape, key), "the request passes checkTileRequest");
  std::size_t const side = static_cast<std::size_t>(shape.cells) + 3;
  ENGINE_ASSERT(firstRow <= lastRow && lastRow <= side, "the rows are in the tile");
  std::size_t const rows = lastRow - firstRow;
  std::size_t const points = rows * side;
  ENGINE_ASSERT(out.size() == points, "the output holds one float for each sample of the rows");
  if (points == 0 || out.size() != points) {
    return;
  }
  memory::ScratchScope const scope(arena);
  double *const xs = take<double>(arena, points);
  double *const ys = take<double>(arena, points);
  double *const zs = take<double>(arena, points);
  // The tangent of a face coordinate depends on one axis only, so it is made once for each column and each row: the same numbers `sampleDirection` makes sample by sample.
  double *const columnTangent = take<double>(arena, side);
  double *const rowTangent = take<double>(arena, rows);
  for (std::size_t column = 0; column < side; ++column) {
    auto const a = static_cast<std::int32_t>(column) - 1;
    columnTangent[column] = tangentCoordinate(faceCoordinate(key.i, a, key.level, shape.cells));
  }
  for (std::size_t row = firstRow; row < lastRow; ++row) {
    auto const b = static_cast<std::int32_t>(row) - 1;
    rowTangent[row - firstRow] = tangentCoordinate(faceCoordinate(key.j, b, key.level, shape.cells));
  }
  for (std::size_t row = firstRow; row < lastRow; ++row) {
    std::size_t const base = (row - firstRow) * side;
    for (std::size_t column = 0; column < side; ++column) {
      glm::dvec3 const direction = normalizedDirection(cubePoint(key.face, columnTangent[column], rowTangent[row - firstRow]));
      xs[base + column] = shape.radius * direction.x;
      ys[base + column] = shape.radius * direction.y;
      zs[base + column] = shape.radius * direction.z;
    }
  }
  gen::Batch batch;
  batch.count = points;
  batch.x = xs;
  batch.y = ys;
  batch.z = zs;
  batch.seed = shape.seed;
  gen::evaluate(program, entry, batch, out, arena);
}

void finishRange(TileSamples &samples) noexcept {
  bool any = false;
  float lowest = 0.0f;
  float highest = 0.0f;
  for (std::int32_t b = 0; b <= static_cast<std::int32_t>(samples.cells); ++b) {
    for (std::int32_t a = 0; a <= static_cast<std::int32_t>(samples.cells); ++a) {
      float const value = samples.at(a, b);
      if (value != value) {
        continue;
      }
      if (!any) {
        lowest = value;
        highest = value;
        any = true;
      } else {
        lowest = value < lowest ? value : lowest;
        highest = value > highest ? value : highest;
      }
    }
  }
  samples.lowest = lowest;
  samples.highest = highest;
}

void applyTileEdits(TileSamples &samples, TileEdits const &edits) noexcept {
  ENGINE_ASSERT(edits.delta.size() == samples.heights.size(), "the edits are for the tile's grid");
  if (edits.delta.size() != samples.heights.size()) {
    return;
  }
  for (std::size_t n = 0; n < samples.heights.size(); ++n) {
    samples.heights[n] += edits.delta[n];
  }
  finishRange(samples);
}

TileSamples sampleTile(gen::Program const &program, std::size_t entry, Shape const &shape, TileKey key, memory::Arena &arena) {
  ENGINE_CHECK(!checkTileRequest(shape, key), "the request passes checkTileRequest");
  TileSamples samples;
  samples.key = key;
  samples.cells = shape.cells;
  samples.side = shape.cells + 3;
  samples.heights.resize(sampleCount(shape));
  sampleRows(program, entry, shape, key, 0, samples.side, samples.heights, arena);
  finishRange(samples);
  return samples;
}

} // namespace planet
