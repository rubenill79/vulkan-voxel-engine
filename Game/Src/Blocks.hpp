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
// The ground and the water of the other biomes.
constexpr BlockId GRAVEL = 13;
constexpr BlockId RED_SAND = 14;
constexpr BlockId SANDSTONE = 15;
constexpr BlockId TERRACOTTA_ORANGE = 16; // the layers of the badlands' cliffs, in five colors of one clay
constexpr BlockId TERRACOTTA_WHITE = 17;
constexpr BlockId TERRACOTTA_YELLOW = 18;
constexpr BlockId TERRACOTTA_BROWN = 19;
constexpr BlockId TERRACOTTA_RED = 20;
constexpr BlockId ICE = 21;
constexpr BlockId MUD = 22;
constexpr BlockId PODZOL = 23;
constexpr BlockId GRASS_COLD = 24; // grass as it grows in the cold, the drought and the wet
constexpr BlockId GRASS_DRY = 25;
constexpr BlockId GRASS_LUSH = 26;
constexpr BlockId CACTUS = 27;
// The trees: a log and its leaves for each kind (the oak's are LOG and LEAVES).
constexpr BlockId BIRCH_LOG = 28;
constexpr BlockId BIRCH_LEAVES = 29;
constexpr BlockId SPRUCE_LOG = 30;
constexpr BlockId SPRUCE_LEAVES = 31;
constexpr BlockId ACACIA_LOG = 32;
constexpr BlockId ACACIA_LEAVES = 33;
constexpr BlockId JUNGLE_LOG = 34;
constexpr BlockId JUNGLE_LEAVES = 35;
constexpr BlockId DARK_LOG = 36;
constexpr BlockId DARK_LEAVES = 37;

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
constexpr uint32_t TILE_GRAVEL = 16;
constexpr uint32_t TILE_RED_SAND = 17;
constexpr uint32_t TILE_SANDSTONE = 18;
constexpr uint32_t TILE_TERRACOTTA = 19; // pale, so that the blocks' tints make its colors
constexpr uint32_t TILE_ICE = 20;
constexpr uint32_t TILE_MUD = 21;
constexpr uint32_t TILE_PODZOL_TOP = 22;
constexpr uint32_t TILE_PODZOL_SIDE = 23;
constexpr uint32_t TILE_GRASS_COLD_TOP = 24;
constexpr uint32_t TILE_GRASS_COLD_SIDE = 25;
constexpr uint32_t TILE_GRASS_DRY_TOP = 26;
constexpr uint32_t TILE_GRASS_DRY_SIDE = 27;
constexpr uint32_t TILE_GRASS_LUSH_TOP = 28;
constexpr uint32_t TILE_GRASS_LUSH_SIDE = 29;
constexpr uint32_t TILE_CACTUS_TOP = 30;
constexpr uint32_t TILE_CACTUS_SIDE = 31;
constexpr uint32_t TILE_BIRCH_BARK = 32;
constexpr uint32_t TILE_BIRCH_END = 33;
constexpr uint32_t TILE_SPRUCE_BARK = 34;
constexpr uint32_t TILE_SPRUCE_END = 35;
constexpr uint32_t TILE_ACACIA_BARK = 36;
constexpr uint32_t TILE_ACACIA_END = 37;
constexpr uint32_t TILE_JUNGLE_BARK = 38;
constexpr uint32_t TILE_JUNGLE_END = 39;
constexpr uint32_t TILE_DARK_BARK = 40;
constexpr uint32_t TILE_DARK_END = 41;
constexpr uint32_t TILE_BIRCH_LEAVES = 42;
constexpr uint32_t TILE_SPRUCE_LEAVES = 43;
constexpr uint32_t TILE_ACACIA_LEAVES = 44;
constexpr uint32_t TILE_JUNGLE_LEAVES = 45;
constexpr uint32_t TILE_DARK_LEAVES = 46;
constexpr uint32_t TILE_COUNT = 47;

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
