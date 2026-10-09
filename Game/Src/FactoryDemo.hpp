#pragma once

#include <functional>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/Chunk.hpp"
#include "Factory.hpp"
#include "Inventory.hpp"
#include "Props.hpp"

/**
 * @brief One model of the factory demo: where it goes, relative to the demo's origin (a block's middle), and how it is turned.
 */
struct DemoPiece {
  /** @brief The model's id (its file's name in lower case); a piece whose model is not in the game is left out. */
  char const *model;
  /** @brief East, in blocks. */
  float x;
  /** @brief North, in blocks. */
  float y;
  /** @brief The turn, in degrees (counter-clockwise seen from above; 0 faces east). */
  float yaw;
  /** @brief For a chest, or a machine that burns fuel: an item model's id to start it with some of, and how many. */
  char const *stockItem = nullptr;
  uint32_t stockCount = 0;
  /** @brief For a miner: the block of the patch under it ("coal_ore"; iron ore if left out). */
  char const *patch = nullptr;
  /** @brief How many blocks higher than the platform it stands, on a block of stone that is put under it (a belt on the top of a bridge). */
  float lift = 0.0f;
};

/**
 * @brief The factory demo: three miners (each on a patch of iron ore that it digs, and uses up) that feed a merger, a splitter that shares what comes out between a smelter on each side and a chest, the smelters' ingots
 * and the rest joined again by another merger and a sorter into two chests (the ingots at its left), a miner on a patch of coal for each smelter, which burns it, and, apart, a chest that unloads the ore in it onto a belt to a smelter of its own
 * (and one that unloads coal to its hatch) and a chest, to try by hand, a line that makes circuits (a press makes gears, a wire drawer wire, an assembler takes both on inputs of its own), a coal generator with its
 * chest of coal and two poles that give the machines and the miners their power, and a bridge of two slopes. A few crates, pipes and lamps stand around. It uses the sample models of the content folder (belt,
 * belt_left, belt_right, belt_up, belt_down, merger, splitter, sorter, miner, smelter, chest, unloader, press, wire_drawer, assembler, generator, pole, crate, copper_pipe, lamp).
 */
std::vector<DemoPiece> const &factoryDemoPieces();

/** @brief The corners of the flat ground the demo stands on, relative to its origin, both included. */
constexpr glm::ivec2 FACTORY_DEMO_LOW{-5, -7};
constexpr glm::ivec2 FACTORY_DEMO_HIGH{13, 9};

/**
 * @brief How the demo reaches the blocks of the world (so that it can be tried without a world).
 */
struct DemoGround {
  std::function<BlockId(glm::ivec3 const &)> get;
  std::function<void(glm::ivec3 const &, BlockId)> set;
  /** @brief Whether a block is ground to stand on (not air, water or a plant). */
  std::function<bool(BlockId)> solid;
};

/**
 * @brief Make the ground for the demo flat: a platform of stone (gravel at its edge, at least four blocks thick) whose top blocks are at height `top`, filled down to
 * the ground under it, with everything above it cleared, and a patch of iron ore under each miner for it to dig.
 * @param ground The world's blocks.
 * @param origin The block the demo's origin is in (x and y).
 * @param top The z of the platform's top blocks.
 */
void prepareFactoryDemoGround(DemoGround const &ground, glm::ivec2 const &origin, int top);

/**
 * @brief Put the demo's models on the platform (standing on `top`): whatever models stood on its ground before are taken away first, their contents going into the
 * inventory, so that doing it twice gives one demo.
 * @return How many models were placed.
 */
int placeFactoryDemo(Props &props, Factory &factory, Inventory &inventory, glm::ivec2 const &origin, int top);
