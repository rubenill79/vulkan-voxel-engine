#pragma once

#include <cstdint>

#include <glm/vec2.hpp>

#include "Input/Key.hpp"

/**
 * @file
 * What the window tells the rest of the engine about the keyboard and the mouse (ADR 012, section A): plain structs, published on the
 * `events::EventBus` by `Window` and delivered at `dispatch()` in the order they happened. A scripted run and a test publish the very same
 * events, which is what makes replaying an input recording possible later.
 */
namespace input {

/** @brief What a key or a button did. `Repeat` is the keyboard's auto-repeat of a key that is held: not an edge, and a mouse button has none. */
enum class ButtonAction : std::uint8_t { Release = 0, Press = 1, Repeat = 2 };

struct KeyEvent {
  Key key = Key::None;
  ButtonAction action = ButtonAction::Press;
  /** @brief The modifiers the window said were down with this event (`InputState` works them out from the keys itself). */
  Modifiers modifiers = Modifiers::None;

  friend bool operator==(KeyEvent const &, KeyEvent const &) = default;
};

struct MouseButtonEvent {
  MouseButton button = MouseButton::Left;
  ButtonAction action = ButtonAction::Press;
  Modifiers modifiers = Modifiers::None;

  friend bool operator==(MouseButtonEvent const &, MouseButtonEvent const &) = default;
};

/** @brief The cursor is at `position`, in the window's own units from its top left corner. */
struct CursorMoved {
  glm::dvec2 position{0.0};

  friend bool operator==(CursorMoved const &, CursorMoved const &) = default;
};

/** @brief The wheel (or a touchpad) scrolled by `offset`: x to the right, y away from the user. */
struct Scrolled {
  glm::dvec2 offset{0.0};

  friend bool operator==(Scrolled const &, Scrolled const &) = default;
};

/** @brief A character was typed (a Unicode code point, after the keyboard layout and the input method). */
struct TextInput {
  char32_t codepoint = 0;

  friend bool operator==(TextInput const &, TextInput const &) = default;
};

/** @brief The window gained or lost the keyboard focus. */
struct FocusChanged {
  bool focused = true;

  friend bool operator==(FocusChanged const &, FocusChanged const &) = default;
};

/** @brief The cursor was captured (hidden and unbounded, for a mouse look) or given back. */
struct CursorCaptureChanged {
  bool captured = false;

  friend bool operator==(CursorCaptureChanged const &, CursorCaptureChanged const &) = default;
};

} // namespace input
