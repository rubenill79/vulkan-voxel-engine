#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

/**
 * @file
 * The keys, mouse buttons and modifiers of the engine (Docs/adr/012-input-ui-and-gpu-timing.md, section A).
 *
 * A **key** is a physical position on the keyboard named for the US layout, which is what the window system's key tokens already are, so
 * that `W` is the same key on an AZERTY keyboard. Each key has a stable **name** (`"W"`, `"LeftShift"`, `"F5"`): the name is what a file
 * holds, the number is never saved, and so a build that adds a key never changes what an old file means. The label a player sees on the
 * key cap is the window's to say at run time, not this layer's. Nothing here knows GLFW: `Window` translates its tokens to these.
 */
namespace input {

/**
 * Every key, once: `ENTRY(identifier, "name")`. The enum and the table of names both come from this list, so they cannot disagree. The order
 * is the numbering, and **new keys go at the end** (a number is never saved, but a pinned test would notice a reorder).
 */
// clang-format off
#define ENGINE_INPUT_KEYS(ENTRY)                                                                                                          \
  ENTRY(A, "A") ENTRY(B, "B") ENTRY(C, "C") ENTRY(D, "D") ENTRY(E, "E") ENTRY(F, "F") ENTRY(G, "G") ENTRY(H, "H") ENTRY(I, "I") ENTRY(J, "J") ENTRY(K, "K") ENTRY(L, "L") ENTRY(M, "M")   \
  ENTRY(N, "N") ENTRY(O, "O") ENTRY(P, "P") ENTRY(Q, "Q") ENTRY(R, "R") ENTRY(S, "S") ENTRY(T, "T") ENTRY(U, "U") ENTRY(V, "V") ENTRY(W, "W") ENTRY(X, "X") ENTRY(Y, "Y") ENTRY(Z, "Z")   \
  ENTRY(Digit0, "0") ENTRY(Digit1, "1") ENTRY(Digit2, "2") ENTRY(Digit3, "3") ENTRY(Digit4, "4")                                                          \
  ENTRY(Digit5, "5") ENTRY(Digit6, "6") ENTRY(Digit7, "7") ENTRY(Digit8, "8") ENTRY(Digit9, "9")                                                          \
  ENTRY(F1, "F1") ENTRY(F2, "F2") ENTRY(F3, "F3") ENTRY(F4, "F4") ENTRY(F5, "F5") ENTRY(F6, "F6") ENTRY(F7, "F7") ENTRY(F8, "F8") ENTRY(F9, "F9") ENTRY(F10, "F10")          \
  ENTRY(F11, "F11") ENTRY(F12, "F12") ENTRY(F13, "F13") ENTRY(F14, "F14") ENTRY(F15, "F15") ENTRY(F16, "F16") ENTRY(F17, "F17") ENTRY(F18, "F18") ENTRY(F19, "F19")       \
  ENTRY(F20, "F20") ENTRY(F21, "F21") ENTRY(F22, "F22") ENTRY(F23, "F23") ENTRY(F24, "F24")                                                               \
  ENTRY(Up, "Up") ENTRY(Down, "Down") ENTRY(Left, "Left") ENTRY(Right, "Right")                                                                       \
  ENTRY(LeftShift, "LeftShift") ENTRY(RightShift, "RightShift") ENTRY(LeftControl, "LeftControl") ENTRY(RightControl, "RightControl")                 \
  ENTRY(LeftAlt, "LeftAlt") ENTRY(RightAlt, "RightAlt") ENTRY(LeftSuper, "LeftSuper") ENTRY(RightSuper, "RightSuper")                                 \
  ENTRY(Space, "Space") ENTRY(Apostrophe, "Apostrophe") ENTRY(Comma, "Comma") ENTRY(Minus, "Minus") ENTRY(Period, "Period") ENTRY(Slash, "Slash")            \
  ENTRY(Semicolon, "Semicolon") ENTRY(Equal, "Equal") ENTRY(LeftBracket, "LeftBracket") ENTRY(Backslash, "Backslash")                                 \
  ENTRY(RightBracket, "RightBracket") ENTRY(GraveAccent, "GraveAccent") ENTRY(World1, "World1") ENTRY(World2, "World2")                               \
  ENTRY(Escape, "Escape") ENTRY(Enter, "Enter") ENTRY(Tab, "Tab") ENTRY(Backspace, "Backspace") ENTRY(Insert, "Insert") ENTRY(Delete, "Delete")               \
  ENTRY(PageUp, "PageUp") ENTRY(PageDown, "PageDown") ENTRY(Home, "Home") ENTRY(End, "End")                                                           \
  ENTRY(CapsLock, "CapsLock") ENTRY(ScrollLock, "ScrollLock") ENTRY(NumLock, "NumLock") ENTRY(PrintScreen, "PrintScreen") ENTRY(Pause, "Pause")          \
  ENTRY(Menu, "Menu")                                                                                                                     \
  ENTRY(Keypad0, "Keypad0") ENTRY(Keypad1, "Keypad1") ENTRY(Keypad2, "Keypad2") ENTRY(Keypad3, "Keypad3") ENTRY(Keypad4, "Keypad4")                       \
  ENTRY(Keypad5, "Keypad5") ENTRY(Keypad6, "Keypad6") ENTRY(Keypad7, "Keypad7") ENTRY(Keypad8, "Keypad8") ENTRY(Keypad9, "Keypad9")                       \
  ENTRY(KeypadDecimal, "KeypadDecimal") ENTRY(KeypadDivide, "KeypadDivide") ENTRY(KeypadMultiply, "KeypadMultiply")                               \
  ENTRY(KeypadSubtract, "KeypadSubtract") ENTRY(KeypadAdd, "KeypadAdd") ENTRY(KeypadEnter, "KeypadEnter") ENTRY(KeypadEqual, "KeypadEqual")
// clang-format on

/** @brief A key. `None` is the key nothing presses: what a token the window cannot name translates to, never a valid binding. */
enum class Key : std::uint16_t {
  None = 0,
#define ENGINE_INPUT_KEY_ENUMERATOR(identifier, text) identifier,
  ENGINE_INPUT_KEYS(ENGINE_INPUT_KEY_ENUMERATOR)
#undef ENGINE_INPUT_KEY_ENUMERATOR
      Count
};

/** @brief How many numbers `Key` uses, `None` included: the size of an array indexed by a key. */
inline constexpr std::size_t keyCount = static_cast<std::size_t>(Key::Count);

/** @brief The mouse buttons the window reports (GLFW's eight, in its order). */
enum class MouseButton : std::uint8_t { Left = 0, Right, Middle, Button4, Button5, Button6, Button7, Button8, Count };

inline constexpr std::size_t mouseButtonCount = static_cast<std::size_t>(MouseButton::Count);

/** @brief The modifier keys as a set of flags (the values are GLFW's, which a test pins). */
enum class Modifiers : std::uint8_t { None = 0, Shift = 1, Control = 2, Alt = 4, Super = 8 };

constexpr Modifiers operator|(Modifiers a, Modifiers b) noexcept {
  return static_cast<Modifiers>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}
constexpr Modifiers operator&(Modifiers a, Modifiers b) noexcept {
  return static_cast<Modifiers>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}
constexpr Modifiers &operator|=(Modifiers &a, Modifiers b) noexcept { return a = a | b; }

/** @brief Whether every flag of `needed` is in `held` (`None` is in everything). */
constexpr bool contains(Modifiers held, Modifiers needed) noexcept { return (held & needed) == needed; }

/** @brief The modifier a key is one of (`LeftShift` and `RightShift` are `Shift`), or `None` for any other key. */
constexpr Modifiers modifierOf(Key key) noexcept {
  switch (key) {
  case Key::LeftShift:
  case Key::RightShift:
    return Modifiers::Shift;
  case Key::LeftControl:
  case Key::RightControl:
    return Modifiers::Control;
  case Key::LeftAlt:
  case Key::RightAlt:
    return Modifiers::Alt;
  case Key::LeftSuper:
  case Key::RightSuper:
    return Modifiers::Super;
  default:
    return Modifiers::None;
  }
}

/** @brief The name of a key (`"W"`), `"None"` for `Key::None` and `"Unknown"` for a number that is no key. Never saved as a number. */
std::string_view keyName(Key key) noexcept;
/** @brief The key with this exact name (case matters), or nothing: `"None"` and every other text that names no key give nothing. */
std::optional<Key> keyFromName(std::string_view name) noexcept;

/** @brief The name of a mouse button (`"MouseLeft"`, `"MouseRight"`, `"MouseMiddle"`, `"Mouse4"` to `"Mouse8"`), `"Unknown"` out of range. */
std::string_view mouseButtonName(MouseButton button) noexcept;
std::optional<MouseButton> mouseButtonFromName(std::string_view name) noexcept;

/** @brief The name of one modifier flag (`"Control"`, `"Shift"`, `"Alt"`, `"Super"`); `"None"` for none or for a combination. */
std::string_view modifierName(Modifiers modifier) noexcept;
/** @brief The single modifier flag with this name, or nothing. */
std::optional<Modifiers> modifierFromName(std::string_view name) noexcept;

} // namespace input
