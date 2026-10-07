#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "Engine/Chunk.hpp"

/**
 * @brief A block that a content folder adds to the game's own (see loadContent()).
 */
struct ContentBlock {
  BlockId id = 0;
  std::string name;
  BlockType type;
  /** @brief Whether the Build menu offers it (a block that only the generator or a machine uses need not be). */
  bool placeable = true;
};

/**
 * @brief What a content folder adds to the game: blocks, and the tiles they use.
 */
struct Content {
  /** @brief The new tiles, TILE_SIZE x TILE_SIZE pixels of 8-bit RGBA each, one after another: the layers from TILE_COUNT on of the tile texture. */
  std::vector<uint8_t> tiles;
  /** @brief The blocks, in the order of the file. */
  std::vector<ContentBlock> blocks;
  /** @brief What could not be loaded and why, one line each ("blocks.ini:12: ..."): the rest is loaded anyway. */
  std::vector<std::string> problems;

  /** @brief How many tiles `tiles` holds. */
  uint32_t tileCount() const;
};

/**
 * @brief The first block id a content folder may use: the ones below are the game's own (the world generator places them).
 */
constexpr BlockId FIRST_CONTENT_BLOCK = 41;

/**
 * @brief Read the blocks and tiles of a content folder.
 *
 * `blocks.ini` in the folder describes the blocks: a section for each, `[name]`, then `key = value` lines (`#` starts a comment line):
 *
 *   id          the block's number, FIRST_CONTENT_BLOCK to 255, and different for every block (it is what a saved world holds: never change it)
 *   name        what the Build menu calls it (the section's name if left out)
 *   tile        the tile on every face; or top, side and bottom for the faces that look up, sideways and down (side and bottom follow top and
 *               side when they are left out)
 *   tint        three numbers, a color the tile is multiplied with (1 1 1)
 *   translucent, fluid, reflective, glossy, plant, placeable   true or false
 *   height      how tall it is, in sixteenths of a block (16): 2 is a layer of snow
 *   landTint    none, grass, sand, foliage or water: which color of the land it takes
 *
 * A tile is named by a PNG of TILE_SIZE x TILE_SIZE pixels in the folder `tiles` (its name without ".png"), or is one of the game's own
 * (see builtInTile()). A section that has a mistake is left out, with a line in Content::problems, and the others are still loaded.
 * @param directory The folder; a missing one is an empty content.
 * @return The content.
 */
Content loadContent(std::filesystem::path const &directory);

/**
 * @brief Put the content's blocks into the block table (indexed by BlockId), growing it as far as it needs.
 * @param types The table of the game's own blocks.
 * @param content The content.
 */
void addContentTypes(std::vector<BlockType> &types, Content const &content);
