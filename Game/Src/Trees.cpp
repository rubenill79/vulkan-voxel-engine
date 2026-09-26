#include "Trees.hpp"

#include <algorithm>
#include <cstdlib>

#include "Engine/Chunk.hpp"

namespace {

std::size_t blockIndex(int x, int y, int z) {
  return (static_cast<std::size_t>(z) * CHUNK_SIZE + static_cast<std::size_t>(y)) * CHUNK_SIZE + static_cast<std::size_t>(x);
}

bool isLeaves(BlockId id) {
  return id == LEAVES || id == BIRCH_LEAVES || id == SPRUCE_LEAVES || id == ACACIA_LEAVES || id == JUNGLE_LEAVES ||
         id == DARK_LEAVES;
}

bool isLog(BlockId id) {
  return id == LOG || id == BIRCH_LOG || id == SPRUCE_LOG || id == ACACIA_LOG || id == JUNGLE_LOG || id == DARK_LOG;
}

// Put a block of a tree in the column of blocks, if it is inside it and there is room.
struct Column {
  std::vector<BlockId> &blocks;
  int worldHeight;

  void put(int x, int y, int z, BlockId id) const {
    if (x < 0 || x >= CHUNK_SIZE || y < 0 || y >= CHUNK_SIZE || z < 0 || z >= worldHeight) {
      return;
    }
    BlockId &block = blocks[blockIndex(x, y, z)];
    if (block == BLOCK_AIR || (isLog(id) && isLeaves(block))) {
      block = id;
    }
  }

  // The leaves of one layer, in the cells around a point that a test lets through (it is given the distances along x and y).
  template <typename Test> void layer(int centerX, int centerY, int z, BlockId leaves, int radius, Test const &test) const {
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (test(dx, dy)) {
          put(centerX + dx, centerY + dy, z, leaves);
        }
      }
    }
  }

  void trunk(int x, int y, int from, int to, BlockId log) const {
    for (int z = from; z <= to; ++z) {
      put(x, y, z, log);
    }
  }
};

// A round-topped tree: a trunk of four to six logs with a rounded crown of leaves.
void plantOak(Column const &column, int x, int y, int ground, uint32_t variation) {
  int top = ground + 3 + static_cast<int>(variation % 3);
  if (top + 3 > column.worldHeight) {
    return;
  }
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      bool corner = std::abs(dx) == 2 && std::abs(dy) == 2;
      if (!corner) {
        column.put(x + dx, y + dy, top - 1, LEAVES);
        column.put(x + dx, y + dy, top, LEAVES);
      }
      if (std::abs(dx) <= 1 && std::abs(dy) <= 1) {
        column.put(x + dx, y + dy, top + 1, LEAVES);
      }
      if (std::abs(dx) + std::abs(dy) <= 1) {
        column.put(x + dx, y + dy, top + 2, LEAVES);
      }
    }
  }
  column.trunk(x, y, ground, top, LOG);
}

// A slim tree with a pale trunk and a small, tall crown; `extra` makes the tall kind.
void plantBirch(Column const &column, int x, int y, int ground, uint32_t variation, int extra) {
  int top = ground + 4 + extra + static_cast<int>(variation % 3);
  if (top + 3 > column.worldHeight) {
    return;
  }
  column.layer(x, y, top - 2, BIRCH_LEAVES, 1, [](int dx, int dy) { return std::abs(dx) + std::abs(dy) <= 1; });
  column.layer(x, y, top - 1, BIRCH_LEAVES, 2, [](int dx, int dy) { return std::abs(dx) + std::abs(dy) <= 2; });
  column.layer(x, y, top, BIRCH_LEAVES, 2, [](int dx, int dy) { return std::abs(dx) + std::abs(dy) <= 2; });
  column.layer(x, y, top + 1, BIRCH_LEAVES, 1, [](int dx, int dy) { return std::abs(dx) + std::abs(dy) <= 1; });
  column.put(x, y, top + 2, BIRCH_LEAVES);
  column.trunk(x, y, ground, top + 1, BIRCH_LOG);
}

// A conifer: a trunk with a cone of leaves that widens downwards; the tall kind is taller and wider.
void plantSpruce(Column const &column, int x, int y, int ground, uint32_t variation, bool tall) {
  int trunk = tall ? 9 + static_cast<int>(variation % 4) : 5 + static_cast<int>(variation % 3);
  int top = ground + trunk - 1;
  if (top + 2 > column.worldHeight) {
    return;
  }
  int widest = tall ? 3 : 2;
  for (int layer = 0; layer <= trunk - 2; ++layer) {
    int radius = std::min(widest, (layer + 1) / 2);
    column.layer(x, y, top + 1 - layer, SPRUCE_LEAVES, radius, [&](int dx, int dy) { return std::abs(dx) + std::abs(dy) <= radius; });
  }
  column.trunk(x, y, ground, top, SPRUCE_LOG);
}

// A short tree with a dark trunk and a broad, flat crown.
void plantDarkOak(Column const &column, int x, int y, int ground, uint32_t variation) {
  int top = ground + 3 + static_cast<int>(variation % 2);
  if (top + 3 > column.worldHeight) {
    return;
  }
  auto disc = [](int limit) { return [limit](int dx, int dy) { return dx * dx + dy * dy <= limit; }; };
  column.layer(x, y, top - 1, DARK_LEAVES, 3, disc(9));
  column.layer(x, y, top, DARK_LEAVES, 3, disc(9));
  column.layer(x, y, top + 1, DARK_LEAVES, 2, disc(5));
  column.layer(x, y, top + 2, DARK_LEAVES, 1, disc(1));
  column.trunk(x, y, ground, top + 1, DARK_LOG);
}

// A savanna tree: a trunk that bends a block to one side on its way up, and a flat crown over the bend.
void plantAcacia(Column const &column, int x, int y, int ground, uint32_t variation) {
  int height = 4 + static_cast<int>(variation % 2);
  int top = ground + height;
  if (top + 2 > column.worldHeight) {
    return;
  }
  constexpr int DIRECTIONS[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  int const *direction = DIRECTIONS[(variation >> 3) & 3];
  int crownX = x + direction[0];
  int crownY = y + direction[1];
  column.layer(crownX, crownY, top, ACACIA_LEAVES, 2, [](int dx, int dy) { return std::abs(dx) < 2 || std::abs(dy) < 2; });
  column.layer(crownX, crownY, top + 1, ACACIA_LEAVES, 1, [](int, int) { return true; });
  column.trunk(x, y, ground, top - 2, ACACIA_LOG);
  column.trunk(crownX, crownY, top - 1, top, ACACIA_LOG);
}

// A tall rainforest tree with a big crown.
void plantJungle(Column const &column, int x, int y, int ground, uint32_t variation) {
  int top = ground + 7 + static_cast<int>(variation % 5);
  if (top + 3 > column.worldHeight) {
    return;
  }
  auto diamond = [](int limit) { return [limit](int dx, int dy) { return std::abs(dx) + std::abs(dy) <= limit; }; };
  column.layer(x, y, top - 1, JUNGLE_LEAVES, 3, diamond(4));
  column.layer(x, y, top, JUNGLE_LEAVES, 3, diamond(4));
  column.layer(x, y, top + 1, JUNGLE_LEAVES, 2, diamond(3));
  column.layer(x, y, top + 2, JUNGLE_LEAVES, 1, diamond(1));
  column.trunk(x, y, ground, top + 1, JUNGLE_LOG);
}

void plantCactus(Column const &column, int x, int y, int ground, uint32_t variation) {
  column.trunk(x, y, ground, ground + static_cast<int>(variation % 3), CACTUS);
}

} // namespace

bool treeGrowsOn(TreeKind kind, BlockId ground) {
  if (kind == TreeKind::Cactus) {
    return ground == SAND || ground == RED_SAND;
  }
  return ground == GRASS || ground == GRASS_COLD || ground == GRASS_DRY || ground == GRASS_LUSH || ground == PODZOL ||
         ground == MUD || ground == DIRT;
}

void plantTree(TreeKind kind, std::vector<BlockId> &blocks, int worldHeight, int x, int y, int ground, uint32_t variation) {
  Column const column{blocks, worldHeight};
  switch (kind) {
  case TreeKind::None:
    break;
  case TreeKind::Oak:
    plantOak(column, x, y, ground, variation);
    break;
  case TreeKind::Birch:
    plantBirch(column, x, y, ground, variation, 0);
    break;
  case TreeKind::TallBirch:
    plantBirch(column, x, y, ground, variation, 3);
    break;
  case TreeKind::Spruce:
    plantSpruce(column, x, y, ground, variation, false);
    break;
  case TreeKind::TallSpruce:
    plantSpruce(column, x, y, ground, variation, true);
    break;
  case TreeKind::DarkOak:
    plantDarkOak(column, x, y, ground, variation);
    break;
  case TreeKind::Acacia:
    plantAcacia(column, x, y, ground, variation);
    break;
  case TreeKind::Jungle:
    plantJungle(column, x, y, ground, variation);
    break;
  case TreeKind::Cactus:
    plantCactus(column, x, y, ground, variation);
    break;
  }
}
