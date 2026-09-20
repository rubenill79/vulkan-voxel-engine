#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <glm/glm.hpp>

/**
 * @brief The number of blocks along each edge of a chunk.
 */
constexpr int CHUNK_SIZE = 16;

/**
 * @brief Identifies a block type. The engine only knows BLOCK_AIR; everything else is defined by
 * the game through a table indexed by BlockId.
 */
using BlockId = uint8_t;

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
};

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
  std::array<BlockId, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE> blocks{};

  static bool inBounds(int x, int y, int z) {
    return x >= 0 && x < CHUNK_SIZE && y >= 0 && y < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE;
  }

  static size_t index(int x, int y, int z) {
    return static_cast<size_t>(x) + static_cast<size_t>(y) * CHUNK_SIZE +
           static_cast<size_t>(z) * CHUNK_SIZE * CHUNK_SIZE;
  }
};
