#include "Input/Binding.hpp"

#include <array>
#include <format>

namespace input {

namespace {

constexpr std::array<Modifiers, 4> modifierOrder = {Modifiers::Control, Modifiers::Shift, Modifiers::Alt, Modifiers::Super};

} // namespace

std::string formatBinding(Binding const &binding) {
  if (!isValid(binding)) {
    return "None";
  }
  std::string text;
  for (Modifiers const modifier : modifierOrder) {
    if (contains(binding.modifiers, modifier)) {
      text += modifierName(modifier);
      text += '+';
    }
  }
  if (binding.kind == Binding::Kind::Key) {
    text += keyName(static_cast<Key>(binding.code));
  } else {
    text += mouseButtonName(static_cast<MouseButton>(binding.code));
  }
  return text;
}

std::expected<Binding, std::string> parseBinding(std::string_view text) {
  if (text.empty()) {
    return std::unexpected("a binding is empty");
  }
  Binding binding;
  std::size_t begin = 0;
  while (true) {
    std::size_t const plus = text.find('+', begin);
    bool const last = plus == std::string_view::npos;
    std::string_view const part = text.substr(begin, last ? std::string_view::npos : plus - begin);
    if (part.empty()) {
      return std::unexpected(std::format("\"{}\" has an empty part", text));
    }
    if (last) {
      if (std::optional<Key> const key = keyFromName(part)) {
        binding.kind = Binding::Kind::Key;
        binding.code = static_cast<std::uint16_t>(*key);
      } else if (std::optional<MouseButton> const button = mouseButtonFromName(part)) {
        binding.kind = Binding::Kind::Mouse;
        binding.code = static_cast<std::uint16_t>(*button);
      } else {
        return std::unexpected(std::format("\"{}\" is not a key, a mouse button or a modifier (in \"{}\")", part, text));
      }
      return binding;
    }
    std::optional<Modifiers> const modifier = modifierFromName(part);
    if (!modifier) {
      return std::unexpected(std::format("\"{}\" is not a modifier (Control, Shift, Alt or Super; in \"{}\")", part, text));
    }
    if (contains(binding.modifiers, *modifier)) {
      return std::unexpected(std::format("\"{}\" names {} twice", text, part));
    }
    binding.modifiers |= *modifier;
    begin = plus + 1;
  }
}

bool pressed(InputState const &state, Binding const &binding) noexcept {
  if (!isValid(binding) || !contains(state.modifiers(), binding.modifiers)) {
    return false;
  }
  return binding.kind == Binding::Kind::Key ? state.pressed(static_cast<Key>(binding.code))
                                            : state.pressed(static_cast<MouseButton>(binding.code));
}

bool down(InputState const &state, Binding const &binding) noexcept {
  if (!isValid(binding) || !contains(state.modifiers(), binding.modifiers)) {
    return false;
  }
  return binding.kind == Binding::Kind::Key ? state.down(static_cast<Key>(binding.code))
                                            : state.down(static_cast<MouseButton>(binding.code));
}

bool released(InputState const &state, Binding const &binding) noexcept {
  if (!isValid(binding) || !contains(state.modifiersAtFrameStart(), binding.modifiers)) {
    return false;
  }
  return binding.kind == Binding::Kind::Key ? state.released(static_cast<Key>(binding.code))
                                            : state.released(static_cast<MouseButton>(binding.code));
}

} // namespace input
