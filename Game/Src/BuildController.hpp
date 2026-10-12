#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Brush.hpp"
#include "Engine/BinaryIO.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/World.hpp"
#include "Factory.hpp"
#include "InventoryWindow.hpp"
#include "Props.hpp"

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
 *
 * The brush makes that more than one block: a width (a square, or a disc, of blocks across the face that is aimed at, [ and ] change it) and a depth
 * (how many blocks into the ground a break goes, or out from the face a place goes; - and = change it), and Tab changes the shape. A box
 * outline around everything the next click would change is drawn when it is more than one block.
 *
 * It also puts models (Props) anywhere: with one chosen from the menu, a right click puts it where the cursor points (on the grid of a fraction of a
 * block, or not on a grid at all), `,` and `.` turn it (by 15 degrees, or 90 with shift), and a left click on a model takes it away (what a chest or machine
 * held goes to the player's inventory). A right click on a chest or machine opens its window, and I the inventory's. The things placed are drawn from here
 * every frame.
 *
 * Placing a model costs what its `cost` in models.ini says, taken from the inventory, and taking one away gives that back; "Free building" in the menu (on to begin
 * with) turns that off.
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

  /** @brief The widest and deepest the brush can be, in blocks. */
  static constexpr int MAX_BRUSH = 9;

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
   * @brief Add a block to the ones the player can place (it comes last in the menu).
   * @param choice The block and its name.
   */
  void addChoice(Choice choice) { choices.push_back(std::move(choice)); }

  /**
   * @brief The blocks the player can place, in the order of the menu.
   */
  std::vector<Choice> const &getChoices() const { return choices; }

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
   * @brief Give the controller the models that can be placed (it draws them every frame and places and takes away the player's).
   * @param newProps The models; they must outlive the controller. Null: none.
   */
  void setProps(Props *newProps) { props = newProps; }

  /**
   * @brief Give the controller the factory (it draws the items on the belts, joins a machine that is placed to a port that is near, and says what the machine
   * that is pointed at is doing).
   * @param newFactory The factory; it must outlive the controller. Null: none.
   */
  void setFactory(Factory *newFactory) { factory = newFactory; }

  /**
   * @brief Give the controller the windows for carrying items (I opens the inventory, a right click on a chest or machine opens its window, and what a chest or
   * machine that is taken away held goes into the inventory).
   * @param newWindow The windows; they must outlive the controller. Null: none.
   */
  void setInventoryWindow(InventoryWindow *newWindow) { inventoryWindow = newWindow; }

  /**
   * @brief Write which block is chosen to place.
   * @param out Where to write.
   */
  void writeState(BinaryWriter &out) const {
    out.writeU32(static_cast<uint32_t>(chosen));
    // (The brush follows the chosen block: saves from before it was made end after that.)
    out.writeU8(static_cast<uint8_t>(brushWidth));
    out.writeU8(static_cast<uint8_t>(brushDepth));
    out.writeU8(static_cast<uint8_t>(brushShape));
    out.writeU8(freeBuilding ? 1 : 0);
  }

  /**
   * @brief Restore which block is chosen to place.
   * @param in The saved state.
   */
  void readState(BinaryReader &in) {
    std::size_t saved = in.readU32();
    chosen = saved < choices.size() ? saved : 0;
    if (in.remaining() >= 3) {
      brushWidth = std::clamp<int>(in.readU8(), 1, MAX_BRUSH);
      brushDepth = std::clamp<int>(in.readU8(), 1, MAX_BRUSH);
      brushShape = in.readU8() == 1 ? BrushShape::Round : BrushShape::Square;
      if (in.remaining() >= 1) {
        freeBuilding = in.readU8() != 0;
      }
    }
  }

  /** @brief Set how many blocks across the brush is (1 to MAX_BRUSH). */
  void setBrushWidth(int blocks) { brushWidth = std::clamp(blocks, 1, MAX_BRUSH); }

  /** @brief Set how many blocks deep the brush is (1 to MAX_BRUSH). */
  void setBrushDepth(int blocks) { brushDepth = std::clamp(blocks, 1, MAX_BRUSH); }

  /** @brief Set the shape of the brush's footprint. */
  void setBrushShape(BrushShape shape) { brushShape = shape; }

  /**
   * @brief The blocks a click would change.
   * @param first The block at the aimed face's side the brush starts from: the one that is aimed at (to break) or the one in front of the face (to place).
   * @param normal The normal of the face that was aimed at (zero: it counts as the top).
   * @param outward True to go out from the face (placing), false to go into the ground (breaking).
   * @return The positions, the first one at `first`.
   */
  std::vector<glm::ivec3> brushCells(glm::ivec3 const &first, glm::ivec3 const &normal, bool outward) const;

private:
  Engine &engine;
  Entity *outline;
  std::vector<Choice> choices;
  float reach;
  // The inventory the cost of a model is taken from, if there is one and building is not free.
  Inventory *payingInventory() const { return freeBuilding || !inventoryWindow ? nullptr : &inventoryWindow->getInventory(); }
  // What a model costs, as the text of the status line and the menu ("6 Iron ingot, 2 Copper ingot"); empty if it is free.
  std::string costText(uint32_t kind) const;
  std::size_t chosen = 0;
  // Chooses the next (1) or the previous (-1) of the blocks and then the models that can be placed, round the end.
  void cycleChoice(int step);
  int brushWidth = 1;
  int brushDepth = 1;
  BrushShape brushShape = BrushShape::Square;
  std::function<std::string(glm::ivec3)> placeNamer;
  // The models: the kinds and the ones placed, which kind is chosen to place (none: blocks are), which way it faces (radians), how much bigger than it
  // is it is made, and which of SNAP_STEPS its position is rounded to.
  Props *props = nullptr;
  Factory *factory = nullptr;
  InventoryWindow *inventoryWindow = nullptr;
  // The machine that is pointed at as of the last update, if any (its id).
  std::optional<uint32_t> aimedProp;
  // Whether placing a model costs nothing (and taking it away gives nothing back).
  bool freeBuilding = true;
  // What the model that is about to be placed would do where it is (a miner: how much ore it reaches), for the status line.
  std::string placementHint;
  std::optional<uint32_t> chosenProp;
  float propYaw = 0.0f;
  float propScale = 1.0f;
  int propSnap = 3;
  // What is typed in the menu's search box: the blocks and models whose names have it in them are listed.
  std::array<char, 64> search{};
  // The block under the cursor as of the last update, if any.
  std::optional<BlockHit> target;
};
