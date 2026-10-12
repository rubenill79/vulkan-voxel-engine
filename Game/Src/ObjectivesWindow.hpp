#pragma once

#include <functional>
#include <string>

#include "Objectives.hpp"

/**
 * @brief The window that shows the objectives: the one that is up with how far each item has come, what it gives, and the ones that are done; and, for a few seconds
 * after one is finished, a notice over the picture.
 */
class ObjectivesWindow {
public:
  /**
   * @param objectives What it shows (must outlive the window).
   * @param itemName What an item's model id is called in the window (already in the player's language).
   */
  ObjectivesWindow(Objectives &objectives, std::function<std::string(std::string const &)> itemName)
      : objectives(objectives), itemName(std::move(itemName)) {}

  /** @brief Whether the window is shown (a flag to bind a menu item to). */
  bool &visible() { return open; }

  /** @brief Show the window if it is hidden, and hide it if it is shown. */
  void toggle() { open = !open; }

  /** @brief Add the window and the notice to the current ImGui frame. */
  void drawGui();

private:
  Objectives &objectives;
  std::function<std::string(std::string const &)> itemName;
  bool open = false;
  uint32_t noticedSerial = 0;
  double noticeUntil = 0.0;
};
