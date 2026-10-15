#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "Engine/Chunk.hpp"
#include "Blocks.hpp"
#include "Engine/ModelData.hpp"
#include "MachineSpec.hpp"
#include "ModelLight.hpp"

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
 * @brief A model (a glTF file) that a content folder adds to the game: something to put anywhere, not a block (see loadContent()).
 */
struct ContentModel {
  /** @brief The file's name without its extension, in lower case: what a saved world calls the model. */
  std::string id;
  /** @brief What the Build menu calls it. */
  std::string name;
  ModelData data;
  /** @brief How much bigger than the file it is made (1: a meter in the file is a block). */
  float scale = 1.0f;
  /** @brief Whether the Build menu offers it. */
  bool placeable = true;
  /** @brief What it does in the factory: nothing, unless models.ini gives it a role. */
  MachineSpec machine;
  /** @brief The light it gives, if models.ini gives it one (`light`). */
  std::optional<ModelLight> light;
};

/**
 * @brief One objective of goals.ini (see Objectives): items to deliver to depots, and what is given for it.
 */
struct ContentGoal {
  /** @brief The section's name. */
  std::string id;
  std::string title;
  std::string text;
  /** @brief The items that have to have come to depots (the items' model ids, with a count each). */
  std::vector<RecipeTerm> deliver;
  /** @brief The items the player is given when it is done. */
  std::vector<RecipeTerm> reward;
};

/**
 * @brief What a content folder adds to the game: blocks and the tiles they use, and models.
 */
struct Content {
  /** @brief The new tiles, TILE_SIZE x TILE_SIZE pixels of 8-bit RGBA each, one after another: the layers from TILE_COUNT on of the tile texture. */
  std::vector<uint8_t> tiles;
  /** @brief How the surface of each of those tiles is (the same number of them): what blocks.ini says with roughness, metallic and relief, else a rough rock. */
  std::vector<TileMaterial> tileMaterials;
  /** @brief The blocks, in the order of the file. */
  std::vector<ContentBlock> blocks;
  /** @brief The models, in the order of their files' names. */
  std::vector<ContentModel> models;
  /** @brief The objectives (goals.ini), in the order of the file. */
  std::vector<ContentGoal> goals;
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
 *   roughness   0 (a mirror) to 1 (chalk): how rough the surfaces of the tiles it uses are (0.85, a rock)
 *   metallic    0 to 1: how much of a metal they are (0)
 *   relief      0 to 3: how much of the tile's picture is made into a relief that the light catches (1: the brighter pixels are higher)
 *   These three are about the tiles, so they hold for every block that uses the tile: two blocks that set different values for one tile are a mistake (the second is
 *   left as it is), and so is setting them for one of the game's own tiles, whose materials are the game's.
 *
 * The models are the .glb and .gltf files in the folder `models` (see loadGltf()): each is there to be placed anywhere. `models.ini` is optional: a
 * section named like a file (without its extension) can set `name` (what the Build menu calls it; the file's name if left out), `scale`
 * (a number the model is made bigger or smaller by; 1) and `placeable` (true or false). A model can also take part in the factory, with `role` (`belt`,
 * `machine`, `chest` or `item`: see MachineSpec), and what the role needs: `speed` (a belt's, in blocks a second), `recipe` and `time` (a machine's: `2 ore_chunk
 * -> 1 ingot`, and the seconds it takes) or, for a machine that digs, `mines` (`iron_ore -> ore_chunk`: the block it digs out of the ground under it and the item it gives),
 * `yield` (how many items one block gives), `dig_depth` and `dig_radius` (how far down and to the sides it reaches), `in` and `out` (the sides of the model that have ports: some of `back`, `front`, `left` and `right`),
 * `takes_back`, `takes_front`, `takes_left` and `takes_right` (the items that input takes; it takes whatever the machine can use if it has none), `gives_back`, `gives_front`,
 * `gives_left` and `gives_right` (the items that output lets out: a sorter; an item goes out at an output that names it if there is one, else at one that names nothing),
 * `rate` (a chest with an output: items a second) and `port_height` (how high the ports are above the model's origin; 0.3). Any model can have a `cost` (`2 ingot + copper_ingot`:
 * what placing it takes from the player's inventory when building is not free). A model can be a lamp: `light = 1 0.8 0.5` (the color of the light it gives, three numbers from
 * 0 to 1) with `light_intensity` (how bright, 5), `light_radius` (how far it reaches, in blocks, 12) and `light_offset` (where the light is, in the model's own space: `0 0 1.25`).
 * A machine can let out smoke, steam or sparks while it works: `emit = smoke 0 0 1.3 rate 7 size 0.25; steam 0.3 0 0.9` (the kind, where it comes out in the machine's own space, and
 * optionally how many a second and how big a particle starts).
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
