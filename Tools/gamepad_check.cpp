// Checks the game controller's mapping (Core/Src/Gamepad.cpp) without a window, a GPU or a controller: it feeds Gamepad made-up states and says what comes out.
// Exit status 0 when everything is as expected.
#include <cmath>
#include <cstdio>
#include <string>

#include "Engine/Gamepad.hpp"

namespace {

int failures = 0;

void check(bool condition, std::string const &what) {
  std::printf("%s  %s\n", condition ? "ok  " : "FAIL", what.c_str());
  if (!condition) {
    ++failures;
  }
}

bool hasKey(GamepadFrame const &frame, Key key, bool pressed) {
  for (auto const &[code, down] : frame.keyEvents) {
    if (code == static_cast<int>(key) && down == pressed) {
      return true;
    }
  }
  return false;
}

bool hasAction(GamepadFrame const &frame, Action action, bool started) {
  for (auto const &[code, down] : frame.actionEvents) {
    if (code == action && down == started) {
      return true;
    }
  }
  return false;
}

bool hasMouse(GamepadFrame const &frame, MouseButton button, bool pressed) {
  for (auto const &[code, down] : frame.mouseEvents) {
    if (code == static_cast<int>(button) && down == pressed) {
      return true;
    }
  }
  return false;
}

GamepadState connected() {
  GamepadState state;
  state.connected = true;
  return state;
}

void press(GamepadState &state, PadButton button, bool down = true) { state.buttons[static_cast<size_t>(button)] = down; }

} // namespace

int main() {
  GamepadSettings settings;
  glm::ivec2 const window{1920, 1080};
  glm::dvec2 const middle{960.0, 540.0};

  // The dead zone: nothing inside it, the full push at the edge, and a smooth start.
  check(Gamepad::applyDeadzone({0.1f, 0.1f}, 0.2f) == glm::vec2(0.0f), "a push inside the dead zone is nothing");
  check(std::abs(glm::length(Gamepad::applyDeadzone({1.0f, 0.0f}, 0.2f)) - 1.0f) < 1e-5f, "a full push is 1");
  float const barely = glm::length(Gamepad::applyDeadzone({0.21f, 0.0f}, 0.2f));
  check(barely > 0.0f && barely < 0.05f, "a push just outside the dead zone starts from nearly 0");
  check(std::abs(glm::length(Gamepad::applyDeadzone({0.0f, -0.6f}, 0.2f)) - 0.5f) < 1e-5f, "the middle of the range is the middle");

  // Nothing connected: nothing happens, and nothing is held.
  {
    Gamepad pad;
    GamepadFrame frame = pad.update(GamepadState{}, settings, 0.016f, middle, window);
    check(!frame.state.connected && !frame.cursorMoved && frame.keyEvents.empty() && frame.mouseEvents.empty(), "no controller, no events");
  }

  // The buttons make clicks and keys, once each, and let go.
  {
    Gamepad pad;
    GamepadState state = connected();
    press(state, PadButton::A);
    press(state, PadButton::LeftBumper);
    GamepadFrame frame = pad.update(state, settings, 0.016f, middle, window);
    check(hasMouse(frame, MouseButton::Left, true), "A presses the left mouse button");
    check(hasAction(frame, Action::TurnLeft, true), "LB starts the turn left action");
    frame = pad.update(state, settings, 0.016f, middle, window);
    check(frame.mouseEvents.empty() && frame.actionEvents.empty() && frame.keyEvents.empty(), "a held button makes no new events");
    state = connected();
    frame = pad.update(state, settings, 0.016f, middle, window);
    check(hasMouse(frame, MouseButton::Left, false) && hasAction(frame, Action::TurnLeft, false), "letting go releases both");
    press(state, PadButton::X);
    check(hasMouse(pad.update(state, settings, 0.016f, middle, window), MouseButton::Right, true), "X presses the right mouse button");
  }

  // Back is a second layer: the bumpers turn a model, the D-pad changes the brush.
  {
    Gamepad pad;
    GamepadState state = connected();
    press(state, PadButton::Back);
    press(state, PadButton::RightBumper);
    press(state, PadButton::DpadUp);
    GamepadFrame frame = pad.update(state, settings, 0.016f, middle, window);
    check(hasAction(frame, Action::ModelTurnRight, true) && !hasAction(frame, Action::TurnRight, true), "Back + RB turns the model, not the view");
    check(hasAction(frame, Action::BrushDeeper, true) && !hasAction(frame, Action::TiltUp, true), "Back + D-pad up is the brush's depth, not the tilt");
    // Letting go of Back with the buttons held switches them over.
    press(state, PadButton::Back, false);
    frame = pad.update(state, settings, 0.016f, middle, window);
    check(hasAction(frame, Action::ModelTurnRight, false) && hasAction(frame, Action::TurnRight, true) && hasAction(frame, Action::BrushDeeper, false) &&
              hasAction(frame, Action::TiltUp, true),
          "letting go of Back turns the held buttons back into turning the view and tilting");
  }

  // The right stick moves the cursor: right and up go right and up (the cursor's y goes down the screen), at a speed that grows faster than the push.
  {
    Gamepad pad;
    GamepadState state = connected();
    state.rightStick = {1.0f, 0.0f};
    GamepadFrame frame = pad.update(state, settings, 0.1f, middle, window);
    check(frame.cursorMoved && std::abs(frame.cursor.x - (middle.x + settings.cursorSpeed * 0.1)) < 0.5 && std::abs(frame.cursor.y - middle.y) < 1e-6,
          "right stick all the way moves the cursor cursorSpeed pixels a second to the right");
    state.rightStick = {0.0f, 1.0f};
    frame = pad.update(state, settings, 0.1f, frame.cursor, window);
    check(frame.cursor.y < middle.y, "stick up moves the cursor up the screen");
    // Part of a push is much less than that part of the speed.
    Gamepad slow;
    state.rightStick = {0.6f, 0.0f}; // after the dead zone: 0.5
    GamepadFrame half = slow.update(state, settings, 0.1f, middle, window);
    check(half.cursor.x - middle.x < 0.3 * settings.cursorSpeed * 0.1, "half a push is much less than half the speed");
    // The cursor stays inside the window.
    Gamepad edge;
    state.rightStick = {1.0f, 0.0f};
    glm::dvec2 position = {window.x - 5.0, 100.0};
    for (int i = 0; i < 30; ++i) {
      position = edge.update(state, settings, 0.1f, position, window).cursor;
    }
    check(position.x <= window.x - 1.0 + 1e-9, "the cursor stops at the window's edge");
    // A mouse that moved the cursor is where it is.
    Gamepad mouse;
    state.rightStick = {1.0f, 0.0f};
    GamepadFrame before = mouse.update(state, settings, 0.1f, middle, window);
    GamepadFrame after = mouse.update(state, settings, 0.1f, {100.0, 100.0}, window);
    check(before.cursorMoved && after.cursor.x > 100.0 && after.cursor.x < 100.0 + settings.cursorSpeed * 0.1 + 1.0,
          "a cursor the mouse moved is where the stick goes on from");
  }

  // The triggers: right in, left out, and nothing at rest.
  {
    Gamepad pad;
    GamepadState state = connected();
    check(pad.update(state, settings, 0.1f, middle, window).wheel == 0.0f, "no trigger, no wheel");
    state.rightTrigger = 1.0f;
    check(pad.update(state, settings, 0.1f, middle, window).wheel > 0.0f, "right trigger zooms in");
    state.rightTrigger = 0.0f;
    state.leftTrigger = 1.0f;
    check(pad.update(state, settings, 0.1f, middle, window).wheel < 0.0f, "left trigger zooms out");
  }

  // The other buttons: B is Escape (a key: no action), Y the inventory, Start the settings, R3 the brush's shape, L3 the faster camera.
  {
    Gamepad pad;
    GamepadState state = connected();
    press(state, PadButton::B);
    press(state, PadButton::Y);
    press(state, PadButton::Start);
    press(state, PadButton::RightThumb);
    press(state, PadButton::LeftThumb);
    GamepadFrame const frame = pad.update(state, settings, 0.016f, middle, window);
    check(hasKey(frame, Key::Escape, true), "B is the Escape key");
    check(hasAction(frame, Action::Inventory, true), "Y is the inventory");
    check(hasAction(frame, Action::Settings, true), "Start is the settings window");
    check(hasAction(frame, Action::BrushShape, true), "R3 is the brush's shape");
    check(hasAction(frame, Action::Fast, true), "L3 is the faster camera");
  }

  // Disabled in the settings: as if nothing were connected, and what was held is let go.
  {
    Gamepad pad;
    GamepadState state = connected();
    press(state, PadButton::A);
    pad.update(state, settings, 0.016f, middle, window);
    GamepadSettings off = settings;
    off.enabled = false;
    GamepadFrame frame = pad.update(state, off, 0.016f, middle, window);
    check(hasMouse(frame, MouseButton::Left, false) && !frame.state.connected, "turning the controller off lets go of what it held");
  }

  std::printf("%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
  return failures == 0 ? 0 : 1;
}
