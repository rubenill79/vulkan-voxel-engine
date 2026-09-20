#include "WorldGenerator.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <glm/glm.hpp>

#include "Blocks.hpp"

namespace {

// How much of the world's height the sea reaches, and above which the ground turns to bare rock.
constexpr float SEA_LEVEL_FRACTION = 0.40f;
constexpr float ROCK_LEVEL_FRACTION = 0.80f;

// Ground this close to the sea is beach (and the sea floor is sand), and a slope this steep between
// neighbouring columns is a cliff of bare stone.
constexpr int BEACH_HEIGHT = 1;
constexpr int CLIFF_SLOPE = 3;

uint32_t hashLattice(int x, int y, uint32_t seed) {
  uint32_t hash = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
  hash = (hash ^ (hash >> 13)) * 1274126177u;
  return hash ^ (hash >> 16);
}

float smootherStep(float t) {
  return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

// Classic gradient (Perlin) noise: smooth, with values from about -1 to 1 and features about one unit across.
float gradientNoise(float x, float y, uint32_t seed) {
  // Sixteen unit gradients around the circle.
  static const std::array<glm::vec2, 16> GRADIENTS = [] {
    std::array<glm::vec2, 16> gradients;
    for (std::size_t i = 0; i < gradients.size(); ++i) {
      float angle = static_cast<float>(i) * (6.2831853f / 16.0f);
      gradients[i] = {std::cos(angle), std::sin(angle)};
    }
    return gradients;
  }();

  int x0 = static_cast<int>(std::floor(x));
  int y0 = static_cast<int>(std::floor(y));
  float fx = x - static_cast<float>(x0);
  float fy = y - static_cast<float>(y0);
  auto corner = [&](int ix, int iy, float dx, float dy) {
    glm::vec2 const &gradient = GRADIENTS[hashLattice(ix, iy, seed) & 15u];
    return gradient.x * dx + gradient.y * dy;
  };
  float u = smootherStep(fx);
  float v = smootherStep(fy);
  float bottom = glm::mix(corner(x0, y0, fx, fy), corner(x0 + 1, y0, fx - 1.0f, fy), u);
  float top = glm::mix(corner(x0, y0 + 1, fx, fy - 1.0f), corner(x0 + 1, y0 + 1, fx - 1.0f, fy - 1.0f), u);
  return glm::mix(bottom, top, v) * 1.4142f;
}

// Layers of noise, each twice as fine and half as strong as the one before; from about -1 to 1.
float fractalNoise(float x, float y, int octaves, uint32_t seed) {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  float frequency = 1.0f;
  for (int i = 0; i < octaves; ++i) {
    sum += amplitude * gradientNoise(x * frequency, y * frequency, seed + static_cast<uint32_t>(i) * 101u);
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0f;
  }
  return sum / total;
}

// Like fractalNoise but folded into sharp ridges: from 0 (valleys) to 1 (crests).
float ridgedNoise(float x, float y, int octaves, uint32_t seed) {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  float frequency = 1.0f;
  for (int i = 0; i < octaves; ++i) {
    float ridge = 1.0f - std::abs(gradientNoise(x * frequency, y * frequency, seed + static_cast<uint32_t>(i) * 131u));
    sum += amplitude * ridge * ridge;
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0f;
  }
  return sum / total;
}

} // namespace

WorldGenerator::WorldGenerator(uint32_t seed, int heightInBlocks)
    : seed(seed), heightInBlocks(heightInBlocks),
      seaLevel(std::clamp(static_cast<int>(std::lround(SEA_LEVEL_FRACTION * static_cast<float>(heightInBlocks))), 1,
                          heightInBlocks - 1)) {}

float WorldGenerator::terrainHeight(float x, float y) const {
  // Bend the coordinates a little, so coastlines and ridges wind instead of following the noise grid.
  float warpedX = x + 70.0f * fractalNoise(x * 0.004f, y * 0.004f, 2, seed + 1);
  float warpedY = y + 70.0f * fractalNoise(x * 0.004f + 31.4f, y * 0.004f - 17.2f, 2, seed + 2);

  float continent = fractalNoise(warpedX * 0.0022f, warpedY * 0.0022f, 4, seed + 3); // broad land and sea
  float hills = fractalNoise(warpedX * 0.010f, warpedY * 0.010f, 4, seed + 4);
  float ranges = ridgedNoise(warpedX * 0.005f, warpedY * 0.005f, 4, seed + 5);
  float detail = fractalNoise(warpedX * 0.05f, warpedY * 0.05f, 2, seed + 6);

  // Mountain ranges only rise well inland, where the continent noise is high.
  float inland = glm::smoothstep(0.0f, 0.5f, continent);
  float height = 0.46f + 0.30f * continent + 0.07f * hills + 0.28f * inland * ranges + 0.015f * detail;

  float blocks = 1.0f + std::clamp(height, 0.0f, 1.0f) * static_cast<float>(heightInBlocks - 2);
  return blocks;
}

std::vector<std::optional<Chunk>> WorldGenerator::generateColumn(glm::ivec2 column, int layers) const {
  // The ground height of every block column of the chunk column and a one-block border, for the slopes.
  constexpr int SIZE = CHUNK_SIZE + 2;
  std::array<int, SIZE * SIZE> heights;
  for (int y = 0; y < SIZE; ++y) {
    for (int x = 0; x < SIZE; ++x) {
      float worldX = static_cast<float>(column.x * CHUNK_SIZE + x - 1);
      float worldY = static_cast<float>(column.y * CHUNK_SIZE + y - 1);
      heights[static_cast<std::size_t>(y * SIZE + x)] =
          std::clamp(static_cast<int>(std::lround(terrainHeight(worldX, worldY))), 1, heightInBlocks);
    }
  }
  auto heightAt = [&](int x, int y) { return heights[static_cast<std::size_t>((y + 1) * SIZE + (x + 1))]; };

  int rockLevel = static_cast<int>(std::lround(ROCK_LEVEL_FRACTION * static_cast<float>(heightInBlocks)));

  std::vector<Chunk> chunks(static_cast<std::size_t>(layers));
  std::vector<bool> hasBlocks(static_cast<std::size_t>(layers), false);
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = heightAt(x, y);
      int slope = std::max({std::abs(height - heightAt(x + 1, y)), std::abs(height - heightAt(x - 1, y)),
                            std::abs(height - heightAt(x, y + 1)), std::abs(height - heightAt(x, y - 1))});

      // What the top of the ground is made of, and how many blocks deep it goes before it's stone.
      BlockId top = GRASS;
      BlockId under = DIRT;
      int depth = 3;
      if (height <= seaLevel + BEACH_HEIGHT) {
        top = under = SAND;
        depth = 4;
      } else if (slope >= CLIFF_SLOPE || height >= rockLevel) {
        top = under = STONE;
      }

      // Ground up to `height`, then water up to the sea level.
      int highest = std::min(std::max(height, seaLevel), layers * CHUNK_SIZE);
      for (int z = 0; z < highest; ++z) {
        BlockId id = WATER;
        if (z < height) {
          id = z == height - 1 ? top : z >= height - depth ? under : STONE;
        }
        std::size_t layer = static_cast<std::size_t>(z / CHUNK_SIZE);
        chunks[layer].setBlock(x, y, z % CHUNK_SIZE, id);
        hasBlocks[layer] = true;
      }
    }
  }

  std::vector<std::optional<Chunk>> result(static_cast<std::size_t>(layers));
  for (std::size_t layer = 0; layer < result.size(); ++layer) {
    if (hasBlocks[layer]) {
      result[layer] = std::move(chunks[layer]);
    }
  }
  return result;
}
