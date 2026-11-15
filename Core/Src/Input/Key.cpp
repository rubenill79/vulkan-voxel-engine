#include "Input/Key.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace input {

namespace {

struct KeyName {
  std::string_view name;
  Key key;
};

/** The names in the order of the numbers, from the one list that makes the enum: index `i` is `Key(i + 1)`. */
constexpr std::array<std::string_view, keyCount - 1> keyNames = {
#define ENGINE_INPUT_KEY_NAME(identifier, text) std::string_view{text},
    ENGINE_INPUT_KEYS(ENGINE_INPUT_KEY_NAME)
#undef ENGINE_INPUT_KEY_NAME
};

/** The same, sorted by name for a binary search; made once, at the first lookup by name. */
std::array<KeyName, keyCount - 1> const &sortedNames() {
  static std::array<KeyName, keyCount - 1> const table = [] {
    std::array<KeyName, keyCount - 1> made{};
    for (std::size_t i = 0; i < made.size(); ++i) {
      made[i] = {keyNames[i], static_cast<Key>(i + 1)};
    }
    std::ranges::sort(made, [](KeyName const &a, KeyName const &b) { return a.name < b.name; });
    return made;
  }();
  return table;
}

constexpr std::array<std::string_view, mouseButtonCount> mouseNames = {"MouseLeft", "MouseRight", "MouseMiddle", "Mouse4",
                                                                       "Mouse5",    "Mouse6",     "Mouse7",      "Mouse8"};

} // namespace

std::string_view keyName(Key key) noexcept {
  if (key == Key::None) {
    return "None";
  }
  std::size_t const number = static_cast<std::size_t>(key);
  if (number >= keyCount) {
    return "Unknown";
  }
  return keyNames[number - 1];
}

std::optional<Key> keyFromName(std::string_view name) noexcept {
  std::array<KeyName, keyCount - 1> const &table = sortedNames();
  auto const found = std::ranges::lower_bound(table, name, {}, &KeyName::name);
  if (found == table.end() || found->name != name) {
    return std::nullopt;
  }
  return found->key;
}

std::string_view mouseButtonName(MouseButton button) noexcept {
  std::size_t const number = static_cast<std::size_t>(button);
  return number < mouseButtonCount ? mouseNames[number] : "Unknown";
}

std::optional<MouseButton> mouseButtonFromName(std::string_view name) noexcept {
  for (std::size_t i = 0; i < mouseButtonCount; ++i) {
    if (mouseNames[i] == name) {
      return static_cast<MouseButton>(i);
    }
  }
  return std::nullopt;
}

std::string_view modifierName(Modifiers modifier) noexcept {
  switch (modifier) {
  case Modifiers::Control:
    return "Control";
  case Modifiers::Shift:
    return "Shift";
  case Modifiers::Alt:
    return "Alt";
  case Modifiers::Super:
    return "Super";
  default:
    return "None";
  }
}

std::optional<Modifiers> modifierFromName(std::string_view name) noexcept {
  for (Modifiers const candidate : {Modifiers::Control, Modifiers::Shift, Modifiers::Alt, Modifiers::Super}) {
    if (modifierName(candidate) == name) {
      return candidate;
    }
  }
  return std::nullopt;
}

} // namespace input
