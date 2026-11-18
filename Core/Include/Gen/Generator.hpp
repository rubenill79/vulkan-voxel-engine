#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Gen/Rules.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Memory/Arena.hpp"

/**
 * @file
 * A generator document turned into columns of blocks (Docs/adr/014-generation-graph.md, sections A, B and G): the graph's fields evaluated in batches
 * (the surface over all the columns of a chunk's footprint at once, the carving field over the heights of each column) and the column rules applied
 * as plain integer code. **A column is a pure function of its place and the seed**: the same blocks at any thread count and in any order, and, for
 * the document that reproduces spike S3, the very bytes of S3's hand-written generator (the pinned generation hash `597a2e4fad553cd3`).
 */
namespace gen {

/** @brief A profile with its names resolved to ids and its range made into two integers. */
struct ResolvedProfile {
  std::int64_t from = std::numeric_limits<std::int64_t>::min();
  std::int64_t to = std::numeric_limits<std::int64_t>::max();
  std::uint32_t top = 0;
  std::uint32_t soil = 0;
  bool hasCap = false;
  std::uint32_t cap = 0;
  bool hasCover = false;
  std::uint32_t coverBlock = 0;
  /** `oneIn - 1`: the bits of the hash that must all be zero. */
  std::uint32_t coverMask = 0;
  std::uint32_t coverSeed = 0;
};

/** @brief A generator document, checked and compiled: the program of its fields and its rules with the names resolved. Immutable; any thread may use it. */
struct Generator {
  Program program;
  /** The entries of `program`: the ground and, if there are caves, the carving field. */
  std::size_t surfaceEntry = 0;
  bool carves = false;
  std::size_t carveEntry = 0;

  int height = 0;
  std::uint32_t base = 0;
  std::uint32_t empty = 0;
  int soilDepth = 0;
  std::int64_t surfaceLowest = 0;
  std::int64_t surfaceHighest = 0;
  std::vector<ResolvedProfile> profiles;
  float carveThreshold = 0.0f;
  std::int64_t carveLowest = 0;
  std::int64_t carveMargin = 0;
  bool hasSea = false;
  std::int64_t seaLevel = 0;
  std::uint32_t seaBlock = 0;
};

/**
 * @brief Check a document and compile it with the host's palette. Every problem is a sentence that names its place (`$.columns.profiles[1].top: ...`,
 * or the graph's own: `$.nodes[3] ("rise").op: ...`), up to twenty and a count of the rest; no document reaches an `ENGINE_CHECK`.
 *
 * The document must have column rules (`columns`), and the fields they name must be nodes that give an `F32`.
 */
std::expected<Generator, Diagnostics> compileGenerator(GraphFile const &document, Palette const &palette, Limits const &limits = {});

/** @brief Which column to generate. */
struct ColumnRequest {
  /** The world coordinate of the column's first block (its chunk coordinate times the chunk's width). */
  std::int64_t originX = 0;
  std::int64_t originY = 0;
  /** The column is `width` by `width` blocks (the chunk's width: 16). At most 64. */
  int width = 16;
  /** Which world. */
  std::uint32_t seed = 0;
};

/** @brief What generating a column found out, for a report. */
struct ColumnStats {
  /** The lowest and the highest surface level in the column. */
  int lowest = 0;
  int highest = 0;
  /** How many blocks the caves took out. */
  std::uint32_t caveBlocks = 0;
};

/** @brief How many points of the carving field one batch gathers at most (several columns' worth): enough that the cost of a call is paid once for hundreds of points, few enough to stay in the cache. */
inline constexpr std::size_t gatherPoints = 4096;

namespace detail {

/** @brief `count` values of `T` from the arena, 32-byte aligned. */
template <class T>
T *take(memory::Arena &arena, std::size_t count) noexcept {
  return static_cast<T *>(arena.allocate(count * sizeof(T), 32));
}

} // namespace detail

/**
 * @brief Generate one column, calling `sink(localX, localY, z, block)` for every block the rules decide: the ground from 0 up to the surface (with the
 * caves as the `empty` block), the sea above it and the cap or cover on top. A block that no call names is the host's to have filled with `empty`
 * beforehand. A block is named at most once, except that the cap or the cover is written over the sea or the air above the surface and a carved
 * block is the `empty` block, so the order of the calls is part of the result only through what the sink does with them: this order is S3's (rows
 * of y, then x, then the ground upward).
 *
 * The fields are evaluated into `arena` (the thread's scratch by default), which is given back before this returns: the surface of every column of the
 * footprint in one batch, and the carving field over the heights that can be carved of up to `gatherPoints` points' worth of columns at a time, so the
 * cost of a call to `evaluate` is paid for hundreds of points and not for one column's fifty. Not thread-safe for one arena; any number of threads may
 * generate with the same `Generator`, each with its own.
 */
template <class Sink>
ColumnStats generateColumn(Generator const &generator, ColumnRequest const &request, Sink &&sink, memory::Arena &arena = memory::threadScratch()) noexcept {
  ENGINE_ASSERT(request.width >= 1 && request.width <= 64, "a column is 1 to 64 blocks wide");
  ENGINE_ASSERT(generator.surfaceHighest + 1 < generator.height, "the highest surface leaves a block above it (`compileGenerator` checks)");
  ColumnStats stats;
  stats.lowest = generator.height;
  int const width = std::clamp(request.width, 1, 64);
  auto const cells = static_cast<std::size_t>(width) * static_cast<std::size_t>(width);
  auto const height = static_cast<std::size_t>(generator.height);
  // What the carving of one column can come to: from `carveFirst` to `surface - margin`, and a surface is below the height.
  std::int64_t const carveFirst = std::max<std::int64_t>(generator.carveLowest, 0);
  auto const carveCountOf = [&generator, carveFirst](std::int64_t surface) noexcept -> std::size_t {
    std::int64_t const last = surface - generator.carveMargin;
    return generator.carves && last >= carveFirst ? static_cast<std::size_t>(last - carveFirst + 1) : 0;
  };
  std::size_t const gatherCapacity = generator.carves ? std::min(std::max(gatherPoints, height), cells * height) : 0;

  memory::ScratchScope const scope(arena);
  double *const xs = detail::take<double>(arena, cells);
  double *const ys = detail::take<double>(arena, cells);
  double *const zeros = detail::take<double>(arena, cells);
  float *const surfaceField = detail::take<float>(arena, cells);
  std::int64_t *const surfaces = detail::take<std::int64_t>(arena, cells);
  double *const gatherX = detail::take<double>(arena, gatherCapacity);
  double *const gatherY = detail::take<double>(arena, gatherCapacity);
  double *const gatherZ = detail::take<double>(arena, gatherCapacity);
  float *const carveField = detail::take<float>(arena, gatherCapacity);

  for (int localY = 0; localY < width; ++localY) {
    for (int localX = 0; localX < width; ++localX) {
      auto const i = static_cast<std::size_t>(localY) * static_cast<std::size_t>(width) + static_cast<std::size_t>(localX);
      xs[i] = static_cast<double>(request.originX + localX);
      ys[i] = static_cast<double>(request.originY + localY);
      zeros[i] = 0.0;
    }
  }
  Batch surfaceBatch;
  surfaceBatch.count = cells;
  surfaceBatch.x = xs;
  surfaceBatch.y = ys;
  surfaceBatch.z = zeros;
  surfaceBatch.seed = request.seed;
  evaluate(generator.program, generator.surfaceEntry, surfaceBatch, std::span<float>(surfaceField, cells), arena);
  for (std::size_t i = 0; i < cells; ++i) {
    surfaces[i] = std::clamp(math::floorToInt64(surfaceField[i]), generator.surfaceLowest, generator.surfaceHighest);
  }

  std::size_t cell = 0;
  while (cell < cells) {
    // The columns of this group, and the carving field over all their heights in one batch.
    std::size_t groupEnd = cell;
    std::size_t points = 0;
    if (generator.carves) {
      while (groupEnd < cells && points + carveCountOf(surfaces[groupEnd]) <= gatherCapacity) {
        points += carveCountOf(surfaces[groupEnd]);
        ++groupEnd;
      }
      ENGINE_ASSERT(groupEnd > cell, "a column's carving points fit in a batch");
      std::size_t p = 0;
      for (std::size_t c = cell; c < groupEnd; ++c) {
        std::size_t const count = carveCountOf(surfaces[c]);
        std::fill_n(gatherX + p, count, xs[c]);
        std::fill_n(gatherY + p, count, ys[c]);
        for (std::size_t k = 0; k < count; ++k) {
          gatherZ[p + k] = static_cast<double>(carveFirst + static_cast<std::int64_t>(k));
        }
        p += count;
      }
      if (points > 0) {
        Batch carveBatch;
        carveBatch.count = points;
        carveBatch.x = gatherX;
        carveBatch.y = gatherY;
        carveBatch.z = gatherZ;
        carveBatch.seed = request.seed;
        evaluate(generator.program, generator.carveEntry, carveBatch, std::span<float>(carveField, points), arena);
      }
    } else {
      groupEnd = cells;
    }

    std::size_t carved = 0;
    for (; cell < groupEnd; ++cell) {
      int const localX = static_cast<int>(cell % static_cast<std::size_t>(width));
      int const localY = static_cast<int>(cell / static_cast<std::size_t>(width));
      std::int64_t const worldX = request.originX + localX;
      std::int64_t const worldY = request.originY + localY;
      std::int64_t const surface = surfaces[cell];
      stats.lowest = std::min(stats.lowest, static_cast<int>(surface));
      stats.highest = std::max(stats.highest, static_cast<int>(surface));

      // The first profile whose range holds the surface (the last has no range: `compileGenerator` checked).
      ResolvedProfile const *profile = &generator.profiles.back();
      for (ResolvedProfile const &candidate : generator.profiles) {
        if (surface >= candidate.from && surface <= candidate.to) {
          profile = &candidate;
          break;
        }
      }

      std::size_t const carveCount = carveCountOf(surface);
      float const *const carve = carveField + carved;
      carved += carveCount;
      for (std::int64_t z = 0; z <= surface; ++z) {
        std::uint32_t block = z == surface ? profile->top : z > surface - generator.soilDepth ? profile->soil : generator.base;
        if (z >= carveFirst && static_cast<std::size_t>(z - carveFirst) < carveCount && carve[z - carveFirst] > generator.carveThreshold) {
          block = generator.empty;
          ++stats.caveBlocks;
        }
        sink(localX, localY, static_cast<int>(z), block);
      }
      if (generator.hasSea) {
        for (std::int64_t z = surface + 1; z <= generator.seaLevel; ++z) {
          sink(localX, localY, static_cast<int>(z), generator.seaBlock);
        }
      }
      if (profile->hasCap) {
        sink(localX, localY, static_cast<int>(surface + 1), profile->cap);
      } else if (profile->hasCover && ((math::hash(worldX, worldY, request.seed + profile->coverSeed) >> 8) & profile->coverMask) == 0u) {
        sink(localX, localY, static_cast<int>(surface + 1), profile->coverBlock);
      }
    }
  }
  return stats;
}

} // namespace gen
