#include "Terrain.hpp"

#include <algorithm>

#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Math/Noise.hpp"
#include "Math/Scalar.hpp"

namespace s3 {

namespace {

// The ground: a wide continental shape, and ridged mountains that only rise on the land.
constexpr double continentScale = 1.0 / 256.0;
constexpr double mountainScale = 1.0 / 128.0;
// The caves: a noise in space, thresholded.
constexpr double caveScaleXY = 0.045;
constexpr double caveScaleZ = 0.06;
constexpr float caveThreshold = 0.2f;
constexpr int snowLine = 92;
constexpr int soilDepth = 4;

constexpr std::uint32_t mountainSeed = 17u;
constexpr std::uint32_t caveSeed = 99u;
constexpr std::uint32_t plantSeed = 3u;
constexpr std::uint32_t tintSeed = 5u;

} // namespace

std::vector<BlockType> makeBlockTypes() {
  std::vector<BlockType> types(blockTypeCount);
  types[Stone] = {.topTile = 1, .sideTile = 1, .bottomTile = 1};
  types[Dirt] = {.topTile = 2, .sideTile = 2, .bottomTile = 2};
  types[Grass] = {.topTile = 3, .sideTile = 4, .bottomTile = 2, .landTint = 1};
  types[Sand] = {.topTile = 5, .sideTile = 5, .bottomTile = 5};
  types[Water] = {.topTile = 6,
                  .sideTile = 6,
                  .bottomTile = 6,
                  .translucent = true,
                  .fluid = true,
                  .reflective = true,
                  .height = 14};
  types[Snow] = {.topTile = 7, .sideTile = 7, .bottomTile = 7, .height = 2};
  types[TallGrass] = {.topTile = 8, .sideTile = 8, .bottomTile = 8, .landTint = 1, .plant = true};
  return types;
}

ColumnInfo generateColumn(glm::ivec2 coordinate, std::uint32_t seed, Column &column) noexcept {
  for (Chunk &chunk : column) {
    chunk.fill(Air);
  }
  auto const set = [&column](int x, int y, int z, BlockId id) noexcept {
    column[static_cast<std::size_t>(z / CHUNK_SIZE)].setBlock(x, y, z % CHUNK_SIZE, id);
  };

  ColumnInfo info;
  info.lowest = CHUNK_SIZE * columnLayers;
  int const baseX = coordinate.x * CHUNK_SIZE;
  int const baseY = coordinate.y * CHUNK_SIZE;
  for (int localY = 0; localY < CHUNK_SIZE; ++localY) {
    for (int localX = 0; localX < CHUNK_SIZE; ++localX) {
      int const worldX = baseX + localX;
      int const worldY = baseY + localY;
      double const x = worldX;
      double const y = worldY;

      float const continent = math::noise::fractal(x * continentScale, y * continentScale, 4, seed);
      float const mountain = math::noise::ridged(x * mountainScale, y * mountainScale, 4, seed + mountainSeed);
      float const rise = math::smoothstep(-0.1f, 0.25f, continent);
      float const height = 44.0f + 60.0f * continent + 80.0f * mountain * rise;
      int const surface = static_cast<int>(std::clamp<std::int64_t>(math::floorToInt64(height), 2, 124));
      info.lowest = std::min(info.lowest, surface);
      info.highest = std::max(info.highest, surface);

      bool const beach = surface <= seaLevel + 1;
      bool const snowy = surface >= snowLine;
      BlockId const top = beach ? Sand : snowy ? Stone : Grass;
      BlockId const soil = beach ? Sand : snowy ? Stone : Dirt;
      for (int z = 0; z <= surface; ++z) {
        BlockId id = z == surface ? top : z > surface - soilDepth ? soil : Stone;
        if (z >= 3 && z <= surface - soilDepth) {
          float const cave = math::noise::gradient(x * caveScaleXY, y * caveScaleXY, z * caveScaleZ, seed + caveSeed);
          if (cave > caveThreshold) {
            id = Air;
            ++info.caveBlocks;
          }
        }
        set(localX, localY, z, id);
      }
      for (int z = surface + 1; z <= seaLevel; ++z) {
        set(localX, localY, z, Water);
      }
      if (snowy) {
        set(localX, localY, surface + 1, Snow);
      } else if (top == Grass && ((math::hash(worldX, worldY, seed + plantSeed) >> 8) & 7u) == 0u) {
        set(localX, localY, surface + 1, TallGrass);
      }
    }
  }
  return info;
}

LandTints landTints(int x, int y, std::uint32_t seed) noexcept {
  float const noise = math::noise::fractal(x * (1.0 / 96.0), y * (1.0 / 96.0), 2, seed + tintSeed);
  float const t = math::clamp(0.5f + 0.5f * noise, 0.0f, 1.0f);
  LandTints tints;
  tints.fill(glm::vec3(1.0f));
  tints[0] = glm::vec3(math::mix(0.25f, 0.55f, t), math::mix(0.55f, 0.50f, t), math::mix(0.12f, 0.20f, t));
  return tints;
}

} // namespace s3
