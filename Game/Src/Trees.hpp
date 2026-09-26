#pragma once

#include <cstdint>
#include <vector>

#include "Biomes.hpp"
#include "Blocks.hpp"

/** @brief How far from its trunk (sideways) any tree puts a block. */
constexpr int TREE_REACH = 3;

/**
 * @brief Check whether a kind of tree grows on some ground.
 * @param kind The kind.
 * @param ground The block the tree would stand on.
 * @return True if it does: a cactus in sand, the others in earth.
 */
bool treeGrowsOn(TreeKind kind, BlockId ground);

/**
 * @brief Put a tree in a column of blocks (a chunk column: CHUNK_SIZE blocks wide and deep, worldHeight tall, x fastest, then y,
 * then z), where the part of it that lies in the column is.
 *
 * The trunk's foot may be outside the column (up to TREE_REACH blocks: that is how a tree reaches into the column next to it), and
 * what falls outside is left out. Leaves only fill air, and logs also replace leaves, so the outcome does not depend on the order the
 * trees are put in.
 * @param kind The kind of tree.
 * @param blocks The column's blocks.
 * @param worldHeight How tall the column is.
 * @param x The trunk's x, in the column's blocks (may be outside it).
 * @param y The trunk's y.
 * @param ground The height of the first block above the ground, where the trunk starts.
 * @param variation A number that varies the tree's height and shape.
 */
void plantTree(TreeKind kind, std::vector<BlockId> &blocks, int worldHeight, int x, int y, int ground, uint32_t variation);
