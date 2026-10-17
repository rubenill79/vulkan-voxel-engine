#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/ChunkMesher.hpp"

/**
 * @file
 * @brief The terrain slice of spike S3: a small world generator on the engine's own noise (`math::noise`), enough to give the
 * mesher what the real one meets (a sea, beaches, hills and mountains with snow, caves, plants) and the job system work of
 * uneven size. It is a pure function of the column's coordinate and the seed, with exact float operations only, so the same
 * bits come out on any thread, in any order.
 */
namespace s3 {

/** @brief How many chunks tall a column is: the world is 128 blocks high, z from 0 up. */
constexpr int columnLayers = 8;

/** @brief The top of the sea, in blocks: water fills the space above lower ground up to this height. */
constexpr int seaLevel = 36;

/** @brief The blocks of the slice, as ids of the table makeBlockTypes() returns. */
enum Block : BlockId { Air = 0, Stone, Dirt, Grass, Sand, Water, Snow, TallGrass, blockTypeCount };

/** @brief The table that says how each block looks, indexed by BlockId (what the mesher takes). */
std::vector<BlockType> makeBlockTypes();

/** @brief The chunks of one column of the world, the lowest first. */
using Column = std::array<Chunk, columnLayers>;

/** @brief What generating a column found out, for the report. */
struct ColumnInfo {
  /** @brief The height of the lowest and the highest ground in the column, in blocks. */
  int lowest = 0;
  int highest = 0;
  /** @brief How many blocks the caves took out. */
  std::uint32_t caveBlocks = 0;
};

/**
 * @brief Generate a column of the world.
 * @param coordinate The column's x and y in chunks.
 * @param seed Which world.
 * @param column Where the chunks go; every block of it is set.
 * @return What was found.
 */
ColumnInfo generateColumn(glm::ivec2 coordinate, std::uint32_t seed, Column &column) noexcept;

/**
 * @brief The colors of the land at a block column of the world (what the mesher asks of its land tint sampler). A pure
 * function, so any thread may call it.
 * @param x The block's x.
 * @param y The block's y.
 * @param seed Which world.
 * @return The colors, in linear light.
 */
LandTints landTints(int x, int y, std::uint32_t seed) noexcept;

} // namespace s3
