#pragma once

#include <cstdint>
#include <optional>

#include "Factory.hpp"
#include "Inventory.hpp"
#include "Props.hpp"

/**
 * @brief The windows for carrying items by hand: what the player carries, and what a chest or machine holds, with buttons to take items out of it and put some in.
 *
 * The inventory window is opened with I (or from the Build menu); the one for a chest or machine is opened by a right click on it (BuildController), shows what
 * it is doing and what is inside, and closes by itself when it is taken away.
 */
class InventoryWindow {
public:
  /**
   * @brief Make the windows (nothing is shown until they are opened).
   * @param props The models (the items' names come from their kinds); it must outlive the window.
   * @param factory The machines and chests; it must outlive the window.
   * @param inventory What the player carries; it must outlive the window.
   */
  InventoryWindow(Props &props, Factory &factory, Inventory &inventory) : props(props), factory(factory), inventory(inventory) {}

  /** @brief Draw the windows that are open (call it every frame from the GUI function). */
  void drawGui();

  /** @brief Show the inventory window if it is hidden, hide it if it is shown. */
  void toggle() { showInventory = !showInventory; }

  /** @brief Whether the inventory window is shown (for a menu's check box). */
  bool &visible() { return showInventory; }

  /** @brief Open the window of a chest or machine (it shows what is inside and lets the player take and put items). */
  void openMachine(uint32_t propId) { machine = propId; }

  /** @brief What the player carries. */
  Inventory &getInventory() { return inventory; }

private:
  Props &props;
  Factory &factory;
  Inventory &inventory;
  bool showInventory = false;
  std::optional<uint32_t> machine;

  void drawInventory();
  void drawMachine();
  std::string itemName(uint32_t kind) const;
};
