#pragma once

#include <cstdint>
#include <vector>

#include "Engine/Chunk.hpp"

// The game's blocks.
constexpr BlockId STONE = 1;
constexpr BlockId DIRT = 2;
constexpr BlockId GRASS = 3;
constexpr BlockId SAND = 4;
constexpr BlockId WATER = 5;
constexpr BlockId GLASS = 6;
constexpr BlockId SNOW = 7;
constexpr BlockId IRON_ORE = 8;
constexpr BlockId COPPER_ORE = 9;
constexpr BlockId COAL_ORE = 10;
constexpr BlockId LOG = 11;
constexpr BlockId LEAVES = 12;

// The block tiles are the layers of one texture array; block types refer to them by these indices.
constexpr uint32_t TILE_SIZE = 16;
constexpr uint32_t TILE_STONE = 0;
constexpr uint32_t TILE_DIRT = 1;
constexpr uint32_t TILE_GRASS_TOP = 2;
constexpr uint32_t TILE_GRASS_SIDE = 3;
constexpr uint32_t TILE_OUTLINE = 4; // plain white, for the outline around the targeted block
constexpr uint32_t TILE_SAND = 5;
constexpr uint32_t TILE_WATER = 6;
constexpr uint32_t TILE_GLASS = 7;
constexpr uint32_t TILE_SNOW = 8;
constexpr uint32_t TILE_SNOW_SIDE = 9;
constexpr uint32_t TILE_IRON_ORE = 10;
constexpr uint32_t TILE_COPPER_ORE = 11;
constexpr uint32_t TILE_COAL_ORE = 12;
constexpr uint32_t TILE_LOG_END = 13;
constexpr uint32_t TILE_LOG_BARK = 14;
constexpr uint32_t TILE_LEAVES = 15;
constexpr uint32_t TILE_COUNT = 16;

/**
 * @brief Describe every block: which tiles it shows, and whether it is see-through or a fluid.
 * @return The block type table, indexed by BlockId.
 */
std::vector<BlockType> makeBlockTypes();

/**
 * @brief Draw the block tiles in code (placeholder art): the layers back to back, each row by row from the top,
 * as 8-bit RGBA.
 * @return TILE_COUNT * TILE_SIZE * TILE_SIZE * 4 bytes.
 */
std::vector<uint8_t> makeBlockTiles();
