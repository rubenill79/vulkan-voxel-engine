#include "Biomes.hpp"

#include <algorithm>
#include <cstdlib>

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
    {"Deep ocean", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.20f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Deep cold ocean", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.15f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Deep frozen ocean", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.10f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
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
    {"River", SAND, SAND, 3, SAND, NONE,       0, GRAVEL,   0.35f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Frozen river", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.20f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Lake", SAND, SAND, 3, SAND, NONE,       0, MUD,      0.30f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
    {"Frozen lake", GRAVEL, GRAVEL, 3, GRAVEL, NONE,       0, SAND,     0.20f, STONE,      false, 0.0f,    {{{TreeKind::None, 0}, {}, {}}},                                             NONE,          0.0f, 0.0f, {}},
}};
// clang-format on

// Where the rows of the lowland table change: frozen, cold, cool, temperate, warm and hot; and arid, dry, mid, moist and wet.
constexpr float HEAT_EDGES[5] = {0.18f, 0.36f, 0.50f, 0.64f, 0.78f};
constexpr float MOISTURE_EDGES[4] = {0.25f, 0.42f, 0.58f, 0.72f};

// How far under the sea's level the ground has to be for the sea to be deep.
constexpr int DEEP_OCEAN_DEPTH = 9;

// The flanks of the mountains are a biome of their own only in the lands cooler than this (so that the warm lands, savanna and jungle,
// do not have them beside them: the lowland between is their buffer).
constexpr float FLANK_HEAT = 0.58f;

// [heat row][moisture column][variant below or above one half]
//
// The places next to each other here (a step in the heat, in the moisture, or in both) hold biomes that go together (see
// biomesGoTogether): the frozen and cold rows end in taiga, which touches the forests of the cool and temperate rows; the plains and
// the savanna are between the forests and the desert; the jungle is only in the hot and wet corner, with the sparse jungle and the
// forests around it.
constexpr Biome LOWLANDS[6][5][2] = {
    // frozen
    {{Biome::SnowyPlains, Biome::SnowyPlains}, {Biome::SnowyPlains, Biome::SnowyPlains}, {Biome::SnowyPlains, Biome::SnowyTaiga}, {Biome::SnowyTaiga, Biome::SnowyTaiga}, {Biome::SnowyTaiga, Biome::SnowyTaiga}},
    // cold
    {{Biome::SnowyPlains, Biome::Plains}, {Biome::Taiga, Biome::Taiga}, {Biome::Taiga, Biome::Taiga}, {Biome::Taiga, Biome::Taiga}, {Biome::Taiga, Biome::Taiga}},
    // cool
    {{Biome::Plains, Biome::Plains}, {Biome::Plains, Biome::Plains}, {Biome::BirchForest, Biome::Forest}, {Biome::BirchForest, Biome::Forest}, {Biome::DarkForest, Biome::Forest}},
    // temperate
    {{Biome::Plains, Biome::Savanna}, {Biome::Plains, Biome::Plains}, {Biome::Forest, Biome::Plains}, {Biome::Forest, Biome::Forest}, {Biome::DarkForest, Biome::Forest}},
    // warm
    {{Biome::Savanna, Biome::Savanna}, {Biome::Savanna, Biome::Savanna}, {Biome::Savanna, Biome::Savanna}, {Biome::Forest, Biome::Forest}, {Biome::SparseJungle, Biome::Jungle}},
    // hot
    {{Biome::Desert, Biome::Badlands}, {Biome::Desert, Biome::Badlands}, {Biome::Savanna, Biome::Savanna}, {Biome::SparseJungle, Biome::SparseJungle}, {Biome::Jungle, Biome::Jungle}},
};

} // namespace

BiomeInfo const &biomeInfo(Biome biome) {
  return BIOMES[static_cast<std::size_t>(biome)];
}

bool biomesGoTogether(Biome a, Biome b) {
  if (a == b) {
    return true;
  }
  auto listed = [](Biome biome, std::initializer_list<Biome> among) { return std::ranges::find(among, biome) != among.end(); };
  // What each land biome may have beside it (the other way round is looked at too).
  auto allows = [&](Biome biome, Biome other) {
    switch (biome) {
    case Biome::SnowyPlains: return listed(other, {Biome::SnowyTaiga, Biome::Taiga, Biome::Plains, Biome::SnowySlopes});
    case Biome::SnowyTaiga: return listed(other, {Biome::Taiga, Biome::SnowySlopes});
    case Biome::Taiga: return listed(other, {Biome::Plains, Biome::BirchForest, Biome::Forest, Biome::DarkForest, Biome::SnowySlopes, Biome::Meadow, Biome::WindsweptHills});
    case Biome::Plains: return listed(other, {Biome::BirchForest, Biome::Forest, Biome::Savanna, Biome::Swamp, Biome::Meadow, Biome::WindsweptHills});
    case Biome::BirchForest: return listed(other, {Biome::Forest, Biome::DarkForest, Biome::Swamp, Biome::Meadow, Biome::WindsweptHills});
    case Biome::Forest: return listed(other, {Biome::DarkForest, Biome::Savanna, Biome::SparseJungle, Biome::Jungle, Biome::Swamp, Biome::Meadow, Biome::WindsweptHills});
    case Biome::DarkForest: return listed(other, {Biome::Swamp, Biome::SparseJungle, Biome::Jungle, Biome::Meadow, Biome::WindsweptHills});
    case Biome::Swamp: return listed(other, {Biome::SparseJungle, Biome::Jungle});
    case Biome::Savanna: return listed(other, {Biome::SparseJungle, Biome::Desert, Biome::Badlands, Biome::WindsweptHills});
    case Biome::SparseJungle: return listed(other, {Biome::Jungle});
    case Biome::Desert: return listed(other, {Biome::Badlands});
    case Biome::Meadow: return listed(other, {Biome::WindsweptHills, Biome::SnowySlopes});
    case Biome::WindsweptHills: return listed(other, {Biome::SnowySlopes});
    default: return true; // (the sea, the shores and the fresh water go with any)
    }
  };
  // The seas: the frozen, the cold, the temperate and the warm one, each next to its own kind and the next.
  auto seaZone = [](Biome biome) {
    switch (biome) {
    case Biome::FrozenOcean:
    case Biome::DeepFrozenOcean: return 0;
    case Biome::ColdOcean:
    case Biome::DeepColdOcean: return 1;
    case Biome::Ocean:
    case Biome::DeepOcean: return 2;
    case Biome::WarmOcean: return 3;
    default: return -1;
    }
  };
  if (seaZone(a) >= 0 && seaZone(b) >= 0) {
    return std::abs(seaZone(a) - seaZone(b)) <= 1;
  }
  bool const landA = a >= Biome::SnowyPlains && a <= Biome::SnowySlopes;
  bool const landB = b >= Biome::SnowyPlains && b <= Biome::SnowySlopes;
  if (!landA || !landB) {
    return true;
  }
  return allows(a, b) || allows(b, a);
}

Biome chooseBiome(float heat, float moisture, float variant, float mountain, int height, int seaLevel, int shoreTop, bool coast,
                  float swamp, float river, float lake) {
  if (swamp > 0.5f) {
    return Biome::Swamp; // its pools and its banks as well as its land
  }
  if (height < seaLevel && (river > 0.5f || lake > 0.5f)) {
    // Fresh water under the sea's level: the channel of a river, or a lake in the lowlands (frozen where it is cold).
    if (lake > 0.5f) {
      return heat < 0.22f ? Biome::FrozenLake : Biome::Lake;
    }
    return heat < 0.22f ? Biome::FrozenRiver : Biome::River;
  }
  if (height < seaLevel) {
    // (The warm sea has no deep part: it is a lagoon.)
    bool const deep = height < seaLevel - DEEP_OCEAN_DEPTH;
    if (heat < 0.22f) {
      return deep ? Biome::DeepFrozenOcean : Biome::FrozenOcean;
    }
    if (heat < 0.40f) {
      return deep ? Biome::DeepColdOcean : Biome::ColdOcean;
    }
    if (heat > 0.72f) {
      return Biome::WarmOcean;
    }
    return deep ? Biome::DeepOcean : Biome::Ocean;
  }
  if (height <= shoreTop && coast) {
    if (heat < 0.22f) {
      return Biome::SnowyBeach;
    }
    return heat < 0.34f || mountain > 0.35f ? Biome::StonyShore : Biome::Beach;
  }
  // The flanks of the mountain ranges, in the cool, cold and frozen lands (higher up it is bare rock and snow, whatever the biome; in the
  // warm and the hot the mountains keep the biome of the land they rise from).
  if (mountain > 0.30f && height > seaLevel + 12 && heat < FLANK_HEAT) {
    if (heat < HEAT_EDGES[1]) {
      return Biome::SnowySlopes;
    }
    if (moisture > 0.5f && mountain < 0.55f) {
      return Biome::Meadow;
    }
    return Biome::WindsweptHills;
  }

  int row = static_cast<int>(std::ranges::count_if(HEAT_EDGES, [&](float edge) { return heat >= edge; }));
  int column = static_cast<int>(std::ranges::count_if(MOISTURE_EDGES, [&](float edge) { return moisture >= edge; }));
  return LOWLANDS[row][column][variant >= 0.5f ? 1 : 0];
}
