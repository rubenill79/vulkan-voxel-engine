// Verbatim from vibe-coded 1af5ab2 (Core/Include/Engine/Chunk.hpp), a vendored reference for spike S3.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <glm/glm.hpp>

/**
 * @brief The number of blocks along each edge of a chunk.
 */
constexpr int CHUNK_SIZE = 16;

/**
 * @brief The number of blocks in a chunk.
 */
constexpr std::size_t CHUNK_VOLUME = static_cast<std::size_t>(CHUNK_SIZE) * CHUNK_SIZE * CHUNK_SIZE;

/**
 * @brief Identifies a block type. The engine only knows BLOCK_AIR; everything else is defined by
 * the game through a table indexed by BlockId.
 */
using BlockId = uint8_t;

/**
 * @brief How many colors of the land the game can give the blocks at a place (see BlockType::landTint).
 */
constexpr int MAX_LAND_TINTS = 4;

/**
 * @brief The colors of the land at a place, in linear light: the blocks that take one of them (BlockType::landTint, from 1) are
 * multiplied by it, so that the same block (grass, sand) looks as the place it is in does.
 */
using LandTints = std::array<glm::vec3, MAX_LAND_TINTS>;

/**
 * @brief The empty block: never drawn, never hides a neighbour's face.
 */
constexpr BlockId BLOCK_AIR = 0;

/**
 * @brief How a block type looks. Games supply a table of these indexed by BlockId.
 *
 * A tile is a layer of the texture array the world is drawn with (see World::setMaterial()).
 */
struct BlockType {
  /** @brief Multiplied with the tile's colors; white leaves them as they are. */
  glm::vec3 tint = {1.0f, 1.0f, 1.0f};
  /** @brief The tile on the faces that point up (+Z). */
  uint32_t topTile = 0;
  /** @brief The tile on the four faces that point sideways. */
  uint32_t sideTile = 0;
  /** @brief The tile on the faces that point down (-Z). */
  uint32_t bottomTile = 0;
  /**
   * @brief The block is see-through (water, glass): its faces are blended over what is behind them, they
   * don't hide the faces of the blocks next to them, and it casts no shadow. The tile's alpha says how
   * see-through it is.
   */
  bool translucent = false;
  /**
   * @brief The block is a liquid: picking rays pass through it (unless they ask to hit fluids), and blocks
   * can be placed into its space.
   */
  bool fluid = false;
  /**
   * @brief The block's top face mirrors the sky (water): see Water. Only worth setting on translucent blocks, whose
   * alpha the mirror image raises where the view is at a low angle.
   */
  bool reflective = false;
  /**
   * @brief The block's top face is smooth and shiny (ice): it reflects the world, but blurred, without the ripples of water, and less
   * of it (more the lower the angle it is seen from). Only worth setting on translucent blocks.
   */
  bool glossy = false;
  /**
   * @brief Which of the land's colors tints the block: 0 for none, else the number of the color (from 1) among the ones the game
   * gives for a place (see LandTintSampler). Each corner of a face has the color of the place it is at, so that the color changes
   * smoothly over the ground, across chunks and at the borders of biomes, and never block by block. The tint applies to the
   * pixels of the tile that are opaque (an alpha of 1); a tile pixel with an alpha of 0 is left as it is (the dirt on the side of
   * grass), and between them it is a share: see the fragment shader.
   */
  uint8_t landTint = 0;
  /**
   * @brief The block is a plant: it is drawn as two pictures of its top tile crossed through the middle of its space (with the pixels
   * whose alpha is under one half cut out) and not as a cube. It hides nothing beside it (its neighbours draw their faces as against
   * air), casts no shadow and is left out of the reflections, and a block put into or against it takes its place.
   */
  bool plant = false;
  /**
   * @brief The block is foliage that moves in the wind (leaves): the corners of its faces are moved by the wind in the vertex shader. A corner that is next to a
   * block that is not foliage (a log, the ground) stays where it is, so that nothing opens between them, and the shadows and the rays still see the block where it
   * stands (the lighting is worked out for the place it is meshed at, only the picture moves).
   */
  bool sways = false;
  /**
   * @brief How tall the block is, in sixteenths of a block from the bottom of its space (a layer of snow is 2). A block that is not
   * a whole block tall leaves the rest of its space free: it does not hide the faces of the blocks beside it above its height.
   * For a fluid it is how high the surface is when nothing is above it (water: 14, so that it is never a whole block tall, as in
   * Minecraft); with any block above it, a fluid fills its whole space.
   */
  uint8_t height = 16;
};

/**
 * @brief How far up its block the surface of water is, when nothing is above it: 14 sixteenths, as in Minecraft, so that water is
 * never a whole block tall (see BlockType::height). The levels the reflections are drawn at, and the sea of the far terrain, are this
 * far into the block.
 */
constexpr float WATER_SURFACE_HEIGHT = 14.0f / 16.0f;

/**
 * @brief Get the chunk that contains a block.
 * @param position A block position in world coordinates; may be negative.
 * @return The chunk coordinate. Chunk c holds the blocks from c * CHUNK_SIZE to (c + 1) * CHUNK_SIZE - 1
 * along each axis.
 */
inline glm::ivec3 chunkCoordOf(glm::ivec3 const &position) {
  // Floor division, so that block -1 is in chunk -1 rather than chunk 0.
  auto floorDivide = [](int value) {
    int quotient = value / CHUNK_SIZE;
    return value % CHUNK_SIZE < 0 ? quotient - 1 : quotient;
  };
  return {floorDivide(position.x), floorDivide(position.y), floorDivide(position.z)};
}

/**
 * @brief Get where a block is inside its chunk.
 * @param position A block position in world coordinates; may be negative.
 * @return The position relative to the chunk's first block, each coordinate from 0 to CHUNK_SIZE - 1.
 */
inline glm::ivec3 localCoordOf(glm::ivec3 const &position) {
  return position - chunkCoordOf(position) * CHUNK_SIZE;
}

/**
 * @brief A CHUNK_SIZE^3 cube of blocks, stored densely. Z is up.
 */
class Chunk {
public:
  /**
   * @brief Get the block at a position inside the chunk.
   * @param x The x coordinate, 0 <= x < CHUNK_SIZE.
   * @param y The y coordinate, 0 <= y < CHUNK_SIZE.
   * @param z The z coordinate, 0 <= z < CHUNK_SIZE.
   * @return The block, or BLOCK_AIR if the position is outside the chunk.
   */
  BlockId getBlock(int x, int y, int z) const {
    if (!inBounds(x, y, z)) {
      return BLOCK_AIR;
    }
    return blocks[index(x, y, z)];
  }

  /**
   * @brief Get the block at a position inside the chunk.
   * @param position The position, each coordinate from 0 to CHUNK_SIZE - 1.
   * @return The block, or BLOCK_AIR if the position is outside the chunk.
   */
  BlockId getBlock(glm::ivec3 const &position) const { return getBlock(position.x, position.y, position.z); }

  /**
   * @brief Set the block at a position inside the chunk.
   * @param position The position, each coordinate from 0 to CHUNK_SIZE - 1.
   * @param id The new block.
   */
  void setBlock(glm::ivec3 const &position, BlockId id) { setBlock(position.x, position.y, position.z, id); }

  /**
   * @brief Get all the blocks, x fastest, then y, then z.
   * @return The CHUNK_VOLUME blocks.
   */
  std::span<BlockId const> getBlocks() const { return blocks; }

  /**
   * @brief Replace all the blocks.
   * @param newBlocks CHUNK_VOLUME blocks, in the order getBlocks() returns them.
   * @throws std::invalid_argument If there aren't exactly CHUNK_VOLUME of them.
   */
  void setBlocks(std::span<BlockId const> newBlocks) {
    if (newBlocks.size() != blocks.size()) {
      throw std::invalid_argument("a chunk needs exactly CHUNK_VOLUME blocks!");
    }
    std::copy(newBlocks.begin(), newBlocks.end(), blocks.begin());
  }

  /**
   * @brief Set every block in the chunk.
   * @param id The block to fill the chunk with.
   */
  void fill(BlockId id) { blocks.fill(id); }

  /**
   * @brief Set the block at a position inside the chunk.
   * @param x The x coordinate, 0 <= x < CHUNK_SIZE.
   * @param y The y coordinate, 0 <= y < CHUNK_SIZE.
   * @param z The z coordinate, 0 <= z < CHUNK_SIZE.
   * @param id The new block.
   */
  void setBlock(int x, int y, int z, BlockId id) {
    if (!inBounds(x, y, z)) {
      throw std::out_of_range("block position is outside the chunk!");
    }
    blocks[index(x, y, z)] = id;
  }

private:
  std::array<BlockId, CHUNK_VOLUME> blocks{};

  static bool inBounds(int x, int y, int z) {
    return x >= 0 && x < CHUNK_SIZE && y >= 0 && y < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE;
  }

  static size_t index(int x, int y, int z) {
    return static_cast<size_t>(x) + static_cast<size_t>(y) * CHUNK_SIZE +
           static_cast<size_t>(z) * CHUNK_SIZE * CHUNK_SIZE;
  }
};
