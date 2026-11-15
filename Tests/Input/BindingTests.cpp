#include <cstdint>
#include <string>

#include <doctest/doctest.h>

#include "Input/Binding.hpp"
#include "Input/InputState.hpp"

namespace {

using input::Binding;
using input::ButtonAction;
using input::InputState;
using input::Key;
using input::KeyEvent;
using input::Modifiers;
using input::MouseButton;
using input::MouseButtonEvent;

void press(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Press, Modifiers::None}); }
void release(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Release, Modifiers::None}); }

std::string errorOf(std::string_view text) {
  auto parsed = input::parseBinding(text);
  REQUIRE_FALSE(parsed.has_value());
  return parsed.error();
}

} // namespace

TEST_CASE("input bindings: the text of a binding is modifiers in a fixed order and then the key") {
  CHECK(input::formatBinding(input::keyBinding(Key::W)) == "W");
  CHECK(input::formatBinding(input::keyBinding(Key::S, Modifiers::Control)) == "Control+S");
  CHECK(input::formatBinding(input::keyBinding(Key::S, Modifiers::Shift | Modifiers::Control)) == "Control+Shift+S");
  CHECK(input::formatBinding(input::keyBinding(Key::F5, Modifiers::Super | Modifiers::Alt | Modifiers::Shift | Modifiers::Control)) ==
        "Control+Shift+Alt+Super+F5");
  CHECK(input::formatBinding(input::mouseBinding(MouseButton::Left)) == "MouseLeft");
  CHECK(input::formatBinding(input::mouseBinding(MouseButton::Button5, Modifiers::Alt)) == "Alt+Mouse5");
  CHECK(input::formatBinding(input::keyBinding(Key::LeftShift)) == "LeftShift");
  CHECK(input::formatBinding(Binding{}) == "None");
  CHECK(input::formatBinding(input::keyBinding(Key::Count)) == "None");
  CHECK(input::formatBinding(input::mouseBinding(MouseButton::Count)) == "None");
}

TEST_CASE("input bindings: every key and button, with every set of modifiers, writes and reads back to itself") {
  for (unsigned mods = 0; mods < 16; ++mods) {
    Modifiers const modifiers = static_cast<Modifiers>(mods);
    for (std::size_t number = 1; number < input::keyCount; ++number) {
      Binding const binding = input::keyBinding(static_cast<Key>(number), modifiers);
      std::string const text = input::formatBinding(binding);
      auto const parsed = input::parseBinding(text);
      CAPTURE(text);
      REQUIRE(parsed.has_value());
      CHECK(*parsed == binding);
      CHECK(input::formatBinding(*parsed) == text);
    }
    for (std::size_t number = 0; number < input::mouseButtonCount; ++number) {
      Binding const binding = input::mouseBinding(static_cast<MouseButton>(number), modifiers);
      auto const parsed = input::parseBinding(input::formatBinding(binding));
      REQUIRE(parsed.has_value());
      CHECK(*parsed == binding);
    }
  }
}

TEST_CASE("input bindings: the parser takes the modifiers in any order") {
  auto const a = input::parseBinding("Shift+Control+S");
  auto const b = input::parseBinding("Control+Shift+S");
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  CHECK(*a == *b);
  CHECK(input::formatBinding(*a) == "Control+Shift+S");
  auto const c = input::parseBinding("Super+Alt+Shift+Control+MouseMiddle");
  REQUIRE(c.has_value());
  CHECK(*c == input::mouseBinding(MouseButton::Middle, Modifiers::Control | Modifiers::Shift | Modifiers::Alt | Modifiers::Super));
}

TEST_CASE("input bindings: what is wrong with a text is said, naming the part") {
  CHECK(errorOf("") == "a binding is empty");
  CHECK(errorOf("+") == "\"+\" has an empty part");
  CHECK(errorOf("Control+") == "\"Control+\" has an empty part");
  CHECK(errorOf("+S") == "\"+S\" has an empty part");
  CHECK(errorOf("Control++S") == "\"Control++S\" has an empty part");
  CHECK(errorOf("Hyper") == "\"Hyper\" is not a key, a mouse button or a modifier (in \"Hyper\")");
  CHECK(errorOf("Control") == "\"Control\" is not a key, a mouse button or a modifier (in \"Control\")");
  CHECK(errorOf("Ctrl+S") == "\"Ctrl\" is not a modifier (Control, Shift, Alt or Super; in \"Ctrl+S\")");
  CHECK(errorOf("W+S") == "\"W\" is not a modifier (Control, Shift, Alt or Super; in \"W+S\")");
  CHECK(errorOf("Control+Control+S") == "\"Control+Control+S\" names Control twice");
  CHECK(errorOf("None") == "\"None\" is not a key, a mouse button or a modifier (in \"None\")");
  CHECK(errorOf("w") == "\"w\" is not a key, a mouse button or a modifier (in \"w\")");
  CHECK(errorOf(" W") == "\" W\" is not a key, a mouse button or a modifier (in \" W\")");
  CHECK(errorOf("Shift+Mouse9").find("Mouse9") != std::string::npos);
}

TEST_CASE("input bindings: validity") {
  CHECK(input::isValid(input::keyBinding(Key::A)));
  CHECK(input::isValid(input::keyBinding(Key::KeypadEqual)));
  CHECK_FALSE(input::isValid(input::keyBinding(Key::None)));
  CHECK_FALSE(input::isValid(input::keyBinding(Key::Count)));
  CHECK(input::isValid(input::mouseBinding(MouseButton::Left)));
  CHECK(input::isValid(input::mouseBinding(MouseButton::Button8)));
  CHECK_FALSE(input::isValid(input::mouseBinding(MouseButton::Count)));
  CHECK_FALSE(input::isValid(Binding{}));
}

TEST_CASE("input bindings: a binding needs its modifiers held and does not mind others") {
  InputState state;
  state.beginFrame();
  press(state, Key::S);
  CHECK(input::pressed(state, input::keyBinding(Key::S)));
  CHECK_FALSE(input::pressed(state, input::keyBinding(Key::S, Modifiers::Control)));

  state.beginFrame();
  press(state, Key::LeftControl);
  press(state, Key::LeftShift);
  CHECK(input::down(state, input::keyBinding(Key::S)));
  CHECK(input::down(state, input::keyBinding(Key::S, Modifiers::Control)));
  CHECK(input::down(state, input::keyBinding(Key::S, Modifiers::Control | Modifiers::Shift)));
  CHECK_FALSE(input::down(state, input::keyBinding(Key::S, Modifiers::Alt)));
  CHECK_FALSE(input::pressed(state, input::keyBinding(Key::S)));

  state.beginFrame();
  release(state, Key::LeftControl);
  CHECK_FALSE(input::down(state, input::keyBinding(Key::S, Modifiers::Control)));
  CHECK(input::down(state, input::keyBinding(Key::S)));
}

TEST_CASE("input bindings: the modifier of a press is what is held when it is asked, in either order of arrival") {
  InputState state;
  state.beginFrame();
  press(state, Key::S);
  press(state, Key::LeftControl);
  CHECK(input::pressed(state, input::keyBinding(Key::S, Modifiers::Control)));

  InputState other;
  other.beginFrame();
  press(other, Key::LeftControl);
  press(other, Key::S);
  CHECK(input::pressed(other, input::keyBinding(Key::S, Modifiers::Control)));
}

TEST_CASE("input bindings: a release is judged by the modifiers held when the frame began") {
  InputState state;
  state.beginFrame();
  press(state, Key::LeftControl);
  press(state, Key::S);
  state.beginFrame();
  // Control goes first, then S: the combination was held until the frame, and S's release belongs to it.
  release(state, Key::LeftControl);
  release(state, Key::S);
  CHECK(input::released(state, input::keyBinding(Key::S, Modifiers::Control)));
  CHECK(input::released(state, input::keyBinding(Key::S)));
  CHECK_FALSE(input::released(state, input::keyBinding(Key::S, Modifiers::Alt)));

  // A key that goes up with Control not held at the frame's start is not Control+S's release.
  InputState without;
  without.beginFrame();
  press(without, Key::S);
  without.beginFrame();
  release(without, Key::S);
  CHECK(input::released(without, input::keyBinding(Key::S)));
  CHECK_FALSE(input::released(without, input::keyBinding(Key::S, Modifiers::Control)));
}

TEST_CASE("input bindings: a mouse binding reads the mouse and a key binding the keys") {
  InputState state;
  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Right, ButtonAction::Press, Modifiers::None});
  press(state, Key::W);
  CHECK(input::pressed(state, input::mouseBinding(MouseButton::Right)));
  CHECK(input::down(state, input::mouseBinding(MouseButton::Right)));
  CHECK_FALSE(input::pressed(state, input::mouseBinding(MouseButton::Left)));
  // The numbers of a key and of a button are not mixed up: Key 1 is `A`, button 1 is the right one.
  CHECK(input::pressed(state, input::keyBinding(Key::W)));
  CHECK_FALSE(input::pressed(state, input::keyBinding(Key::A)));
  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Right, ButtonAction::Release, Modifiers::None});
  CHECK(input::released(state, input::mouseBinding(MouseButton::Right)));
  CHECK_FALSE(input::down(state, input::mouseBinding(MouseButton::Right)));
}

TEST_CASE("input bindings: a binding that names nothing is never triggered") {
  InputState state;
  state.beginFrame();
  press(state, Key::A);
  CHECK_FALSE(input::pressed(state, Binding{}));
  CHECK_FALSE(input::down(state, Binding{}));
  CHECK_FALSE(input::released(state, Binding{}));
  CHECK_FALSE(input::pressed(state, input::keyBinding(Key::Count)));
}

TEST_CASE("input bindings: a binding that names nothing real never fires, whatever its number truncates to") {
  InputState state;
  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Press, Modifiers::None});
  press(state, Key::A);
  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Release, Modifiers::None});
  state.apply(MouseButtonEvent{MouseButton::Right, ButtonAction::Press, Modifiers::None});
  release(state, Key::A);
  press(state, Key::B);
  REQUIRE(input::pressed(state, input::mouseBinding(MouseButton::Right)));
  REQUIRE(input::released(state, input::mouseBinding(MouseButton::Left)));
  REQUIRE(input::down(state, input::mouseBinding(MouseButton::Right)));

  // A mouse button's number is a byte in the state and 16 bits in a binding: 256 + 1 is the right button to the byte, and nothing to the file.
  Binding const wrapsToRight{Binding::Kind::Mouse, 256 + static_cast<std::uint16_t>(MouseButton::Right), Modifiers::None};
  Binding const wrapsToLeft{Binding::Kind::Mouse, 256, Modifiers::None};
  CHECK_FALSE(input::isValid(wrapsToRight));
  CHECK_FALSE(input::isValid(wrapsToLeft));
  CHECK_FALSE(input::pressed(state, wrapsToRight));
  CHECK_FALSE(input::down(state, wrapsToRight));
  CHECK_FALSE(input::released(state, wrapsToLeft));
  CHECK_FALSE(input::pressed(state, Binding{Binding::Kind::Mouse, static_cast<std::uint16_t>(input::mouseButtonCount), Modifiers::None}));
  // Keys: none, and one past the last.
  CHECK_FALSE(input::pressed(state, Binding{Binding::Kind::Key, 0, Modifiers::None}));
  CHECK_FALSE(input::down(state, Binding{Binding::Kind::Key, static_cast<std::uint16_t>(input::keyCount), Modifiers::None}));
  CHECK_FALSE(input::released(state, Binding{Binding::Kind::Key, 9999, Modifiers::None}));
}
