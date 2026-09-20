#pragma once

#include <array>
#include <string>
#include <vector>

#include "Engine/Engine.hpp"

/**
 * @brief The "Save / Load" window: a name to save under, and a list of the saves that exist to load or delete.
 *
 * It only asks the engine to save and load (Engine::requestSave() and friends); the engine does it at the start
 * of the next frame. F9 and F11 quick-save and quick-load a save called "quicksave" without the window.
 */
class SaveWindow {
public:
  /**
   * @brief Create the window.
   * @param engine The engine that saves and loads (must outlive the window).
   */
  explicit SaveWindow(Engine &engine);

  /**
   * @brief Add the window to the current ImGui frame.
   */
  void drawGui();

private:
  Engine &engine;
  std::array<char, 64> name{};
  std::vector<SaveInfo> saves;
  double lastRefresh = -1.0e9;
  // The save whose delete button was pressed once; pressing it again deletes it.
  std::string confirmingDelete;

  void refresh();
};
