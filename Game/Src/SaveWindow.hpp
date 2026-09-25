#pragma once

#include <array>
#include <string>
#include <vector>

#include "Engine/Engine.hpp"

/**
 * @brief The "Save / Load" window: a name to save under, and a list of the saves that exist to load or delete.
 *
 * It only asks the engine to save and load (Engine::requestSave() and friends); the engine does it at the start
 * of the next frame. F9 and F11 quick-save and quick-load a save called "quicksave" without the window. It is closed
 * until the menu's "Saves..." item opens it.
 */
class SaveWindow {
public:
  /**
   * @brief Create the window.
   * @param engine The engine that saves and loads (must outlive the window).
   */
  explicit SaveWindow(Engine &engine);

  /**
   * @brief Add the window to the current ImGui frame, if it is open.
   */
  void drawGui();

  /**
   * @brief Get whether the window is open, to open or close it (the menu's "Saves..." item does).
   * @return The flag; it is false at the start, and set to false when the window's close button is pressed.
   */
  bool &visible() { return open; }

private:
  Engine &engine;
  bool open = false;
  std::array<char, 64> name{};
  std::vector<SaveInfo> saves;
  double lastRefresh = -1.0e9;
  // The save whose delete button was pressed once; pressing it again deletes it.
  std::string confirmingDelete;

  void refresh();
};
