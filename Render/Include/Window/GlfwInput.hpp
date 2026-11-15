#pragma once

#include <optional>
#include <span>
#include <utility>

#include "Input/Events.hpp"
#include "Input/Key.hpp"

/**
 * @file
 * The one place that knows GLFW's numbers for keys, buttons, actions and modifiers (Docs/adr/012-input-ui-and-gpu-timing.md, section C).
 * Nothing here calls GLFW, so it is tested with no window; `Window` calls it from the callbacks, and the rest of the engine never sees a
 * GLFW token. The header takes plain `int`s for that reason.
 */
namespace window {

/**
 * @brief Every GLFW key token the engine names and the key it stands for, once each. **Every `input::Key` but `None` is in it exactly once**
 * (a test says so), so every key of the engine can be pressed and every token in it has one meaning.
 */
std::span<std::pair<int, input::Key> const> glfwKeyTable() noexcept;

/** @brief The key for a GLFW key token; `Key::None` for `GLFW_KEY_UNKNOWN`, for a token the table does not name and for one out of range. */
input::Key keyFromGlfw(int token) noexcept;

/** @brief The GLFW token of a key (what `glfwGetKeyName` takes), or -1 (`GLFW_KEY_UNKNOWN`) for `Key::None` and for a number that is no key. */
int glfwKeyOf(input::Key key) noexcept;

/** @brief The modifier flags of a GLFW `mods` field: shift, control, alt and super; caps lock and num lock are not modifiers here. */
input::Modifiers modifiersFromGlfw(int mods) noexcept;

/** @brief The mouse button for a GLFW button number (0 to 7), or nothing. */
std::optional<input::MouseButton> mouseButtonFromGlfw(int button) noexcept;

/** @brief What a GLFW action (`GLFW_RELEASE`, `GLFW_PRESS`, `GLFW_REPEAT`) is, or nothing for any other number. */
std::optional<input::ButtonAction> actionFromGlfw(int action) noexcept;

} // namespace window
