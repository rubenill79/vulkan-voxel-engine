#pragma once

#include <array>
#include <cstddef>

#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

#include "Engine/KeyBindings.hpp"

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
 * @brief The buttons of a game controller, in the layout of an Xbox one (GLFW's gamepad mapping: the values are GLFW_GAMEPAD_BUTTON_*; a PlayStation controller's cross is A,
 * its circle B, its square X and its triangle Y).
 */
enum class PadButton : int {
  A = GLFW_GAMEPAD_BUTTON_A,
  B = GLFW_GAMEPAD_BUTTON_B,
  X = GLFW_GAMEPAD_BUTTON_X,
  Y = GLFW_GAMEPAD_BUTTON_Y,
  LeftBumper = GLFW_GAMEPAD_BUTTON_LEFT_BUMPER,
  RightBumper = GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER,
  Back = GLFW_GAMEPAD_BUTTON_BACK,
  Start = GLFW_GAMEPAD_BUTTON_START,
  Guide = GLFW_GAMEPAD_BUTTON_GUIDE,
  LeftThumb = GLFW_GAMEPAD_BUTTON_LEFT_THUMB,
  RightThumb = GLFW_GAMEPAD_BUTTON_RIGHT_THUMB,
  DpadUp = GLFW_GAMEPAD_BUTTON_DPAD_UP,
  DpadRight = GLFW_GAMEPAD_BUTTON_DPAD_RIGHT,
  DpadDown = GLFW_GAMEPAD_BUTTON_DPAD_DOWN,
  DpadLeft = GLFW_GAMEPAD_BUTTON_DPAD_LEFT,
};

/** @brief How many buttons a PadButton can be (GLFW's count). */
constexpr size_t PAD_BUTTON_COUNT = GLFW_GAMEPAD_BUTTON_LAST + 1;

/**
 * @brief What a game controller is doing at one moment: the buttons, and the sticks and triggers as numbers (see Gamepad, which makes the mouse and keyboard of it).
 */
struct GamepadState {
  /** @brief Whether a controller is connected (and the game's window is the one in front: otherwise the state is empty). */
  bool connected = false;
  /** @brief Which buttons are down. */
  std::array<bool, PAD_BUTTON_COUNT> buttons{};
  /** @brief The left stick, x to the right and y up (forward), each from -1 to 1, before any dead zone. */
  glm::vec2 leftStick{0.0f};
  /** @brief The right stick, the same. */
  glm::vec2 rightStick{0.0f};
  /** @brief The triggers, from 0 (let go) to 1 (all the way). */
  float leftTrigger = 0.0f;
  float rightTrigger = 0.0f;
};

/**
 * @brief The current keyboard and mouse state, updated by the engine from the window's callbacks (and a game controller's, see Gamepad).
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
   * @brief Check whether an action is being done: one of the keys it has is down, or a game controller's button that makes it.
   * @param action The action.
   * @return True while it is. Always false while a key is being chosen for an action (Settings > Controls).
   */
  bool isActionDown(Action action) const {
    if (capturingKey) {
      return false;
    }
    for (int slot = 0; slot < KEY_SLOTS; ++slot) {
      int const key = bindings.getKey(action, slot);
      if (key != KEY_NONE && keys[static_cast<size_t>(key)]) {
        return true;
      }
    }
    return padActionDown[static_cast<size_t>(action)];
  }

  /**
   * @brief Check whether an action started during the current frame (not counting key repeat).
   * @param action The action.
   * @return True for the one frame in which it was pressed.
   */
  bool wasActionPressed(Action action) const {
    if (capturingKey) {
      return false;
    }
    for (int slot = 0; slot < KEY_SLOTS; ++slot) {
      int const key = bindings.getKey(action, slot);
      if (key != KEY_NONE && keysPressed[static_cast<size_t>(key)]) {
        return true;
      }
    }
    return padActionPressed[static_cast<size_t>(action)];
  }

  /** @brief The keys the actions have (the settings window changes them). */
  KeyBindings &getBindings() { return bindings; }
  KeyBindings const &getBindings() const { return bindings; }

  /**
   * @brief Start or stop waiting for a key to give to an action: while it is on, no action is done by a key (the key that is pressed is only recorded).
   * @param on True to start.
   */
  void setKeyCapture(bool on) {
    capturingKey = on;
    capturedKey = KEY_NONE;
  }

  /** @brief Get whether a key is being waited for. */
  bool isCapturingKey() const { return capturingKey; }

  /**
   * @brief Take the key that was pressed since the capture began (or since the last call).
   * @return The GLFW key code, or KEY_NONE.
   */
  int takeCapturedKey() {
    int const key = capturedKey;
    capturedKey = KEY_NONE;
    return key;
  }

  /**
   * @brief Get the cursor position.
   * @return The position in screen coordinates, relative to the window's top-left corner.
   */
  glm::dvec2 const &getCursorPosition() const { return cursorPosition; }

  /**
   * @brief Get the game controller, if one is connected (the stick values are what the player did, after the dead zone: Gamepad::update() makes them).
   * @return Its state; `connected` is false without one.
   */
  GamepadState const &getGamepad() const { return pad; }

  /**
   * @brief Check whether a controller's button is held down.
   * @param button The button.
   * @return True while it is down.
   */
  bool isPadDown(PadButton button) const { return pad.buttons[static_cast<size_t>(button)]; }

  /**
   * @brief Check whether a controller's button went down during the current frame.
   * @param button The button.
   * @return True for the one frame in which it was pressed.
   */
  bool wasPadPressed(PadButton button) const { return padPressed[static_cast<size_t>(button)]; }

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
    if (pressed && capturingKey && key >= 0) {
      capturedKey = key;
    }
    if (key >= 0 && key <= GLFW_KEY_LAST) {
      if (pressed && !keys[static_cast<size_t>(key)]) {
        keysPressed[static_cast<size_t>(key)] = true;
      }
      keys[static_cast<size_t>(key)] = pressed;
    }
  }

  /**
   * @brief Record an action that a game controller's button does (it is down while the button is). Called by the engine.
   * @param action The action.
   * @param pressed True when it starts, false when it stops.
   */
  void onAction(Action action, bool pressed) {
    size_t const index = static_cast<size_t>(action);
    if (pressed && !padActionDown[index]) {
      padActionPressed[index] = true;
    }
    padActionDown[index] = pressed;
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
   * @brief Record the game controller's state for this frame. Called by the engine.
   * @param state The state (the sticks after the dead zone).
   */
  void onGamepad(GamepadState const &state) {
    for (size_t i = 0; i < PAD_BUTTON_COUNT; ++i) {
      if (state.buttons[i] && !pad.buttons[i]) {
        padPressed[i] = true;
      }
    }
    pad = state;
  }

  /**
   * @brief Clear the per-frame state (scroll, "pressed this frame"). Called by the engine once a frame's
   * update is done.
   */
  void endFrame() {
    scrollDelta = 0.0;
    keysPressed.fill(false);
    mouseButtonsPressed.fill(false);
    padPressed.fill(false);
    padActionPressed.fill(false);
  }

private:
  std::array<bool, GLFW_KEY_LAST + 1> keys{};
  std::array<bool, GLFW_KEY_LAST + 1> keysPressed{};
  std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtons{};
  std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtonsPressed{};
  glm::dvec2 cursorPosition{0.0};
  double scrollDelta = 0.0;
  GamepadState pad;
  std::array<bool, PAD_BUTTON_COUNT> padPressed{};
  KeyBindings bindings;
  std::array<bool, ACTION_COUNT> padActionDown{};
  std::array<bool, ACTION_COUNT> padActionPressed{};
  bool capturingKey = false;
  int capturedKey = KEY_NONE;
};
