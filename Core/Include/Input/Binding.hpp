#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "Input/InputState.hpp"
#include "Input/Key.hpp"

namespace input {

/**
 * @brief One way to trigger an action: a key or a mouse button, with modifiers that have to be held (ADR 012, section B).
 *
 * The modifiers a binding names must all be down; modifiers it does not name may be down too, so `W` still walks while Shift is held and
 * `Control+S` is a different binding from `S` (and both fire on Control+S: that is what a conflict report is for, not a rule of the
 * query). Its text is `"Control+Shift+S"` or `"MouseLeft"`: modifiers in the order Control, Shift, Alt, Super, then the key's name or the
 * mouse button's, joined by `+`; the parser takes the modifiers in any order and the writer always gives that one.
 */
struct Binding {
  enum class Kind : std::uint8_t { Key, Mouse };

  Kind kind = Kind::Key;
  /** @brief A `Key` or a `MouseButton`, as a number, by `kind`. */
  std::uint16_t code = 0;
  Modifiers modifiers = Modifiers::None;

  friend bool operator==(Binding const &, Binding const &) = default;
  friend auto operator<=>(Binding const &, Binding const &) = default;
};

constexpr Binding keyBinding(Key key, Modifiers modifiers = Modifiers::None) noexcept {
  return Binding{Binding::Kind::Key, static_cast<std::uint16_t>(key), modifiers};
}
constexpr Binding mouseBinding(MouseButton button, Modifiers modifiers = Modifiers::None) noexcept {
  return Binding{Binding::Kind::Mouse, static_cast<std::uint16_t>(button), modifiers};
}

/** @brief Whether the binding names a real key or a real mouse button. */
constexpr bool isValid(Binding const &binding) noexcept {
  return binding.kind == Binding::Kind::Key ? binding.code != 0 && binding.code < keyCount : binding.code < mouseButtonCount;
}

/** @brief The text of a binding (`"Control+S"`); `"None"` for one that names nothing real. */
std::string formatBinding(Binding const &binding);

/** @brief Read the text of a binding, or say what is wrong with it (the message names the part). */
std::expected<Binding, std::string> parseBinding(std::string_view text);

/** @brief Whether the binding's key or button went down this frame while its modifiers were held now. */
bool pressed(InputState const &state, Binding const &binding) noexcept;
/** @brief Whether the key or button is held now and its modifiers are held. */
bool down(InputState const &state, Binding const &binding) noexcept;
/** @brief Whether the key or button went up this frame, having had its modifiers held when the frame began. */
bool released(InputState const &state, Binding const &binding) noexcept;

} // namespace input
