#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Input/Binding.hpp"
#include "Input/InputState.hpp"
#include "Serialization/Type.hpp"

namespace input {

/** @brief An action as an index into its map: a frame's query is an array read. Only the map that made it knows what it stands for. */
struct ActionId {
  static constexpr std::uint32_t none = 0xFFFFFFFFu;

  std::uint32_t index = none;

  constexpr bool valid() const noexcept { return index != none; }
  friend constexpr bool operator==(ActionId const &, ActionId const &) = default;
};

/** @brief What a registration says about an action. */
struct ActionDesc {
  /** @brief The bindings it has until the player changes them. */
  std::vector<Binding> defaults;
  /** @brief The localization key of its label (plan, section 6.7); empty means `action.` and the name. */
  std::string label;
};

/** @brief Two actions that one binding triggers (`conflicts()`), the actions in the order they were registered. */
struct BindingConflict {
  Binding binding;
  std::vector<ActionId> actions;
};

/**
 * @brief The player's bindings as a document: only what was changed, over the registered defaults, the way a layer of cvars is
 * (`<state>/bindings.json`). `actions` maps an action's name to its bindings as text; an action that is listed has exactly those (an empty
 * list is an action the player unbound), one that is not listed has its defaults.
 */
struct BindingsFile {
  std::map<std::string, std::vector<std::string>> actions;
};
ENGINE_TYPE(BindingsFile, "input.Bindings", 1, ENGINE_FIELD(actions))

/** @brief What reading a bindings document did. */
struct BindingsReport {
  /** @brief One line for each thing wrong with the text (`file:line:col: error: ...` where there is a place). */
  std::vector<std::string> problems;
  /** @brief Actions whose bindings the document set. */
  std::size_t applied = 0;
  /** @brief Actions in the document that nobody has registered: kept, and written back (a mod that is not installed now). */
  std::size_t kept = 0;
  /** @brief False when the text could not be read at all, or its structure was wrong: then nothing was changed. */
  bool loaded = true;

  bool ok() const noexcept { return loaded && problems.empty(); }
};

/** @brief Whether a text can be an action's name: a letter, then letters, digits and `_ . : -`, up to 128 bytes (a mod's is `mod:name`). */
bool isValidActionName(std::string_view name) noexcept;

/**
 * @brief The actions of a run, registered by the engine, the game and mods under stable names, with the bindings that trigger them
 * (ADR 012, section B). One made by whoever owns the input (no global); the owner thread's.
 *
 * - **Names are the identity** (`camera.move_forward`, `mymod:zoom`); registering the same name again gives the same `ActionId` (and warns if
 *   its defaults differ: the first registration stands). A mod adds the things a player does by registering them.
 * - **Bindings are data**: `loadBindings` and `dumpBindings` read and write the `BindingsFile` text and touch no file. A document is the
 *   whole layer (what it does not name goes back to its defaults) and is applied all or nothing as a document; an action with a binding
 *   that cannot be read has its defaults and the problem is reported. **An action nobody has registered is kept and written
 *   back**, and applied if it is registered later, so a mod that is not installed does not lose its keys.
 * - **Queries** take the `InputState` (the map holds no pointer to it). They return nothing while the UI has the keyboard or the mouse
 *   (`InputState::blocksKeyboard`, `blocksMouse`, which a captured cursor lifts): `pressed`, `down` and `released` all, so a held action
 *   ends when a panel takes the keyboard and a press that the UI swallowed has no release to match. A continuous action uses `down`.
 * - **Conflicts** are reported, not refused: a binding two actions share fires both, and the editor will list them.
 */
class ActionMap {
public:
  /** @brief Make an action, or find the one that has this name. Fails (a message, nothing made) for a name `isValidActionName` refuses or a default that names nothing real. */
  std::expected<ActionId, std::string> registerAction(std::string_view name, ActionDesc desc);

  std::optional<ActionId> find(std::string_view name) const;
  std::size_t size() const noexcept { return entries_.size(); }
  /** @brief The name and the label's key of an action; empty for an id this map did not make. */
  std::string_view name(ActionId id) const noexcept;
  std::string_view label(ActionId id) const noexcept;

  /** @brief The bindings in force and the ones the registration gave; empty for an id this map did not make. */
  std::span<Binding const> bindings(ActionId id) const noexcept;
  std::span<Binding const> defaults(ActionId id) const noexcept;
  /** @brief Whether the bindings differ from the defaults (what `dumpBindings` writes). */
  bool isChanged(ActionId id) const noexcept;
  /** @brief Replace an action's bindings (the player's rebinding). A binding that names nothing real is left out. False for a bad id. */
  bool setBindings(ActionId id, std::vector<Binding> bindings);
  void resetBindings(ActionId id);
  /** @brief Every action back to its defaults. The kept bindings of uninstalled mods stay. */
  void resetAll();

  bool pressed(InputState const &state, ActionId id) const noexcept;
  bool down(InputState const &state, ActionId id) const noexcept;
  bool released(InputState const &state, ActionId id) const noexcept;
  /** @brief -1, 0 or 1: `positive` held minus `negative` held (both held is 0). */
  float axis(InputState const &state, ActionId negative, ActionId positive) const noexcept;

  /** @brief The bindings that more than one action has, sorted by binding. */
  std::vector<BindingConflict> conflicts() const;

  /** @brief Make the document the bindings (see the class). `file` names the text in the problems. */
  BindingsReport loadBindings(std::string_view text, std::string_view file = {});
  /** @brief The document of what differs from the defaults, and of the kept bindings of actions nobody has registered. */
  std::expected<std::string, std::string> dumpBindings() const;
  /** @brief How many actions of uninstalled mods are kept. */
  std::size_t keptCount() const noexcept { return kept_.size(); }

private:
  struct Entry {
    std::string name;
    std::string label;
    std::vector<Binding> defaults;
    std::vector<Binding> bindings;
  };

  Entry const *entryOf(ActionId id) const noexcept {
    return id.index < entries_.size() ? &entries_[id.index] : nullptr;
  }
  /** Whether a binding of this kind may be answered now (the UI's say). */
  static bool allowed(InputState const &state, Binding const &binding) noexcept;
  /** Parse the texts of one action's bindings, or the first problem. */
  static std::expected<std::vector<Binding>, std::string> parseAll(std::vector<std::string> const &texts);

  std::vector<Entry> entries_;
  std::unordered_map<std::string, std::uint32_t> byName_;
  /** The actions of the document that nobody registered, as the text the document had. */
  std::map<std::string, std::vector<std::string>> kept_;
};

} // namespace input
