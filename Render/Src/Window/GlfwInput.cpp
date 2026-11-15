#include "Window/GlfwInput.hpp"

#include <array>

#include <GLFW/glfw3.h>

namespace window {

namespace {

using input::Key;

// The engine's flags are GLFW's numbers, so a window can hand over the field it was given; these say so at compile time.
static_assert(static_cast<int>(input::Modifiers::Shift) == GLFW_MOD_SHIFT);
static_assert(static_cast<int>(input::Modifiers::Control) == GLFW_MOD_CONTROL);
static_assert(static_cast<int>(input::Modifiers::Alt) == GLFW_MOD_ALT);
static_assert(static_cast<int>(input::Modifiers::Super) == GLFW_MOD_SUPER);
static_assert(static_cast<int>(input::ButtonAction::Release) == GLFW_RELEASE);
static_assert(static_cast<int>(input::ButtonAction::Press) == GLFW_PRESS);
static_assert(static_cast<int>(input::ButtonAction::Repeat) == GLFW_REPEAT);
static_assert(static_cast<int>(input::MouseButton::Left) == GLFW_MOUSE_BUTTON_LEFT);
static_assert(static_cast<int>(input::MouseButton::Right) == GLFW_MOUSE_BUTTON_RIGHT);
static_assert(static_cast<int>(input::MouseButton::Middle) == GLFW_MOUSE_BUTTON_MIDDLE);
static_assert(static_cast<int>(input::MouseButton::Button8) == GLFW_MOUSE_BUTTON_8);
static_assert(input::mouseButtonCount == GLFW_MOUSE_BUTTON_LAST + 1);

// clang-format off
constexpr std::array table = {
    std::pair{GLFW_KEY_A, Key::A}, std::pair{GLFW_KEY_B, Key::B}, std::pair{GLFW_KEY_C, Key::C}, std::pair{GLFW_KEY_D, Key::D},
    std::pair{GLFW_KEY_E, Key::E}, std::pair{GLFW_KEY_F, Key::F}, std::pair{GLFW_KEY_G, Key::G}, std::pair{GLFW_KEY_H, Key::H},
    std::pair{GLFW_KEY_I, Key::I}, std::pair{GLFW_KEY_J, Key::J}, std::pair{GLFW_KEY_K, Key::K}, std::pair{GLFW_KEY_L, Key::L},
    std::pair{GLFW_KEY_M, Key::M}, std::pair{GLFW_KEY_N, Key::N}, std::pair{GLFW_KEY_O, Key::O}, std::pair{GLFW_KEY_P, Key::P},
    std::pair{GLFW_KEY_Q, Key::Q}, std::pair{GLFW_KEY_R, Key::R}, std::pair{GLFW_KEY_S, Key::S}, std::pair{GLFW_KEY_T, Key::T},
    std::pair{GLFW_KEY_U, Key::U}, std::pair{GLFW_KEY_V, Key::V}, std::pair{GLFW_KEY_W, Key::W}, std::pair{GLFW_KEY_X, Key::X},
    std::pair{GLFW_KEY_Y, Key::Y}, std::pair{GLFW_KEY_Z, Key::Z},
    std::pair{GLFW_KEY_0, Key::Digit0}, std::pair{GLFW_KEY_1, Key::Digit1}, std::pair{GLFW_KEY_2, Key::Digit2},
    std::pair{GLFW_KEY_3, Key::Digit3}, std::pair{GLFW_KEY_4, Key::Digit4}, std::pair{GLFW_KEY_5, Key::Digit5},
    std::pair{GLFW_KEY_6, Key::Digit6}, std::pair{GLFW_KEY_7, Key::Digit7}, std::pair{GLFW_KEY_8, Key::Digit8},
    std::pair{GLFW_KEY_9, Key::Digit9},
    std::pair{GLFW_KEY_F1, Key::F1}, std::pair{GLFW_KEY_F2, Key::F2}, std::pair{GLFW_KEY_F3, Key::F3}, std::pair{GLFW_KEY_F4, Key::F4},
    std::pair{GLFW_KEY_F5, Key::F5}, std::pair{GLFW_KEY_F6, Key::F6}, std::pair{GLFW_KEY_F7, Key::F7}, std::pair{GLFW_KEY_F8, Key::F8},
    std::pair{GLFW_KEY_F9, Key::F9}, std::pair{GLFW_KEY_F10, Key::F10}, std::pair{GLFW_KEY_F11, Key::F11},
    std::pair{GLFW_KEY_F12, Key::F12}, std::pair{GLFW_KEY_F13, Key::F13}, std::pair{GLFW_KEY_F14, Key::F14},
    std::pair{GLFW_KEY_F15, Key::F15}, std::pair{GLFW_KEY_F16, Key::F16}, std::pair{GLFW_KEY_F17, Key::F17},
    std::pair{GLFW_KEY_F18, Key::F18}, std::pair{GLFW_KEY_F19, Key::F19}, std::pair{GLFW_KEY_F20, Key::F20},
    std::pair{GLFW_KEY_F21, Key::F21}, std::pair{GLFW_KEY_F22, Key::F22}, std::pair{GLFW_KEY_F23, Key::F23},
    std::pair{GLFW_KEY_F24, Key::F24},
    std::pair{GLFW_KEY_UP, Key::Up}, std::pair{GLFW_KEY_DOWN, Key::Down}, std::pair{GLFW_KEY_LEFT, Key::Left},
    std::pair{GLFW_KEY_RIGHT, Key::Right},
    std::pair{GLFW_KEY_LEFT_SHIFT, Key::LeftShift}, std::pair{GLFW_KEY_RIGHT_SHIFT, Key::RightShift},
    std::pair{GLFW_KEY_LEFT_CONTROL, Key::LeftControl}, std::pair{GLFW_KEY_RIGHT_CONTROL, Key::RightControl},
    std::pair{GLFW_KEY_LEFT_ALT, Key::LeftAlt}, std::pair{GLFW_KEY_RIGHT_ALT, Key::RightAlt},
    std::pair{GLFW_KEY_LEFT_SUPER, Key::LeftSuper}, std::pair{GLFW_KEY_RIGHT_SUPER, Key::RightSuper},
    std::pair{GLFW_KEY_SPACE, Key::Space}, std::pair{GLFW_KEY_APOSTROPHE, Key::Apostrophe}, std::pair{GLFW_KEY_COMMA, Key::Comma},
    std::pair{GLFW_KEY_MINUS, Key::Minus}, std::pair{GLFW_KEY_PERIOD, Key::Period}, std::pair{GLFW_KEY_SLASH, Key::Slash},
    std::pair{GLFW_KEY_SEMICOLON, Key::Semicolon}, std::pair{GLFW_KEY_EQUAL, Key::Equal},
    std::pair{GLFW_KEY_LEFT_BRACKET, Key::LeftBracket}, std::pair{GLFW_KEY_BACKSLASH, Key::Backslash},
    std::pair{GLFW_KEY_RIGHT_BRACKET, Key::RightBracket}, std::pair{GLFW_KEY_GRAVE_ACCENT, Key::GraveAccent},
    std::pair{GLFW_KEY_WORLD_1, Key::World1}, std::pair{GLFW_KEY_WORLD_2, Key::World2},
    std::pair{GLFW_KEY_ESCAPE, Key::Escape}, std::pair{GLFW_KEY_ENTER, Key::Enter}, std::pair{GLFW_KEY_TAB, Key::Tab},
    std::pair{GLFW_KEY_BACKSPACE, Key::Backspace}, std::pair{GLFW_KEY_INSERT, Key::Insert}, std::pair{GLFW_KEY_DELETE, Key::Delete},
    std::pair{GLFW_KEY_PAGE_UP, Key::PageUp}, std::pair{GLFW_KEY_PAGE_DOWN, Key::PageDown}, std::pair{GLFW_KEY_HOME, Key::Home},
    std::pair{GLFW_KEY_END, Key::End},
    std::pair{GLFW_KEY_CAPS_LOCK, Key::CapsLock}, std::pair{GLFW_KEY_SCROLL_LOCK, Key::ScrollLock},
    std::pair{GLFW_KEY_NUM_LOCK, Key::NumLock}, std::pair{GLFW_KEY_PRINT_SCREEN, Key::PrintScreen},
    std::pair{GLFW_KEY_PAUSE, Key::Pause}, std::pair{GLFW_KEY_MENU, Key::Menu},
    std::pair{GLFW_KEY_KP_0, Key::Keypad0}, std::pair{GLFW_KEY_KP_1, Key::Keypad1}, std::pair{GLFW_KEY_KP_2, Key::Keypad2},
    std::pair{GLFW_KEY_KP_3, Key::Keypad3}, std::pair{GLFW_KEY_KP_4, Key::Keypad4}, std::pair{GLFW_KEY_KP_5, Key::Keypad5},
    std::pair{GLFW_KEY_KP_6, Key::Keypad6}, std::pair{GLFW_KEY_KP_7, Key::Keypad7}, std::pair{GLFW_KEY_KP_8, Key::Keypad8},
    std::pair{GLFW_KEY_KP_9, Key::Keypad9},
    std::pair{GLFW_KEY_KP_DECIMAL, Key::KeypadDecimal}, std::pair{GLFW_KEY_KP_DIVIDE, Key::KeypadDivide},
    std::pair{GLFW_KEY_KP_MULTIPLY, Key::KeypadMultiply}, std::pair{GLFW_KEY_KP_SUBTRACT, Key::KeypadSubtract},
    std::pair{GLFW_KEY_KP_ADD, Key::KeypadAdd}, std::pair{GLFW_KEY_KP_ENTER, Key::KeypadEnter},
    std::pair{GLFW_KEY_KP_EQUAL, Key::KeypadEqual},
};
// clang-format on

static_assert(table.size() == input::keyCount - 1, "every key but None has a GLFW token");

/** The table as arrays indexed by the token and by the key, made once at the first lookup. */
struct Lookup {
  std::array<Key, GLFW_KEY_LAST + 1> byToken{};
  std::array<int, input::keyCount> byKey{};

  Lookup() {
    byToken.fill(Key::None);
    byKey.fill(GLFW_KEY_UNKNOWN);
    for (auto const &[token, key] : table) {
      byToken[static_cast<std::size_t>(token)] = key;
      byKey[static_cast<std::size_t>(key)] = token;
    }
  }
};

Lookup const &lookup() {
  static Lookup const made;
  return made;
}

/** The table as a span of the type the header promises (a `std::array` of `std::pair<int, Key>`). */
constexpr std::array<std::pair<int, Key>, table.size()> asPairs = [] {
  std::array<std::pair<int, Key>, table.size()> made{};
  for (std::size_t i = 0; i < table.size(); ++i) {
    made[i] = table[i];
  }
  return made;
}();

} // namespace

std::span<std::pair<int, input::Key> const> glfwKeyTable() noexcept { return asPairs; }

input::Key keyFromGlfw(int token) noexcept {
  if (token < 0 || token > GLFW_KEY_LAST) {
    return Key::None;
  }
  return lookup().byToken[static_cast<std::size_t>(token)];
}

int glfwKeyOf(input::Key key) noexcept {
  std::size_t const number = static_cast<std::size_t>(key);
  return number < input::keyCount ? lookup().byKey[number] : GLFW_KEY_UNKNOWN;
}

input::Modifiers modifiersFromGlfw(int mods) noexcept {
  return static_cast<input::Modifiers>(mods & (GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER));
}

std::optional<input::MouseButton> mouseButtonFromGlfw(int button) noexcept {
  if (button < 0 || button >= static_cast<int>(input::mouseButtonCount)) {
    return std::nullopt;
  }
  return static_cast<input::MouseButton>(button);
}

std::optional<input::ButtonAction> actionFromGlfw(int action) noexcept {
  switch (action) {
  case GLFW_RELEASE:
    return input::ButtonAction::Release;
  case GLFW_PRESS:
    return input::ButtonAction::Press;
  case GLFW_REPEAT:
    return input::ButtonAction::Repeat;
  default:
    return std::nullopt;
  }
}

} // namespace window
