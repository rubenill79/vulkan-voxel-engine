#pragma once

#include <cstdint>
#include <functional>

#include "Engine/Engine.hpp"

/**
 * @brief The "World" window: which world this is, how far around the camera it is loaded and drawn (with a
 * slider to change that), and what the chunk streamer is doing.
 */
class WorldWindow {
public:
  /**
   * @brief Create the window.
   * @param engine The engine whose streamer it shows and controls (must outlive the window).
   * @param seed The seed of the world being generated (must outlive the window).
   * @param onViewDistanceChanged Called with the new view distance, in chunks, when the slider is moved.
   */
  WorldWindow(Engine &engine, uint32_t const &seed, std::function<void(int)> onViewDistanceChanged);

  /**
   * @brief Add the window to the current ImGui frame.
   */
  void drawGui();

private:
  Engine &engine;
  uint32_t const &seed;
  std::function<void(int)> onViewDistanceChanged;
};
