#include "Biomes.hpp"

#include <algorithm>

namespace {

constexpr BlockId NONE = BLOCK_AIR;

// clang-format off
// In the order of Biome.
//                     name              top          under  depth floor  lower      lowerDepth patch     patchShare cliff       snowy treeChance  trees                                                               canopy block   canopy  plantChance  plants (each: block and weight)
const std::array<BiomeInfo, BIOME_COUNT> BIOMES = {{
    {"Ocean", SAND, SAND, 3, SAND, NONE,       0, GRAVEL,   0.30f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Cold ocean", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.25f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Frozen ocean", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.15f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Warm ocean", SAND, SAND, 3, SAND, NONE,       0, NONE,     0.0f,  STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Beach", SAND, SAND, 4, SAND, NONE,       0, NONE,     0.0f,  STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Snowy beach", SAND, SAND, 4, SAND, NONE,       0, NONE,     0.0f,  STONE,      true,  0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Stony shore", GRAVEL, GRAVEL, 2, GRAVEL, NONE,       0, NONE,     0.0f,  STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Snowy plains", GRASS,      DIRT, 3, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      true,  0.004f,  {{{TreeKind::Spruce, 1.0f}, {}, {}}},                                        SPRUCE_LEAVES, 0.05f, 0.0f, {}},
    {"Snowy taiga", GRASS,      DIRT, 3, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      true,  0.032f,  {{{TreeKind::Spruce, 0.6f}, {TreeKind::TallSpruce, 0.4f}, {}}},              SPRUCE_LEAVES, 0.55f, 0.0f, {}},
    {"Plains", GRASS, DIRT, 3, GRASS, NONE,       0, NONE,     0.0f,  STONE,      false, 0.0025f, {{{TreeKind::Oak, 1.0f}, {}, {}}},                                           LEAVES,        0.06f, 0.2f, {{{TALL_GRASS, 0.85f}, {FLOWER_RED, 0.05f}, {FLOWER_YELLOW, 0.05f}, {FLOWER_BLUE, 0.03f}, {FLOWER_WHITE, 0.02f}}}},
    {"Taiga", GRASS,      DIRT, 3, GRASS,      NONE,       0, PODZOL,   0.30f, STONE,      false, 0.035f,  {{{TreeKind::Spruce, 0.7f}, {TreeKind::TallSpruce, 0.3f}, {}}},              SPRUCE_LEAVES, 0.55f, 0.16f, {{{FERN, 0.55f}, {TALL_GRASS, 0.35f}, {SPRUCE_LEAVES, 0.1f}}}},
    {"Birch forest", GRASS, DIRT, 3, GRASS, NONE,       0, NONE,     0.0f,  STONE,      false, 0.05f,   {{{TreeKind::Birch, 0.7f}, {TreeKind::TallBirch, 0.3f}, {}}},                BIRCH_LEAVES,  0.5f, 0.16f, {{{TALL_GRASS, 0.72f}, {FLOWER_YELLOW, 0.08f}, {FLOWER_WHITE, 0.08f}, {BIRCH_LEAVES, 0.12f}}}},
    {"Forest", GRASS, DIRT, 3, GRASS, NONE,       0, NONE,     0.0f,  STONE,      false, 0.045f,  {{{TreeKind::Oak, 0.7f}, {TreeKind::Birch, 0.3f}, {}}},                      LEAVES,        0.55f, 0.14f, {{{TALL_GRASS, 0.6f}, {FERN, 0.12f}, {FLOWER_RED, 0.06f}, {FLOWER_YELLOW, 0.06f}, {LEAVES, 0.16f}}}},
    {"Dark forest", GRASS,      DIRT, 3, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      false, 0.075f,  {{{TreeKind::DarkOak, 0.8f}, {TreeKind::Oak, 0.2f}, {}}},                    DARK_LEAVES,   0.8f, 0.12f, {{{FERN, 0.45f}, {TALL_GRASS, 0.4f}, {DARK_LEAVES, 0.15f}}}},
    {"Swamp", GRASS,      DIRT, 3, MUD, NONE,       0, MUD,      0.40f, STONE,      false, 0.02f,   {{{TreeKind::Oak, 1.0f}, {}, {}}},                                           LEAVES,        0.25f, 0.2f, {{{TALL_GRASS, 0.7f}, {FERN, 0.3f}}}},
    {"Savanna", GRASS,     DIRT, 3, GRASS,     NONE,       0, NONE,     0.0f,  STONE,      false, 0.008f,  {{{TreeKind::Acacia, 0.9f}, {TreeKind::Oak, 0.1f}, {}}},                     ACACIA_LEAVES, 0.15f, 0.24f, {{{TALL_GRASS, 0.94f}, {ACACIA_LEAVES, 0.06f}}}},
    {"Sparse jungle", GRASS,      DIRT, 3, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      false, 0.02f,   {{{TreeKind::Jungle, 0.5f}, {TreeKind::Oak, 0.5f}, {}}},                     JUNGLE_LEAVES, 0.3f, 0.22f, {{{FERN, 0.45f}, {TALL_GRASS, 0.45f}, {JUNGLE_LEAVES, 0.1f}}}},
    {"Jungle", GRASS,      DIRT, 3, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      false, 0.075f,  {{{TreeKind::Jungle, 1.0f}, {}, {}}},                                        JUNGLE_LEAVES, 0.85f, 0.28f, {{{FERN, 0.5f}, {TALL_GRASS, 0.38f}, {JUNGLE_LEAVES, 0.12f}}}},
    {"Desert", SAND, SAND, 4, SAND, SANDSTONE,  4, NONE,     0.0f,  SANDSTONE,  false, 0.004f,  {{{TreeKind::Cactus, 1.0f}, {}, {}}},                                       NONE,          0.0f, 0.012f, {{{DEAD_BUSH, 1.0f}}}},
    {"Badlands", SAND,     TERRACOTTA_ORANGE, 2, SAND,     NONE, 0, NONE,   0.0f,  TERRACOTTA_ORANGE, false, 0.0008f, {{{TreeKind::Cactus, 1.0f}, {}, {}}},                                  NONE,          0.0f, 0.02f, {{{DEAD_BUSH, 1.0f}}}},
    {"Meadow", GRASS,      DIRT, 3, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      false, 0.012f,  {{{TreeKind::Birch, 0.5f}, {TreeKind::Spruce, 0.5f}, {}}},                   BIRCH_LEAVES,  0.1f, 0.34f, {{{TALL_GRASS, 0.45f}, {FLOWER_RED, 0.15f}, {FLOWER_YELLOW, 0.15f}, {FLOWER_BLUE, 0.15f}, {FLOWER_WHITE, 0.1f}}}},
    {"Windswept hills", GRASS, DIRT, 3, GRASS, NONE,       0, GRAVEL,   0.30f, STONE,      false, 0.008f,  {{{TreeKind::Spruce, 0.6f}, {TreeKind::Oak, 0.4f}, {}}},                    SPRUCE_LEAVES, 0.1f, 0.07f, {{{TALL_GRASS, 1.0f}}}},
    {"Snowy slopes", GRASS,      DIRT, 2, GRASS,      NONE,       0, NONE,     0.0f,  STONE,      true,  0.02f,   {{{TreeKind::Spruce, 1.0f}, {}, {}}},                                        SPRUCE_LEAVES, 0.25f, 0.0f, {}},
}};
// clang-format on

// Where the rows of the lowland table change: cold, cool, mild, warm and hot; and dry, semi-dry, moist and wet.
constexpr float HEAT_EDGES[4] = {0.20f, 0.40f, 0.60f, 0.78f};
constexpr float MOISTURE_EDGES[3] = {0.30f, 0.50f, 0.68f};

// [heat row][moisture column][variant below or above one half]
constexpr Biome LOWLANDS[5][4][2] = {
    // cold
    {{Biome::SnowyPlains, Biome::SnowyPlains}, {Biome::SnowyPlains, Biome::SnowyTaiga}, {Biome::SnowyTaiga, Biome::SnowyTaiga}, {Biome::SnowyTaiga, Biome::SnowyTaiga}},
    // cool
    {{Biome::Plains, Biome::Taiga}, {Biome::Taiga, Biome::BirchForest}, {Biome::Taiga, Biome::BirchForest}, {Biome::Taiga, Biome::DarkForest}},
    // mild
    {{Biome::Plains, Biome::Plains}, {Biome::Plains, Biome::Forest}, {Biome::Forest, Biome::BirchForest}, {Biome::Forest, Biome::DarkForest}},
    // warm
    {{Biome::Savanna, Biome::Savanna}, {Biome::Savanna, Biome::Plains}, {Biome::Forest, Biome::SparseJungle}, {Biome::Jungle, Biome::Jungle}},
    // hot
    {{Biome::Desert, Biome::Badlands}, {Biome::Desert, Biome::Badlands}, {Biome::Savanna, Biome::SparseJungle}, {Biome::Jungle, Biome::SparseJungle}},
};

} // namespace

BiomeInfo const &biomeInfo(Biome biome) {
  return BIOMES[static_cast<std::size_t>(biome)];
}

Biome chooseBiome(float heat, float moisture, float variant, float mountain, int height, int seaLevel, int shoreTop, bool coast,
                  float swamp) {
  if (swamp > 0.5f) {
    return Biome::Swamp; // its pools and its banks as well as its land
  }
  if (height < seaLevel) {
    if (heat < 0.22f) {
      return Biome::FrozenOcean;
    }
    if (heat < 0.40f) {
      return Biome::ColdOcean;
    }
    return heat > 0.72f ? Biome::WarmOcean : Biome::Ocean;
  }
  if (height <= shoreTop && coast) {
    if (heat < 0.22f) {
      return Biome::SnowyBeach;
    }
    return heat < 0.34f || mountain > 0.35f ? Biome::StonyShore : Biome::Beach;
  }
  // The flanks of the mountain ranges (higher up it is bare rock and snow, whatever the biome).
  if (mountain > 0.30f && height > seaLevel + 12 && heat < 0.82f) {
    if (heat < 0.28f) {
      return Biome::SnowySlopes;
    }
    if (moisture > 0.5f && heat > 0.30f && mountain < 0.55f) {
      return Biome::Meadow;
    }
    return Biome::WindsweptHills;
  }

  int row = static_cast<int>(std::ranges::count_if(HEAT_EDGES, [&](float edge) { return heat >= edge; }));
  int column = static_cast<int>(std::ranges::count_if(MOISTURE_EDGES, [&](float edge) { return moisture >= edge; }));
  return LOWLANDS[row][column][variant >= 0.5f ? 1 : 0];
}
