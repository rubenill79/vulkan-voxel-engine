#include "WorldGenerator.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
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

// The continents. Two noises make the continentalness `c` of a place: a very broad one (MASS_FREQUENCY per block: landmasses and seas
// thousands of blocks across, bent by up to MASS_WARP blocks so that they are not blobs) and a finer one for the bays and headlands of the
// coasts, added with a bias (LAND_BIAS, which says how much of the world is land). Under 0 is the sea, over it land, rising inland toward 1.
// COAST_PROFILE says how high the ground is at each c, in blocks from the sea's level (see coastOffset): the deep sea, the slope up to the
// shelf, the shelf, a steep rise at the coast, and the plains rising inland.
constexpr float MASS_FREQUENCY = 0.00009f;
constexpr float MASS_WARP = 900.0f;
constexpr float MASS_GAIN = 3.4f;
constexpr float COAST_GAIN = 0.28f;
constexpr float LAND_BIAS = 0.0f;
// Mountain ranges rise only in the deep inland: from INLAND_START (none) to INLAND_FULL (all of them) of c.
constexpr float INLAND_START = 0.4f;
constexpr float INLAND_FULL = 1.1f;

// The islands. In the parts of the sea that a broad noise (ARCHIPELAGO_FREQUENCY) makes archipelagos, the continentalness is raised by up to
// ISLAND_RAISE where a lumpier noise (ISLAND_LUMP_FREQUENCY) is high: islands some hundreds of blocks to some thousands across, with
// shelves and beaches like the continents'. And small ones: chains along the crests of a ridged noise (ISLAND_FREQUENCY), broken into
// separate islands by a finer one; an island's crest is ISLAND_TOP blocks above the sea, where the noise is over ISLAND_THRESHOLD.
constexpr float ISLAND_FREQUENCY = 0.0011f;
constexpr float ISLAND_SCATTER_FREQUENCY = 0.0045f;
constexpr float ISLAND_THRESHOLD = 0.88f;
constexpr float ISLAND_TOP = 12.0f;
constexpr float ARCHIPELAGO_FREQUENCY = 0.00028f;
constexpr float ISLAND_LUMP_FREQUENCY = 0.0016f;
constexpr float ISLAND_RAISE = 1.2f;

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
constexpr float CLIMATE_FREQUENCY = 0.00045f;
// How much of a cell's climate is its own (heat and moisture, up to half of it either way), on top of the smooth noise at its site.
constexpr float CELL_VARIATION = 0.08f;
constexpr float BIOME_WARP = 60.0f;

// The climates of the cells are mixed where they meet, so that the trees thin out, the ground and its colors change gradually, and
// nothing changes in a step: every cell counts with a weight that falls off with the square of how far it is compared with the nearest
// (exp(-difference / BIOME_BLEND), in cells squared; about 140 blocks from a border of two cells that are a cell apart, to go from a tenth
// to nine tenths of the way over), and fine noise moves the places about by up to BIOME_RAGGEDNESS blocks so that the borders are ragged
// rather than clean lines. (A cell's heat and moisture go from 0 to 1, and Biomes.cpp says which biome each climate is.)
constexpr float BIOME_BLEND = 0.2f;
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

// How warm the sea is: in the open sea by broad zones (SEA_HEAT_FREQUENCY per block: thousands of blocks across, the currents), and near
// the shore (`depth` blocks under the sea's level, up to a few) as warm as the land there.
constexpr float SEA_HEAT_FREQUENCY = 0.00012f;

float seaHeatOf(float x, float y, float landHeat, float depth, uint32_t seed) {
  float open = glm::smoothstep(1.0f, 18.0f, depth);
  if (open <= 0.0f) {
    return landHeat;
  }
  float broad = std::clamp(0.5f + 1.3f * noise::fractal(x * SEA_HEAT_FREQUENCY + 2.2f, y * SEA_HEAT_FREQUENCY - 7.4f, 2, seed + 39), 0.0f, 1.0f);
  return glm::mix(landHeat, broad, open);
}

// Whether the water of a biome is frozen over (a sheet of ice on top).
bool isFrozenWater(Biome biome) {
  return biome == Biome::FrozenOcean || biome == Biome::DeepFrozenOcean || biome == Biome::FrozenRiver || biome == Biome::FrozenLake;
}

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
               CELL_VARIATION * (noise::unit(site.cellX, site.cellY, seed + 16) - 0.5f);
  float moisture = 0.5f + 1.2f * noise::fractal(blocks.x * CLIMATE_FREQUENCY * 1.2f, blocks.y * CLIMATE_FREQUENCY * 1.2f, 2, seed + 11) +
                   CELL_VARIATION * (noise::unit(site.cellX, site.cellY, seed + 17) - 0.5f);
  return {std::clamp(heat, 0.0f, 1.0f), std::clamp(moisture, 0.0f, 1.0f)};
}

// The site and the climate of a biome cell, remembered by each thread for the next places it is asked about: places a block apart have the
// same cells around them, and working out a cell (two noises of several layers) is most of what a place costs. They only depend on the cell
// and the seed, so what is remembered is what would be worked out again.
struct CellMemo {
  uint32_t seed = 0;
  int cellX = 0;
  int cellY = 0;
  bool used = false;
  bool hasClimate = false;
  BiomeSite site{};
  Climate climate{};
};

CellMemo &cellMemo(int cellX, int cellY, uint32_t seed) {
  constexpr std::size_t SLOTS = 128;
  thread_local std::array<CellMemo, SLOTS> memos;
  CellMemo &memo = memos[(static_cast<uint32_t>(cellX) * 73856093u ^ static_cast<uint32_t>(cellY) * 19349663u ^ seed * 2654435761u) % SLOTS];
  if (!memo.used || memo.cellX != cellX || memo.cellY != cellY || memo.seed != seed) {
    memo = CellMemo{seed, cellX, cellY, true, false, biomeSite(cellX, cellY, seed), {}};
  }
  return memo;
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
      sites[index] = cellMemo(baseX + dx, baseY + dy, seed).site;
      glm::vec2 offset = sites[index].position - grid;
      distances[index] = glm::dot(offset, offset);
      nearest = std::min(nearest, distances[index]);
    }
  }
  float heat = 0.0f;
  float moisture = 0.0f;
  float total = 0.0f;
  for (std::size_t index = 0; index < sites.size(); ++index) {
    if ((distances[index] - nearest) / BIOME_BLEND > 6.3f) {
      continue; // (its weight is under exp(-6.3), which is too little to count: no need to work it out)
    }
    float weight = std::exp(-(distances[index] - nearest) / BIOME_BLEND);
    if (weight < 0.002f) {
      continue; // (too far to count, which saves working out its climate)
    }
    CellMemo &memo = cellMemo(sites[index].cellX, sites[index].cellY, seed);
    if (!memo.hasClimate) {
      memo.climate = cellClimate(memo.site, seed);
      memo.hasClimate = true;
    }
    Climate cell = memo.climate;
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

// How much of a place is hot and dry (desert and badlands land), from 0 to 1: smooth in the climate. It is where the table of Biomes.cpp
// has the desert and the badlands (the hot row, arid and dry), and the ground there takes its shape a little before the biome does.
float hotDryOf(Climate const &climate) {
  return glm::smoothstep(0.72f, 0.84f, climate.heat) * (1.0f - glm::smoothstep(0.36f, 0.46f, climate.moisture));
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

// The rivers run along the line where a smooth noise is zero (bent a little so that they wind), the whole length of it, so that they
// reach the sea or a lake at one end and go on until the ground is high at the other (RIVER_FADE_START to RIVER_FADE_END blocks above
// the sea, where the channel fills up). They are narrow and shallow. Their water is at the sea's level, as the sea's, so they are
// channels cut into the ground: RIVER_DEPTH under the sea in the middle, with banks level with the water for a few blocks (the shore,
// of sand or gravel) and then rising at BANK_SLOPE blocks for every block, a valley in the higher ground that reaches out to
// RIVER_REACH_END blocks. The lakes are where another noise is over LAKE_EDGE, in the lowlands (less than LAKE_LOW_START to
// LAKE_LOW_END blocks above the sea), scooped out to LAKE_DEPTH under it.
constexpr float RIVER_FREQUENCY = 0.0012f;
constexpr float RIVER_MIN_RATE = 0.0004f;
constexpr float RIVER_BEND = 36.0f;
constexpr float RIVER_BEND_FREQUENCY = 0.007f;
constexpr float RIVER_MIN_HALF_WIDTH = 2.6f;
constexpr float RIVER_MAX_HALF_WIDTH = 5.5f;
constexpr float RIVER_DEPTH = 1.6f;
constexpr float BANK_SLOPE = 0.3f;
constexpr float BANK_ROUNDING = 4.0f;
constexpr float VALLEY_ROUNDING = 2.0f;
constexpr float SHORE_WIDTH = 5.0f;
constexpr float WANDER_FREQUENCY = 0.035f;
constexpr float EDGE_JITTER = 1.6f;
constexpr float RIVER_FINE_SHARE = 0.3f;
constexpr float STREAM_FREQUENCY = 0.0021f;
constexpr float BANK_LEAN_MIN = 0.5f;
constexpr float BANK_LEAN_MAX = 1.8f;
constexpr float RIVER_FADE_START = 24.0f;
constexpr float RIVER_FADE_END = 56.0f;
constexpr float RIVER_REACH_START = 100.0f;
constexpr float RIVER_REACH_END = 150.0f;
constexpr float LAKE_FREQUENCY = 0.0032f;
constexpr float LAKE_EDGE = 0.31f;
constexpr float LAKE_DEPTH = 6.0f;
constexpr float LAKE_LOW_START = 3.0f;
constexpr float LAKE_LOW_END = 15.0f;

// The smaller of two numbers, with the corner between where they cross rounded off over `k`.
float smoothMin(float a, float b, float k) {
  float h = std::max(k - std::fabs(a - b), 0.0f) / k;
  return std::min(a, b) - h * h * k * 0.25f;
}

// The height of the ground, in blocks from the sea's level, for a continentalness: between the points of the profile, smoothly.
float coastOffset(float c) {
  struct Point {
    float c;
    float offset;
  };
  static constexpr std::array<Point, 8> PROFILE = {{{-0.95f, -21.0f}, {-0.50f, -8.0f}, {-0.20f, -3.0f}, {0.00f, -0.6f}, {0.10f, 2.0f}, {0.50f, 7.0f}, {1.20f, 10.0f}, {2.00f, 12.0f}}};
  if (c <= PROFILE.front().c) {
    return PROFILE.front().offset;
  }
  for (std::size_t i = 1; i < PROFILE.size(); ++i) {
    if (c < PROFILE[i].c) {
      return glm::mix(PROFILE[i - 1].offset, PROFILE[i].offset, glm::smoothstep(PROFILE[i - 1].c, PROFILE[i].c, c));
    }
  }
  return PROFILE.back().offset;
}

// The ground of a place with the rivers and the lakes cut into it, and how much of a channel of each the place is.
struct Waterways {
  float ground;
  float river; // 0 to 1
  float lake;  // 0 to 1
  float shore; // 0 to 1: the bank of a river, where the low ground is sand or gravel
};

// What one kind of channel is like: the noise it follows the zero line of (and how fast that noise changes), how wide and deep it is, and
// the heights above the sea between which it fills up. A river is a broad channel; the streams that run into it are narrow ones.
struct ChannelStyle {
  float frequency;
  uint32_t seedOffset;
  float minHalfWidth;
  float maxHalfWidth;
  float maxDepth;
  float fadeStart;
  float fadeEnd;
  float wander; // how far (in blocks) the fine bends move it
  float maxRate; // the most that its noise changes for a block (measured, for skipping the places that are far from it)
  float bankScale; // how much steeper than the river's its banks are (the valley of a stream is narrow)
};

constexpr ChannelStyle RIVER{RIVER_FREQUENCY, 110, RIVER_MIN_HALF_WIDTH, RIVER_MAX_HALF_WIDTH, RIVER_DEPTH, RIVER_FADE_START, RIVER_FADE_END, 7.0f, 0.0058f, 1.0f};
constexpr ChannelStyle STREAM{STREAM_FREQUENCY, 130, 1.0f, 2.0f, 1.2f, 14.0f, 40.0f, 4.0f, 0.0105f, 2.4f};

// How the channels bend at a place: broadly, and finer (unit noises, which each channel takes as much of as it wants).
struct Bend {
  float broadX;
  float broadY;
  float wanderX;
  float wanderY;
};

// Cut a channel into the ground of a place (what is already cut there stays: the lower ground of the two counts).
//
// Nothing about a channel is even, or it looks like a race track: the line bends broadly and wanders finer, the edge of the water is
// ragged, the width swells into pools and pinches between them (and the depth with it), wide pools have bars of sand in them, one bank is
// steeper than the other, and the shore of sand is broad in some places and none in others.
void carveChannel(Waterways &result, ChannelStyle const &style, Bend const &bend, float warpedX, float warpedY, float ground, float moisture, float sea, uint32_t seed) {
  float elevation = ground - sea;
  float lowland = 1.0f - glm::smoothstep(style.fadeStart, style.fadeEnd, elevation);
  if (lowland <= 0.0f) {
    return;
  }
  uint32_t const base = seed + style.seedOffset;
  auto noiseAt = [&](float x, float y, float frequency, float dx, float dy, uint32_t which) {
    return noise::fractal(x * frequency + dx, y * frequency + dy, 1, base + which);
  };
  // The line bends broadly, and wanders finer.
  float bentX = warpedX + bend.broadX + style.wander * bend.wanderX;
  float bentY = warpedY + bend.broadY + style.wander * bend.wanderY;
  // The noise it follows: a broad one, and a finer one that keeps the loops from being ovals.
  auto field = [&](float px, float py) {
    return noiseAt(px, py, style.frequency, 0.0f, 0.0f, 0) + RIVER_FINE_SHARE * noiseAt(px, py, style.frequency * 2.7f, 5.5f, -3.3f, 5);
  };
  constexpr float STEP = 4.0f;
  float center = field(bentX, bentY);
  // The valley of a channel is not felt further than where its bank is higher than the ground here, so the places whose noise is too far
  // from zero (it changes by style.maxRate at most for a block) are not near enough to look at.
  float reach = std::min(RIVER_REACH_END, style.maxHalfWidth * 1.4f + SHORE_WIDTH + 2.0f +
                                              BANK_ROUNDING + (std::max(elevation, 0.0f) + 0.5f + VALLEY_ROUNDING) / (BANK_SLOPE * style.bankScale * BANK_LEAN_MIN));
  if (std::fabs(center) >= reach * style.maxRate) {
    return;
  }
  float changeX = field(bentX + STEP, bentY) - center;
  float changeY = field(bentX, bentY + STEP) - center;
  float rate = std::max(std::sqrt(changeX * changeX + changeY * changeY) / STEP, RIVER_MIN_RATE);
  // How far from the middle, about, in blocks: the noise there over how fast it changes, and the edge of the water is ragged.
  float distance = std::max(std::fabs(center) / rate + EDGE_JITTER * noiseAt(warpedX, warpedY, 0.09f, 2.2f, -1.7f, 8), 0.0f);
  if (distance >= RIVER_REACH_END) {
    return;
  }
  // How wide: a slow noise, the wetness of the land, and pools and pinches along it.
  float widthNoise = std::clamp(0.5f + 1.2f * noiseAt(bentX, bentY, 0.0025f, 13.0f, 7.0f, 9), 0.0f, 1.0f);
  float wet = 0.65f + 0.35f * glm::smoothstep(0.10f, 0.45f, moisture);
  float pinch = 0.6f + 0.8f * glm::smoothstep(-0.35f, 0.35f, noiseAt(bentX, bentY, 0.012f, 1.0f, 3.0f, 10));
  float halfWidth = glm::mix(style.minHalfWidth, style.maxHalfWidth, widthNoise) * wet * pinch;
  // The channel fades out with the distance and with the height of the ground (which lets it go under the hills, its shape never
  // depending on them), and with how narrow it is, so that it has no edge where it stops.
  float weight = lowland * glm::smoothstep(0.35f, 1.0f, halfWidth) * (1.0f - glm::smoothstep(RIVER_REACH_START, RIVER_REACH_END, distance));
  if (weight <= 0.0f) {
    return;
  }
  // The bed is as deep as the channel is wide allows, deeper in the pools and shallow between them, flat at the bottom and with no
  // slope where it meets the water; and in the wide places bars of sand rise out of the middle.
  float pool = glm::smoothstep(-0.35f, 0.35f, noiseAt(bentX, bentY, 0.02f, 3.0f, 0.0f, 6));
  float depth = std::min(style.maxDepth, halfWidth * 0.6f) * (0.55f + 0.65f * pool);
  float bar = glm::smoothstep(0.30f, 0.55f, noiseAt(bentX, bentY, 0.028f, -8.0f, 2.0f, 7)) * glm::smoothstep(2.6f, 3.6f, halfWidth);
  // The banks start flat at the water and then rise; one is steeper than the other, by a slow noise, and which one is which changes.
  float lean = std::clamp(1.0f + 1.1f * (center < 0.0f ? -1.0f : 1.0f) * noiseAt(bentX, bentY, 0.004f, 5.0f, 5.0f, 11), BANK_LEAN_MIN, BANK_LEAN_MAX);
  float across = distance / halfWidth;
  float cut;
  if (across < 1.0f) {
    float rim = 1.0f - across * across;
    cut = sea - 0.5f - depth + depth * (1.0f - rim * rim) + bar * (depth + 0.9f) * rim;
  } else {
    float away = distance - halfWidth;
    cut = sea - 0.5f + BANK_SLOPE * style.bankScale * lean * away * away / (away + BANK_ROUNDING);
  }
  result.ground = result.ground - weight * (result.ground - smoothMin(result.ground, cut, VALLEY_ROUNDING));
  // (Not where the sea is deep: there the river is just the sea.)
  float river = (1.0f - glm::smoothstep(halfWidth * 0.9f, halfWidth * 1.15f + 0.5f, distance)) * glm::smoothstep(-3.0f, -1.0f, elevation);
  // The shore: sand or gravel, broad in some places and none at all in others.
  float shoreEdge = halfWidth + 0.5f + SHORE_WIDTH * glm::smoothstep(-0.2f, 0.5f, noiseAt(bentX, bentY, 0.04f, 1.0f, -6.0f, 12));
  float shore = weight * (1.0f - glm::smoothstep(shoreEdge - 1.0f, shoreEdge + 1.0f, distance));
  result.river = std::max(result.river, river);
  result.shore = std::max(result.shore, shore);
}

Waterways carveWaterways(float warpedX, float warpedY, float ground, float moisture, float sea, uint32_t seed) {
  Waterways result{ground, 0.0f, 0.0f, 0.0f};
  float const elevation = ground - sea;

  // The river, and the streams that run into it.
  if (elevation < std::max(RIVER.fadeEnd, STREAM.fadeEnd)) {
    Bend const bend{RIVER_BEND * noise::fractal(warpedX * RIVER_BEND_FREQUENCY, warpedY * RIVER_BEND_FREQUENCY, 1, seed + 101),
                    RIVER_BEND * noise::fractal(warpedX * RIVER_BEND_FREQUENCY + 9.1f, warpedY * RIVER_BEND_FREQUENCY - 4.7f, 1, seed + 102),
                    noise::fractal(warpedX * WANDER_FREQUENCY + 4.4f, warpedY * WANDER_FREQUENCY + 1.3f, 1, seed + 103),
                    noise::fractal(warpedX * WANDER_FREQUENCY - 2.9f, warpedY * WANDER_FREQUENCY + 6.1f, 1, seed + 104)};
    carveChannel(result, RIVER, bend, warpedX, warpedY, ground, moisture, sea, seed);
    carveChannel(result, STREAM, bend, warpedX, warpedY, ground, moisture, sea, seed);
  }

  // A lake: a basin scooped out of low ground.
  float low = 1.0f - glm::smoothstep(sea + LAKE_LOW_START, sea + LAKE_LOW_END, result.ground);
  float basin = low > 0.0f ? glm::smoothstep(LAKE_EDGE, LAKE_EDGE + 0.14f, noise::fractal(warpedX * LAKE_FREQUENCY + 71.0f, warpedY * LAKE_FREQUENCY - 33.0f, 2, seed + 105)) : 0.0f;
  float scoop = basin * low;
  if (scoop > 0.0f) {
    float target = sea + 1.0f - scoop * (LAKE_DEPTH + 1.0f);
    float weight = glm::smoothstep(0.0f, 0.12f, scoop);
    result.ground -= weight * std::max(result.ground - target, 0.0f);
    // (Not in the open sea: a lake is where the land is, or was a little way from the sea.)
    result.lake = glm::smoothstep(0.05f, 0.14f, scoop) * glm::smoothstep(-3.0f, -1.0f, ground - sea); // (the water starts at about 0.14)
  }
  return result;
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

// The samples of the block columns of a world, by column of chunks.
//
// A column of chunks is generated with a margin of samples around it (see Terrain), which is mostly the edge of the columns next to it:
// as they are all generated, each sample would be worked out nearly three times. They are made once here instead, a tile (the samples of
// the CHUNK_SIZE x CHUNK_SIZE block columns of one column of chunks) by whichever thread claims it first (the others that need it wait for
// it, after making what else they can), and kept while there are not too many, the longest unused first to go. A sample is the same
// wherever it is worked out, so what is generated does not depend on any of this.
class WorldGenerator::SampleCache {
public:
  struct Tile {
    static constexpr int EMPTY = 0;
    static constexpr int MAKING = 1;
    static constexpr int MADE = 2;
    std::atomic<int> state{EMPTY};
    std::array<Sample, CHUNK_SIZE * CHUNK_SIZE> samples;
    uint64_t lastUsed = 0; // (under the cache's mutex)

    // Take the making of the tile, if nobody has: then the caller has to make it and say so with finish() (or give it back with release()).
    bool claim() {
      int expected = EMPTY;
      return state.compare_exchange_strong(expected, MAKING);
    }
    void finish() {
      state.store(MADE);
      state.notify_all();
    }
    // Give a claim back (the making failed): whoever waits for the tile makes it.
    void release() {
      state.store(EMPTY);
      state.notify_all();
    }
    // Wait for the tile to be made by someone else; if it is given back, make it here.
    template <typename Make> void waitUntilMade(Make &&make) {
      for (int now = state.load(); now != MADE; now = state.load()) {
        if (now == EMPTY && claim()) {
          make(*this);
          return;
        }
        state.wait(now);
      }
    }
  };

  // The tile of a column of chunks, empty if it has not been made (see Tile::made).
  std::shared_ptr<Tile> tile(glm::ivec2 column) {
    std::lock_guard lock(mutex);
    std::shared_ptr<Tile> &slot = tiles[column];
    if (!slot) {
      slot = std::make_shared<Tile>();
    }
    slot->lastUsed = ++clock;
    std::shared_ptr<Tile> found = slot;
    if (tiles.size() > MAX_TILES) {
      trim();
    }
    return found;
  }

private:
  // The most tiles kept (about 10 KB each): a ring of columns around the camera that is being generated needs the tiles of the ring
  // before it, which is some hundreds of columns ago.
  static constexpr std::size_t MAX_TILES = 4096;
  static constexpr std::size_t KEEP_TILES = 3072;

  struct ColumnHash {
    std::size_t operator()(glm::ivec2 const &column) const {
      return static_cast<std::size_t>(static_cast<uint32_t>(column.x)) * 73856093u ^ static_cast<std::size_t>(static_cast<uint32_t>(column.y)) * 19349663u;
    }
  };

  // Let go of the tiles that were used least recently, down to KEEP_TILES (what is using one keeps it alive).
  void trim() {
    std::vector<uint64_t> stamps;
    stamps.reserve(tiles.size());
    for (auto const &entry : tiles) {
      stamps.push_back(entry.second->lastUsed);
    }
    std::nth_element(stamps.begin(), stamps.begin() + static_cast<std::ptrdiff_t>(stamps.size() - KEEP_TILES), stamps.end());
    uint64_t const oldestKept = stamps[stamps.size() - KEEP_TILES];
    for (auto it = tiles.begin(); it != tiles.end();) {
      it = it->second->lastUsed < oldestKept ? tiles.erase(it) : std::next(it);
    }
  }

  std::mutex mutex;
  std::unordered_map<glm::ivec2, std::shared_ptr<Tile>, ColumnHash> tiles;
  uint64_t clock = 0;
};

// The samples and ground heights of a chunk column and a margin around it (in block columns, x and y from
// -MARGIN to CHUNK_SIZE + MARGIN - 1 relative to the column's first block), computed once.
struct WorldGenerator::Terrain {
  glm::ivec2 origin; // the world position of the column's first block
  int worldHeight;
  std::array<Sample, EXTENT * EXTENT> samples;
  std::array<int, EXTENT * EXTENT> heights; // in whole blocks, at least 1 and at most worldHeight

  Terrain(WorldGenerator const &generator, glm::ivec2 column, int worldHeight)
      : origin(column * CHUNK_SIZE), worldHeight(worldHeight) {
    // The margin is less than a column wide, so the square reaches into the eight columns around this one and no further.
    static_assert(MARGIN <= CHUNK_SIZE);
    // This column's own tile first, then the ones around it. Whatever nobody has made yet is made here, and only then is what others are
    // making waited for, so that threads that work on neighbouring columns share the work rather than wait for each other.
    static constexpr glm::ivec2 AROUND[9] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
    std::array<std::shared_ptr<SampleCache::Tile>, 9> tiles;
    for (std::size_t i = 0; i < 9; ++i) {
      tiles[i] = generator.sampleCache->tile(column + AROUND[i]);
    }
    // (If making one fails, the claim is given back so that a thread waiting for it does not wait for ever.)
    auto make = [&generator](SampleCache::Tile &tile, glm::ivec2 columnOfTile) {
      try {
        glm::ivec2 const first = columnOfTile * CHUNK_SIZE;
        for (int y = 0; y < CHUNK_SIZE; ++y) {
          for (int x = 0; x < CHUNK_SIZE; ++x) {
            tile.samples[static_cast<std::size_t>(y * CHUNK_SIZE + x)] = generator.sample(first.x + x, first.y + y);
          }
        }
      } catch (...) {
        tile.release();
        throw;
      }
      tile.finish();
    };
    for (std::size_t i = 0; i < 9; ++i) {
      if (tiles[i]->claim()) {
        make(*tiles[i], column + AROUND[i]);
      }
    }
    for (std::size_t i = 0; i < 9; ++i) {
      tiles[i]->waitUntilMade([&](SampleCache::Tile &tile) { make(tile, column + AROUND[i]); });
    }
    for (std::size_t i = 0; i < 9; ++i) {
      SampleCache::Tile const &tile = *tiles[i];
      int const dx = AROUND[i].x;
      int const dy = AROUND[i].y;
      // The part of the square that lies in that column (x and y relative to this column's first block).
      for (int y = std::max(-MARGIN, dy * CHUNK_SIZE); y < std::min(CHUNK_SIZE + MARGIN, (dy + 1) * CHUNK_SIZE); ++y) {
        for (int x = std::max(-MARGIN, dx * CHUNK_SIZE); x < std::min(CHUNK_SIZE + MARGIN, (dx + 1) * CHUNK_SIZE); ++x) {
          Sample const &found = tile.samples[static_cast<std::size_t>((y - dy * CHUNK_SIZE) * CHUNK_SIZE + (x - dx * CHUNK_SIZE))];
          samples[index(x, y)] = found;
          heights[index(x, y)] = std::clamp(static_cast<int>(std::lround(found.height)), 1, worldHeight);
        }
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
    : sampleCache(std::make_shared<SampleCache>()), seed(seed), heightInBlocks(heightInBlocks),
      seaLevel(std::clamp(static_cast<int>(std::lround(SEA_LEVEL_FRACTION *
                                                       static_cast<float>(std::min(heightInBlocks, BASE_HEIGHT)))),
                          1, heightInBlocks - 1)) {}

// The ground's height before the climate shapes it (dunes, mesas, swamps): the sea, the coasts and the ranges. `hillsScale` is how much
// of the hills there is, and `mountain` is told the mountain value.
float WorldGenerator::baseGround(float fx, float fy, float hillsScale, float &mountain, float &warpedX, float &warpedY) const {
  // Bend the coordinates a little, so coastlines and ridges wind instead of following the noise grid.
  warpedX = fx + 70.0f * noise::fractal(fx * 0.004f, fy * 0.004f, 2, seed + 1);
  warpedY = fy + 70.0f * noise::fractal(fx * 0.004f + 31.4f, fy * 0.004f - 17.2f, 2, seed + 2);

  // The continents: a very broad noise (bent a great deal), and the finer one of the coasts.
  float massX = warpedX + MASS_WARP * noise::fractal(fx * 0.00025f + 3.7f, fy * 0.00025f, 2, seed + 36);
  float massY = warpedY + MASS_WARP * noise::fractal(fx * 0.00025f, fy * 0.00025f - 5.1f, 2, seed + 37);
  float mass = noise::fractal(massX * MASS_FREQUENCY, massY * MASS_FREQUENCY, 4, seed + 3);
  float coast = noise::fractal(warpedX * 0.0022f, warpedY * 0.0022f, 3, seed + 32);
  float c = MASS_GAIN * mass + COAST_GAIN * coast + LAND_BIAS;

  // Islands rise out of the sea (not out of the land), in archipelagos: lumps of land, and chains of small ones.
  float archipelago = 0.0f;
  if (c < 0.5f) {
    archipelago = glm::smoothstep(0.08f, 0.45f, noise::fractal(warpedX * ARCHIPELAGO_FREQUENCY + 8.8f, warpedY * ARCHIPELAGO_FREQUENCY - 2.4f, 2, seed + 35));
    if (archipelago > 0.0f) {
      float lump = glm::smoothstep(0.12f, 0.50f, noise::fractal(warpedX * ISLAND_LUMP_FREQUENCY - 1.9f, warpedY * ISLAND_LUMP_FREQUENCY + 6.6f, 3, seed + 38));
      c += ISLAND_RAISE * archipelago * lump * (1.0f - glm::smoothstep(-0.1f, 0.5f, c));
    }
  }
  float offset = coastOffset(c);
  float oceanic = 1.0f - glm::smoothstep(-0.05f, 0.15f, c);
  if (oceanic > 0.0f) {
    if (archipelago > 0.0f) {
      float ridge = noise::ridged(warpedX * ISLAND_FREQUENCY, warpedY * ISLAND_FREQUENCY, 3, seed + 33);
      float scatter = noise::fractal(warpedX * ISLAND_SCATTER_FREQUENCY, warpedY * ISLAND_SCATTER_FREQUENCY, 2, seed + 34);
      float isle = glm::smoothstep(ISLAND_THRESHOLD - 0.14f, ISLAND_THRESHOLD + 0.10f, ridge + 0.5f * scatter) * archipelago * oceanic;
      // (The island's slopes come out of the deep sea to its crest.)
      float isleHeight = glm::mix(-22.0f, ISLAND_TOP, isle);
      offset = -smoothMin(-offset, -isleHeight, 3.0f);
    }
  }

  float hills = noise::fractal(warpedX * 0.010f, warpedY * 0.010f, 4, seed + 4);
  float ranges = noise::ridged(warpedX * 0.005f, warpedY * 0.005f, 4, seed + 5);
  float detail = noise::fractal(warpedX * 0.05f, warpedY * 0.05f, 2, seed + 6);

  // Mountain ranges only rise well inland, where the continent is high.
  float inland = glm::smoothstep(INLAND_START, INLAND_FULL, c);
  mountain = inland * ranges;
  float const base = static_cast<float>(std::min(heightInBlocks, BASE_HEIGHT));
  float const sea = static_cast<float>(seaLevel);
  // (The hills are gentler on the sea floor, and flat at the coast, so that the coast is where the continent puts it and not a scatter of
  // lagoons and islets.)
  float hillFade = 0.15f + 0.85f * glm::smoothstep(0.0f, 8.0f, offset);
  float ground = sea + offset + 0.07f * base * hills * hillsScale * hillFade + 0.28f * base * mountain + 0.015f * base * detail * hillFade;
  ground = std::clamp(ground, 2.0f, base - 1.0f);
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
  float warm = glm::smoothstep(0.58f, 0.70f, climate.heat);
  float jungle = warm * glm::smoothstep(0.62f, 0.74f, climate.moisture);
  float savanna = warm * (1.0f - glm::smoothstep(0.42f, 0.58f, climate.moisture)) * (1.0f - hotDry);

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
  float swamp = glm::smoothstep(0.66f, 0.78f, climate.moisture) * glm::smoothstep(0.54f, 0.62f, climate.heat) *
                (1.0f - glm::smoothstep(0.70f, 0.78f, climate.heat)) * (1.0f - glm::smoothstep(sea + 2.0f, sea + 9.0f, ground));
  if (swamp > 0.0f) {
    ground = glm::mix(ground, sea + 0.6f + 2.2f * noise::fractal(fx * 0.05f, fy * 0.05f, 2, seed + 9), swamp * 0.85f);
  }

  // The rivers and the lakes are cut into the ground last.
  Waterways waters = carveWaterways(warpedX, warpedY, ground, climate.moisture, sea, seed);
  ground = waters.ground;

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
  coast = coast || waters.shore > 0.5f;
  // (In the sea the biome follows the sea's own heat.)
  float biomeHeat = rounded < seaLevel ? seaHeatOf(fx, fy, climate.heat, static_cast<float>(seaLevel - rounded), seed) : climate.heat;
  Biome biome = chooseBiome(biomeHeat, climate.moisture, variant, mountain, rounded, seaLevel, seaLevel + BEACH_HEIGHT, coast, swamp,
                            waters.river, waters.lake);
  // Trees grow in glades and thickets: the biome's chance is made greater and smaller from place to place.
  float thickets = std::clamp(1.0f + 1.6f * noise::fractal(fx * 0.025f, fy * 0.025f, 2, seed + 21), 0.15f, 2.2f);
  return {ground,        mountain,      std::clamp(temperature, 0.0f, 1.0f), climate.heat,
          climate.moisture, variant, biome, biomeInfo(biome).treeChance * thickets, waters.river, waters.lake};
}

WorldGenerator::ColumnDescription WorldGenerator::describe(int x, int y) const {
  Sample found = sample(x, y);
  return {found.height, found.mountain, found.temperature, found.heat, found.moisture, found.variant, found.biome, found.river, found.lake};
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
    if (isFrozenWater(column.biome)) {
      return {sea, farColor(ICE) * 1.1f, false};
    }
    float depth = std::clamp((sea - column.height) / (sea * 0.5f), 0.0f, 1.0f);
    // The color of the water there, as it looks from far away (lighter than the tile, with the sky mirrored in it), and darker where it is deep.
    Climate climate = biomeClimate(static_cast<float>(x), static_cast<float>(y), seed, 0.0f);
    glm::vec3 water = waterColorOf(seaHeatOf(static_cast<float>(x), static_cast<float>(y), climate.heat, sea - column.height, seed), climate.moisture);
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
  // For each column (x + CHUNK_SIZE * y): below `solidBelow` it is all stone and from `airFrom` up it is all air; in between, the noise decides.
  std::array<int, CHUNK_SIZE * CHUNK_SIZE> solidBelow;
  std::array<int, CHUNK_SIZE * CHUNK_SIZE> airFrom;
  std::array<float, CHUNK_SIZE * CHUNK_SIZE> amplitudes;
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = terrain.heightAt(x, y);
      float amplitude = 0.0f;
      if (height > seaLevel + CRAG_MIN_ABOVE_SEA) {
        amplitude = CRAG_AMPLITUDE * glm::smoothstep(CRAG_START, CRAG_FULL, terrain.sampleAt(x, y).mountain);
      }
      auto const column = static_cast<std::size_t>(x + CHUNK_SIZE * y);
      solidBelow[column] = height;
      airFrom[column] = height;
      if (amplitude > 0.0f) {
        craggy = true;
        solidBelow[column] = std::max(0, height - CRAG_REACH);
        airFrom[column] = std::min(terrain.worldHeight, height + CRAG_REACH);
      }
      amplitudes[column] = amplitude;
    }
  }
  // A layer of the column at a time (its blocks are next to each other, x fastest, then y).
  for (int z = 0; z < terrain.worldHeight; ++z) {
    BlockId const open = z < seaLevel ? WATER : BLOCK_AIR;
    BlockId *layer = blocks.data() + blockIndex(0, 0, z);
    for (int y = 0; y < CHUNK_SIZE; ++y) {
      for (int x = 0; x < CHUNK_SIZE; ++x) {
        auto const column = static_cast<std::size_t>(x + CHUNK_SIZE * y);
        bool solid = z < solidBelow[column];
        if (!solid && z < airFrom[column]) {
          float worldX = static_cast<float>(terrain.origin.x + x);
          float worldY = static_cast<float>(terrain.origin.y + y);
          float density = static_cast<float>(terrain.heightAt(x, y) - z) - 0.5f +
                          amplitudes[column] * noise::gradient(worldX * CRAG_FREQUENCY, worldY * CRAG_FREQUENCY,
                                                               static_cast<float>(z) * CRAG_FREQUENCY_Z, seed + 20);
          solid = density > 0.0f;
        }
        layer[column] = solid ? STONE : open;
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
  // A cell between the nodes is blended from its eight corners, so the noise in it is never outside what the corners have: where no tunnel or
  // cavern can be in the corners' range (with a little to spare for the rounding), nothing is cut there, and the cell is not looked at block by
  // block. Nearly all of them are like that.
  constexpr int CELLS_ACROSS = CHUNK_SIZE / CAVE_CELL;
  auto const cellLevels = static_cast<std::size_t>(levels - 1);
  std::vector<uint8_t> mayCarve(static_cast<std::size_t>(CELLS_ACROSS) * CELLS_ACROSS * cellLevels);
  {
    constexpr float SPARE = 1.0e-4f;
    auto const nearestToZero = [](float low, float high) { return low <= 0.0f && high >= 0.0f ? 0.0f : std::min(low * low, high * high); };
    for (int k = 0; k < levels - 1; ++k) {
      for (int j = 0; j < CELLS_ACROSS; ++j) {
        for (int i = 0; i < CELLS_ACROSS; ++i) {
          float aLow = std::numeric_limits<float>::max(), aHigh = std::numeric_limits<float>::lowest();
          float bLow = aLow, bHigh = aHigh, cavernLow = aLow;
          for (int corner = 0; corner < 8; ++corner) {
            std::size_t const index = nodeIndex(i + (corner & 1), j + ((corner >> 1) & 1), k + ((corner >> 2) & 1));
            aLow = std::min(aLow, tunnelA[index]);
            aHigh = std::max(aHigh, tunnelA[index]);
            bLow = std::min(bLow, tunnelB[index]);
            bHigh = std::max(bHigh, tunnelB[index]);
            cavernLow = std::min(cavernLow, cavern[index]);
          }
          bool const tunnel = nearestToZero(aLow, aHigh) + nearestToZero(bLow, bHigh) < TUNNEL_WIDTH * TUNNEL_WIDTH + SPARE;
          bool const hollow = cavernLow < CAVERN_THRESHOLD + SPARE;
          mayCarve[(static_cast<std::size_t>(k) * CELLS_ACROSS + static_cast<std::size_t>(j)) * CELLS_ACROSS + static_cast<std::size_t>(i)] =
              (tunnel || hollow) ? 1 : 0;
        }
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
        if (!mayCarve[(static_cast<std::size_t>(z / CAVE_CELL) * CELLS_ACROSS + static_cast<std::size_t>(y / CAVE_CELL)) * CELLS_ACROSS +
                      static_cast<std::size_t>(x / CAVE_CELL)]) {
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
      } else if (isFrozenWater(column.biome) && seaLevel >= 1) {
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
