#pragma once

#include <array>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/Input.hpp"

/**
 * @brief What the player can set about the game controller (the "Camera" menu has them; they are kept with the settings).
 */
struct GamepadSettings {
  /** @brief Whether a connected controller is used at all. */
  bool enabled = true;
  /** @brief How fast the cursor moves with the right stick all the way over, in pixels a second (it is slower for less: the stick's push is squared). */
  float cursorSpeed = 900.0f;
  /** @brief How far a stick has to be pushed before it counts, from 0 to 1 (a worn stick rests off the middle). */
  float deadzone = 0.2f;
};

/**
 * @brief What a game controller did in one frame, in terms of what the rest of the engine already understands: a cursor that moved, actions (what keys do: they follow
 * whatever keys the player gave them) and mouse buttons that started or stopped, and a few turns of the wheel.
 */
struct GamepadFrame {
  /** @brief The controller as game code should see it (the sticks after the dead zone). */
  GamepadState state;
  /** @brief Whether the cursor moved, and where it is now (in screen coordinates, relative to the window). */
  bool cursorMoved = false;
  glm::dvec2 cursor{0.0};
  /** @brief The actions that started (true) or stopped (false) this frame. */
  std::vector<std::pair<Action, bool>> actionEvents;
  /** @brief The keys (GLFW key codes) that went down (true) or up (false) this frame: only Escape, which is no action. */
  std::vector<std::pair<int, bool>> keyEvents;
  /** @brief The mouse buttons (GLFW codes) that went down or up. */
  std::vector<std::pair<int, bool>> mouseEvents;
  /** @brief How far the wheel turned, in notches (the triggers: right in, left out): for the camera's zoom, or for a window's list when the cursor is over one. */
  float wheel = 0.0f;
};

/**
 * @brief Turns a game controller into the mouse and keyboard the game is made for, so that all of it (the menus, building, the camera) can be played with one.
 *
 * The layout (an Xbox one's; a PlayStation controller's cross is A, circle B, square X, triangle Y):
 * - left stick: the camera moves over the ground (analog: the further, the faster; `Input::getGamepad()`), L3 held: faster
 * - right stick: the cursor (so everything that works with the mouse does, windows and menus too)
 * - A: left click (break a block, take a model away, choose in a menu), X: right click (place, open a machine's window)
 * - B: Escape, Y: the inventory, Start: the settings window, R3: the brush's shape
 * - LB / RB: turn the view
 * - D-pad up / down: tilt; D-pad left / right: the previous / next block or model to place
 * - LT / RT: zoom out / in (toward the cursor); over a window, they scroll its list
 * - Back held changes the buttons: LB / RB turn the model that is being placed, D-pad up / down the brush's depth, left / right its width
 *
 * The buttons make actions (`Action`), so they do what the keys do whichever keys the player chose.
 * The class keeps only what it needs to see changes (which actions and buttons it holds down); it touches no window: Engine does the polling and applies the result.
 */
class Gamepad {
public:
  /**
   * @brief Work out what the controller did this frame.
   * @param raw The controller as it is (GLFW's state); `connected` false releases everything that was held.
   * @param settings The player's settings.
   * @param deltaTime The seconds since the last call.
   * @param cursor Where the cursor is now (the mouse may have moved it).
   * @param windowSize The window's size in screen coordinates (the cursor stays inside it).
   * @return What to apply.
   */
  GamepadFrame update(GamepadState const &raw, GamepadSettings const &settings, float deltaTime, glm::dvec2 cursor, glm::ivec2 windowSize);

  /**
   * @brief Apply the dead zone to one stick: nothing inside it, and the rest stretched back over 0 to 1 (a smooth start, not a jump).
   * @param stick The stick, each axis from -1 to 1.
   * @param deadzone The radius of the dead zone.
   * @return The stick, with its length from 0 to 1.
   */
  static glm::vec2 applyDeadzone(glm::vec2 stick, float deadzone);

private:
  std::array<bool, ACTION_COUNT> actionsDown{};
  std::array<bool, GLFW_KEY_LAST + 1> keysDown{};
  std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> mouseDown{};
  // The cursor as this class moves it, in fractions of pixels (the window's cursor has whole pixels), and where it was put last: a mouse moves it away from there.
  glm::dvec2 virtualCursor{0.0};
  glm::dvec2 lastPut{-1.0e9};
};
