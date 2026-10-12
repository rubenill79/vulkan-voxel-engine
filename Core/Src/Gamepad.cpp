#include "Engine/Gamepad.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float ZOOM_NOTCHES_PER_SECOND = 5.0f;

/// One key a button makes: it is down while the button is, and the Back button is held (`withBack`) or not; `anyBack` ignores Back.
struct KeyBinding {
  Key key;
  PadButton button;
  bool withBack;
  bool anyBack;
};

constexpr KeyBinding KEY_BINDINGS[] = {
    {Key::Q, PadButton::LeftBumper, false, false},
    {Key::E, PadButton::RightBumper, false, false},
    {Key::Comma, PadButton::LeftBumper, true, false},
    {Key::Period, PadButton::RightBumper, true, false},
    {Key::R, PadButton::DpadUp, false, false},
    {Key::F, PadButton::DpadDown, false, false},
    {Key::Equal, PadButton::DpadUp, true, false},
    {Key::Minus, PadButton::DpadDown, true, false},
    {Key::RightBracket, PadButton::DpadRight, true, false},
    {Key::LeftBracket, PadButton::DpadLeft, true, false},
    {Key::I, PadButton::Y, false, true},
    {Key::Escape, PadButton::B, false, true},
    {Key::F10, PadButton::Start, false, true},
    {Key::Tab, PadButton::RightThumb, false, true},
    {Key::LeftShift, PadButton::LeftThumb, false, true},
};

struct MouseBinding {
  MouseButton mouse;
  PadButton button;
};

constexpr MouseBinding MOUSE_BINDINGS[] = {
    {MouseButton::Left, PadButton::A},
    {MouseButton::Right, PadButton::X},
};

} // namespace

glm::vec2 Gamepad::applyDeadzone(glm::vec2 stick, float deadzone) {
  float const length = glm::length(stick);
  deadzone = std::clamp(deadzone, 0.0f, 0.9f);
  if (length <= deadzone || length < 1e-6f) {
    return glm::vec2(0.0f);
  }
  float const scaled = std::min((length - deadzone) / (1.0f - deadzone), 1.0f);
  return stick * (scaled / length);
}

GamepadFrame Gamepad::update(GamepadState const &raw, GamepadSettings const &settings, float deltaTime, glm::dvec2 cursor, glm::ivec2 windowSize) {
  GamepadFrame frame;
  bool const active = raw.connected && settings.enabled;
  if (active) {
    frame.state = raw;
    frame.state.leftStick = applyDeadzone(raw.leftStick, settings.deadzone);
    frame.state.rightStick = applyDeadzone(raw.rightStick, settings.deadzone);
    // (The triggers rest a little off zero on some controllers.)
    float const triggerZone = std::min(settings.deadzone, 0.3f);
    frame.state.leftTrigger = std::clamp((raw.leftTrigger - triggerZone) / (1.0f - triggerZone), 0.0f, 1.0f);
    frame.state.rightTrigger = std::clamp((raw.rightTrigger - triggerZone) / (1.0f - triggerZone), 0.0f, 1.0f);
  } else {
    frame.state = GamepadState{};
  }
  GamepadState const &state = frame.state;
  bool const back = state.buttons[static_cast<size_t>(PadButton::Back)];

  // The keys: each follows the buttons it is bound to, so that holding a button holds the key, and what was held when the mode (Back) changed switches over by itself.
  std::array<bool, GLFW_KEY_LAST + 1> wanted{};
  for (KeyBinding const &binding : KEY_BINDINGS) {
    if (state.buttons[static_cast<size_t>(binding.button)] && (binding.anyBack || binding.withBack == back)) {
      wanted[static_cast<size_t>(binding.key)] = true;
    }
  }
  for (KeyBinding const &binding : KEY_BINDINGS) {
    size_t const key = static_cast<size_t>(binding.key);
    if (wanted[key] != keysDown[key]) {
      keysDown[key] = wanted[key];
      frame.keyEvents.emplace_back(static_cast<int>(binding.key), wanted[key]);
    }
  }
  for (MouseBinding const &binding : MOUSE_BINDINGS) {
    size_t const button = static_cast<size_t>(binding.mouse);
    bool const down = state.buttons[static_cast<size_t>(binding.button)];
    if (down != mouseDown[button]) {
      mouseDown[button] = down;
      frame.mouseEvents.emplace_back(static_cast<int>(binding.mouse), down);
    }
  }

  // The cursor: moved by the right stick, squared so that a small push is a fine one. A cursor the mouse (or the system) moved is where it is: ours starts from there.
  if (glm::distance(cursor, lastPut) > 2.0) {
    virtualCursor = cursor;
  }
  glm::vec2 const stick = state.rightStick;
  float const push = glm::length(stick);
  if (push > 0.0f && deltaTime > 0.0f) {
    glm::dvec2 const step = glm::dvec2(stick.x, -stick.y) * static_cast<double>(push * settings.cursorSpeed * deltaTime);
    virtualCursor = glm::clamp(virtualCursor + step, glm::dvec2(0.0), glm::dvec2(std::max(windowSize.x - 1, 0), std::max(windowSize.y - 1, 0)));
    frame.cursorMoved = true;
    frame.cursor = virtualCursor;
    lastPut = virtualCursor;
  }

  // The wheel: right trigger in, left out.
  frame.wheel = (state.rightTrigger - state.leftTrigger) * ZOOM_NOTCHES_PER_SECOND * deltaTime;
  return frame;
}
