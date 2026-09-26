#pragma once

#include <array>
#include <cstdint>

#include "Blocks.hpp"

/**
 * @brief The places the world is divided into: each has its own ground, its own trees, and (through the climate it comes
 * from) its own kind of land.
 */
enum class Biome : uint8_t {
  // Where the ground is under the sea.
  Ocean,
  ColdOcean,
  FrozenOcean,
  WarmOcean,
  // The same where the sea is deep.
  DeepOcean,
  DeepColdOcean,
  DeepFrozenOcean,
  // Where it meets the sea.
  Beach,
  SnowyBeach,
  StonyShore,
  // The lowlands, from the cold to the hot and from the dry to the wet.
  SnowyPlains,
  SnowyTaiga,
  Plains,
  Taiga,
  BirchForest,
  Forest,
  DarkForest,
  Swamp,
  Savanna,
  SparseJungle,
  Jungle,
  Desert,
  Badlands,
  // The mountains' flanks.
  Meadow,
  WindsweptHills,
  SnowySlopes,
  // The fresh water: the rivers, and the lakes in the lowlands.
  River,
  FrozenRiver,
  Lake,
  FrozenLake,
  Count
};

/** @brief How many biomes there are. */
constexpr int BIOME_COUNT = static_cast<int>(Biome::Count);

/** @brief The kinds of tree (and of plant that stands like one) that a biome can grow. */
enum class TreeKind : uint8_t { None, Oak, Birch, TallBirch, Spruce, TallSpruce, DarkOak, Acacia, Jungle, Cactus };

/** @brief A kind of tree, and how likely it is among the ones a biome grows. */
struct BiomeTree {
  TreeKind kind = TreeKind::None;
  float weight = 0.0f;
};

/** @brief A plant that grows on the ground of a biome (or a bush: a block of leaves), and how likely it is among the ones it grows. */
struct BiomePlant {
  BlockId block = BLOCK_AIR;
  float weight = 0.0f;
};

/**
 * @brief What a biome is made of and grows.
 */
struct BiomeInfo {
  char const *name;
  /** @brief The block on the ground, and the blocks under it; together they are `depth` blocks deep. */
  BlockId top;
  BlockId under;
  int depth;
  /** @brief The block on the ground where it is under the water (`top` everywhere else). */
  BlockId floor;
  /** @brief The blocks under those, `lowerDepth` of them (BLOCK_AIR: bare stone follows at once). */
  BlockId lower;
  int lowerDepth;
  /** @brief Scattered over the ground in patches instead of `top` (BLOCK_AIR: none), and how much of the ground they cover. */
  BlockId patch;
  float patchShare;
  /** @brief What steep ground and the bare rock of the heights are made of. */
  BlockId cliff;
  /** @brief Snow lies on the ground (a layer of it, over the top block). */
  bool snowy;
  /** @brief How likely a block column is to have a tree, before the glades and thickets that noise makes of it. */
  float treeChance;
  /** @brief The kinds of tree that grow there. */
  std::array<BiomeTree, 3> trees;
  /** @brief The leaves seen from far away, and how much of the ground they hide (0 to 1). */
  BlockId canopyBlock;
  float canopy;
  /** @brief How likely a block column of grass is to have a plant on it, before the clumps that noise makes of it, and the kinds. */
  float plantChance;
  std::array<BiomePlant, 6> plants;
};

/**
 * @brief Get what a biome is made of and grows.
 * @param biome The biome.
 * @return Its description.
 */
BiomeInfo const &biomeInfo(Biome biome);

/**
 * @brief Whether two biomes may be next to each other (two land biomes: a desert may not be next to a forest, the snowy plains not next
 * to the jungle, and so on; the sea, the shores and the fresh water go with any).
 * @param a A biome.
 * @param b Another.
 * @return True if the border between them is a natural one.
 */
bool biomesGoTogether(Biome a, Biome b);

/**
 * @brief Pick the biome of a block column from its climate and its place.
 *
 * The lowlands follow the climate: frozen, cold, cool, temperate, warm and hot rows, and arid to wet columns, each place in the table
 * holding two biomes that `variant` (a smooth noise) chooses between, so that neighbouring stretches of one climate are not all alike.
 * The table is laid out so that places next to each other in it (a step in either the heat or the moisture, or both) hold biomes that
 * belong together: a desert has only savanna and badlands beside it, the jungle only its sparse kind and forests, the snowy plains only
 * taiga and the like. Since the climate changes smoothly, so do the biomes. The sea, its shores and the mountains' flanks are decided
 * by the height first.
 * @param heat 0 (cold) to 1 (hot).
 * @param moisture 0 (dry) to 1 (wet).
 * @param variant 0 to 1, from a smooth noise.
 * @param mountain 0 to 1: how much of a mountain range the place is.
 * @param height The ground's height in whole blocks.
 * @param seaLevel The height of the sea.
 * @param shoreTop The greatest height that is shore: the sea level and a block or so.
 * @param coast Whether there is water close by: only then is ground at the height of the sea a shore.
 * @param swamp 0 to 1: how much of a swamp the place is (very wet, mild, low): where it is over one half, it is one.
 * @param river 0 to 1: how much of the channel of a river the place is (where it is under water and this is over one half, it is a
 * river).
 * @param lake 0 to 1: how much of a lake the place is (the same).
 * @return The biome.
 */
Biome chooseBiome(float heat, float moisture, float variant, float mountain, int height, int seaLevel, int shoreTop, bool coast,
                  float swamp, float river, float lake);
