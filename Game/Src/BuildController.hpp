#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Engine/BinaryIO.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/World.hpp"

/**
 * @brief Build the outline drawn around the block the player is pointing at.
 *
 * Twelve thin bars along the edges of a unit cube, a little bigger than the block so the block doesn't
 * hide them. Draw it at the block's position.
 * @param tile The tile (texture array layer) to draw it with; it should be a plain light one, because
 * the outline's color comes from the vertices.
 * @return The mesh geometry.
 */
MeshData makeBlockOutline(uint32_t tile);

/**
 * @brief Lets the player break and place blocks with the mouse.
 *
 * Left click breaks the block under the cursor, right click places the chosen block against the face under
 * the cursor, and keys 1 to 9 (or the "Build" menu) choose which block to place. The block under
 * the cursor is marked by an outline entity that this component moves around.
 */
class BuildController final : public Component {
public:
  /**
   * @brief A block the player can place.
   */
  struct Choice {
    BlockId block;
    std::string name;
  };

  /**
   * @brief Create a controller.
   * @param engine The engine, for the cursor ray, the input and the world (must outlive the controller).
   * @param outline The entity that marks the targeted block: it needs a TransformComponent, and is hidden
   * while nothing is targeted.
   * @param choices The blocks the player can place; the first one is chosen at the start.
   * @param reach How far from the camera the player can target blocks.
   */
  BuildController(Engine &engine, Entity *outline, std::vector<Choice> choices, float reach);

  void update(float deltaTime) override;

  /**
   * @brief Add the contents of the "Build" menu (the controls and the blocks to choose from) to the menu that is open.
   */
  void drawMenu();

  /**
   * @brief Say what is chosen to place and what the cursor points at, for the menu bar to show.
   * @return The text; empty if there is nothing to say.
   */
  std::string getStatus() const;

  /**
   * @brief Say the name of the place a block is in, which the status shows next to the block the cursor points at.
   * @param namer Gets the block's position and returns the name (an empty one shows nothing).
   */
  void setPlaceNamer(std::function<std::string(glm::ivec3)> namer) { placeNamer = std::move(namer); }

  /**
   * @brief Set how far from the camera blocks can be targeted.
   * @param newReach The distance, in blocks.
   */
  void setReach(float newReach) { reach = newReach; }

  /**
   * @brief Write which block is chosen to place.
   * @param out Where to write.
   */
  void writeState(BinaryWriter &out) const { out.writeU32(static_cast<uint32_t>(chosen)); }

  /**
   * @brief Restore which block is chosen to place.
   * @param in The saved state.
   */
  void readState(BinaryReader &in) {
    std::size_t saved = in.readU32();
    chosen = saved < choices.size() ? saved : 0;
  }

private:
  Engine &engine;
  Entity *outline;
  std::vector<Choice> choices;
  float reach;
  std::size_t chosen = 0;
  std::function<std::string(glm::ivec3)> placeNamer;
  // The block under the cursor as of the last update, if any.
  std::optional<BlockHit> target;
};
