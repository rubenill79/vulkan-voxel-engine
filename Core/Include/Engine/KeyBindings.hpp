#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "Engine/Settings.hpp"

/**
 * @brief The things the player can do with the keyboard that have a key of their own: game code asks `Input::isActionDown(Action::MoveForward)`, not for a key, so that the
 * player can choose the keys (Settings > Controls) and a game controller's buttons can do the same things (Gamepad).
 *
 * The mouse's buttons, the number keys that choose a block, and Escape are not actions: they are what they are.
 */
enum class Action : int {
  // The camera.
  MoveForward,
  MoveBack,
  MoveLeft,
  MoveRight,
  TurnLeft,
  TurnRight,
  TiltUp,
  TiltDown,
  Fast,
  Slow,
  // Building.
  Inventory,
  BrushNarrower,
  BrushWider,
  BrushShallower,
  BrushDeeper,
  BrushShape,
  ModelTurnLeft,
  ModelTurnRight,
  // The game.
  Settings,
  QuickSave,
  QuickLoad,
  Objectives,
  // The display and the diagnostics.
  Wireframe,
  PerformanceLog,
  PerformanceWindows,
  FrustumCulling,
  Shadows,
  ChunkBorders,
  Pause,
  SimulationSpeed,
  Count
};

/** @brief How many actions there are. */
constexpr std::size_t ACTION_COUNT = static_cast<std::size_t>(Action::Count);

/** @brief How many keys an action can have (a primary and a second one: W and the up arrow both move forward). */
constexpr int KEY_SLOTS = 2;

/** @brief The key code of "no key" (GLFW's GLFW_KEY_UNKNOWN). */
constexpr int KEY_NONE = -1;

/** @brief What the settings window needs to say about an action. The texts are English, for `tr()`. */
struct ActionInfo {
  /** @brief The name in `settings.ini` (`keys.<id>`). It never changes: saved settings use it. */
  char const *id;
  /** @brief The group the settings window lists it under. */
  char const *group;
  /** @brief What it is called. */
  char const *label;
  /** @brief A sentence for a tooltip, or null. */
  char const *help;
  /** @brief The keys it has until the player changes them (GLFW key codes, KEY_NONE for none). */
  std::array<int, KEY_SLOTS> defaults;
};

/**
 * @brief Which keys do which actions: two for each, settable, saved in the settings file (`keys.<id> = W, Up`, only for the ones that are not the defaults).
 *
 * A key does one action: giving a key to an action takes it from the one that had it (assign() says which). The class keeps no state of the keyboard: Input has that, and the
 * bindings to read it with.
 */
class KeyBindings {
public:
  /** @brief The action that lost a key to another one (see assign()). */
  struct Displaced {
    Action action;
    int slot;
    int key;
  };

  KeyBindings() { resetAll(); }

  /** @brief Get what is said about an action. */
  static ActionInfo const &info(Action action);

  /** @brief Get the key an action has in a slot (GLFW code), or KEY_NONE. */
  int getKey(Action action, int slot) const { return keys[static_cast<std::size_t>(action)][static_cast<std::size_t>(slot)]; }

  /** @brief Get whether a key is one of an action's. */
  bool isBoundTo(Action action, int key) const;

  /** @brief Get the actions a key makes (none, or one: a key is given to one action at a time). */
  std::vector<Action> actionsFor(int key) const;

  /**
   * @brief Give a key to an action. If another action had it, it loses it.
   * @param action The action.
   * @param slot Which of its keys (0 to KEY_SLOTS - 1).
   * @param key The GLFW key code; refused (nothing changes) unless isBindable().
   * @return The action that lost the key, if there was one.
   */
  std::optional<Displaced> assign(Action action, int slot, int key);

  /** @brief Take the key away from a slot. */
  void clear(Action action, int slot) { keys[static_cast<std::size_t>(action)][static_cast<std::size_t>(slot)] = KEY_NONE; }

  /** @brief Give an action its default keys back (a default another action took stays with it: it is taken from there). */
  void reset(Action action);

  /** @brief Give every action its default keys. */
  void resetAll();

  /** @brief Get whether an action has its default keys. */
  bool isDefault(Action action) const;

  /**
   * @brief The keys of an action as text, for a label ("W / Up"), in the player's language and keyboard layout.
   * @return The names, or an empty text for an action with no key.
   */
  std::string describe(Action action) const;

  /** @brief The name of the key in a slot, or an empty text. */
  std::string describeSlot(Action action, int slot) const { return keyName(getKey(action, slot)); }

  /**
   * @brief A label with the action's key after it: "Shadows (F5)" (the label as it is without a key).
   * @param label The label, already translated.
   * @param action The action.
   */
  std::string labelWithKey(char const *label, Action action) const;

  /**
   * @brief The name of a key to show: the glyph the keyboard layout has on it for the printable ones, our own (translated) word for the others.
   * @param key The GLFW key code.
   * @return The text, or an empty one for KEY_NONE or a key nobody can name.
   */
  static std::string keyName(int key);

  /** @brief The name a key has in the settings file (`LeftBracket`, `F5`), the same on every machine; empty if it has none. */
  static std::string settingName(int key);

  /** @brief The key with a name of the settings file, or KEY_NONE. */
  static int keyFromSettingName(std::string const &name);

  /** @brief Get whether a key can be given to an action (any key that has a name; not Escape, which leaves menus and cancels the choosing of a key). */
  static bool isBindable(int key);

  /** @brief Write what differs from the defaults. */
  void save(Settings &out) const;

  /** @brief Read what the file says (the defaults for what it does not, or cannot be read). */
  void load(Settings const &in);

private:
  std::array<std::array<int, KEY_SLOTS>, ACTION_COUNT> keys{};
};
