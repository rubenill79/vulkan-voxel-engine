#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Gen/Generator.hpp"
#include "Memory/Arena.hpp"

/**
 * @file
 * A tile of the generator's own samples (Docs/adr/014-generation-graph.md, section E): the surface field of a compiled document evaluated on a square grid
 * of points. **It is not an approximation of the terrain: it is the terrain at those points**, the very function that `generateColumn` floors into
 * blocks, and the far-terrain model of the plan is this same function on a bigger grid. Pure: no jobs, no graphics; `Gen/Preview.hpp` runs it on the
 * job system and the scene turns it into a mesh.
 */
namespace gen {

/** @brief The most samples along one side of a tile: 2,048 x 2,048 floats are 16 MiB. */
inline constexpr std::uint32_t maxTileSamples = 2'048;

/** @brief Which tile: `count` x `count` samples, `spacing` apart, the first at (`originX`, `originY`) in the world's plane. */
struct TileRequest {
  double originX = 0.0;
  double originY = 0.0;
  /** The distance between two samples, in blocks. Finite and positive. */
  double spacing = 4.0;
  /** How many samples along each side: 2 to `maxTileSamples`. */
  std::uint32_t count = 256;
  /** Which world. */
  std::uint32_t seed = 0;

  friend bool operator==(TileRequest const &, TileRequest const &) = default;
};

/**
 * @brief A sentence that says what is wrong with a request, or nothing if it can be sampled. A request comes from a scene file or an inspector, so nothing
 * that a file can hold reaches an `ENGINE_CHECK` here.
 */
std::optional<std::string> checkTile(TileRequest const &request);

/** @brief The samples of a tile: the surface field's value at each point, row by row (`heights[row * count + column]`, a row is a step in y). */
struct TileSamples {
  TileRequest request;
  std::vector<float> heights;

  float at(std::uint32_t column, std::uint32_t row) const { return heights[static_cast<std::size_t>(row) * request.count + column]; }
};

/**
 * @brief Evaluate rows `firstRow` to `lastRow` (exclusive) of a tile into `out`, which has `(lastRow - firstRow) * count` floats. The surface field before it is
 * floored: what the rules call the ground, as a real number.
 *
 * Each sample is a pure function of its place and the seed: the position is `origin + index * spacing` in `double`, and the graph's lanes do not see each other,
 * so any rows in any order and any number of threads give the same bits (`ENGINE_ASSERT`: the rows are in the tile and `out` is the right size). Not thread-safe for
 * one arena; any number of threads may sample with the same generator, each with its own.
 */
void sampleTileRows(Generator const &generator, TileRequest const &request, std::size_t firstRow, std::size_t lastRow, std::span<float> out,
                    memory::Arena &arena = memory::threadScratch()) noexcept;

/** @brief The whole tile, on the calling thread: the reference that the service's pieces must add up to. The request must pass `checkTile`. */
TileSamples sampleTile(Generator const &generator, TileRequest const &request, memory::Arena &arena = memory::threadScratch());

/**
 * @brief The height a tile shows for a sample: the field held to the range the rules allow a surface (so a mountain beyond the world's top is drawn at it) and
 * never below the sea, which a sea level covers. A NaN is the lowest.
 */
float shownHeight(Generator const &generator, float field) noexcept;

} // namespace gen
