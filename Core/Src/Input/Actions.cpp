#include "Input/Actions.hpp"

#include <algorithm>
#include <format>

#include "Logging/Log.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"

namespace input {

namespace {

logging::Channel const channel{"input"};

/** `file: ` where there is a file name, else nothing: the front of a line of the report that has no place in the text. */
std::string prefixOf(std::string_view file) { return file.empty() ? std::string() : std::format("{}: ", file); }

bool sameBindings(std::span<Binding const> a, std::span<Binding const> b) noexcept {
  return std::ranges::equal(a, b);
}

} // namespace

bool isValidActionName(std::string_view name) noexcept {
  if (name.empty() || name.size() > 128) {
    return false;
  }
  auto const letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (!letter(name.front())) {
    return false;
  }
  return std::ranges::all_of(name, [&](char c) {
    return letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
  });
}

std::expected<std::vector<Binding>, std::string> ActionMap::parseAll(std::vector<std::string> const &texts) {
  std::vector<Binding> parsed;
  parsed.reserve(texts.size());
  for (std::string const &text : texts) {
    std::expected<Binding, std::string> binding = parseBinding(text);
    if (!binding) {
      return std::unexpected(std::move(binding.error()));
    }
    parsed.push_back(*binding);
  }
  return parsed;
}

std::expected<ActionId, std::string> ActionMap::registerAction(std::string_view name, ActionDesc desc) {
  if (!isValidActionName(name)) {
    return std::unexpected(std::format("\"{}\" is not a name for an action (a letter, then letters, digits and _ . : -, up to 128 bytes)",
                                       name.substr(0, 64)));
  }
  for (Binding const &binding : desc.defaults) {
    if (!isValid(binding)) {
      return std::unexpected(std::format("action \"{}\" has a default binding that names no real key or button", name));
    }
  }
  if (auto const existing = byName_.find(std::string(name)); existing != byName_.end()) {
    Entry const &entry = entries_[existing->second];
    if (!sameBindings(entry.defaults, desc.defaults)) {
      logging::warning(channel, "action \"{}\" is registered again with other default bindings; the first stand", name);
    }
    return ActionId{existing->second};
  }

  Entry entry;
  entry.name = std::string(name);
  entry.label = desc.label.empty() ? std::format("action.{}", name) : std::move(desc.label);
  entry.defaults = std::move(desc.defaults);
  entry.bindings = entry.defaults;

  // A document that was read before this registration may have had bindings for it (a mod that came later than the file).
  if (auto const waiting = kept_.find(entry.name); waiting != kept_.end()) {
    std::expected<std::vector<Binding>, std::string> parsed = parseAll(waiting->second);
    if (parsed) {
      entry.bindings = std::move(*parsed);
    } else {
      logging::warning(channel, "the saved bindings of action \"{}\" cannot be read ({}); its defaults are used", name, parsed.error());
    }
    kept_.erase(waiting);
  }

  std::uint32_t const index = static_cast<std::uint32_t>(entries_.size());
  byName_.emplace(entry.name, index);
  entries_.push_back(std::move(entry));
  return ActionId{index};
}

std::optional<ActionId> ActionMap::find(std::string_view name) const {
  auto const found = byName_.find(std::string(name));
  if (found == byName_.end()) {
    return std::nullopt;
  }
  return ActionId{found->second};
}

std::string_view ActionMap::name(ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  return entry != nullptr ? std::string_view(entry->name) : std::string_view();
}

std::string_view ActionMap::label(ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  return entry != nullptr ? std::string_view(entry->label) : std::string_view();
}

std::span<Binding const> ActionMap::bindings(ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  return entry != nullptr ? std::span<Binding const>(entry->bindings) : std::span<Binding const>();
}

std::span<Binding const> ActionMap::defaults(ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  return entry != nullptr ? std::span<Binding const>(entry->defaults) : std::span<Binding const>();
}

bool ActionMap::isChanged(ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  return entry != nullptr && !sameBindings(entry->bindings, entry->defaults);
}

bool ActionMap::setBindings(ActionId id, std::vector<Binding> bindings) {
  if (id.index >= entries_.size()) {
    return false;
  }
  std::erase_if(bindings, [](Binding const &binding) { return !isValid(binding); });
  entries_[id.index].bindings = std::move(bindings);
  return true;
}

void ActionMap::resetBindings(ActionId id) {
  if (id.index < entries_.size()) {
    entries_[id.index].bindings = entries_[id.index].defaults;
  }
}

void ActionMap::resetAll() {
  for (Entry &entry : entries_) {
    entry.bindings = entry.defaults;
  }
}

bool ActionMap::allowed(InputState const &state, Binding const &binding) noexcept {
  return binding.kind == Binding::Kind::Key ? !state.blocksKeyboard() : !state.blocksMouse();
}

bool ActionMap::pressed(InputState const &state, ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  if (entry == nullptr) {
    return false;
  }
  return std::ranges::any_of(entry->bindings, [&](Binding const &binding) {
    return allowed(state, binding) && input::pressed(state, binding);
  });
}

bool ActionMap::down(InputState const &state, ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  if (entry == nullptr) {
    return false;
  }
  return std::ranges::any_of(entry->bindings, [&](Binding const &binding) {
    return allowed(state, binding) && input::down(state, binding);
  });
}

bool ActionMap::released(InputState const &state, ActionId id) const noexcept {
  Entry const *entry = entryOf(id);
  if (entry == nullptr) {
    return false;
  }
  return std::ranges::any_of(entry->bindings, [&](Binding const &binding) {
    return allowed(state, binding) && input::released(state, binding);
  });
}

float ActionMap::axis(InputState const &state, ActionId negative, ActionId positive) const noexcept {
  return (down(state, positive) ? 1.0f : 0.0f) - (down(state, negative) ? 1.0f : 0.0f);
}

std::vector<BindingConflict> ActionMap::conflicts() const {
  std::map<Binding, std::vector<ActionId>> users;
  for (std::uint32_t i = 0; i < entries_.size(); ++i) {
    std::vector<Binding> seen;
    for (Binding const &binding : entries_[i].bindings) {
      if (std::ranges::find(seen, binding) != seen.end()) {
        continue;
      }
      seen.push_back(binding);
      users[binding].push_back(ActionId{i});
    }
  }
  std::vector<BindingConflict> found;
  for (auto &[binding, actions] : users) {
    if (actions.size() > 1) {
      found.push_back(BindingConflict{binding, std::move(actions)});
    }
  }
  return found;
}

BindingsReport ActionMap::loadBindings(std::string_view text, std::string_view file) {
  BindingsReport report;
  BindingsFile document;
  std::expected<serialization::ReadReport, serialization::Issue> read =
      serialization::loadJson(text, document, serialization::ParseLimits::untrusted());
  if (!read) {
    report.loaded = false;
    report.problems.push_back(serialization::format(read.error(), file, text));
    return report;
  }
  for (serialization::Issue const &issue : read->issues) {
    report.problems.push_back(serialization::format(issue, file, text));
  }
  if (read->suppressed() > 0) {
    report.problems.push_back(std::format("{}and {} more problems", prefixOf(file), read->suppressed()));
  }
  if (!read->ok()) {
    // The structure is wrong (an action's bindings that are not a list of texts, say): reading it as a layer would unbind everything.
    report.loaded = false;
    return report;
  }

  resetAll();
  kept_.clear();
  for (auto &[name, texts] : document.actions) {
    std::optional<ActionId> const id = find(name);
    if (!id) {
      kept_.emplace(name, std::move(texts));
      ++report.kept;
      continue;
    }
    std::expected<std::vector<Binding>, std::string> parsed = parseAll(texts);
    if (!parsed) {
      report.problems.push_back(std::format("{}error: action \"{}\": {}; its defaults are used", prefixOf(file), name, parsed.error()));
      continue;
    }
    entries_[id->index].bindings = std::move(*parsed);
    ++report.applied;
  }

  for (BindingConflict const &conflict : conflicts()) {
    std::string users;
    for (ActionId const action : conflict.actions) {
      users += users.empty() ? "" : ", ";
      users += name(action);
    }
    logging::warning(channel, "{} is bound to more than one action: {}", formatBinding(conflict.binding), users);
  }
  if (report.kept > 0) {
    logging::info(channel, "{} saved action(s) are not registered and are kept as they are", report.kept);
  }
  return report;
}

std::expected<std::string, std::string> ActionMap::dumpBindings() const {
  BindingsFile document;
  document.actions = kept_;
  for (Entry const &entry : entries_) {
    if (sameBindings(entry.bindings, entry.defaults)) {
      continue;
    }
    std::vector<std::string> texts;
    texts.reserve(entry.bindings.size());
    for (Binding const &binding : entry.bindings) {
      texts.push_back(formatBinding(binding));
    }
    document.actions[entry.name] = std::move(texts);
  }
  std::expected<std::string, serialization::Issue> text = serialization::dumpJson(document);
  if (!text) {
    return std::unexpected(std::move(text.error().message));
  }
  return std::move(*text);
}

} // namespace input
