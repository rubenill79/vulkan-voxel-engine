#include "WorldGenerator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Blocks.hpp"
#include "Noise.hpp"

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

// Ground this close to the sea is beach (and the sea floor is sand), and a slope this steep between
// neighbouring columns is a cliff of bare stone.
constexpr int BEACH_HEIGHT = 1;
constexpr int CLIFF_SLOPE = 3;

// Biomes are the cells of a jittered grid, BIOME_CELL blocks across, and each cell has a climate of its own (the
// smooth climate noise where the cell's centre is, nudged a little): so a biome can't be much smaller than a cell,
// which thresholds on smooth noise can't promise. The borders are bent by up to BIOME_WARP blocks so that they wind
// instead of running straight.
constexpr float BIOME_CELL = 224.0f;
constexpr float BIOME_WARP = 36.0f;

// Near a border the climates of the two cells are mixed over BIOME_TRANSITION blocks on either side of it, so that
// the trees thin out and the ground changes gradually, and fine noise moves the border itself about by up to
// BIOME_RAGGEDNESS blocks so that it is ragged rather than a clean line. DESERT_SPECKLE scatters sand and grass over
// the stretch where one turns into the other.
constexpr float BIOME_TRANSITION = 50.0f;
constexpr float BIOME_RAGGEDNESS = 24.0f;
constexpr float DESERT_SPECKLE = 0.10f;

// A cell's heat and moisture go from 0 to 1, and these are where its biome changes: hot and dry is desert, wet is
// forest, and in a cold cell the trees are conifers.
constexpr float COLD_TEMPERATURE = 0.30f;
constexpr float HOT_TEMPERATURE = 0.68f;
constexpr float DRY_MOISTURE = 0.45f;
constexpr float WET_MOISTURE = 0.60f;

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

// Trees: leaves reach TREE_REACH blocks from the trunk, and no two trees are closer than TREE_SPACING + 1.
// A chunk column is generated together with a margin around it, enough to know about every tree that reaches
// into it and to decide which of them win their neighbourhoods.
constexpr int TREE_REACH = 2;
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
  float heat = 0.5f + 1.2f * noise::fractal(blocks.x * 0.0017f, blocks.y * 0.0017f, 2, seed + 10) +
               0.3f * (noise::unit(site.cellX, site.cellY, seed + 16) - 0.5f);
  float moisture = 0.5f + 1.2f * noise::fractal(blocks.x * 0.0021f, blocks.y * 0.0021f, 2, seed + 11) +
                   0.3f * (noise::unit(site.cellX, site.cellY, seed + 17) - 0.5f);
  return {std::clamp(heat, 0.0f, 1.0f), std::clamp(moisture, 0.0f, 1.0f)};
}

// The climate at a position: that of the biome cell it lies in, mixed with the neighbouring cell's near the border.
Climate biomeClimate(float x, float y, uint32_t seed) {
  // Bend the borders, so that they wind instead of running straight.
  float bentX = x + BIOME_WARP * noise::fractal(x * 0.005f, y * 0.005f, 2, seed + 12);
  float bentY = y + BIOME_WARP * noise::fractal(x * 0.005f + 17.3f, y * 0.005f - 9.1f, 2, seed + 13);
  glm::vec2 grid(bentX / BIOME_CELL, bentY / BIOME_CELL);
  int baseX = static_cast<int>(std::floor(grid.x));
  int baseY = static_cast<int>(std::floor(grid.y));

  // Every cell has a site somewhere in its middle, and a position belongs to the cell with the nearest site. The
  // second nearest is the neighbour across the closest border.
  BiomeSite first{};
  BiomeSite second{};
  float firstDistance = std::numeric_limits<float>::max(); // squared, in cells
  float secondDistance = std::numeric_limits<float>::max();
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      BiomeSite candidate = biomeSite(baseX + dx, baseY + dy, seed);
      glm::vec2 offset = candidate.position - grid;
      float distance = glm::dot(offset, offset);
      if (distance < firstDistance) {
        second = first;
        secondDistance = firstDistance;
        first = candidate;
        firstDistance = distance;
      } else if (distance < secondDistance) {
        second = candidate;
        secondDistance = distance;
      }
    }
  }
  Climate climate = cellClimate(first, seed);

  // How far the border is, in blocks: the distance to the line halfway between the two sites.
  float separation = glm::distance(first.position, second.position);
  float border = (secondDistance - firstDistance) / (2.0f * separation) * BIOME_CELL;
  if (border >= BIOME_TRANSITION + BIOME_RAGGEDNESS) {
    return climate;
  }

  // Fine noise moves the border about. Seen from the other cell the border is on the other side, so the move is
  // reversed there, which keeps the two views the same.
  bool firstLower = first.cellX != second.cellX ? first.cellX < second.cellX : first.cellY < second.cellY;
  float displacement = BIOME_RAGGEDNESS * noise::fractal(x * 0.05f, y * 0.05f, 2, seed + 18);
  float shifted = border + (firstLower ? displacement : -displacement);
  float weight = glm::smoothstep(-BIOME_TRANSITION, BIOME_TRANSITION, shifted);
  Climate other = cellClimate(second, seed);
  return {glm::mix(other.heat, climate.heat, weight), glm::mix(other.moisture, climate.moisture, weight)};
}

// Fine noise that scatters patches where one ground turns into another.
float speckle(int x, int y, uint32_t seed) {
  return noise::gradient(static_cast<float>(x) * 0.15f, static_cast<float>(y) * 0.15f, seed + 19);
}

// How cold a climate is, from 0 to 1: at 1 the trees are all conifers.
float coldness(float heat) {
  return 1.0f - glm::smoothstep(COLD_TEMPERATURE - 0.08f, COLD_TEMPERATURE + 0.08f, heat);
}

// The surface of the ground where it is `height` blocks high on a slope of `slope`, in a place with this climate.
Surface surfaceFor(float temperature, float heat, float moisture, float patchiness, int height, int slope,
                   int seaLevel, int rockLevel, int worldHeight, float lineNoise) {
  if (height <= seaLevel + BEACH_HEIGHT) {
    return {SAND, SAND, 4};
  }
  float altitude =
      std::clamp(static_cast<float>(height - seaLevel) / static_cast<float>(std::max(1, worldHeight - seaLevel)), 0.0f,
                 1.0f);
  bool freezing = altitude > SNOW_LINE_BASE + SNOW_LINE_WARMTH * temperature + SNOW_LINE_WAVER * lineNoise;
  if (slope >= CLIFF_SLOPE || height >= rockLevel) {
    return Surface{STONE, STONE, 1, freezing};
  }
  if (freezing) {
    return {GRASS, DIRT, 3, true};
  }
  // Hot and dry is desert, and where it is about to become one, sand and grass are scattered about.
  float dryness = std::min(heat - HOT_TEMPERATURE, DRY_MOISTURE - moisture);
  if (dryness + DESERT_SPECKLE * patchiness > 0.0f) {
    return {SAND, SAND, 5};
  }
  return {GRASS, DIRT, 3};
}

// How likely a block column is to be where a tree is planted, in a place with this climate: the odd tree on the
// plains, dense in the forest, sparse conifers in the cold, none in the desert, changing smoothly in between.
float treeChance(float heat, float moisture) {
  float forest = glm::smoothstep(WET_MOISTURE - 0.08f, WET_MOISTURE + 0.08f, moisture);
  float chance = glm::mix(0.0025f, 0.045f, forest);
  chance = glm::mix(chance, 0.006f, coldness(heat));
  float desert = glm::smoothstep(0.0f, 0.12f, std::min(heat - HOT_TEMPERATURE, DRY_MOISTURE - moisture));
  return chance * (1.0f - desert);
}

// Put a block of a tree in the column of blocks, if it is inside it and there is room. Leaves only fill air, and
// logs also replace leaves, so the outcome doesn't depend on the order the trees are drawn in.
void putTreeBlock(std::vector<BlockId> &blocks, int worldHeight, int x, int y, int z, BlockId id) {
  if (x < 0 || x >= CHUNK_SIZE || y < 0 || y >= CHUNK_SIZE || z < 0 || z >= worldHeight) {
    return;
  }
  BlockId &block = blocks[blockIndex(x, y, z)];
  if (block == BLOCK_AIR || (id == LOG && block == LEAVES)) {
    block = id;
  }
}

// A round-topped tree: a trunk of four to six logs with a rounded crown of leaves.
void plantOak(std::vector<BlockId> &blocks, int worldHeight, int x, int y, int ground, uint32_t variation) {
  int top = ground + 3 + static_cast<int>(variation % 3);
  if (top + 3 > worldHeight) {
    return;
  }
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      bool corner = std::abs(dx) == 2 && std::abs(dy) == 2;
      if (!corner) {
        putTreeBlock(blocks, worldHeight, x + dx, y + dy, top - 1, LEAVES);
        putTreeBlock(blocks, worldHeight, x + dx, y + dy, top, LEAVES);
      }
      if (std::abs(dx) <= 1 && std::abs(dy) <= 1) {
        putTreeBlock(blocks, worldHeight, x + dx, y + dy, top + 1, LEAVES);
      }
      if (std::abs(dx) + std::abs(dy) <= 1) {
        putTreeBlock(blocks, worldHeight, x + dx, y + dy, top + 2, LEAVES);
      }
    }
  }
  for (int z = ground; z <= top; ++z) {
    putTreeBlock(blocks, worldHeight, x, y, z, LOG);
  }
}

// A conifer: a taller trunk with a cone of leaves that widens downwards.
void plantSpruce(std::vector<BlockId> &blocks, int worldHeight, int x, int y, int ground, uint32_t variation) {
  int trunk = 5 + static_cast<int>(variation % 3);
  int top = ground + trunk - 1;
  if (top + 2 > worldHeight) {
    return;
  }
  for (int layer = 0; layer <= trunk - 2; ++layer) {
    int radius = std::min(2, (layer + 1) / 2);
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (std::abs(dx) + std::abs(dy) <= radius) {
          putTreeBlock(blocks, worldHeight, x + dx, y + dy, top + 1 - layer, LEAVES);
        }
      }
    }
  }
  for (int z = ground; z <= top; ++z) {
    putTreeBlock(blocks, worldHeight, x, y, z, LOG);
  }
}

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

WorldGenerator::Sample WorldGenerator::sample(int x, int y) const {
  float fx = static_cast<float>(x);
  float fy = static_cast<float>(y);

  // Bend the coordinates a little, so coastlines and ridges wind instead of following the noise grid.
  float warpedX = fx + 70.0f * noise::fractal(fx * 0.004f, fy * 0.004f, 2, seed + 1);
  float warpedY = fy + 70.0f * noise::fractal(fx * 0.004f + 31.4f, fy * 0.004f - 17.2f, 2, seed + 2);

  float continent = noise::fractal(warpedX * 0.0022f, warpedY * 0.0022f, 4, seed + 3); // broad land and sea
  float hills = noise::fractal(warpedX * 0.010f, warpedY * 0.010f, 4, seed + 4);
  float ranges = noise::ridged(warpedX * 0.005f, warpedY * 0.005f, 4, seed + 5);
  float detail = noise::fractal(warpedX * 0.05f, warpedY * 0.05f, 2, seed + 6);

  // Mountain ranges only rise well inland, where the continent noise is high.
  float inland = glm::smoothstep(0.0f, 0.5f, continent);
  float mountain = inland * ranges;
  float height = 0.46f + 0.30f * continent + 0.07f * hills + 0.28f * mountain + 0.015f * detail;
  float ground = 1.0f + std::clamp(height, 0.0f, 1.0f) * static_cast<float>(std::min(heightInBlocks, BASE_HEIGHT) - 2);
  // The ranges rise beyond the base height, into the room a taller world has: the crests of the highest reach nearly to the top.
  float room = static_cast<float>(std::max(0, heightInBlocks - BASE_HEIGHT));
  ground += room * std::pow(glm::smoothstep(MOUNTAIN_LIFT_START, 1.0f, mountain), MOUNTAIN_LIFT_SHARPNESS);

  float temperature = 0.5f + 1.2f * noise::fractal(fx * 0.0017f, fy * 0.0017f, 2, seed + 10);
  Climate climate = biomeClimate(fx, fy, seed);
  return {ground, mountain, std::clamp(temperature, 0.0f, 1.0f), climate.heat, climate.moisture};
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

glm::vec3 farColor(BlockId block) {
  switch (block) {
  case SAND:
    return toLinear({0.86f, 0.79f, 0.56f});
  case SNOW:
    return toLinear({0.93f, 0.95f, 0.99f});
  case STONE:
    return toLinear({0.50f, 0.50f, 0.53f});
  case DIRT:
    return toLinear({0.45f, 0.30f, 0.18f});
  default:
    return toLinear({0.30f, 0.62f, 0.22f}); // grass
  }
}

} // namespace

FarTerrainSample WorldGenerator::sampleFar(int x, int y) const {
  Sample column = sample(x, y);
  float sea = static_cast<float>(seaLevel);

  if (static_cast<int>(std::lround(column.height)) < seaLevel) {
    // The sea (where the chunks have water: their ground is at the rounded height): its surface, darker where the water is deep.
    float depth = std::clamp((sea - column.height) / (sea * 0.5f), 0.0f, 1.0f);
    // (The top of the water in the chunks is not a whole block tall.)
    return {sea - (1.0f - WATER_SURFACE_HEIGHT), glm::mix(toLinear({0.14f, 0.40f, 0.66f}), toLinear({0.05f, 0.19f, 0.42f}), depth), true};
  }

  float lineNoise = lineWaver(x, y);
  int rockLevel = rockLevelAt(column.mountain, lineNoise);
  int height = std::clamp(static_cast<int>(std::lround(column.height)), 1, heightInBlocks);
  // Steep mountain sides are bare rock (their slope isn't known from one sample, but the ranges are what make it).
  int slope = column.mountain > 0.55f ? CLIFF_SLOPE : 0;
  Surface surface = surfaceFor(column.temperature, column.heat, column.moisture, 0.0f, height, slope, seaLevel,
                               rockLevel, heightInBlocks, lineNoise);

  glm::vec3 color = farColor(surface.top);
  if (surface.top == GRASS) {
    // Hint at the forests and the conifers that the terrain up close has.
    if (column.moisture > WET_MOISTURE) {
      color *= 0.72f;
    }
    if (column.heat < COLD_TEMPERATURE) {
      color = glm::mix(color, toLinear({0.12f, 0.36f, 0.26f}), 0.6f);
    }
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
      float patchiness = speckle(terrain.origin.x + x, terrain.origin.y + y, seed);
      float lineNoise = lineWaver(terrain.origin.x + x, terrain.origin.y + y);
      Surface surface = surfaceFor(column.temperature, column.heat, column.moisture, patchiness, height, slope,
                                   seaLevel, rockLevelAt(column.mountain, lineNoise), heightInBlocks, lineNoise);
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
        }
      }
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
  // A block column is a candidate for a tree when its hash is under the chance the climate gives; among the
  // candidates within TREE_SPACING of each other, the one with the smallest hash is planted.
  auto candidateKey = [&](int x, int y) -> std::optional<uint32_t> {
    Sample const &column = terrain.sampleAt(x, y);
    float chance = treeChance(column.heat, column.moisture);
    if (chance <= 0.0f) {
      return std::nullopt;
    }
    uint32_t key = noise::hash(terrain.origin.x + x, terrain.origin.y + y, seed + 80);
    uint32_t limit = static_cast<uint32_t>(static_cast<double>(chance) * 4294967295.0);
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
      if (terrain.slopeAt(x, y) > 1 || height <= seaLevel + BEACH_HEIGHT || column.mountain >= CRAG_START ||
          isCaveEntrance(worldX, worldY) || oreAt(worldX, worldY).block != BLOCK_AIR) {
        continue;
      }
      float patchiness = speckle(worldX, worldY, seed);
      float lineNoise = lineWaver(worldX, worldY);
      Surface surface = surfaceFor(column.temperature, column.heat, column.moisture, patchiness, height, 0, seaLevel,
                                   rockLevelAt(column.mountain, lineNoise), heightInBlocks, lineNoise);
      uint32_t variation = noise::hash(worldX, worldY, seed + 81) >> 8;
      if (surface.under == DIRT) {
        // Grass or snow over dirt: conifers where there is snow and, more and more, as the climate gets colder;
        // oaks elsewhere.
        if (surface.snow || noise::unit(worldX, worldY, seed + 82) < coldness(column.heat)) {
          plantSpruce(blocks, terrain.worldHeight, x, y, height, variation);
        } else {
          plantOak(blocks, terrain.worldHeight, x, y, height, variation);
        }
      }
    }
  }
}
