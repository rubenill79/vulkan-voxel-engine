#include "WorldGenerator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Biomes.hpp"
#include "Blocks.hpp"
#include "Noise.hpp"
#include "Trees.hpp"

namespace {

// The numbers that shape the world. Distances are in blocks, and noise frequencies are per block (so 0.01 is a
// feature about a hundred blocks across).

// The height the lowlands, the sea and the hills are shaped for: a world this tall or taller has them as they always were
// (a world shorter than this squeezes them into its height). What the world has above that is room for the mountain ranges,
// which rise into it: adding layers to the world makes taller peaks, not a stretched landscape.
constexpr int BASE_HEIGHT = 64;

// How much of the base height the sea reaches, and above which the ground turns to bare rock.
constexpr float SEA_LEVEL_FRACTION = 0.40f;
constexpr float ROCK_LEVEL_FRACTION = 0.86f;

// How the mountain ranges rise into the room above the base height: from where the mountain value passes MOUNTAIN_LIFT_START
// the ground is lifted by a smooth curve of it (raised to MOUNTAIN_LIFT_SHARPNESS, below 1 spreads the foothills wider), up to
// all of the room at the crest of the highest ranges.
constexpr float MOUNTAIN_LIFT_START = 0.10f;
constexpr float MOUNTAIN_LIFT_SHARPNESS = 0.8f;

// The shapes the climate gives the land: how high the desert's dunes are, and how far the badlands' mesas rise (in blocks).
constexpr float DUNE_HEIGHT = 5.0f;
constexpr float MESA_HEIGHT = 12.0f;

// Ground this close to the sea is beach (and the sea floor is sand), and a slope this steep between
// neighbouring columns is a cliff of bare stone.
constexpr int BEACH_HEIGHT = 1;
constexpr int CLIFF_SLOPE = 3;

// Biomes are the cells of a jittered grid, BIOME_CELL blocks across, and each cell has a climate of its own (the
// smooth climate noise where the cell's centre is, nudged a little): so a biome can't be much smaller than a cell,
// which thresholds on smooth noise can't promise. The borders are bent by up to BIOME_WARP blocks so that they wind
// instead of running straight.
constexpr float BIOME_CELL = 480.0f;
// How fast the heat and the moisture change from place to place (per block): their regions are about a thousand blocks across.
constexpr float CLIMATE_FREQUENCY = 0.0007f;
constexpr float BIOME_WARP = 60.0f;

// The climates of the cells are mixed where they meet, so that the trees thin out, the ground and its colors change gradually, and
// nothing changes in a step: every cell counts with a weight that falls off with the square of how far it is compared with the nearest
// (exp(-difference / BIOME_BLEND), in cells squared; about 140 blocks from a border of two cells that are a cell apart, to go from a tenth
// to nine tenths of the way over), and fine noise moves the places about by up to BIOME_RAGGEDNESS blocks so that the borders are ragged
// rather than clean lines. (A cell's heat and moisture go from 0 to 1, and Biomes.cpp says which biome each climate is.)
constexpr float BIOME_BLEND = 0.13f;
constexpr float BIOME_RAGGEDNESS = 44.0f;

// Snow lies above the snow line, whatever the biome. It is a fraction of the way from the sea level to the top of
// the world, and rises with the temperature: SNOW_LINE_BASE + SNOW_LINE_WARMTH * temperature (so it is never lower
// than SNOW_LINE_BASE, and above 1 there is no snow at all). It follows the smooth temperature rather than the
// cell's, so it doesn't jump at a biome border.
constexpr float SNOW_LINE_BASE = 0.30f;
constexpr float SNOW_LINE_WARMTH = 0.80f;

// Neither the rock nor the snow starts at one height, or the mountains would be cut by a level line. How high they start
// wavers from place to place: ROCK_WAVER blocks up and down for the rock and SNOW_LINE_WAVER of the way to the top for the snow
// (by smooth noise, LINE_WAVE_FREQUENCY per block, with a little jitter for each block column so that the edge is ragged), and the
// rock starts up to ROCK_MOUNTAIN_DROP blocks lower on the mountain ranges, which are bare above their foothills.
constexpr float ROCK_WAVER = 12.0f;
constexpr float ROCK_MOUNTAIN_DROP = 16.0f;
constexpr float SNOW_LINE_WAVER = 0.05f;
constexpr float LINE_WAVE_FREQUENCY = 0.012f;
constexpr float LINE_JITTER = 0.25f; // how much of the wavering is each block column's own
constexpr float LINE_WAVE_GAIN = 2.2f; // the smooth noise seldom goes beyond half of its range: this brings it to the full one

// Craggy mountains: where the mountain value is above CRAG_START, the ground's surface is pushed in and out by
// 3D noise, by up to CRAG_AMPLITUDE blocks, which makes ledges, pockets and overhangs. CRAG_REACH is how far
// above and below the smooth ground that can happen.
constexpr float CRAG_START = 0.45f;
constexpr float CRAG_FULL = 0.75f;
constexpr float CRAG_AMPLITUDE = 6.0f;
constexpr int CRAG_REACH = 7;
constexpr float CRAG_FREQUENCY = 0.07f;
constexpr float CRAG_FREQUENCY_Z = 0.10f;
constexpr int CRAG_MIN_ABOVE_SEA = 4;

// Caves. The noise is only computed at every CAVE_CELL blocks and blended in between, which is plenty smooth
// and far cheaper. Tunnels are where two noises are both near zero (TUNNEL_WIDTH sets how thick), caverns are
// where a third is very low. The top CAVE_CRUST blocks of the ground are left alone (so that trees, buildings
// and beaches stand on something), except on steep ground and at the cave entrances that a noise scatters
// over the land.
constexpr int CAVE_CELL = 4;
constexpr int CAVE_FLOOR = 3;
constexpr int CAVE_CRUST = 3;
constexpr float TUNNEL_FREQUENCY = 0.028f;
constexpr float TUNNEL_FREQUENCY_Z = 0.045f;
constexpr float TUNNEL_WIDTH = 0.075f;
constexpr float CAVERN_FREQUENCY = 0.022f;
constexpr float CAVERN_FREQUENCY_Z = 0.038f;
constexpr float CAVERN_THRESHOLD = -0.48f;
constexpr int CAVERN_FLOOR = 6;
constexpr float ENTRANCE_FREQUENCY = 0.045f;
constexpr float ENTRANCE_THRESHOLD = 0.42f;

// Only the top blocks below a column's height (and above it, on a craggy mountain) get the surface layers.
constexpr int SURFACE_BAND = 6;

// Ore patches: one may lie in each RESOURCE_CELL-sized square of the world, with RESOURCE_CHANCE, at least
// RESOURCE_MARGIN from its edges so that a patch never crosses into the next square. They grow larger and richer
// with the distance from the origin, reaching their full size at RESOURCE_FAR.
constexpr int RESOURCE_CELL = 96;
constexpr float RESOURCE_MARGIN = 26.0f;
constexpr float RESOURCE_CHANCE = 0.6f;
constexpr float RESOURCE_FAR = 2500.0f;

// Trees: their blocks reach TREE_REACH (see Trees.hpp) blocks from the trunk, and no two trees are closer than TREE_SPACING + 1.
// A chunk column is generated together with a margin around it, enough to know about every tree that reaches
// into it and to decide which of them win their neighbourhoods.
constexpr int TREE_SPACING = 2;
constexpr int MARGIN = TREE_REACH + TREE_SPACING;
constexpr int EXTENT = CHUNK_SIZE + 2 * MARGIN;

// Where the ground turns to bare rock: a fraction of the base height, so the mountains of a taller world are rock all the way up.
int rockLevelFor(int heightInBlocks) {
  return static_cast<int>(std::lround(ROCK_LEVEL_FRACTION * static_cast<float>(std::min(heightInBlocks, BASE_HEIGHT))));
}

int floorDivide(int value, int divisor) {
  int quotient = value / divisor;
  return value % divisor < 0 ? quotient - 1 : quotient;
}

std::size_t blockIndex(int x, int y, int z) {
  return (static_cast<std::size_t>(z) * CHUNK_SIZE + static_cast<std::size_t>(y)) * CHUNK_SIZE +
         static_cast<std::size_t>(x);
}

// What the top of the ground is made of, and how many blocks deep the layers go before it's stone.
struct Surface {
  BlockId top;
  BlockId under;
  int depth;
  // Snow lies on it: a layer of snow in the block above the ground (the ground itself is what it would be without the snow).
  bool snow = false;
  // What follows the top and under blocks, if it is not stone.
  BlockId lower = BLOCK_AIR;
  int lowerDepth = 0;
};

// The heat and moisture of a biome cell.
struct Climate {
  float heat;
  float moisture;
};

// A biome cell's site: a point somewhere in the cell's middle (in cells), and which cell it is.
struct BiomeSite {
  glm::vec2 position;
  int cellX;
  int cellY;
};

BiomeSite biomeSite(int cellX, int cellY, uint32_t seed) {
  glm::vec2 jitter(noise::unit(cellX, cellY, seed + 14), noise::unit(cellX, cellY, seed + 15));
  glm::vec2 corner(static_cast<float>(cellX), static_cast<float>(cellY));
  return {corner + 0.15f + 0.7f * jitter, cellX, cellY};
}

// The climate of a biome cell: the smooth noise where its site is, plus a little of the cell's own, so that
// neighbouring cells are related but not alike.
Climate cellClimate(BiomeSite const &site, uint32_t seed) {
  glm::vec2 blocks = site.position * BIOME_CELL;
  float heat = 0.5f + 1.2f * noise::fractal(blocks.x * CLIMATE_FREQUENCY, blocks.y * CLIMATE_FREQUENCY, 2, seed + 10) +
               0.2f * (noise::unit(site.cellX, site.cellY, seed + 16) - 0.5f);
  float moisture = 0.5f + 1.2f * noise::fractal(blocks.x * CLIMATE_FREQUENCY * 1.2f, blocks.y * CLIMATE_FREQUENCY * 1.2f, 2, seed + 11) +
                   0.2f * (noise::unit(site.cellX, site.cellY, seed + 17) - 0.5f);
  return {std::clamp(heat, 0.0f, 1.0f), std::clamp(moisture, 0.0f, 1.0f)};
}

// The climate at a position: the climates of the cells around it, each weighted by how near its site is (see BIOME_BLEND). It is smooth
// everywhere: no place where a cell takes over from another, or where three of them meet, has a step in it. `raggedness` is how far the
// fine noise moves the places about (the borders of the biomes are ragged; the colors of the land, which run on smoothly, are not).
Climate biomeClimate(float x, float y, uint32_t seed, float raggedness = BIOME_RAGGEDNESS) {
  // Bend the position, so that the borders wind instead of running straight, and a little finer so that they are ragged.
  float bentX = x + BIOME_WARP * noise::fractal(x * 0.005f, y * 0.005f, 2, seed + 12) +
                raggedness * noise::fractal(x * 0.05f, y * 0.05f, 2, seed + 18);
  float bentY = y + BIOME_WARP * noise::fractal(x * 0.005f + 17.3f, y * 0.005f - 9.1f, 2, seed + 13) +
                raggedness * noise::fractal(x * 0.05f + 7.7f, y * 0.05f - 3.1f, 2, seed + 18);
  glm::vec2 grid(bentX / BIOME_CELL, bentY / BIOME_CELL);
  int baseX = static_cast<int>(std::floor(grid.x));
  int baseY = static_cast<int>(std::floor(grid.y));

  // Every cell has a site somewhere in its middle. How far each of the cells around is (squared, in cells), and which is the nearest.
  std::array<BiomeSite, 9> sites;
  std::array<float, 9> distances;
  float nearest = std::numeric_limits<float>::max();
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      std::size_t index = static_cast<std::size_t>((dy + 1) * 3 + (dx + 1));
      sites[index] = biomeSite(baseX + dx, baseY + dy, seed);
      glm::vec2 offset = sites[index].position - grid;
      distances[index] = glm::dot(offset, offset);
      nearest = std::min(nearest, distances[index]);
    }
  }
  float heat = 0.0f;
  float moisture = 0.0f;
  float total = 0.0f;
  for (std::size_t index = 0; index < sites.size(); ++index) {
    float weight = std::exp(-(distances[index] - nearest) / BIOME_BLEND);
    if (weight < 0.002f) {
      continue; // (too far to count, which saves working out its climate)
    }
    Climate cell = cellClimate(sites[index], seed);
    heat += weight * cell.heat;
    moisture += weight * cell.moisture;
    total += weight;
  }
  return {heat / total, moisture / total};
}

// Fine noise that scatters patches of one ground over another (in the biomes that have them).
float patchNoise(int x, int y, uint32_t seed) {
  return noise::fractal(static_cast<float>(x) * 0.06f, static_cast<float>(y) * 0.06f, 2, seed + 22);
}

// Which of the two biomes of a climate a place is: smooth, in stretches a couple of hundred blocks across.
float variantAt(float x, float y, uint32_t seed) {
  return std::clamp(0.5f + 1.3f * noise::fractal(x * 0.0016f, y * 0.0016f, 2, seed + 7), 0.0f, 1.0f);
}

// How much of a place is hot and dry (desert and badlands land), from 0 to 1: smooth in the climate.
float hotDryOf(Climate const &climate) {
  return glm::smoothstep(0.68f, 0.80f, climate.heat) * (1.0f - glm::smoothstep(0.42f, 0.52f, climate.moisture));
}

// How much of it is badlands, of the hot and dry land there is: it is the desert where the variant is low.
float badlandsOf(float hotDry, float variant) {
  return hotDry * glm::smoothstep(0.44f, 0.56f, variant);
}

// The color of the land: what grass and sand look like at a place. The colors are as they look on screen (like the colors of the
// tiles, which are in sRGB); `lightest` is how far above 1 the grain of the tile goes (the tile is divided by it to fit, see
// TILE_GRASS_TOP); the tint is what the vertices hold: linear light.
constexpr float GRASS_LIGHTEST = 1.2f;
constexpr float SAND_LIGHTEST = 1.08f;
constexpr float FOLIAGE_LIGHTEST = 1.25f;
constexpr float WATER_LIGHTEST = 1.5f;

glm::vec3 tintOfColor(glm::vec3 color, float lightest) {
  return glm::pow(glm::min(color * lightest, glm::vec3(1.0f)), glm::vec3(2.2f));
}

// Where a value lies among the nodes of a table (ascending): the node it is past, and how far it is toward the next (0 to 1).
template <std::size_t N> void locateNode(float const (&nodes)[N], float value, int &index, float &along) {
  if (value >= nodes[N - 1]) {
    index = static_cast<int>(N) - 2;
    along = 1.0f;
    return;
  }
  index = 0;
  while (index < static_cast<int>(N) - 2 && value > nodes[index + 1]) {
    ++index;
  }
  along = std::clamp((value - nodes[index]) / (nodes[index + 1] - nodes[index]), 0.0f, 1.0f);
}

// The color of grass in a climate: a table of it in cold to hot rows and dry to wet columns, blended between the places in it: pale and
// bluish in the cold, dry and yellow-brown in the drought, and rich green where it is hot and wet.
glm::vec3 grassColorOf(float heat, float moisture) {
  static constexpr float HEATS[5] = {0.10f, 0.30f, 0.50f, 0.70f, 0.90f};
  static constexpr float MOISTURES[4] = {0.15f, 0.40f, 0.60f, 0.85f};
  static const glm::vec3 COLORS[5][4] = {
      {{0.32f, 0.52f, 0.42f}, {0.31f, 0.53f, 0.41f}, {0.30f, 0.52f, 0.40f}, {0.29f, 0.52f, 0.40f}}, // cold
      {{0.40f, 0.58f, 0.30f}, {0.30f, 0.55f, 0.35f}, {0.28f, 0.53f, 0.33f}, {0.22f, 0.50f, 0.26f}}, // cool
      {{0.42f, 0.62f, 0.24f}, {0.32f, 0.62f, 0.22f}, {0.26f, 0.58f, 0.20f}, {0.17f, 0.50f, 0.14f}}, // mild
      {{0.62f, 0.60f, 0.27f}, {0.52f, 0.60f, 0.25f}, {0.30f, 0.58f, 0.16f}, {0.14f, 0.52f, 0.10f}}, // warm
      {{0.66f, 0.58f, 0.26f}, {0.60f, 0.58f, 0.25f}, {0.32f, 0.56f, 0.14f}, {0.12f, 0.50f, 0.10f}}, // hot
  };
  int row = 0;
  int column = 0;
  float alongRow = 0.0f;
  float alongColumn = 0.0f;
  locateNode(HEATS, heat, row, alongRow);
  locateNode(MOISTURES, moisture, column, alongColumn);
  return glm::mix(glm::mix(COLORS[row][column], COLORS[row][column + 1], alongColumn),
                  glm::mix(COLORS[row + 1][column], COLORS[row + 1][column + 1], alongColumn), alongRow);
}

// The color of sand in a climate: pale and grey by cold shores, golden in the heat, and red where the land is badlands (`redness`, 0 to 1).
glm::vec3 sandColorOf(float heat, float redness) {
  glm::vec3 color = glm::mix(glm::vec3(0.82f, 0.80f, 0.70f), glm::vec3(0.86f, 0.79f, 0.56f), glm::smoothstep(0.15f, 0.45f, heat));
  color = glm::mix(color, glm::vec3(0.90f, 0.80f, 0.50f), glm::smoothstep(0.62f, 0.85f, heat));
  return glm::mix(color, glm::vec3(0.74f, 0.39f, 0.20f), redness);
}

// The color of the leaves of oaks in a climate (the other kinds are tinted by how far theirs is from this, see leavesTint() in Blocks.cpp): a
// deep green, that dries to olive in the drought, goes blue-green in the cold and darkens where it is wet.
glm::vec3 foliageColorOf(float heat, float moisture) {
  static constexpr float HEATS[5] = {0.10f, 0.30f, 0.50f, 0.70f, 0.90f};
  static constexpr float MOISTURES[4] = {0.15f, 0.40f, 0.60f, 0.85f};
  static const glm::vec3 COLORS[5][4] = {
      {{0.20f, 0.42f, 0.30f}, {0.20f, 0.42f, 0.30f}, {0.20f, 0.42f, 0.30f}, {0.19f, 0.41f, 0.30f}}, // cold
      {{0.30f, 0.46f, 0.16f}, {0.22f, 0.44f, 0.22f}, {0.18f, 0.42f, 0.22f}, {0.14f, 0.40f, 0.18f}}, // cool
      {{0.32f, 0.48f, 0.13f}, {0.17f, 0.46f, 0.15f}, {0.14f, 0.42f, 0.12f}, {0.10f, 0.36f, 0.10f}}, // mild
      {{0.42f, 0.46f, 0.10f}, {0.30f, 0.46f, 0.10f}, {0.14f, 0.46f, 0.09f}, {0.09f, 0.44f, 0.08f}}, // warm
      {{0.44f, 0.44f, 0.10f}, {0.36f, 0.44f, 0.10f}, {0.14f, 0.44f, 0.08f}, {0.08f, 0.42f, 0.08f}}, // hot
  };
  int row = 0;
  int column = 0;
  float alongRow = 0.0f;
  float alongColumn = 0.0f;
  locateNode(HEATS, heat, row, alongRow);
  locateNode(MOISTURES, moisture, column, alongColumn);
  return glm::mix(glm::mix(COLORS[row][column], COLORS[row][column + 1], alongColumn),
                  glm::mix(COLORS[row + 1][column], COLORS[row + 1][column + 1], alongColumn), alongRow);
}

// The color of water in a climate: deep blue in the cold, blue, turquoise in the heat, and murky green where it is very wet and mild (the
// swamps, and the seas by them). As the water tile shows it, over the ground under it.
glm::vec3 waterColorOf(float heat, float moisture) {
  glm::vec3 color = glm::mix(glm::vec3(0.07f, 0.25f, 0.52f), glm::vec3(0.10f, 0.33f, 0.62f), glm::smoothstep(0.15f, 0.45f, heat));
  color = glm::mix(color, glm::vec3(0.09f, 0.50f, 0.60f), glm::smoothstep(0.62f, 0.85f, heat));
  float murk = glm::smoothstep(0.56f, 0.86f, moisture) * glm::smoothstep(0.35f, 0.50f, heat) * (1.0f - glm::smoothstep(0.72f, 0.85f, heat));
  return glm::mix(color, glm::vec3(0.18f, 0.32f, 0.26f), 0.85f * murk);
}

// The colors of the land for a place, from its climate.
LandTints landTintsOf(float heat, float moisture, float variant) {
  LandTints tints;
  tints.fill(glm::vec3(1.0f));
  // How red the sand is: where the land is hot and dry, and badlands rather than desert. (The windows are broader than the ones the shape
  // of the land goes by, so that the color blends over a longer way than the ground changes, and never in a step.)
  float hotDry = glm::smoothstep(0.55f, 0.92f, heat) * (1.0f - glm::smoothstep(0.32f, 0.66f, moisture));
  float redness = glm::smoothstep(0.0f, 0.9f, hotDry * glm::smoothstep(0.25f, 0.75f, variant));
  tints[LAND_TINT_GRASS - 1] = tintOfColor(grassColorOf(heat, moisture), GRASS_LIGHTEST);
  tints[LAND_TINT_SAND - 1] = tintOfColor(sandColorOf(heat, redness), SAND_LIGHTEST);
  tints[LAND_TINT_FOLIAGE - 1] = tintOfColor(foliageColorOf(heat, moisture), FOLIAGE_LIGHTEST);
  tints[LAND_TINT_WATER - 1] = tintOfColor(waterColorOf(heat, moisture), WATER_LIGHTEST);
  return tints;
}

// A height rounded onto steps `step` blocks tall: flat between them, and climbing quickly at the edge of each.
float terrace(float height, float step) {
  float t = height / step;
  float whole = std::floor(t);
  return (whole + glm::smoothstep(0.8f, 1.0f, t - whole)) * step;
}

// The surface of the ground where it is `height` blocks high on a slope of `slope`, in a biome.
Surface surfaceOf(BiomeInfo const &info, float temperature, float patches, int height, int slope, int seaLevel, int rockLevel,
                  int worldHeight, float lineNoise) {
  // The patches are where the noise is lowest: a share of the ground (the noise is mostly within a third of its range).
  bool patched = info.patch != BLOCK_AIR && patches < (info.patchShare - 0.5f) * 0.4f;
  BlockId top = height < seaLevel ? info.floor : patched ? info.patch : info.top;
  if (height <= seaLevel + BEACH_HEIGHT) {
    // The sea floor and the shore.
    return Surface{top, info.under, info.depth, info.snowy && height > seaLevel, info.lower, info.lowerDepth};
  }
  float altitude =
      std::clamp(static_cast<float>(height - seaLevel) / static_cast<float>(std::max(1, worldHeight - seaLevel)), 0.0f,
                 1.0f);
  bool freezing = altitude > SNOW_LINE_BASE + SNOW_LINE_WARMTH * temperature + SNOW_LINE_WAVER * lineNoise;
  if (slope >= CLIFF_SLOPE || height >= rockLevel) {
    return Surface{info.cliff, info.cliff, 1, freezing || info.snowy};
  }
  return Surface{top, info.under, info.depth, freezing || info.snowy, info.lower, info.lowerDepth};
}

// Choose which of a biome's kinds of tree a tree is, from a hash.
TreeKind pickTree(BiomeInfo const &info, uint32_t hash) {
  float total = 0.0f;
  for (BiomeTree const &tree : info.trees) {
    total += tree.weight;
  }
  if (total <= 0.0f) {
    return TreeKind::None;
  }
  float roll = noise::toUnit(hash) * total;
  for (BiomeTree const &tree : info.trees) {
    if (roll < tree.weight) {
      return tree.kind;
    }
    roll -= tree.weight;
  }
  return TreeKind::None;
}

// The layers of the badlands' cliffs, from the bottom up, repeating.
constexpr std::array<BlockId, 14> STRATA = {TERRACOTTA_ORANGE, TERRACOTTA_ORANGE, TERRACOTTA_WHITE,  TERRACOTTA_YELLOW, TERRACOTTA_YELLOW,
                                            TERRACOTTA_BROWN,  TERRACOTTA_ORANGE, TERRACOTTA_RED,    TERRACOTTA_RED,    TERRACOTTA_ORANGE,
                                            TERRACOTTA_WHITE,  TERRACOTTA_BROWN,  TERRACOTTA_BROWN,  TERRACOTTA_ORANGE};

// Remove the stone that isn't held to the rest of the ground: the craggy noise can leave islands of it hanging
// in the air. Stone touching the bottom of the world or the sides of the column counts as held (what it is
// connected to there is the neighbouring columns' business, and both sides of a border see it the same way).
void removeFloaters(std::vector<BlockId> &blocks, int worldHeight, int seaLevel) {
  std::vector<uint8_t> held(blocks.size(), 0);
  std::vector<std::size_t> pending;
  auto hold = [&](int x, int y, int z) {
    std::size_t index = blockIndex(x, y, z);
    if (blocks[index] == STONE && held[index] == 0) {
      held[index] = 1;
      pending.push_back(index);
    }
  };

  for (int z = 0; z < worldHeight; ++z) {
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (int x = 0; x < CHUNK_SIZE; ++x) {
        if (z == 0 || x == 0 || y == 0 || x == CHUNK_SIZE - 1 || y == CHUNK_SIZE - 1) {
          hold(x, y, z);
        }
      }
    }
  }
  while (!pending.empty()) {
    std::size_t index = pending.back();
    pending.pop_back();
    int x = static_cast<int>(index % CHUNK_SIZE);
    int y = static_cast<int>(index / CHUNK_SIZE % CHUNK_SIZE);
    int z = static_cast<int>(index / (CHUNK_SIZE * CHUNK_SIZE));
    if (x > 0) {
      hold(x - 1, y, z);
    }
    if (x < CHUNK_SIZE - 1) {
      hold(x + 1, y, z);
    }
    if (y > 0) {
      hold(x, y - 1, z);
    }
    if (y < CHUNK_SIZE - 1) {
      hold(x, y + 1, z);
    }
    if (z > 0) {
      hold(x, y, z - 1);
    }
    if (z < worldHeight - 1) {
      hold(x, y, z + 1);
    }
  }

  for (std::size_t index = 0; index < blocks.size(); ++index) {
    if (blocks[index] == STONE && held[index] == 0) {
      int z = static_cast<int>(index / (CHUNK_SIZE * CHUNK_SIZE));
      blocks[index] = z < seaLevel ? WATER : BLOCK_AIR;
    }
  }
}

} // namespace

// The samples and ground heights of a chunk column and a margin around it (in block columns, x and y from
// -MARGIN to CHUNK_SIZE + MARGIN - 1 relative to the column's first block), computed once.
struct WorldGenerator::Terrain {
  glm::ivec2 origin; // the world position of the column's first block
  int worldHeight;
  std::array<Sample, EXTENT * EXTENT> samples;
  std::array<int, EXTENT * EXTENT> heights; // in whole blocks, at least 1 and at most worldHeight

  Terrain(WorldGenerator const &generator, glm::ivec2 column, int worldHeight)
      : origin(column * CHUNK_SIZE), worldHeight(worldHeight) {
    for (int y = -MARGIN; y < CHUNK_SIZE + MARGIN; ++y) {
      for (int x = -MARGIN; x < CHUNK_SIZE + MARGIN; ++x) {
        Sample found = generator.sample(origin.x + x, origin.y + y);
        samples[index(x, y)] = found;
        heights[index(x, y)] = std::clamp(static_cast<int>(std::lround(found.height)), 1, worldHeight);
      }
    }
  }

  static std::size_t index(int x, int y) { return static_cast<std::size_t>((y + MARGIN) * EXTENT + (x + MARGIN)); }
  Sample const &sampleAt(int x, int y) const { return samples[index(x, y)]; }
  int heightAt(int x, int y) const { return heights[index(x, y)]; }

  // The biggest height difference to the four neighbours (so x and y can't be on the very edge of the margin).
  int slopeAt(int x, int y) const {
    int height = heightAt(x, y);
    return std::max({std::abs(height - heightAt(x + 1, y)), std::abs(height - heightAt(x - 1, y)),
                     std::abs(height - heightAt(x, y + 1)), std::abs(height - heightAt(x, y - 1))});
  }
};

WorldGenerator::WorldGenerator(uint32_t seed, int heightInBlocks)
    : seed(seed), heightInBlocks(heightInBlocks),
      seaLevel(std::clamp(static_cast<int>(std::lround(SEA_LEVEL_FRACTION *
                                                       static_cast<float>(std::min(heightInBlocks, BASE_HEIGHT)))),
                          1, heightInBlocks - 1)) {}

// The ground's height before the climate shapes it (dunes, mesas, swamps): the sea, the coasts and the ranges. `hillsScale` is how much
// of the hills there is, and `mountain` is told the mountain value.
float WorldGenerator::baseGround(float fx, float fy, float hillsScale, float &mountain, float &warpedX, float &warpedY) const {
  // Bend the coordinates a little, so coastlines and ridges wind instead of following the noise grid.
  warpedX = fx + 70.0f * noise::fractal(fx * 0.004f, fy * 0.004f, 2, seed + 1);
  warpedY = fy + 70.0f * noise::fractal(fx * 0.004f + 31.4f, fy * 0.004f - 17.2f, 2, seed + 2);

  float continent = noise::fractal(warpedX * 0.0022f, warpedY * 0.0022f, 4, seed + 3); // broad land and sea
  float hills = noise::fractal(warpedX * 0.010f, warpedY * 0.010f, 4, seed + 4);
  float ranges = noise::ridged(warpedX * 0.005f, warpedY * 0.005f, 4, seed + 5);
  float detail = noise::fractal(warpedX * 0.05f, warpedY * 0.05f, 2, seed + 6);

  // Mountain ranges only rise well inland, where the continent noise is high.
  float inland = glm::smoothstep(0.0f, 0.5f, continent);
  mountain = inland * ranges;
  float height = 0.46f + 0.30f * continent + 0.07f * hills * hillsScale + 0.28f * mountain + 0.015f * detail;
  float ground = 1.0f + std::clamp(height, 0.0f, 1.0f) * static_cast<float>(std::min(heightInBlocks, BASE_HEIGHT) - 2);
  // The ranges rise beyond the base height, into the room a taller world has: the crests of the highest reach nearly to the top.
  float room = static_cast<float>(std::max(0, heightInBlocks - BASE_HEIGHT));
  return ground + room * std::pow(glm::smoothstep(MOUNTAIN_LIFT_START, 1.0f, mountain), MOUNTAIN_LIFT_SHARPNESS);
}

WorldGenerator::Sample WorldGenerator::sample(int x, int y) const {
  float fx = static_cast<float>(x);
  float fy = static_cast<float>(y);

  float temperature = 0.5f + 1.2f * noise::fractal(fx * CLIMATE_FREQUENCY, fy * CLIMATE_FREQUENCY, 2, seed + 10);
  Climate climate = biomeClimate(fx, fy, seed);
  // Which of the two biomes of a climate this is: smooth, in stretches a couple of hundred blocks across.
  float variant = variantAt(fx, fy, seed);

  // How much of each kind of land this is. They are smooth (they follow the climate, which is blended across the borders of the biome
  // cells), so that the shape of the ground changes gradually and never in a cliff at the border of a biome.
  float hotDry = hotDryOf(climate);
  float badlands = badlandsOf(hotDry, variant);
  float desert = hotDry - badlands;
  float warm = glm::smoothstep(0.62f, 0.78f, climate.heat);
  float jungle = warm * glm::smoothstep(0.62f, 0.76f, climate.moisture);
  float savanna = warm * (1.0f - glm::smoothstep(0.35f, 0.55f, climate.moisture)) * (1.0f - hotDry);

  // The hills are flatter in the desert and the badlands and rounder in the rainforest.
  float hillsScale = 1.0f - 0.75f * desert - 0.4f * badlands + 0.5f * jungle;
  float mountain = 0.0f;
  float warpedX = 0.0f;
  float warpedY = 0.0f;
  float ground = baseGround(fx, fy, hillsScale, mountain, warpedX, warpedY);

  // The desert rolls in dunes; the badlands rise in mesas that step up in layers; the savanna's rises are a little terraced; and the
  // swamp is flat land at the sea's edge with pools in it.
  if (desert > 0.0f) {
    ground += desert * DUNE_HEIGHT * noise::ridged(warpedX * 0.02f, warpedY * 0.012f, 2, seed + 7);
  }
  if (badlands > 0.0f) {
    float plateau = glm::smoothstep(0.55f, 0.75f, 0.5f + 1.4f * noise::fractal(warpedX * 0.006f, warpedY * 0.006f, 2, seed + 8));
    ground += badlands * MESA_HEIGHT * plateau;
    ground = glm::mix(ground, terrace(ground, 4.0f), badlands * 0.9f);
  }
  if (savanna > 0.0f) {
    ground = glm::mix(ground, terrace(ground, 7.0f), savanna * 0.35f);
  }
  float sea = static_cast<float>(seaLevel);
  float swamp = glm::smoothstep(0.66f, 0.78f, climate.moisture) * glm::smoothstep(0.38f, 0.48f, climate.heat) *
                (1.0f - glm::smoothstep(0.74f, 0.82f, climate.heat)) * (1.0f - glm::smoothstep(sea + 2.0f, sea + 9.0f, ground));
  if (swamp > 0.0f) {
    ground = glm::mix(ground, sea + 0.6f + 2.2f * noise::fractal(fx * 0.05f, fy * 0.05f, 2, seed + 9), swamp * 0.85f);
  }

  int rounded = std::clamp(static_cast<int>(std::lround(ground)), 1, heightInBlocks);
  // Ground at the height of the sea is a beach only where there is water close by (else it is just low land).
  bool coast = false;
  if (rounded >= seaLevel && rounded <= seaLevel + BEACH_HEIGHT) {
    constexpr float REACH = 6.0f;
    for (glm::vec2 const &probe : {glm::vec2(REACH, 0.0f), glm::vec2(-REACH, 0.0f), glm::vec2(0.0f, REACH), glm::vec2(0.0f, -REACH)}) {
      float ignoredMountain = 0.0f;
      float ignoredX = 0.0f;
      float ignoredY = 0.0f;
      float there = baseGround(fx + probe.x, fy + probe.y, 1.0f, ignoredMountain, ignoredX, ignoredY);
      if (std::lround(there) < seaLevel) {
        coast = true;
        break;
      }
    }
  }
  Biome biome = chooseBiome(climate.heat, climate.moisture, variant, mountain, rounded, seaLevel, seaLevel + BEACH_HEIGHT, coast, swamp);
  // Trees grow in glades and thickets: the biome's chance is made greater and smaller from place to place.
  float thickets = std::clamp(1.0f + 1.6f * noise::fractal(fx * 0.025f, fy * 0.025f, 2, seed + 21), 0.15f, 2.2f);
  return {ground,        mountain,      std::clamp(temperature, 0.0f, 1.0f), climate.heat,
          climate.moisture, variant, biome, biomeInfo(biome).treeChance * thickets};
}

WorldGenerator::ColumnDescription WorldGenerator::describe(int x, int y) const {
  Sample found = sample(x, y);
  return {found.height, found.mountain, found.temperature, found.heat, found.moisture, found.variant, found.biome};
}

Biome WorldGenerator::biomeAt(int x, int y) const {
  return sample(x, y).biome;
}

float WorldGenerator::lineWaver(int x, int y) const {
  float smooth = noise::fractal(static_cast<float>(x) * LINE_WAVE_FREQUENCY, static_cast<float>(y) * LINE_WAVE_FREQUENCY, 2,
                                seed + 95);
  float jitter = noise::unit(x, y, seed + 96) * 2.0f - 1.0f;
  return std::clamp(smooth * LINE_WAVE_GAIN * (1.0f - LINE_JITTER) + jitter * LINE_JITTER, -1.0f, 1.0f);
}

int WorldGenerator::rockLevelAt(float mountain, float lineNoise) const {
  float level = static_cast<float>(rockLevelFor(heightInBlocks));
  level -= ROCK_MOUNTAIN_DROP * glm::smoothstep(0.15f, 0.75f, mountain);
  level += ROCK_WAVER * lineNoise;
  return static_cast<int>(std::lround(level));
}

bool WorldGenerator::isCaveEntrance(int x, int y) const {
  return noise::gradient(static_cast<float>(x) * ENTRANCE_FREQUENCY, static_cast<float>(y) * ENTRANCE_FREQUENCY,
                         seed + 40) > ENTRANCE_THRESHOLD;
}

std::optional<WorldGenerator::Patch> WorldGenerator::cellPatch(int cellX, int cellY) const {
  if (noise::unit(cellX, cellY, seed + 60) >= RESOURCE_CHANCE) {
    return std::nullopt;
  }
  float room = static_cast<float>(RESOURCE_CELL) - 2.0f * RESOURCE_MARGIN;
  glm::vec2 cell(static_cast<float>(cellX), static_cast<float>(cellY));
  glm::vec2 corner = cell * static_cast<float>(RESOURCE_CELL);
  glm::vec2 center = corner + glm::vec2(RESOURCE_MARGIN + room * noise::unit(cellX, cellY, seed + 61),
                                        RESOURCE_MARGIN + room * noise::unit(cellX, cellY, seed + 62));
  float remoteness = std::clamp(glm::length(center) / RESOURCE_FAR, 0.0f, 1.0f);
  Patch patch;
  patch.center = center;
  patch.radius = glm::mix(7.0f, 18.0f, remoteness) * (0.85f + 0.3f * noise::unit(cellX, cellY, seed + 63));
  patch.depth = 2 + static_cast<int>(3.0f * remoteness);
  float pick = noise::unit(cellX, cellY, seed + 64);
  patch.ore = pick < 0.4f ? IRON_ORE : pick < 0.7f ? COPPER_ORE : COAL_ORE;
  return patch;
}

WorldGenerator::Ore WorldGenerator::oreAt(int x, int y) const {
  glm::vec2 position(static_cast<float>(x), static_cast<float>(y));
  // A patch is a ragged disc: richest, and deepest, in the middle.
  auto measure = [&](Patch const &patch) -> Ore {
    float distance = glm::distance(position, patch.center);
    if (distance >= patch.radius * 1.25f) {
      return {};
    }
    float edge = noise::fractal(position.x * 0.11f, position.y * 0.11f, 2, seed + 50 + patch.ore);
    float reach = patch.radius * (1.0f + 0.3f * edge);
    if (distance >= reach) {
      return {};
    }
    float richness = 1.0f - distance / reach;
    return {patch.ore, std::max(1, static_cast<int>(std::ceil(richness * static_cast<float>(patch.depth))))};
  };

  std::optional<Patch> patch = cellPatch(floorDivide(x, RESOURCE_CELL), floorDivide(y, RESOURCE_CELL));
  return patch ? measure(*patch) : Ore{};
}

namespace {

// The colors of the ground seen from far away: about the average of the block textures (see Blocks.cpp), as they look
// on screen, turned into the linear light that vertex colors are in.
glm::vec3 toLinear(glm::vec3 color) {
  return glm::pow(color, glm::vec3(2.2f));
}

// The color of the top of a block seen from far away: the average of its tile (in linear light, which is what the mipmaps of the sRGB
// texture average in) times its tint, so that it is what the block looks like on screen.
glm::vec3 farColor(BlockId block) {
  static std::array<glm::vec3, 256> const COLORS = [] {
    std::array<glm::vec3, 256> colors{};
    colors.fill(glm::vec3(1.0f, 0.0f, 1.0f));
    std::vector<BlockType> const types = makeBlockTypes();
    std::vector<uint8_t> const tiles = makeBlockTiles();
    for (std::size_t id = 1; id < types.size(); ++id) {
      glm::vec3 sum(0.0f);
      for (uint32_t pixel = 0; pixel < TILE_SIZE * TILE_SIZE; ++pixel) {
        std::size_t base = (std::size_t{types[id].topTile} * TILE_SIZE * TILE_SIZE + pixel) * 4;
        sum += glm::pow(glm::vec3(tiles[base], tiles[base + 1], tiles[base + 2]) / 255.0f, glm::vec3(2.2f));
      }
      colors[id] = sum / static_cast<float>(TILE_SIZE * TILE_SIZE) * types[id].tint;
    }
    return colors;
  }();
  return COLORS[block];
}

// Which of the land's colors tints the top of a block (BlockType::landTint), 0 for none.
uint8_t farTintChannel(BlockId block) {
  static std::vector<BlockType> const TYPES = makeBlockTypes();
  return block < TYPES.size() ? TYPES[block].landTint : 0;
}

} // namespace

LandTints WorldGenerator::landTints(int x, int y) const {
  float fx = static_cast<float>(x);
  float fy = static_cast<float>(y);
  Climate climate = biomeClimate(fx, fy, seed, 0.0f); // (smooth: without the ragged borders of the biomes)
  return landTintsOf(climate.heat, climate.moisture, variantAt(fx, fy, seed));
}

FarTerrainSample WorldGenerator::sampleFar(int x, int y) const {
  Sample column = sample(x, y);
  float sea = static_cast<float>(seaLevel);
  int height = std::clamp(static_cast<int>(std::lround(column.height)), 1, heightInBlocks);
  BiomeInfo const &info = biomeInfo(column.biome);

  if (height < seaLevel) {
    // The sea (where the chunks have water: their ground is at the rounded height), darker where it is deep; a sheet of ice in the cold.
    if (column.biome == Biome::FrozenOcean) {
      return {sea, farColor(ICE) * 1.1f, false};
    }
    float depth = std::clamp((sea - column.height) / (sea * 0.5f), 0.0f, 1.0f);
    // The color of the water there, as it looks from far away (lighter than the tile, with the sky mirrored in it), and darker where it is deep.
    Climate climate = biomeClimate(static_cast<float>(x), static_cast<float>(y), seed, 0.0f);
    glm::vec3 water = waterColorOf(climate.heat, climate.moisture);
    glm::vec3 shallow = toLinear(glm::min(water * glm::vec3(1.4f, 1.21f, 1.06f), glm::vec3(1.0f)));
    glm::vec3 deep = toLinear(water * glm::vec3(0.5f, 0.58f, 0.68f));
    // (The top of the water in the chunks is not a whole block tall.)
    return {sea - (1.0f - WATER_SURFACE_HEIGHT), glm::mix(shallow, deep, depth), true};
  }

  float lineNoise = lineWaver(x, y);
  int rockLevel = rockLevelAt(column.mountain, lineNoise);
  // Steep mountain sides are bare rock (their slope isn't known from one sample, but the ranges are what make it).
  int slope = column.mountain > 0.55f ? CLIFF_SLOPE : 0;
  Surface surface = surfaceOf(info, column.temperature, patchNoise(x, y, seed), height, slope, seaLevel, rockLevel, heightInBlocks, lineNoise);

  // Grass, sand and leaves take the color of the land.
  LandTints const tints = landTints(x, y);
  auto colorOf = [&](BlockId block) {
    glm::vec3 blockColor = farColor(block);
    if (uint8_t channel = farTintChannel(block)) {
      blockColor *= tints[channel - 1];
    }
    return blockColor;
  };
  glm::vec3 color = colorOf(surface.top);
  if (column.biome == Biome::Badlands) {
    color = glm::mix(color, farColor(TERRACOTTA_ORANGE), 0.35f); // its cliffs are layered
  }
  // The trees hide some of the ground: more where they are thick.
  if (info.canopyBlock != BLOCK_AIR && info.treeChance > 0.0f && surface.top != info.cliff) {
    float thickness = std::clamp(column.treeChance / info.treeChance, 0.2f, 1.5f);
    color = glm::mix(color, colorOf(info.canopyBlock), std::clamp(info.canopy * thickness, 0.0f, 0.9f));
  }
  // Snow lies on the tops of the ground, which is what is seen from far away.
  if (surface.snow) {
    color = glm::mix(color, farColor(SNOW), 0.8f);
  }
  // A little variation, so that a wide field isn't one flat color.
  color *= 1.0f + 0.06f * noise::gradient(static_cast<float>(x) * 0.05f, static_cast<float>(y) * 0.05f, seed + 90);
  return {column.height, color};
}

std::vector<std::optional<Chunk>> WorldGenerator::generateColumn(glm::ivec2 column, int layers) const {
  int worldHeight = layers * CHUNK_SIZE;
  Terrain terrain(*this, column, worldHeight);
  // Every block of the column, x fastest, then y, then z: so each chunk is one stretch of it.
  std::vector<BlockId> blocks(static_cast<std::size_t>(CHUNK_SIZE) * CHUNK_SIZE * static_cast<std::size_t>(worldHeight),
                              BLOCK_AIR);

  if (shapeGround(terrain, blocks)) {
    removeFloaters(blocks, worldHeight, seaLevel);
  }
  carveCaves(terrain, blocks);
  std::vector<int> snowCells;
  surfaceGround(terrain, blocks, snowCells);
  plantTrees(terrain, blocks);
  plantGround(terrain, blocks, snowCells);
  layerSnow(terrain, blocks, snowCells);

  std::vector<std::optional<Chunk>> result(static_cast<std::size_t>(layers));
  for (std::size_t layer = 0; layer < result.size(); ++layer) {
    std::span<BlockId const> slice(blocks.data() + layer * CHUNK_VOLUME, CHUNK_VOLUME);
    if (std::any_of(slice.begin(), slice.end(), [](BlockId id) { return id != BLOCK_AIR; })) {
      Chunk chunk;
      chunk.setBlocks(slice);
      result[layer] = std::move(chunk);
    }
  }
  return result;
}

// Stone up to each column's height and water up to the sea level, except that on a craggy mountain the surface is
// pushed in and out by noise. Returns whether any column was craggy.
bool WorldGenerator::shapeGround(Terrain const &terrain, std::vector<BlockId> &blocks) const {
  bool craggy = false;
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = terrain.heightAt(x, y);
      float amplitude = 0.0f;
      if (height > seaLevel + CRAG_MIN_ABOVE_SEA) {
        amplitude = CRAG_AMPLITUDE * glm::smoothstep(CRAG_START, CRAG_FULL, terrain.sampleAt(x, y).mountain);
      }

      // Below `solidBelow` it is all stone and from `airFrom` up it is all air; in between, the noise decides.
      int solidBelow = height;
      int airFrom = height;
      if (amplitude > 0.0f) {
        craggy = true;
        solidBelow = std::max(0, height - CRAG_REACH);
        airFrom = std::min(terrain.worldHeight, height + CRAG_REACH);
      }
      float worldX = static_cast<float>(terrain.origin.x + x);
      float worldY = static_cast<float>(terrain.origin.y + y);
      for (int z = 0; z < terrain.worldHeight; ++z) {
        bool solid = z < solidBelow;
        if (!solid && z < airFrom) {
          float density = static_cast<float>(height - z) - 0.5f +
                          amplitude * noise::gradient(worldX * CRAG_FREQUENCY, worldY * CRAG_FREQUENCY,
                                                      static_cast<float>(z) * CRAG_FREQUENCY_Z, seed + 20);
          solid = density > 0.0f;
        }
        blocks[blockIndex(x, y, z)] = solid ? STONE : z < seaLevel ? WATER : BLOCK_AIR;
      }
    }
  }
  return craggy;
}

// Cut tunnels and caverns out of the stone.
void WorldGenerator::carveCaves(Terrain const &terrain, std::vector<BlockId> &blocks) const {
  int highest = 0;
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      highest = std::max(highest, terrain.heightAt(x, y));
    }
  }
  if (highest <= CAVE_FLOOR + 1) {
    return;
  }

  // The noises, at every CAVE_CELL blocks: lattice points of the world, so that neighbouring columns agree on
  // the ones they share.
  constexpr int NODES = CHUNK_SIZE / CAVE_CELL + 1;
  int levels = highest / CAVE_CELL + 2;
  auto nodeIndex = [&](int i, int j, int k) { return static_cast<std::size_t>((k * NODES + j) * NODES + i); };
  std::size_t nodeCount = static_cast<std::size_t>(NODES) * NODES * static_cast<std::size_t>(levels);
  std::vector<float> tunnelA(nodeCount);
  std::vector<float> tunnelB(nodeCount);
  std::vector<float> cavern(nodeCount);
  for (int k = 0; k < levels; ++k) {
    for (int j = 0; j < NODES; ++j) {
      for (int i = 0; i < NODES; ++i) {
        float worldX = static_cast<float>(terrain.origin.x + i * CAVE_CELL);
        float worldY = static_cast<float>(terrain.origin.y + j * CAVE_CELL);
        float worldZ = static_cast<float>(k * CAVE_CELL);
        std::size_t index = nodeIndex(i, j, k);
        tunnelA[index] = noise::gradient(worldX * TUNNEL_FREQUENCY, worldY * TUNNEL_FREQUENCY,
                                         worldZ * TUNNEL_FREQUENCY_Z, seed + 30);
        tunnelB[index] = noise::gradient(worldX * TUNNEL_FREQUENCY, worldY * TUNNEL_FREQUENCY,
                                         worldZ * TUNNEL_FREQUENCY_Z, seed + 31);
        cavern[index] = noise::gradient(worldX * CAVERN_FREQUENCY, worldY * CAVERN_FREQUENCY,
                                        worldZ * CAVERN_FREQUENCY_Z, seed + 32);
      }
    }
  }
  auto blend = [&](std::vector<float> const &field, int x, int y, int z) {
    int i = x / CAVE_CELL;
    int j = y / CAVE_CELL;
    int k = z / CAVE_CELL;
    float fx = static_cast<float>(x % CAVE_CELL) / static_cast<float>(CAVE_CELL);
    float fy = static_cast<float>(y % CAVE_CELL) / static_cast<float>(CAVE_CELL);
    float fz = static_cast<float>(z % CAVE_CELL) / static_cast<float>(CAVE_CELL);
    auto at = [&](int di, int dj, int dk) { return field[nodeIndex(i + di, j + dj, k + dk)]; };
    float low = glm::mix(glm::mix(at(0, 0, 0), at(1, 0, 0), fx), glm::mix(at(0, 1, 0), at(1, 1, 0), fx), fy);
    float high = glm::mix(glm::mix(at(0, 0, 1), at(1, 0, 1), fx), glm::mix(at(0, 1, 1), at(1, 1, 1), fx), fy);
    return glm::mix(low, high, fz);
  };

  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = terrain.heightAt(x, y);
      // Steep ground and the entrances let caves break through to the surface; the rest keeps a crust.
      bool open = height > seaLevel + BEACH_HEIGHT &&
                  (terrain.slopeAt(x, y) >= 2 || isCaveEntrance(terrain.origin.x + x, terrain.origin.y + y));
      int ceiling = height - (open ? 0 : CAVE_CRUST);
      for (int z = CAVE_FLOOR; z < ceiling; ++z) {
        BlockId &block = blocks[blockIndex(x, y, z)];
        if (block != STONE) {
          continue;
        }
        float a = blend(tunnelA, x, y, z);
        float b = blend(tunnelB, x, y, z);
        bool carve = a * a + b * b < TUNNEL_WIDTH * TUNNEL_WIDTH;
        if (!carve && z >= CAVERN_FLOOR) {
          carve = blend(cavern, x, y, z) < CAVERN_THRESHOLD;
        }
        if (carve) {
          block = BLOCK_AIR;
        }
      }
    }
  }
}

// Turn the top of the ground into what the biome says (grass on dirt, sand, snow, ...) and lay the ore patches
// on it.
void WorldGenerator::surfaceGround(Terrain const &terrain, std::vector<BlockId> &blocks, std::vector<int> &snowCells) const {
  snowCells.assign(static_cast<std::size_t>(CHUNK_SIZE) * CHUNK_SIZE, -1);
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = terrain.heightAt(x, y);
      Sample const &column = terrain.sampleAt(x, y);
      int slope = terrain.slopeAt(x, y);
      float lineNoise = lineWaver(terrain.origin.x + x, terrain.origin.y + y);
      Surface surface = surfaceOf(biomeInfo(column.biome), column.temperature, patchNoise(terrain.origin.x + x, terrain.origin.y + y, seed),
                                  height, slope, seaLevel, rockLevelAt(column.mountain, lineNoise), heightInBlocks, lineNoise);
      Ore ore;
      if (height > seaLevel + BEACH_HEIGHT) {
        ore = oreAt(terrain.origin.x + x, terrain.origin.y + y);
      }

      // Walk down through the topmost stretch of stone: an ore patch replaces its first few blocks, otherwise the
      // surface layers do.
      int run = 0;
      int lowest = std::max(0, height - SURFACE_BAND);
      for (int z = std::min(terrain.worldHeight - 1, height + CRAG_REACH); z >= lowest; --z) {
        BlockId &block = blocks[blockIndex(x, y, z)];
        if (block != STONE) {
          if (run > 0) {
            break;
          }
          continue;
        }
        int depth = run++;
        if (depth == 0 && surface.snow) {
          snowCells[static_cast<std::size_t>(x + CHUNK_SIZE * y)] = z + 1; // the block above the ground gets a layer of snow
        }
        if (ore.block != BLOCK_AIR && depth < ore.depth) {
          block = ore.block;
        } else if (depth == 0) {
          block = surface.top;
        } else if (depth < surface.depth) {
          block = surface.under;
        } else if (depth < surface.depth + surface.lowerDepth) {
          block = surface.lower;
        }
      }

      if (column.biome == Biome::Badlands) {
        // The cliffs of the badlands are layers of clay of different colors; the layers tilt a little from place to place.
        int tilt = static_cast<int>(std::lround(4.0f * noise::fractal(static_cast<float>(terrain.origin.x + x) * 0.004f,
                                                                       static_cast<float>(terrain.origin.y + y) * 0.004f, 2, seed + 23)));
        for (int z = seaLevel; z < terrain.worldHeight; ++z) {
          BlockId &block = blocks[blockIndex(x, y, z)];
          if (block == STONE) {
            block = STRATA[static_cast<std::size_t>((z + tilt + 1000) % static_cast<int>(STRATA.size()))];
          }
        }
      } else if (column.biome == Biome::FrozenOcean && seaLevel >= 1) {
        // A sheet of ice over the frozen sea.
        BlockId &block = blocks[blockIndex(x, y, seaLevel - 1)];
        if (block == WATER) {
          block = ICE;
        }
      }
    }
  }
}

// Put plants on the ground: grass, ferns, flowers, dead bushes, and bushes (a block of leaves), by the biome, in clumps that a noise makes
// (a glade of flowers, a thick patch of grass), on grass and the like and where there is room above it, and not where snow lies.
void WorldGenerator::plantGround(Terrain const &terrain, std::vector<BlockId> &blocks, std::vector<int> const &snowCells) const {
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      Sample const &column = terrain.sampleAt(x, y);
      BiomeInfo const &info = biomeInfo(column.biome);
      int height = terrain.heightAt(x, y);
      if (info.plantChance <= 0.0f || snowCells[static_cast<std::size_t>(x + CHUNK_SIZE * y)] >= 0 || height <= seaLevel ||
          height < 1 || height + 1 >= terrain.worldHeight || column.mountain >= CRAG_START) {
        continue;
      }
      int worldX = terrain.origin.x + x;
      int worldY = terrain.origin.y + y;
      float clump = std::clamp(1.0f + 1.4f * noise::fractal(static_cast<float>(worldX) * 0.07f, static_cast<float>(worldY) * 0.07f, 2, seed + 61),
                               0.0f, 2.2f);
      if (noise::toUnit(noise::hash(worldX, worldY, seed + 62)) >= info.plantChance * clump) {
        continue;
      }
      // Which of the biome's plants (by weight).
      float total = 0.0f;
      for (BiomePlant const &plant : info.plants) {
        total += plant.weight;
      }
      float roll = noise::toUnit(noise::hash(worldX, worldY, seed + 63)) * total;
      BlockId chosen = BLOCK_AIR;
      for (BiomePlant const &plant : info.plants) {
        if (roll < plant.weight) {
          chosen = plant.block;
          break;
        }
        roll -= plant.weight;
      }
      // On the ground (the first block above it has to be empty, and what is under is what the plant grows on).
      BlockId ground = blocks[blockIndex(x, y, height - 1)];
      bool onSand = ground == SAND;
      bool onEarth = ground == GRASS || ground == PODZOL;
      if (chosen == BLOCK_AIR || blocks[blockIndex(x, y, height)] != BLOCK_AIR || (chosen == DEAD_BUSH ? !onSand : !onEarth)) {
        continue;
      }
      blocks[blockIndex(x, y, height)] = chosen;
    }
  }
}

// Lay a layer of snow on the ground where it is snowy: in the block above it, if that is empty (a tree's trunk, or its leaves, keep
// their place).
void WorldGenerator::layerSnow(Terrain const &terrain, std::vector<BlockId> &blocks, std::vector<int> const &snowCells) const {
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int z = snowCells[static_cast<std::size_t>(x + CHUNK_SIZE * y)];
      if (z >= 0 && z < terrain.worldHeight && blocks[blockIndex(x, y, z)] == BLOCK_AIR) {
        blocks[blockIndex(x, y, z)] = SNOW;
      }
    }
  }
}

// Plant the trees that stand in, or reach into, the column.
void WorldGenerator::plantTrees(Terrain const &terrain, std::vector<BlockId> &blocks) const {
  // A block column is a candidate for a tree when its hash is under the chance the biome gives; among the
  // candidates within TREE_SPACING of each other, the one with the smallest hash is planted.
  auto candidateKey = [&](int x, int y) -> std::optional<uint32_t> {
    Sample const &column = terrain.sampleAt(x, y);
    float chance = column.treeChance;
    if (chance <= 0.0f) {
      return std::nullopt;
    }
    uint32_t key = noise::hash(terrain.origin.x + x, terrain.origin.y + y, seed + 80);
    uint32_t limit = static_cast<uint32_t>(static_cast<double>(std::min(chance, 1.0f)) * 4294967295.0);
    return key < limit ? std::optional<uint32_t>(key) : std::nullopt;
  };

  for (int y = -TREE_REACH; y < CHUNK_SIZE + TREE_REACH; ++y) {
    for (int x = -TREE_REACH; x < CHUNK_SIZE + TREE_REACH; ++x) {
      std::optional<uint32_t> key = candidateKey(x, y);
      if (!key) {
        continue;
      }
      bool beaten = false;
      for (int dy = -TREE_SPACING; dy <= TREE_SPACING && !beaten; ++dy) {
        for (int dx = -TREE_SPACING; dx <= TREE_SPACING; ++dx) {
          std::optional<uint32_t> other = candidateKey(x + dx, y + dy);
          bool before = dy < 0 || (dy == 0 && dx < 0);
          if (other && (*other < *key || (*other == *key && before))) {
            beaten = true;
            break;
          }
        }
      }
      if (beaten) {
        continue;
      }

      // It must stand on flat, solid, unbroken ground that is land, and not on ore or a craggy mountain.
      int worldX = terrain.origin.x + x;
      int worldY = terrain.origin.y + y;
      int height = terrain.heightAt(x, y);
      Sample const &column = terrain.sampleAt(x, y);
      if (terrain.slopeAt(x, y) > 1 || height <= seaLevel || column.mountain >= CRAG_START ||
          isCaveEntrance(worldX, worldY) || oreAt(worldX, worldY).block != BLOCK_AIR) {
        continue;
      }
      BiomeInfo const &info = biomeInfo(column.biome);
      float lineNoise = lineWaver(worldX, worldY);
      Surface surface = surfaceOf(info, column.temperature, patchNoise(worldX, worldY, seed), height, 0, seaLevel,
                                  rockLevelAt(column.mountain, lineNoise), heightInBlocks, lineNoise);
      TreeKind kind = pickTree(info, noise::hash(worldX, worldY, seed + 82));
      if (kind != TreeKind::None && treeGrowsOn(kind, surface.top)) {
        plantTree(kind, blocks, terrain.worldHeight, x, y, height, noise::hash(worldX, worldY, seed + 81) >> 8);
      }
    }
  }
}
