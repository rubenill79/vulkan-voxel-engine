#include "Blocks.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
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
    return glm::vec4(noise(x, y, 101) > 0.92f ? color * 0.7f : color, 1.0f); // dark clumps
  }
  case TILE_GRASS_TOP:
    return glm::vec4(glm::vec3(0.30f, 0.62f, 0.22f) * grain, 1.0f);
  case TILE_GRASS_SIDE: {
    // Dirt with a ragged strip of grass hanging from the top edge.
    uint32_t grassDepth = 3 + hashPixel(x, 0, 102) % 3;
    return y < grassDepth ? tilePixel(TILE_GRASS_TOP, x, y) : tilePixel(TILE_DIRT, x, y);
  }
  case TILE_OUTLINE:
    return {1.0f, 1.0f, 1.0f, 1.0f};
  case TILE_SAND: {
    // Pale and fine-grained, with a few darker grains.
    glm::vec3 color = glm::vec3(0.86f, 0.79f, 0.56f) * (0.92f + 0.16f * noise(x, y, 103));
    return glm::vec4(noise(x, y, 104) > 0.93f ? color * 0.85f : color, 1.0f);
  }
  case TILE_WATER: {
    // Blue and half see-through, with the odd lighter ripple.
    bool ripple = noise(x, y, 105) > 0.93f;
    glm::vec3 color = glm::vec3(0.10f, 0.33f, 0.62f) * (0.9f + 0.2f * noise(x, y, 106));
    return glm::vec4(ripple ? color * 1.35f : color, ripple ? 0.75f : 0.62f);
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
    // Dark green, in chunky clumps of darker and lighter leaves.
    glm::vec3 color = glm::vec3(0.17f, 0.46f, 0.15f) * (0.75f + 0.5f * noise(x, y, 109));
    return glm::vec4(noise(x >> 1, y >> 1, 110) > 0.8f ? color * 0.6f : color, 1.0f);
  }
  }
  return {1.0f, 0.0f, 1.0f, 1.0f};
}

} // namespace

std::vector<BlockType> makeBlockTypes() {
  return {
      {}, // BLOCK_AIR (never drawn)
      {.topTile = TILE_STONE, .sideTile = TILE_STONE, .bottomTile = TILE_STONE},         // STONE
      {.topTile = TILE_DIRT, .sideTile = TILE_DIRT, .bottomTile = TILE_DIRT},            // DIRT
      {.topTile = TILE_GRASS_TOP, .sideTile = TILE_GRASS_SIDE, .bottomTile = TILE_DIRT}, // GRASS
      {.topTile = TILE_SAND, .sideTile = TILE_SAND, .bottomTile = TILE_SAND},            // SAND
      {.topTile = TILE_WATER, .sideTile = TILE_WATER, .bottomTile = TILE_WATER, .translucent = true, .fluid = true,
       .reflective = true, .height = static_cast<uint8_t>(WATER_SURFACE_HEIGHT * 16.0f)}, // WATER: never a whole block tall
      {.topTile = TILE_GLASS, .sideTile = TILE_GLASS, .bottomTile = TILE_GLASS, .translucent = true}, // GLASS
      {.topTile = TILE_SNOW, .sideTile = TILE_SNOW, .bottomTile = TILE_SNOW, .height = 2},            // SNOW: a layer on top of a block
      {.topTile = TILE_IRON_ORE, .sideTile = TILE_IRON_ORE, .bottomTile = TILE_IRON_ORE},             // IRON_ORE
      {.topTile = TILE_COPPER_ORE, .sideTile = TILE_COPPER_ORE, .bottomTile = TILE_COPPER_ORE},       // COPPER_ORE
      {.topTile = TILE_COAL_ORE, .sideTile = TILE_COAL_ORE, .bottomTile = TILE_COAL_ORE},             // COAL_ORE
      {.topTile = TILE_LOG_END, .sideTile = TILE_LOG_BARK, .bottomTile = TILE_LOG_END},               // LOG
      {.topTile = TILE_LEAVES, .sideTile = TILE_LEAVES, .bottomTile = TILE_LEAVES},                   // LEAVES
  };
}

std::vector<uint8_t> makeBlockTiles() {
  std::vector<uint8_t> pixels(std::size_t{TILE_COUNT} * TILE_SIZE * TILE_SIZE * 4);
  for (uint32_t tile = 0; tile < TILE_COUNT; ++tile) {
    // Most tiles get a slightly darker rim so the block grid stays readable; on water it would show up as a
    // grid across the surface, and glass draws its own frame.
    bool rim = tile != TILE_WATER && tile != TILE_GLASS;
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
