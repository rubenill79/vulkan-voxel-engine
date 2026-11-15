#include <set>
#include <string>
#include <string_view>

#include <doctest/doctest.h>

#include "Input/Key.hpp"
#include "Math/Hash.hpp"

namespace {

using input::Key;
using input::Modifiers;
using input::MouseButton;

} // namespace

TEST_CASE("input keys: every key has a name that parses back to it, and no two share one") {
  std::set<std::string_view> seen;
  for (std::size_t number = 1; number < input::keyCount; ++number) {
    Key const key = static_cast<Key>(number);
    std::string_view const name = input::keyName(key);
    CAPTURE(number);
    CAPTURE(name);
    REQUIRE_FALSE(name.empty());
    CHECK(name != "None");
    CHECK(name != "Unknown");
    CHECK(name.find('+') == std::string_view::npos);
    CHECK(name.find(' ') == std::string_view::npos);
    CHECK(seen.insert(name).second);
    std::optional<Key> const parsed = input::keyFromName(name);
    REQUIRE(parsed.has_value());
    CHECK(*parsed == key);
  }
  CHECK(seen.size() == input::keyCount - 1);
}

TEST_CASE("input keys: the names are pinned, because a file holds them") {
  CHECK(input::keyCount == 120);
  CHECK(input::keyName(Key::W) == "W");
  CHECK(input::keyName(Key::LeftShift) == "LeftShift");
  CHECK(input::keyName(Key::F5) == "F5");
  CHECK(input::keyName(Key::Digit0) == "0");
  CHECK(input::keyName(Key::Digit9) == "9");
  CHECK(input::keyName(Key::KeypadEnter) == "KeypadEnter");
  CHECK(input::keyName(Key::GraveAccent) == "GraveAccent");
  CHECK(static_cast<int>(Key::A) == 1);
  CHECK(static_cast<int>(Key::Z) == 26);

  // The whole list in one hash: a renamed or reordered key changes it (and so would break a saved file).
  math::Hasher64 hasher;
  for (std::size_t number = 1; number < input::keyCount; ++number) {
    std::string_view const name = input::keyName(static_cast<Key>(number));
    hasher.update(name.data(), name.size());
    hasher.add(std::uint8_t{0});
  }
  CHECK(hasher.digest() == 0xbeb08429be8f1344ull);
}

TEST_CASE("input keys: names that are not keys give nothing, and the match is exact") {
  CHECK_FALSE(input::keyFromName("").has_value());
  CHECK_FALSE(input::keyFromName("None").has_value());
  CHECK_FALSE(input::keyFromName("Unknown").has_value());
  CHECK_FALSE(input::keyFromName("w").has_value());
  CHECK_FALSE(input::keyFromName("W ").has_value());
  CHECK_FALSE(input::keyFromName("leftshift").has_value());
  CHECK_FALSE(input::keyFromName("F25").has_value());
  CHECK_FALSE(input::keyFromName("MouseLeft").has_value());
  // A name that sorts after every key's, and one before every key's: the lookup is a search of a sorted table and must not read past its end.
  CHECK_FALSE(input::keyFromName("zzzz").has_value());
  CHECK_FALSE(input::keyFromName("~").has_value());
  CHECK_FALSE(input::keyFromName("ÿ").has_value());
  CHECK_FALSE(input::keyFromName(" ").has_value());
  CHECK(input::keyName(Key::None) == "None");
  CHECK(input::keyName(Key::Count) == "Unknown");
  CHECK(input::keyName(static_cast<Key>(60000)) == "Unknown");
}

TEST_CASE("input keys: mouse buttons and modifiers have names too") {
  CHECK(input::mouseButtonName(MouseButton::Left) == "MouseLeft");
  CHECK(input::mouseButtonName(MouseButton::Right) == "MouseRight");
  CHECK(input::mouseButtonName(MouseButton::Middle) == "MouseMiddle");
  CHECK(input::mouseButtonName(MouseButton::Button4) == "Mouse4");
  CHECK(input::mouseButtonName(MouseButton::Button8) == "Mouse8");
  CHECK(input::mouseButtonName(MouseButton::Count) == "Unknown");
  for (std::size_t number = 0; number < input::mouseButtonCount; ++number) {
    MouseButton const button = static_cast<MouseButton>(number);
    std::optional<MouseButton> const parsed = input::mouseButtonFromName(input::mouseButtonName(button));
    REQUIRE(parsed.has_value());
    CHECK(*parsed == button);
  }
  CHECK_FALSE(input::mouseButtonFromName("Mouse9").has_value());
  CHECK_FALSE(input::mouseButtonFromName("mouseleft").has_value());
  CHECK_FALSE(input::mouseButtonFromName("W").has_value());

  for (Modifiers const modifier : {Modifiers::Control, Modifiers::Shift, Modifiers::Alt, Modifiers::Super}) {
    std::optional<Modifiers> const parsed = input::modifierFromName(input::modifierName(modifier));
    REQUIRE(parsed.has_value());
    CHECK(*parsed == modifier);
  }
  CHECK(input::modifierName(Modifiers::None) == "None");
  CHECK(input::modifierName(Modifiers::Shift | Modifiers::Alt) == "None");
  CHECK_FALSE(input::modifierFromName("None").has_value());
  CHECK_FALSE(input::modifierFromName("Ctrl").has_value());
}

TEST_CASE("input keys: the modifier flags are GLFW's values, and each modifier key is one of them") {
  // Window passes the window system's bits through, so these numbers are a contract with it.
  CHECK(static_cast<int>(Modifiers::Shift) == 1);
  CHECK(static_cast<int>(Modifiers::Control) == 2);
  CHECK(static_cast<int>(Modifiers::Alt) == 4);
  CHECK(static_cast<int>(Modifiers::Super) == 8);

  CHECK(input::modifierOf(Key::LeftShift) == Modifiers::Shift);
  CHECK(input::modifierOf(Key::RightShift) == Modifiers::Shift);
  CHECK(input::modifierOf(Key::LeftControl) == Modifiers::Control);
  CHECK(input::modifierOf(Key::RightControl) == Modifiers::Control);
  CHECK(input::modifierOf(Key::LeftAlt) == Modifiers::Alt);
  CHECK(input::modifierOf(Key::RightAlt) == Modifiers::Alt);
  CHECK(input::modifierOf(Key::LeftSuper) == Modifiers::Super);
  CHECK(input::modifierOf(Key::RightSuper) == Modifiers::Super);
  CHECK(input::modifierOf(Key::W) == Modifiers::None);
  CHECK(input::modifierOf(Key::None) == Modifiers::None);

  CHECK(input::contains(Modifiers::Shift | Modifiers::Alt, Modifiers::Shift));
  CHECK(input::contains(Modifiers::Shift, Modifiers::None));
  CHECK(input::contains(Modifiers::None, Modifiers::None));
  CHECK_FALSE(input::contains(Modifiers::Shift, Modifiers::Shift | Modifiers::Alt));
  CHECK_FALSE(input::contains(Modifiers::None, Modifiers::Control));
}
