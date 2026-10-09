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
  Num1 = GLFW_KEY_1,
  Num2 = GLFW_KEY_2,
  Num3 = GLFW_KEY_3,
  Num4 = GLFW_KEY_4,
  Num5 = GLFW_KEY_5,
  Num6 = GLFW_KEY_6,
  Num7 = GLFW_KEY_7,
  Num8 = GLFW_KEY_8,
  Num9 = GLFW_KEY_9,
  A = GLFW_KEY_A,
  D = GLFW_KEY_D,
  E = GLFW_KEY_E,
  Q = GLFW_KEY_Q,
  R = GLFW_KEY_R,
  F = GLFW_KEY_F,
  I = GLFW_KEY_I,
  S = GLFW_KEY_S,
  W = GLFW_KEY_W,
  Escape = GLFW_KEY_ESCAPE,
  F1 = GLFW_KEY_F1,
  F2 = GLFW_KEY_F2,
  F3 = GLFW_KEY_F3,
  F4 = GLFW_KEY_F4,
  F5 = GLFW_KEY_F5,
  F6 = GLFW_KEY_F6,
  F7 = GLFW_KEY_F7,
  F8 = GLFW_KEY_F8,
  F9 = GLFW_KEY_F9,
  F10 = GLFW_KEY_F10,
  F11 = GLFW_KEY_F11,
  Right = GLFW_KEY_RIGHT,
  Left = GLFW_KEY_LEFT,
  Down = GLFW_KEY_DOWN,
  Up = GLFW_KEY_UP,
  Tab = GLFW_KEY_TAB,
  Minus = GLFW_KEY_MINUS,
  Equal = GLFW_KEY_EQUAL,
  Comma = GLFW_KEY_COMMA,
  Period = GLFW_KEY_PERIOD,
  LeftBracket = GLFW_KEY_LEFT_BRACKET,
  RightBracket = GLFW_KEY_RIGHT_BRACKET,
  LeftShift = GLFW_KEY_LEFT_SHIFT,
  LeftControl = GLFW_KEY_LEFT_CONTROL,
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
   * @brief Check whether a key went down during the current frame (not counting key repeat).
   * @param key The key.
   * @return True for the one frame in which the key was pressed.
   */
  bool wasKeyPressed(Key key) const { return keysPressed[static_cast<size_t>(key)]; }

  /**
   * @brief Check whether a mouse button went down during the current frame.
   * @param button The mouse button.
   * @return True for the one frame in which the button was pressed.
   */
  bool wasMouseButtonPressed(MouseButton button) const { return mouseButtonsPressed[static_cast<size_t>(button)]; }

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
      if (pressed && !keys[static_cast<size_t>(key)]) {
        keysPressed[static_cast<size_t>(key)] = true;
      }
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
      if (pressed && !mouseButtons[static_cast<size_t>(button)]) {
        mouseButtonsPressed[static_cast<size_t>(button)] = true;
      }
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
   * @brief Clear the per-frame state (scroll, "pressed this frame"). Called by the engine once a frame's
   * update is done.
   */
  void endFrame() {
    scrollDelta = 0.0;
    keysPressed.fill(false);
    mouseButtonsPressed.fill(false);
  }

private:
  std::array<bool, GLFW_KEY_LAST + 1> keys{};
  std::array<bool, GLFW_KEY_LAST + 1> keysPressed{};
  std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtons{};
  std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtonsPressed{};
  glm::dvec2 cursorPosition{0.0};
  double scrollDelta = 0.0;
};
