#include <limits>
#include <set>

#include <doctest/doctest.h>

#include <GLFW/glfw3.h>

#include "Input/Key.hpp"
#include "Window/GlfwInput.hpp"

namespace {

using input::ButtonAction;
using input::Key;
using input::Modifiers;
using input::MouseButton;

} // namespace

TEST_CASE("glfw input: every key of the engine but None has one GLFW token, and every token one key") {
  std::set<int> tokens;
  std::set<Key> keys;
  for (auto const &[token, key] : window::glfwKeyTable()) {
    CAPTURE(token);
    CAPTURE(input::keyName(key));
    CHECK(token > 0);
    CHECK(token <= GLFW_KEY_LAST);
    CHECK(key != Key::None);
    CHECK(tokens.insert(token).second);
    CHECK(keys.insert(key).second);
  }
  CHECK(keys.size() == input::keyCount - 1);
  for (std::size_t number = 1; number < input::keyCount; ++number) {
    CAPTURE(input::keyName(static_cast<Key>(number)));
    CHECK(keys.contains(static_cast<Key>(number)));
  }
}

TEST_CASE("glfw input: a token translates to its key and back") {
  for (auto const &[token, key] : window::glfwKeyTable()) {
    CAPTURE(token);
    CHECK(window::keyFromGlfw(token) == key);
    CHECK(window::glfwKeyOf(key) == token);
  }
}

TEST_CASE("glfw input: keys are the physical positions of the US layout, which is what GLFW's tokens are") {
  CHECK(window::keyFromGlfw(GLFW_KEY_W) == Key::W);
  CHECK(window::keyFromGlfw(GLFW_KEY_A) == Key::A);
  CHECK(window::keyFromGlfw(GLFW_KEY_Z) == Key::Z);
  CHECK(window::keyFromGlfw(GLFW_KEY_0) == Key::Digit0);
  CHECK(window::keyFromGlfw(GLFW_KEY_9) == Key::Digit9);
  CHECK(window::keyFromGlfw(GLFW_KEY_F1) == Key::F1);
  CHECK(window::keyFromGlfw(GLFW_KEY_F5) == Key::F5);
  CHECK(window::keyFromGlfw(GLFW_KEY_F24) == Key::F24);
  CHECK(window::keyFromGlfw(GLFW_KEY_LEFT_SHIFT) == Key::LeftShift);
  CHECK(window::keyFromGlfw(GLFW_KEY_RIGHT_SHIFT) == Key::RightShift);
  CHECK(window::keyFromGlfw(GLFW_KEY_LEFT_CONTROL) == Key::LeftControl);
  CHECK(window::keyFromGlfw(GLFW_KEY_RIGHT_ALT) == Key::RightAlt);
  CHECK(window::keyFromGlfw(GLFW_KEY_LEFT_SUPER) == Key::LeftSuper);
  CHECK(window::keyFromGlfw(GLFW_KEY_SPACE) == Key::Space);
  CHECK(window::keyFromGlfw(GLFW_KEY_ENTER) == Key::Enter);
  CHECK(window::keyFromGlfw(GLFW_KEY_KP_ENTER) == Key::KeypadEnter);
  CHECK(window::keyFromGlfw(GLFW_KEY_KP_0) == Key::Keypad0);
  CHECK(window::keyFromGlfw(GLFW_KEY_GRAVE_ACCENT) == Key::GraveAccent);
  CHECK(window::keyFromGlfw(GLFW_KEY_LEFT_BRACKET) == Key::LeftBracket);
  CHECK(window::keyFromGlfw(GLFW_KEY_UP) == Key::Up);
  CHECK(window::keyFromGlfw(GLFW_KEY_PAGE_DOWN) == Key::PageDown);
  CHECK(window::keyFromGlfw(GLFW_KEY_MENU) == Key::Menu);
  CHECK(window::keyFromGlfw(GLFW_KEY_WORLD_1) == Key::World1);
  CHECK(window::keyFromGlfw(GLFW_KEY_ESCAPE) == Key::Escape);
}

TEST_CASE("glfw input: a token the engine does not name is no key, whatever it is") {
  CHECK(window::keyFromGlfw(GLFW_KEY_UNKNOWN) == Key::None);
  CHECK(window::keyFromGlfw(0) == Key::None);
  CHECK(window::keyFromGlfw(31) == Key::None);
  CHECK(window::keyFromGlfw(33) == Key::None);
  CHECK(window::keyFromGlfw(GLFW_KEY_F25) == Key::None);
  CHECK(window::keyFromGlfw(GLFW_KEY_LAST) == Key::Menu);
  CHECK(window::keyFromGlfw(GLFW_KEY_LAST + 1) == Key::None);
  CHECK(window::keyFromGlfw(100000) == Key::None);
  CHECK(window::keyFromGlfw(-2) == Key::None);
  CHECK(window::keyFromGlfw(-100000) == Key::None);
  CHECK(window::keyFromGlfw(std::numeric_limits<int>::min()) == Key::None);
  CHECK(window::keyFromGlfw(std::numeric_limits<int>::max()) == Key::None);

  CHECK(window::glfwKeyOf(Key::None) == GLFW_KEY_UNKNOWN);
  CHECK(window::glfwKeyOf(Key::Count) == GLFW_KEY_UNKNOWN);
  CHECK(window::glfwKeyOf(static_cast<Key>(60000)) == GLFW_KEY_UNKNOWN);
}

TEST_CASE("glfw input: of the modifier bits only shift, control, alt and super are modifiers") {
  CHECK(window::modifiersFromGlfw(0) == Modifiers::None);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_SHIFT) == Modifiers::Shift);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_CONTROL) == Modifiers::Control);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_ALT) == Modifiers::Alt);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_SUPER) == Modifiers::Super);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_SHIFT | GLFW_MOD_ALT) == (Modifiers::Shift | Modifiers::Alt));
  CHECK(window::modifiersFromGlfw(GLFW_MOD_CAPS_LOCK) == Modifiers::None);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_NUM_LOCK) == Modifiers::None);
  CHECK(window::modifiersFromGlfw(GLFW_MOD_CAPS_LOCK | GLFW_MOD_NUM_LOCK | GLFW_MOD_CONTROL) == Modifiers::Control);
  CHECK(window::modifiersFromGlfw(0xFF) == (Modifiers::Shift | Modifiers::Control | Modifiers::Alt | Modifiers::Super));
}

TEST_CASE("glfw input: mouse buttons and actions") {
  CHECK(window::mouseButtonFromGlfw(GLFW_MOUSE_BUTTON_LEFT) == MouseButton::Left);
  CHECK(window::mouseButtonFromGlfw(GLFW_MOUSE_BUTTON_RIGHT) == MouseButton::Right);
  CHECK(window::mouseButtonFromGlfw(GLFW_MOUSE_BUTTON_MIDDLE) == MouseButton::Middle);
  CHECK(window::mouseButtonFromGlfw(GLFW_MOUSE_BUTTON_4) == MouseButton::Button4);
  CHECK(window::mouseButtonFromGlfw(GLFW_MOUSE_BUTTON_8) == MouseButton::Button8);
  CHECK_FALSE(window::mouseButtonFromGlfw(8).has_value());
  CHECK_FALSE(window::mouseButtonFromGlfw(-1).has_value());
  CHECK_FALSE(window::mouseButtonFromGlfw(1000).has_value());

  CHECK(window::actionFromGlfw(GLFW_RELEASE) == ButtonAction::Release);
  CHECK(window::actionFromGlfw(GLFW_PRESS) == ButtonAction::Press);
  CHECK(window::actionFromGlfw(GLFW_REPEAT) == ButtonAction::Repeat);
  CHECK_FALSE(window::actionFromGlfw(3).has_value());
  CHECK_FALSE(window::actionFromGlfw(-1).has_value());
}
