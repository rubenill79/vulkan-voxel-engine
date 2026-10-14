#include "Blocks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>
#include <glm/glm.hpp>

namespace {

// A well-mixed hash of a pixel position, so that each seed gives a different noise pattern.
uint32_t hashPixel(uint32_t x, uint32_t y, uint32_t seed) {
  uint32_t hash = (x * 73856093u) ^ (y * 19349663u) ^ (seed * 83492791u);
  hash ^= hash >> 13;
  hash *= 0x5bd1e995u;
  hash ^= hash >> 15;
  return hash;
}

// The hash as a number in [0, 1).
float noise(uint32_t x, uint32_t y, uint32_t seed) {
  return static_cast<float>(hashPixel(x, y, seed) & 0xFFFF) / 65536.0f;
}

glm::vec4 tilePixel(uint32_t tile, uint32_t x, uint32_t y);

// Stone with chunky flecks of an ore in it.
glm::vec4 orePixel(uint32_t tile, uint32_t x, uint32_t y, glm::vec3 fleck) {
  if (noise(x >> 1, y >> 1, 200 + tile) > 0.68f) {
    return glm::vec4(fleck * (0.85f + 0.3f * noise(x, y, 300 + tile)), 1.0f);
  }
  return tilePixel(TILE_STONE, x, y);
}

// What a plant's tile is where the plant is not.
constexpr glm::vec4 CLEAR = {0.0f, 0.0f, 0.0f, 0.0f};

// Blades of grass: uneven, reaching up from the foot of the tile, lighter at the tips; neutral in color, for the land's grass color.
glm::vec4 tallGrassPixel(uint32_t x, uint32_t y) {
  uint32_t hash = hashPixel(x, 0, 170);
  uint32_t height = 5 + (hash >> 4) % 9;
  uint32_t fromFoot = TILE_SIZE - 1 - y;
  if (hash % 4 == 0 || fromFoot >= height) {
    return CLEAR;
  }
  float grain = (0.8f + 0.4f * noise(x, y, 171)) / 1.2f;
  return glm::vec4(glm::vec3(fromFoot + 2 >= height ? std::min(1.0f, grain * 1.15f) : grain), 1.0f);
}

// A fern: a stem with leaflets along it, longer toward the foot; neutral in color, for the foliage color of the land.
glm::vec4 fernPixel(uint32_t x, uint32_t y) {
  float dx = std::abs(static_cast<float>(x) - 7.5f);
  float reach = 1.0f + (static_cast<float>(y) - 3.0f) * 0.55f;
  bool stem = dx < 1.0f && y >= 4;
  bool leaflet = y >= 4 && y <= 14 && dx <= reach && ((y & 1) == 0 || dx < 2.0f) && noise(x, y, 172) > 0.12f;
  if (!stem && !leaflet) {
    return CLEAR;
  }
  return glm::vec4(glm::vec3((0.8f + 0.4f * noise(x, y, 173)) / 1.25f), 1.0f);
}

// A dead bush: brown twigs that spread upward.
glm::vec4 deadBushPixel(uint32_t x, uint32_t y) {
  float dx = std::abs(static_cast<float>(x) - 7.5f);
  bool stem = dx < 1.0f && y >= 9;
  bool twig = y >= 3 && y <= 11 && std::abs(dx - (12.0f - static_cast<float>(y)) * 0.7f) < 0.75f;
  if (!stem && !twig) {
    return CLEAR;
  }
  return glm::vec4(glm::vec3(0.46f, 0.33f, 0.16f) * (0.85f + 0.3f * noise(x, y, 174)), 1.0f);
}

// A flower on a stem with two leaves: a round head of petals of a color round a yellow middle.
glm::vec4 flowerPixel(uint32_t x, uint32_t y, glm::vec3 petals) {
  float dx = std::abs(static_cast<float>(x) - 7.5f);
  float dy = std::abs(static_cast<float>(y) - 5.5f);
  bool stem = dx < 1.0f && y >= 8;
  bool leaf = (y == 12 && (x == 5 || x == 6 || x == 9 || x == 10)) || (y == 11 && (x == 4 || x == 11));
  if (stem || leaf) {
    return glm::vec4(glm::vec3(0.20f, 0.46f, 0.14f) * (0.85f + 0.3f * noise(x, y, 175)), 1.0f);
  }
  if (dx < 1.0f && dy < 1.0f) {
    return {0.95f, 0.75f, 0.10f, 1.0f};
  }
  if (dx <= 2.5f && dy <= 2.5f && !(dx > 1.9f && dy > 1.9f)) {
    return glm::vec4(petals * (0.9f + 0.2f * noise(x, y, 176)), 1.0f);
  }
  return CLEAR;
}

// The bark of a tree: streaks running up the trunk.
glm::vec4 barkPixel(uint32_t x, uint32_t y, glm::vec3 color, uint32_t seed) {
  return glm::vec4(color * (0.7f + 0.6f * noise(x, y >> 2, seed)), 1.0f);
}

// The cut end of a trunk: growth rings inside a rim of bark.
glm::vec4 logEndPixel(uint32_t x, uint32_t y, uint32_t barkTile, glm::vec3 light, glm::vec3 dark, uint32_t seed) {
  float distance = std::max(std::abs(static_cast<float>(x) - 7.5f), std::abs(static_cast<float>(y) - 7.5f));
  if (distance > 6.0f) {
    return tilePixel(barkTile, x, y);
  }
  bool ring = static_cast<int>(distance) % 2 == 0;
  return glm::vec4((ring ? light : dark) * (0.95f + 0.1f * noise(x, y, seed)), 1.0f);
}

// Leaves of some color, in chunky clumps of darker and lighter ones.
glm::vec4 leavesPixel(uint32_t x, uint32_t y, glm::vec3 base, uint32_t seed) {
  glm::vec3 color = base * (0.75f + 0.5f * noise(x, y, seed));
  return glm::vec4(noise(x >> 1, y >> 1, seed + 1) > 0.8f ? color * 0.6f : color, 1.0f);
}

// The color and opacity (alpha) of one pixel of a tile: a base color with some grain, plus a few details per
// tile.
glm::vec4 tilePixel(uint32_t tile, uint32_t x, uint32_t y) {
  float grain = 0.8f + 0.4f * noise(x, y, tile);
  switch (tile) {
  case TILE_STONE: {
    glm::vec3 color = glm::vec3(0.50f, 0.50f, 0.53f) * grain;
    return glm::vec4(noise(x, y, 100) > 0.9f ? color * 0.7f : color, 1.0f); // dark specks
  }
  case TILE_DIRT: {
    glm::vec3 color = glm::vec3(0.45f, 0.30f, 0.18f) * grain;
    // (An alpha of 0: the color of the land, which colors the grass beside it on the side of a block of grass, does not color it.)
    return glm::vec4(noise(x, y, 101) > 0.92f ? color * 0.7f : color, 0.0f); // dark clumps
  }
  case TILE_GRASS_TOP:
    // Only the grain: the color comes from the land (the grain goes up to 1.2, and the tile can't go past 1, so it is divided by that
    // and the tint has it back).
    return glm::vec4(glm::vec3(grain / 1.2f), 1.0f);
  case TILE_GRASS_SIDE: {
    // Dirt with a ragged strip of grass hanging from the top edge.
    uint32_t grassDepth = 3 + hashPixel(x, 0, 102) % 3;
    return y < grassDepth ? tilePixel(TILE_GRASS_TOP, x, y) : tilePixel(TILE_DIRT, x, y);
  }
  case TILE_OUTLINE:
    return {1.0f, 1.0f, 1.0f, 1.0f};
  case TILE_SAND: {
    // Fine-grained, with a few darker grains; the color is the land's (the grain goes up to 1.08: see TILE_GRASS_TOP).
    glm::vec3 color = glm::vec3((0.92f + 0.16f * noise(x, y, 103)) / 1.08f);
    return glm::vec4(noise(x, y, 104) > 0.93f ? color * 0.85f : color, 1.0f);
  }
  case TILE_WATER: {
    // Half see-through, with the odd lighter ripple; the color is the land's (the grain goes up to 1.5, and the tile can't go past 1: see
    // TILE_GRASS_TOP).
    bool ripple = noise(x, y, 105) > 0.93f;
    float shade = (0.9f + 0.2f * noise(x, y, 106)) * (ripple ? 1.35f : 1.0f);
    return glm::vec4(glm::vec3(shade / 1.5f), ripple ? 0.75f : 0.62f);
  }
  case TILE_GLASS: {
    // An almost clear pane with a pale frame and a diagonal glint.
    bool frame = x == 0 || y == 0 || x == TILE_SIZE - 1 || y == TILE_SIZE - 1;
    bool glint = x + 3 >= y && x <= y + 4 && x > 2 && x < 9 && y > 2 && y < 9 && (x + 8 - y) % 8 < 2;
    if (frame) {
      return {0.78f, 0.92f, 0.96f, 0.6f};
    }
    return glint ? glm::vec4(0.95f, 1.0f, 1.0f, 0.45f) : glm::vec4(0.80f, 0.92f, 0.98f, 0.12f);
  }
  case TILE_SNOW:
    return glm::vec4(glm::vec3(0.93f, 0.95f, 0.99f) * (0.94f + 0.08f * noise(x, y, 107)), 1.0f);
  case TILE_SNOW_SIDE: {
    // Dirt with a ragged cap of snow along the top edge.
    uint32_t snowDepth = 4 + hashPixel(x, 0, 108) % 3;
    return y < snowDepth ? tilePixel(TILE_SNOW, x, y) : tilePixel(TILE_DIRT, x, y);
  }
  case TILE_IRON_ORE:
    return orePixel(tile, x, y, {0.86f, 0.74f, 0.62f}); // pale, rusty beige
  case TILE_COPPER_ORE:
    return orePixel(tile, x, y, {0.88f, 0.48f, 0.24f}); // orange
  case TILE_COAL_ORE:
    return orePixel(tile, x, y, {0.09f, 0.09f, 0.10f}); // near black
  case TILE_LOG_END: {
    // Growth rings inside a rim of bark.
    float distance = std::max(std::abs(static_cast<float>(x) - 7.5f), std::abs(static_cast<float>(y) - 7.5f));
    if (distance > 6.0f) {
      return tilePixel(TILE_LOG_BARK, x, y);
    }
    bool ring = static_cast<int>(distance) % 2 == 0;
    glm::vec3 wood = ring ? glm::vec3(0.66f, 0.50f, 0.30f) : glm::vec3(0.55f, 0.40f, 0.22f);
    return glm::vec4(wood * (0.95f + 0.1f * noise(x, y, 112)), 1.0f);
  }
  case TILE_LOG_BARK:
    // Dark, with streaks running up the trunk.
    return glm::vec4(glm::vec3(0.40f, 0.28f, 0.16f) * (0.7f + 0.6f * noise(x, y >> 2, 111)), 1.0f);
  case TILE_LEAVES: {
    // Chunky clumps of darker and lighter leaves; the color is the land's (the grain goes up to 1.25: see TILE_GRASS_TOP).
    float color = (0.75f + 0.5f * noise(x, y, 109)) / 1.25f;
    return glm::vec4(glm::vec3(noise(x >> 1, y >> 1, 110) > 0.8f ? color * 0.6f : color), 1.0f);
  }
  case TILE_GRAVEL: {
    // Grey pebbles, lighter and darker ones in clumps of a pixel or two.
    float pebble = noise(x >> 1, y, 120);
    glm::vec3 color = glm::vec3(0.55f, 0.53f, 0.52f) * (0.72f + 0.5f * pebble);
    return glm::vec4(noise(x, y, 121) > 0.88f ? color * 0.65f : color, 1.0f);
  }
  case TILE_SANDSTONE: {
    // Sand pressed into layers.
    glm::vec3 color = glm::vec3(0.83f, 0.75f, 0.53f) * (0.94f + 0.12f * noise(x, y, 124));
    return glm::vec4(y % 5 == 0 ? color * 0.9f : color, 1.0f);
  }
  case TILE_TERRACOTTA:
    // Pale, with fine grain: the blocks' tints make the colors of the layers.
    return glm::vec4(glm::vec3(0.86f, 0.74f, 0.66f) * (0.93f + 0.14f * noise(x, y, 125)), 1.0f);
  case TILE_ICE: {
    // Pale blue and half see-through, with white streaks.
    bool streak = noise(x >> 1, y, 126) > 0.86f;
    glm::vec3 color = glm::vec3(0.66f, 0.83f, 0.95f) * (0.95f + 0.1f * noise(x, y, 127));
    return glm::vec4(streak ? glm::vec3(0.88f, 0.95f, 1.0f) : color, streak ? 0.82f : 0.68f);
  }
  case TILE_MUD: {
    glm::vec3 color = glm::vec3(0.25f, 0.21f, 0.19f) * (0.85f + 0.3f * noise(x, y, 128));
    return glm::vec4(noise(x >> 1, y >> 1, 129) > 0.75f ? color * 0.75f : color, 1.0f);
  }
  case TILE_PODZOL_TOP: {
    // Reddish-brown forest floor with dark flecks.
    glm::vec3 color = glm::vec3(0.40f, 0.27f, 0.11f) * (0.8f + 0.4f * noise(x, y, 130));
    return glm::vec4(noise(x, y, 131) > 0.88f ? color * 0.6f : color, 1.0f);
  }
  case TILE_PODZOL_SIDE: {
    uint32_t depth = 3 + hashPixel(x, 0, 132) % 3;
    return y < depth ? tilePixel(TILE_PODZOL_TOP, x, y) : tilePixel(TILE_DIRT, x, y);
  }
  case TILE_CACTUS_TOP: {
    float distance = std::max(std::abs(static_cast<float>(x) - 7.5f), std::abs(static_cast<float>(y) - 7.5f));
    glm::vec3 color = distance < 3.0f ? glm::vec3(0.26f, 0.54f, 0.24f) : glm::vec3(0.16f, 0.40f, 0.16f);
    return glm::vec4(color * (0.9f + 0.2f * noise(x, y, 139)), 1.0f);
  }
  case TILE_CACTUS_SIDE: {
    // Green with pale ribs and the odd spine.
    glm::vec3 color = (x % 4 == 1) ? glm::vec3(0.26f, 0.54f, 0.24f) : glm::vec3(0.17f, 0.42f, 0.17f);
    color *= 0.9f + 0.2f * noise(x, y, 140);
    return glm::vec4(noise(x, y, 141) > 0.95f ? glm::vec3(0.78f, 0.80f, 0.55f) : color, 1.0f);
  }
  case TILE_BIRCH_BARK: {
    // Pale, with dark marks across it.
    glm::vec3 color = glm::vec3(0.86f, 0.86f, 0.82f) * (0.92f + 0.16f * noise(x, y, 142));
    return glm::vec4(noise(x, y >> 1, 143) > 0.84f ? glm::vec3(0.13f, 0.13f, 0.12f) : color, 1.0f);
  }
  case TILE_BIRCH_END:
    return logEndPixel(x, y, TILE_BIRCH_BARK, {0.78f, 0.70f, 0.50f}, {0.70f, 0.62f, 0.44f}, 144);
  case TILE_SPRUCE_BARK:
    return barkPixel(x, y, {0.26f, 0.18f, 0.10f}, 145);
  case TILE_SPRUCE_END:
    return logEndPixel(x, y, TILE_SPRUCE_BARK, {0.48f, 0.36f, 0.22f}, {0.40f, 0.30f, 0.17f}, 146);
  case TILE_ACACIA_BARK:
    return barkPixel(x, y, {0.50f, 0.46f, 0.42f}, 147);
  case TILE_ACACIA_END:
    return logEndPixel(x, y, TILE_ACACIA_BARK, {0.72f, 0.42f, 0.25f}, {0.62f, 0.35f, 0.20f}, 148);
  case TILE_JUNGLE_BARK: {
    // Brown, with patches of moss.
    glm::vec4 bark = barkPixel(x, y, {0.34f, 0.28f, 0.13f}, 149);
    return noise(x >> 1, y >> 1, 150) > 0.72f ? glm::vec4(0.16f, 0.36f, 0.12f, 1.0f) * (0.8f + 0.4f * noise(x, y, 151)) : bark;
  }
  case TILE_JUNGLE_END:
    return logEndPixel(x, y, TILE_JUNGLE_BARK, {0.60f, 0.46f, 0.26f}, {0.50f, 0.38f, 0.20f}, 152);
  case TILE_DARK_BARK:
    return barkPixel(x, y, {0.17f, 0.12f, 0.08f}, 153);
  case TILE_DARK_END:
    return logEndPixel(x, y, TILE_DARK_BARK, {0.38f, 0.28f, 0.16f}, {0.30f, 0.22f, 0.12f}, 154);
  case TILE_BIRCH_LEAVES:
    return leavesPixel(x, y, {0.36f, 0.56f, 0.20f}, 155);
  case TILE_SPRUCE_LEAVES:
    return leavesPixel(x, y, {0.10f, 0.32f, 0.22f}, 157);
  case TILE_ACACIA_LEAVES:
    return leavesPixel(x, y, {0.40f, 0.50f, 0.12f}, 159);
  case TILE_TALL_GRASS:
    return tallGrassPixel(x, y);
  case TILE_FERN:
    return fernPixel(x, y);
  case TILE_DEAD_BUSH:
    return deadBushPixel(x, y);
  case TILE_FLOWER_RED:
    return flowerPixel(x, y, {0.85f, 0.10f, 0.10f});
  case TILE_FLOWER_YELLOW:
    return flowerPixel(x, y, {0.98f, 0.86f, 0.15f});
  case TILE_FLOWER_BLUE:
    return flowerPixel(x, y, {0.25f, 0.36f, 0.90f});
  case TILE_FLOWER_WHITE:
    return flowerPixel(x, y, {0.95f, 0.95f, 0.90f});
  }
  return {1.0f, 0.0f, 1.0f, 1.0f};
}

} // namespace

namespace {

// The tint of a kind of leaves that is that color where the oak's leaves (the land's foliage color, which is theirs) are the color of the
// foliage: the ratio of the two, in the linear light that tints are in.
glm::vec3 leavesTint(glm::vec3 color) {
  return glm::pow(color / glm::vec3(0.17f, 0.46f, 0.15f), glm::vec3(2.2f));
}

} // namespace

std::vector<BlockType> makeBlockTypes() {
  return {
      {}, // BLOCK_AIR (never drawn)
      {.topTile = TILE_STONE, .sideTile = TILE_STONE, .bottomTile = TILE_STONE},         // STONE
      {.topTile = TILE_DIRT, .sideTile = TILE_DIRT, .bottomTile = TILE_DIRT},            // DIRT
      {.topTile = TILE_GRASS_TOP, .sideTile = TILE_GRASS_SIDE, .bottomTile = TILE_DIRT, .landTint = LAND_TINT_GRASS}, // GRASS
      {.topTile = TILE_SAND, .sideTile = TILE_SAND, .bottomTile = TILE_SAND, .landTint = LAND_TINT_SAND},            // SAND
      {.topTile = TILE_WATER, .sideTile = TILE_WATER, .bottomTile = TILE_WATER, .translucent = true, .fluid = true,
       .reflective = true, .landTint = LAND_TINT_WATER, .height = static_cast<uint8_t>(WATER_SURFACE_HEIGHT * 16.0f)}, // WATER: never a whole block tall
      {.topTile = TILE_GLASS, .sideTile = TILE_GLASS, .bottomTile = TILE_GLASS, .translucent = true}, // GLASS
      {.topTile = TILE_SNOW, .sideTile = TILE_SNOW, .bottomTile = TILE_SNOW, .height = 2},            // SNOW: a layer on top of a block
      {.topTile = TILE_IRON_ORE, .sideTile = TILE_IRON_ORE, .bottomTile = TILE_IRON_ORE},             // IRON_ORE
      {.topTile = TILE_COPPER_ORE, .sideTile = TILE_COPPER_ORE, .bottomTile = TILE_COPPER_ORE},       // COPPER_ORE
      {.topTile = TILE_COAL_ORE, .sideTile = TILE_COAL_ORE, .bottomTile = TILE_COAL_ORE},             // COAL_ORE
      {.topTile = TILE_LOG_END, .sideTile = TILE_LOG_BARK, .bottomTile = TILE_LOG_END},               // LOG
      {.topTile = TILE_LEAVES, .sideTile = TILE_LEAVES, .bottomTile = TILE_LEAVES, .landTint = LAND_TINT_FOLIAGE, .sways = true}, // LEAVES
      {.topTile = TILE_GRAVEL, .sideTile = TILE_GRAVEL, .bottomTile = TILE_GRAVEL},                   // GRAVEL
      {.topTile = TILE_SANDSTONE, .sideTile = TILE_SANDSTONE, .bottomTile = TILE_SANDSTONE},          // SANDSTONE
      // The layers of the badlands: one clay, tinted.
      {.tint = {1.00f, 0.66f, 0.40f}, .topTile = TILE_TERRACOTTA, .sideTile = TILE_TERRACOTTA, .bottomTile = TILE_TERRACOTTA},
      {.tint = {1.00f, 0.92f, 0.86f}, .topTile = TILE_TERRACOTTA, .sideTile = TILE_TERRACOTTA, .bottomTile = TILE_TERRACOTTA},
      {.tint = {0.98f, 0.80f, 0.38f}, .topTile = TILE_TERRACOTTA, .sideTile = TILE_TERRACOTTA, .bottomTile = TILE_TERRACOTTA},
      {.tint = {0.62f, 0.42f, 0.32f}, .topTile = TILE_TERRACOTTA, .sideTile = TILE_TERRACOTTA, .bottomTile = TILE_TERRACOTTA},
      {.tint = {0.82f, 0.36f, 0.28f}, .topTile = TILE_TERRACOTTA, .sideTile = TILE_TERRACOTTA, .bottomTile = TILE_TERRACOTTA},
      {.topTile = TILE_ICE, .sideTile = TILE_ICE, .bottomTile = TILE_ICE, .translucent = true, .glossy = true}, // ICE
      {.topTile = TILE_MUD, .sideTile = TILE_MUD, .bottomTile = TILE_MUD},                            // MUD
      {.topTile = TILE_PODZOL_TOP, .sideTile = TILE_PODZOL_SIDE, .bottomTile = TILE_DIRT},            // PODZOL
      {.topTile = TILE_CACTUS_TOP, .sideTile = TILE_CACTUS_SIDE, .bottomTile = TILE_CACTUS_TOP},      // CACTUS
      {.topTile = TILE_BIRCH_END, .sideTile = TILE_BIRCH_BARK, .bottomTile = TILE_BIRCH_END},         // BIRCH_LOG
      {.topTile = TILE_BIRCH_LEAVES, .sideTile = TILE_BIRCH_LEAVES, .bottomTile = TILE_BIRCH_LEAVES, .sways = true},  // BIRCH_LEAVES
      {.topTile = TILE_SPRUCE_END, .sideTile = TILE_SPRUCE_BARK, .bottomTile = TILE_SPRUCE_END},      // SPRUCE_LOG
      {.topTile = TILE_SPRUCE_LEAVES, .sideTile = TILE_SPRUCE_LEAVES, .bottomTile = TILE_SPRUCE_LEAVES, .sways = true}, // SPRUCE_LEAVES
      {.topTile = TILE_ACACIA_END, .sideTile = TILE_ACACIA_BARK, .bottomTile = TILE_ACACIA_END},      // ACACIA_LOG
      {.topTile = TILE_ACACIA_LEAVES, .sideTile = TILE_ACACIA_LEAVES, .bottomTile = TILE_ACACIA_LEAVES, .sways = true}, // ACACIA_LEAVES
      {.topTile = TILE_JUNGLE_END, .sideTile = TILE_JUNGLE_BARK, .bottomTile = TILE_JUNGLE_END},      // JUNGLE_LOG
      {.tint = leavesTint({0.12f, 0.52f, 0.10f}), .topTile = TILE_LEAVES, .sideTile = TILE_LEAVES, .bottomTile = TILE_LEAVES,
       .landTint = LAND_TINT_FOLIAGE, .sways = true}, // JUNGLE_LEAVES
      {.topTile = TILE_DARK_END, .sideTile = TILE_DARK_BARK, .bottomTile = TILE_DARK_END},            // DARK_LOG
      {.tint = leavesTint({0.10f, 0.30f, 0.10f}), .topTile = TILE_LEAVES, .sideTile = TILE_LEAVES, .bottomTile = TILE_LEAVES,
       .landTint = LAND_TINT_FOLIAGE, .sways = true}, // DARK_LEAVES
      {.topTile = TILE_TALL_GRASS, .sideTile = TILE_TALL_GRASS, .bottomTile = TILE_TALL_GRASS, .landTint = LAND_TINT_GRASS, .plant = true},
      {.topTile = TILE_FERN, .sideTile = TILE_FERN, .bottomTile = TILE_FERN, .landTint = LAND_TINT_FOLIAGE, .plant = true},
      {.topTile = TILE_DEAD_BUSH, .sideTile = TILE_DEAD_BUSH, .bottomTile = TILE_DEAD_BUSH, .plant = true},
      {.topTile = TILE_FLOWER_RED, .sideTile = TILE_FLOWER_RED, .bottomTile = TILE_FLOWER_RED, .plant = true},
      {.topTile = TILE_FLOWER_YELLOW, .sideTile = TILE_FLOWER_YELLOW, .bottomTile = TILE_FLOWER_YELLOW, .plant = true},
      {.topTile = TILE_FLOWER_BLUE, .sideTile = TILE_FLOWER_BLUE, .bottomTile = TILE_FLOWER_BLUE, .plant = true},
      {.topTile = TILE_FLOWER_WHITE, .sideTile = TILE_FLOWER_WHITE, .bottomTile = TILE_FLOWER_WHITE, .plant = true},
  };
}

std::optional<uint32_t> builtInTile(std::string_view name) {
  static constexpr std::pair<std::string_view, uint32_t> TILES[] = {
      {"stone", TILE_STONE}, {"dirt", TILE_DIRT}, {"grass_top", TILE_GRASS_TOP}, {"grass_side", TILE_GRASS_SIDE}, {"outline", TILE_OUTLINE},
      {"sand", TILE_SAND}, {"water", TILE_WATER}, {"glass", TILE_GLASS}, {"snow", TILE_SNOW}, {"snow_side", TILE_SNOW_SIDE},
      {"iron_ore", TILE_IRON_ORE}, {"copper_ore", TILE_COPPER_ORE}, {"coal_ore", TILE_COAL_ORE}, {"log_end", TILE_LOG_END},
      {"log_bark", TILE_LOG_BARK}, {"leaves", TILE_LEAVES}, {"gravel", TILE_GRAVEL}, {"sandstone", TILE_SANDSTONE},
      {"terracotta", TILE_TERRACOTTA}, {"ice", TILE_ICE}, {"mud", TILE_MUD}, {"podzol_top", TILE_PODZOL_TOP},
      {"podzol_side", TILE_PODZOL_SIDE}, {"cactus_top", TILE_CACTUS_TOP}, {"cactus_side", TILE_CACTUS_SIDE},
      {"birch_bark", TILE_BIRCH_BARK}, {"birch_end", TILE_BIRCH_END}, {"spruce_bark", TILE_SPRUCE_BARK}, {"spruce_end", TILE_SPRUCE_END},
      {"acacia_bark", TILE_ACACIA_BARK}, {"acacia_end", TILE_ACACIA_END}, {"jungle_bark", TILE_JUNGLE_BARK}, {"jungle_end", TILE_JUNGLE_END},
      {"dark_bark", TILE_DARK_BARK}, {"dark_end", TILE_DARK_END}, {"birch_leaves", TILE_BIRCH_LEAVES}, {"spruce_leaves", TILE_SPRUCE_LEAVES},
      {"acacia_leaves", TILE_ACACIA_LEAVES}, {"tall_grass", TILE_TALL_GRASS}, {"fern", TILE_FERN}, {"dead_bush", TILE_DEAD_BUSH},
      {"flower_red", TILE_FLOWER_RED}, {"flower_yellow", TILE_FLOWER_YELLOW}, {"flower_blue", TILE_FLOWER_BLUE}, {"flower_white", TILE_FLOWER_WHITE},
  };
  for (auto const &[tileName, tile] : TILES) {
    if (tileName == name) {
      return tile;
    }
  }
  return std::nullopt;
}

std::vector<uint8_t> makeBlockTiles() {
  std::vector<uint8_t> pixels(std::size_t{TILE_COUNT} * TILE_SIZE * TILE_SIZE * 4);
  for (uint32_t tile = 0; tile < TILE_COUNT; ++tile) {
    // Most tiles get a slightly darker rim so the block grid stays readable; on water it would show up as a
    // grid across the surface, and glass draws its own frame.
    bool rim = tile != TILE_WATER && tile != TILE_GLASS && tile != TILE_ICE && tile < TILE_TALL_GRASS;
    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
      for (uint32_t x = 0; x < TILE_SIZE; ++x) {
        glm::vec4 pixel = tilePixel(tile, x, y);
        if (rim && (x == 0 || y == 0 || x == TILE_SIZE - 1 || y == TILE_SIZE - 1)) {
          pixel *= glm::vec4(0.85f, 0.85f, 0.85f, 1.0f);
        }
        uint8_t *out = &pixels[((std::size_t{tile} * TILE_SIZE + y) * TILE_SIZE + x) * 4];
        for (int channel = 0; channel < 4; ++channel) {
          out[channel] = static_cast<uint8_t>(glm::clamp(pixel[channel], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
      }
    }
  }
  return pixels;
}

namespace {

TileMaterial builtInMaterial(uint32_t tile) {
  switch (tile) {
  case TILE_STONE: return {0.85f, 0.0f, 1.0f};
  case TILE_DIRT: return {0.95f, 0.0f, 0.8f};
  case TILE_GRASS_TOP: return {0.9f, 0.0f, 0.5f};
  case TILE_GRASS_SIDE: return {0.9f, 0.0f, 0.7f};
  case TILE_OUTLINE: return {0.5f, 0.0f, 0.0f};
  case TILE_SAND: return {0.95f, 0.0f, 0.4f};
  case TILE_WATER: return {0.08f, 0.0f, 0.0f};
  case TILE_GLASS: return {0.05f, 0.0f, 0.0f};
  case TILE_SNOW: return {0.7f, 0.0f, 0.25f};
  case TILE_SNOW_SIDE: return {0.7f, 0.0f, 0.4f};
  case TILE_IRON_ORE: return {0.75f, 0.0f, 1.2f};
  case TILE_COPPER_ORE: return {0.75f, 0.0f, 1.2f};
  case TILE_COAL_ORE: return {0.7f, 0.0f, 1.2f};
  case TILE_LOG_END: return {0.85f, 0.0f, 0.8f};
  case TILE_LOG_BARK: return {0.95f, 0.0f, 1.5f};
  case TILE_LEAVES: return {0.8f, 0.0f, 0.4f};
  case TILE_GRAVEL: return {0.9f, 0.0f, 1.4f};
  case TILE_SANDSTONE: return {0.9f, 0.0f, 0.7f};
  case TILE_TERRACOTTA: return {0.85f, 0.0f, 0.6f};
  case TILE_ICE: return {0.08f, 0.0f, 0.15f};
  case TILE_MUD: return {0.7f, 0.0f, 0.6f};
  case TILE_PODZOL_TOP:
  case TILE_PODZOL_SIDE: return {0.95f, 0.0f, 0.7f};
  case TILE_CACTUS_TOP: return {0.7f, 0.0f, 0.5f};
  case TILE_CACTUS_SIDE: return {0.6f, 0.0f, 0.7f};
  case TILE_BIRCH_BARK:
  case TILE_SPRUCE_BARK:
  case TILE_ACACIA_BARK:
  case TILE_JUNGLE_BARK:
  case TILE_DARK_BARK: return {0.95f, 0.0f, 1.5f};
  case TILE_BIRCH_END:
  case TILE_SPRUCE_END:
  case TILE_ACACIA_END:
  case TILE_JUNGLE_END:
  case TILE_DARK_END: return {0.85f, 0.0f, 0.8f};
  case TILE_BIRCH_LEAVES:
  case TILE_SPRUCE_LEAVES:
  case TILE_ACACIA_LEAVES: return {0.8f, 0.0f, 0.4f};
  default:
    if (tile >= TILE_TALL_GRASS && tile < TILE_COUNT) {
      return {0.8f, 0.0f, 0.3f}; // (the plants)
    }
    return {0.85f, 0.0f, 0.8f}; // (a tile of the content folder: a rough rock)
  }
}

} // namespace

std::vector<uint8_t> makeBlockMaterials(std::span<uint8_t const> albedoTiles, uint32_t layerCount, std::span<TileMaterial const> contentMaterials) {
  constexpr int SIZE = static_cast<int>(TILE_SIZE);
  constexpr std::size_t TILE_BYTES = std::size_t{TILE_SIZE} * TILE_SIZE * 4;
  std::vector<uint8_t> materials(std::size_t{layerCount} * TILE_BYTES);
  for (uint32_t layer = 0; layer < layerCount; ++layer) {
    uint8_t const *tile = albedoTiles.data() + std::size_t{layer} * TILE_BYTES;
    uint8_t *out = materials.data() + std::size_t{layer} * TILE_BYTES;
    TileMaterial const material = layer >= TILE_COUNT && layer - TILE_COUNT < contentMaterials.size() ? contentMaterials[layer - TILE_COUNT] : builtInMaterial(layer);

    // The height of each pixel: how bright it is. The tile wraps round, as it does when blocks lie side by side.
    std::array<float, TILE_SIZE * TILE_SIZE> height{};
    float mean = 0.0f;
    float highest = 0.0f;
    for (int i = 0; i < SIZE * SIZE; ++i) {
      float const luminance = (0.299f * tile[i * 4] + 0.587f * tile[i * 4 + 1] + 0.114f * tile[i * 4 + 2]) / 255.0f;
      height[static_cast<std::size_t>(i)] = luminance;
      mean += luminance / static_cast<float>(SIZE * SIZE);
      highest = std::max(highest, luminance);
    }
    auto at = [&](int x, int y) { return height[static_cast<std::size_t>(((y + SIZE) % SIZE) * SIZE + (x + SIZE) % SIZE)]; };

    for (int y = 0; y < SIZE; ++y) {
      for (int x = 0; x < SIZE; ++x) {
        // The slope to the right and downward; the normal leans away from what is higher (its y is up the picture, the way the shader reads it).
        float const slopeX = (at(x + 1, y) - at(x - 1, y)) * 0.5f;
        float const slopeY = (at(x, y + 1) - at(x, y - 1)) * 0.5f;
        float nx = -slopeX * material.bump * 1.1f;
        float ny = slopeY * material.bump * 1.1f;
        float const length = std::sqrt(nx * nx + ny * ny + 1.0f);
        nx /= length;
        ny /= length;

        float roughness = material.roughness;
        float metallic = material.metallic;
        float const luminance = at(x, y);
        // The flecks of ore: the pixels brighter than the rock around them shine like metal (iron and copper), or are glossy (coal, whose flecks are the dark ones).
        if (layer == TILE_IRON_ORE || layer == TILE_COPPER_ORE) {
          if (luminance > mean + 0.12f) {
            metallic = 0.5f; // (half metal: all metal would be dark, the pixel art's flecks have to stay bright)
            roughness = 0.4f;
          }
        } else if (layer == TILE_COAL_ORE) {
          if (luminance < mean - 0.08f) {
            roughness = 0.22f;
          }
        }
        std::size_t const o = static_cast<std::size_t>(y * SIZE + x) * 4;
        out[o + 0] = static_cast<uint8_t>(std::lround((nx * 0.5f + 0.5f) * 255.0f));
        out[o + 1] = static_cast<uint8_t>(std::lround((ny * 0.5f + 0.5f) * 255.0f));
        out[o + 2] = static_cast<uint8_t>(std::lround(std::clamp(roughness, 0.0f, 1.0f) * 255.0f));
        out[o + 3] = static_cast<uint8_t>(std::lround(std::clamp(metallic, 0.0f, 1.0f) * 255.0f));
      }
    }
    (void)highest;
  }
  return materials;
}
