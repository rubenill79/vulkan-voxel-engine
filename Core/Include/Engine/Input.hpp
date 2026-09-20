#pragma once

#include <array>
#include <cstddef>

#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

/**
 * @brief Keyboard keys the engine reports. Values are GLFW key codes.
 */
enum class Key : int {
  Space = GLFW_KEY_SPACE,
  A = GLFW_KEY_A,
  D = GLFW_KEY_D,
  E = GLFW_KEY_E,
  Q = GLFW_KEY_Q,
  S = GLFW_KEY_S,
  W = GLFW_KEY_W,
  Escape = GLFW_KEY_ESCAPE,
  F3 = GLFW_KEY_F3,
  F4 = GLFW_KEY_F4,
  Right = GLFW_KEY_RIGHT,
  Left = GLFW_KEY_LEFT,
  Down = GLFW_KEY_DOWN,
  Up = GLFW_KEY_UP,
  LeftShift = GLFW_KEY_LEFT_SHIFT,
};

/**
 * @brief Mouse buttons the engine reports. Values are GLFW mouse button codes.
 */
enum class MouseButton : int {
  Left = GLFW_MOUSE_BUTTON_LEFT,
  Right = GLFW_MOUSE_BUTTON_RIGHT,
  Middle = GLFW_MOUSE_BUTTON_MIDDLE,
};

/**
 * @brief The current keyboard and mouse state, updated by the engine from the window's callbacks.
 *
 * Game code only reads it; the on*() methods are for the engine to feed it.
 */
class Input {
public:
  /**
   * @brief Check whether a key is currently held down.
   * @param key The key.
   * @return True while the key is down.
   */
  bool isKeyDown(Key key) const { return keys[static_cast<size_t>(key)]; }

  /**
   * @brief Check whether a mouse button is currently held down.
   * @param button The mouse button.
   * @return True while the button is down.
   */
  bool isMouseButtonDown(MouseButton button) const { return mouseButtons[static_cast<size_t>(button)]; }

  /**
   * @brief Get the cursor position.
   * @return The position in screen coordinates, relative to the window's top-left corner.
   */
  glm::dvec2 const &getCursorPosition() const { return cursorPosition; }

  /**
   * @brief Get how far the scroll wheel turned during the current frame.
   * @return The vertical scroll offset; positive is away from the user (scrolling up).
   */
  double getScrollDelta() const { return scrollDelta; }

  /**
   * @brief Record a key press or release. Called by the engine.
   * @param key The GLFW key code.
   * @param pressed True on press, false on release.
   */
  void onKey(int key, bool pressed) {
    if (key >= 0 && key <= GLFW_KEY_LAST) {
      keys[static_cast<size_t>(key)] = pressed;
    }
  }

  /**
   * @brief Record a mouse button press or release. Called by the engine.
   * @param button The GLFW mouse button code.
   * @param pressed True on press, false on release.
   */
  void onMouseButton(int button, bool pressed) {
    if (button >= 0 && button <= GLFW_MOUSE_BUTTON_LAST) {
      mouseButtons[static_cast<size_t>(button)] = pressed;
    }
  }

  /**
   * @brief Record the cursor moving. Called by the engine.
   * @param x The new x position, in screen coordinates.
   * @param y The new y position, in screen coordinates.
   */
  void onCursorPos(double x, double y) { cursorPosition = {x, y}; }

  /**
   * @brief Record scroll wheel input. Called by the engine.
   * @param xOffset The horizontal scroll offset.
   * @param yOffset The vertical scroll offset.
   */
  void onScroll(double xOffset, double yOffset) { scrollDelta += yOffset; }

  /**
   * @brief Clear the per-frame state (scroll). Called by the engine once a frame's update is done.
   */
  void endFrame() { scrollDelta = 0.0; }

private:
  std::array<bool, GLFW_KEY_LAST + 1> keys{};
  std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtons{};
  glm::dvec2 cursorPosition{0.0};
  double scrollDelta = 0.0;
};
