#pragma once

#include <cstdint>
#include <span>
#include <optional>
#include <string_view>
#include <vector>

#include "Engine/Chunk.hpp"

// The game's blocks.
constexpr BlockId STONE = 1;
constexpr BlockId DIRT = 2;
constexpr BlockId GRASS = 3; // it takes the color of the land it is on (LAND_TINT_GRASS), and so does sand
constexpr BlockId SAND = 4;  // (LAND_TINT_SAND): pale in the desert, red in the badlands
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
constexpr BlockId SANDSTONE = 14;
constexpr BlockId TERRACOTTA_ORANGE = 15; // the layers of the badlands' cliffs, in five colors of one clay
constexpr BlockId TERRACOTTA_WHITE = 16;
constexpr BlockId TERRACOTTA_YELLOW = 17;
constexpr BlockId TERRACOTTA_BROWN = 18;
constexpr BlockId TERRACOTTA_RED = 19;
constexpr BlockId ICE = 20;
constexpr BlockId MUD = 21;
constexpr BlockId PODZOL = 22;
constexpr BlockId CACTUS = 23;
// The trees: a log and its leaves for each kind (the oak's are LOG and LEAVES).
constexpr BlockId BIRCH_LOG = 24;
constexpr BlockId BIRCH_LEAVES = 25;
constexpr BlockId SPRUCE_LOG = 26;
constexpr BlockId SPRUCE_LEAVES = 27;
constexpr BlockId ACACIA_LOG = 28;
constexpr BlockId ACACIA_LEAVES = 29;
constexpr BlockId JUNGLE_LOG = 30;
constexpr BlockId JUNGLE_LEAVES = 31;
constexpr BlockId DARK_LOG = 32;
constexpr BlockId DARK_LEAVES = 33;
// The plants (BlockType::plant): drawn as crossed pictures, on the ground.
constexpr BlockId TALL_GRASS = 34; // (the land's grass color tints it, and the ferns take the foliage color)
constexpr BlockId FERN = 35;
constexpr BlockId DEAD_BUSH = 36;
constexpr BlockId FLOWER_RED = 37;
constexpr BlockId FLOWER_YELLOW = 38;
constexpr BlockId FLOWER_BLUE = 39;
constexpr BlockId FLOWER_WHITE = 40;

// The colors of the land that blocks follow (BlockType::landTint): which of the colors the generator gives for a place each one is.
constexpr uint8_t LAND_TINT_GRASS = 1;
constexpr uint8_t LAND_TINT_SAND = 2;
constexpr uint8_t LAND_TINT_FOLIAGE = 3; // the leaves of the oak, the jungle tree and the dark oak
constexpr uint8_t LAND_TINT_WATER = 4;

// The block tiles are the layers of one texture array; block types refer to them by these indices. The tiles of the blocks that follow
// the land's colors are pale, so that the tint makes their colors, and their alpha says where it applies (1) and where it does not (0).
// (The scene shader lists the layers of TILE_DIRT, TILE_GRASS_TOP, TILE_SAND, TILE_GRAVEL, TILE_MUD and TILE_PODZOL_TOP by number, for the
// puddles that form on flat ground in the rain: if these change, change that list in scene.slang too.)
constexpr uint32_t TILE_SIZE = 16;
constexpr uint32_t TILE_STONE = 0;
constexpr uint32_t TILE_DIRT = 1; // (alpha 0: what the land's color does not color)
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
constexpr uint32_t TILE_SANDSTONE = 17;
constexpr uint32_t TILE_TERRACOTTA = 18; // pale, so that the blocks' tints make its colors
constexpr uint32_t TILE_ICE = 19;
constexpr uint32_t TILE_MUD = 20;
constexpr uint32_t TILE_PODZOL_TOP = 21;
constexpr uint32_t TILE_PODZOL_SIDE = 22;
constexpr uint32_t TILE_CACTUS_TOP = 23;
constexpr uint32_t TILE_CACTUS_SIDE = 24;
constexpr uint32_t TILE_BIRCH_BARK = 25;
constexpr uint32_t TILE_BIRCH_END = 26;
constexpr uint32_t TILE_SPRUCE_BARK = 27;
constexpr uint32_t TILE_SPRUCE_END = 28;
constexpr uint32_t TILE_ACACIA_BARK = 29;
constexpr uint32_t TILE_ACACIA_END = 30;
constexpr uint32_t TILE_JUNGLE_BARK = 31;
constexpr uint32_t TILE_JUNGLE_END = 32;
constexpr uint32_t TILE_DARK_BARK = 33;
constexpr uint32_t TILE_DARK_END = 34;
constexpr uint32_t TILE_BIRCH_LEAVES = 35;
constexpr uint32_t TILE_SPRUCE_LEAVES = 36;
constexpr uint32_t TILE_ACACIA_LEAVES = 37;
constexpr uint32_t TILE_TALL_GRASS = 38; // the plants' tiles are see-through where the plant is not (alpha 0); they are the last: no rim
constexpr uint32_t TILE_FERN = 39;
constexpr uint32_t TILE_DEAD_BUSH = 40;
constexpr uint32_t TILE_FLOWER_RED = 41;
constexpr uint32_t TILE_FLOWER_YELLOW = 42;
constexpr uint32_t TILE_FLOWER_BLUE = 43;
constexpr uint32_t TILE_FLOWER_WHITE = 44;
constexpr uint32_t TILE_COUNT = 45;

/**
 * @brief Describe every block: which tiles it shows, and whether it is see-through or a fluid.
 * @return The block type table, indexed by BlockId.
 */
std::vector<BlockType> makeBlockTypes();

/**
 * @brief Find one of the game's own tiles by name (lower case, as in the tile constants without the TILE_: "stone", "grass_top", "log_bark" ...).
 * @param name The name.
 * @return The tile's layer, or nothing if there is no tile of that name.
 */
std::optional<uint32_t> builtInTile(std::string_view name);

/**
 * @brief Draw the block tiles in code (placeholder art): the layers back to back, each row by row from the top,
 * as 8-bit RGBA.
 * @return TILE_COUNT * TILE_SIZE * TILE_SIZE * 4 bytes.
 */
std::vector<uint8_t> makeBlockTiles();

/**
 * @brief How a tile's surface is: how rough (1: chalk, 0: a mirror), how metal, and how much of its picture's relief is made into a normal map.
 */
struct TileMaterial {
  float roughness = 0.85f;
  float metallic = 0.0f;
  float bump = 1.0f;
};

/**
 * @brief Work out the material of every tile from its picture: the numbers the scene shader lights the world's surfaces by.
 *
 * Each tile gets a roughness and a metalness (the game's own tiles from a table: stone and bark rough, ice and water smooth, the flecks of ore metal or glossy;
 * a tile of the content folder has what blocks.ini says for it, or the defaults of a rough rock) and a normal map made from its own picture, taking the brighter
 * pixels for higher ones (the pixel art's own relief, a texel at a time). The picture is not changed.
 * @param albedoTiles The tiles as makeBlockTiles() gives them (and the content folder's after them): 8-bit RGBA, each row by row from the top.
 * @param layerCount How many tiles there are.
 * @param contentMaterials The materials of the tiles of the content folder, the layers from TILE_COUNT on (Content::tileMaterials); a layer without one has the defaults.
 * @return The same number of layers, 8-bit RGBA, not for the sRGB curve: red and green are the normal's x and y (0 to 1 for -1 to 1: the tile's right and its
 * top, z is what makes it a unit vector), blue is the roughness, alpha the metalness.
 */
std::vector<uint8_t> makeBlockMaterials(std::span<uint8_t const> albedoTiles, uint32_t layerCount, std::span<TileMaterial const> contentMaterials = {});
