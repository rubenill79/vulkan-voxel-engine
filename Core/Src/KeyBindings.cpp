#include "Engine/KeyBindings.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

#include <GLFW/glfw3.h>

#include "Engine/Localization.hpp"

namespace {

using Keys = std::array<int, KEY_SLOTS>;

// In the order of `Action`. The groups are the settings window's sections.
constexpr ActionInfo ACTIONS[ACTION_COUNT] = {
    {"moveForward", "Camera", "Move forward", nullptr, {GLFW_KEY_W, GLFW_KEY_UP}},
    {"moveBack", "Camera", "Move back", nullptr, {GLFW_KEY_S, GLFW_KEY_DOWN}},
    {"moveLeft", "Camera", "Move left", nullptr, {GLFW_KEY_A, GLFW_KEY_LEFT}},
    {"moveRight", "Camera", "Move right", nullptr, {GLFW_KEY_D, GLFW_KEY_RIGHT}},
    {"turnLeft", "Camera", "Turn left", nullptr, {GLFW_KEY_Q, KEY_NONE}},
    {"turnRight", "Camera", "Turn right", nullptr, {GLFW_KEY_E, KEY_NONE}},
    {"tiltUp", "Camera", "Raise the view", "Raises the camera and, at the top, looks up at the sky.", {GLFW_KEY_R, KEY_NONE}},
    {"tiltDown", "Camera", "Lower the view", nullptr, {GLFW_KEY_F, KEY_NONE}},
    {"fast", "Camera", "Faster, coarser (hold)",
     "Hold it to move the view faster, to grab the ground with a middle button drag instead of orbiting, and to turn a model that is being placed in quarter turns.",
     {GLFW_KEY_LEFT_SHIFT, KEY_NONE}},
    {"slow", "Camera", "Slower (hold)", "Hold it to move the view slower.", {GLFW_KEY_LEFT_CONTROL, KEY_NONE}},

    {"inventory", "Building", "Inventory", nullptr, {GLFW_KEY_I, KEY_NONE}},
    {"brushNarrower", "Building", "Narrower brush", nullptr, {GLFW_KEY_LEFT_BRACKET, KEY_NONE}},
    {"brushWider", "Building", "Wider brush", nullptr, {GLFW_KEY_RIGHT_BRACKET, KEY_NONE}},
    {"brushShallower", "Building", "Shallower brush", nullptr, {GLFW_KEY_MINUS, KEY_NONE}},
    {"brushDeeper", "Building", "Deeper brush", nullptr, {GLFW_KEY_EQUAL, KEY_NONE}},
    {"brushShape", "Building", "Round or square brush", nullptr, {GLFW_KEY_TAB, KEY_NONE}},
    {"modelTurnLeft", "Building", "Turn the model left", "Turns the model that is being placed (the Faster key: a quarter turn).", {GLFW_KEY_COMMA, KEY_NONE}},
    {"modelTurnRight", "Building", "Turn the model right", nullptr, {GLFW_KEY_PERIOD, KEY_NONE}},

    {"settings", "Game", "Settings window", nullptr, {GLFW_KEY_F10, KEY_NONE}},
    {"quickSave", "Game", "Quick save", nullptr, {GLFW_KEY_F9, KEY_NONE}},
    {"quickLoad", "Game", "Quick load", nullptr, {GLFW_KEY_F11, KEY_NONE}},
    {"objectives", "Game", "Objectives", nullptr, {GLFW_KEY_O, KEY_NONE}},

    {"wireframe", "Display and diagnostics", "Wireframe", "Off, outlines over the scene, outlines only.", {GLFW_KEY_F1, KEY_NONE}},
    {"performanceLog", "Display and diagnostics", "Performance log (start / stop)", nullptr, {GLFW_KEY_F2, KEY_NONE}},
    {"performanceWindows", "Display and diagnostics", "Performance windows", nullptr, {GLFW_KEY_F3, KEY_NONE}},
    {"frustumCulling", "Display and diagnostics", "Skip what is outside the view", nullptr, {GLFW_KEY_F4, KEY_NONE}},
    {"shadows", "Display and diagnostics", "Shadows", nullptr, {GLFW_KEY_F5, KEY_NONE}},
    {"chunkBorders", "Display and diagnostics", "Chunk borders", "Off, hidden by the terrain, see-through.", {GLFW_KEY_F6, KEY_NONE}},
    {"pause", "Display and diagnostics", "Pause the simulation", nullptr, {GLFW_KEY_F7, KEY_NONE}},
    {"simulationSpeed", "Display and diagnostics", "Simulation speed", "Goes through the speeds, and back to the slowest.", {GLFW_KEY_F8, KEY_NONE}},
};

static_assert(ACTIONS[ACTION_COUNT - 1].id != nullptr, "an action has no row in the table of actions");

struct KeyName {
  int key;
  std::string setting; // the same on every machine, no spaces
  std::string display; // English; for the printable keys the layout's own glyph is shown instead
  bool translate;      // whether `display` is a word that has a translation
};

std::vector<KeyName> const &keyNames() {
  static std::vector<KeyName> const names = [] {
    std::vector<KeyName> list;
    auto add = [&list](int key, std::string setting, std::string display, bool translate) {
      list.push_back(KeyName{key, std::move(setting), std::move(display), translate});
    };
    for (int letter = 0; letter < 26; ++letter) {
      std::string const name(1, static_cast<char>('A' + letter));
      add(GLFW_KEY_A + letter, name, name, false);
    }
    for (int digit = 0; digit < 10; ++digit) {
      std::string const name(1, static_cast<char>('0' + digit));
      add(GLFW_KEY_0 + digit, name, name, false);
    }
    for (int number = 1; number <= 25; ++number) {
      std::string const name = "F" + std::to_string(number);
      add(GLFW_KEY_F1 + number - 1, name, name, false);
    }
    for (int digit = 0; digit < 10; ++digit) {
      std::string const digitText(1, static_cast<char>('0' + digit));
      add(GLFW_KEY_KP_0 + digit, "Keypad" + digitText, "Num " + digitText, false);
    }
    add(GLFW_KEY_KP_DECIMAL, "KeypadDecimal", "Num .", false);
    add(GLFW_KEY_KP_DIVIDE, "KeypadDivide", "Num /", false);
    add(GLFW_KEY_KP_MULTIPLY, "KeypadMultiply", "Num *", false);
    add(GLFW_KEY_KP_SUBTRACT, "KeypadSubtract", "Num -", false);
    add(GLFW_KEY_KP_ADD, "KeypadAdd", "Num +", false);
    add(GLFW_KEY_KP_ENTER, "KeypadEnter", "Num Enter", false);
    add(GLFW_KEY_KP_EQUAL, "KeypadEqual", "Num =", false);

    add(GLFW_KEY_SPACE, "Space", "Space", true);
    add(GLFW_KEY_APOSTROPHE, "Apostrophe", "'", false);
    add(GLFW_KEY_COMMA, "Comma", ",", false);
    add(GLFW_KEY_MINUS, "Minus", "-", false);
    add(GLFW_KEY_PERIOD, "Period", ".", false);
    add(GLFW_KEY_SLASH, "Slash", "/", false);
    add(GLFW_KEY_SEMICOLON, "Semicolon", ";", false);
    add(GLFW_KEY_EQUAL, "Equal", "=", false);
    add(GLFW_KEY_LEFT_BRACKET, "LeftBracket", "[", false);
    add(GLFW_KEY_BACKSLASH, "Backslash", "\\", false);
    add(GLFW_KEY_RIGHT_BRACKET, "RightBracket", "]", false);
    add(GLFW_KEY_GRAVE_ACCENT, "GraveAccent", "`", false);
    add(GLFW_KEY_WORLD_1, "World1", "<", false);
    add(GLFW_KEY_WORLD_2, "World2", ">", false);

    add(GLFW_KEY_ENTER, "Enter", "Enter", true);
    add(GLFW_KEY_TAB, "Tab", "Tab", true);
    add(GLFW_KEY_BACKSPACE, "Backspace", "Backspace", true);
    add(GLFW_KEY_INSERT, "Insert", "Insert", true);
    add(GLFW_KEY_DELETE, "Delete", "Delete", true);
    add(GLFW_KEY_RIGHT, "Right", "Right", true);
    add(GLFW_KEY_LEFT, "Left", "Left", true);
    add(GLFW_KEY_DOWN, "Down", "Down", true);
    add(GLFW_KEY_UP, "Up", "Up", true);
    add(GLFW_KEY_PAGE_UP, "PageUp", "Page up", true);
    add(GLFW_KEY_PAGE_DOWN, "PageDown", "Page down", true);
    add(GLFW_KEY_HOME, "Home", "Home", true);
    add(GLFW_KEY_END, "End", "End", true);
    add(GLFW_KEY_CAPS_LOCK, "CapsLock", "Caps lock", true);
    add(GLFW_KEY_SCROLL_LOCK, "ScrollLock", "Scroll lock", true);
    add(GLFW_KEY_NUM_LOCK, "NumLock", "Num lock", true);
    add(GLFW_KEY_PRINT_SCREEN, "PrintScreen", "Print screen", true);
    add(GLFW_KEY_PAUSE, "Pause", "Pause", true);
    add(GLFW_KEY_LEFT_SHIFT, "LeftShift", "Left Shift", true);
    add(GLFW_KEY_LEFT_CONTROL, "LeftControl", "Left Ctrl", true);
    add(GLFW_KEY_LEFT_ALT, "LeftAlt", "Left Alt", true);
    add(GLFW_KEY_LEFT_SUPER, "LeftSuper", "Left Super", true);
    add(GLFW_KEY_RIGHT_SHIFT, "RightShift", "Right Shift", true);
    add(GLFW_KEY_RIGHT_CONTROL, "RightControl", "Right Ctrl", true);
    add(GLFW_KEY_RIGHT_ALT, "RightAlt", "Right Alt", true);
    add(GLFW_KEY_RIGHT_SUPER, "RightSuper", "Right Super", true);
    add(GLFW_KEY_MENU, "Menu", "Menu", true);
    return list;
  }();
  return names;
}

KeyName const *findKey(int key) {
  for (KeyName const &name : keyNames()) {
    if (name.key == key) {
      return &name;
    }
  }
  return nullptr;
}

// The layout's glyph for a key as an upper case letter where it is one (GLFW gives lower case, in UTF-8).
std::string upperCase(char const *text) {
  std::string result = text;
  if (result.size() == 1) {
    result[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(result[0])));
  } else if (result.size() == 2 && static_cast<unsigned char>(result[0]) == 0xC3 && static_cast<unsigned char>(result[1]) >= 0xA0 &&
             static_cast<unsigned char>(result[1]) <= 0xBE && static_cast<unsigned char>(result[1]) != 0xB7) {
    result[1] = static_cast<char>(static_cast<unsigned char>(result[1]) - 0x20); // a with an accent, n with a tilde...
  }
  return result;
}

} // namespace

ActionInfo const &KeyBindings::info(Action action) { return ACTIONS[static_cast<std::size_t>(action)]; }

bool KeyBindings::isBoundTo(Action action, int key) const {
  if (key == KEY_NONE) {
    return false;
  }
  for (int slot = 0; slot < KEY_SLOTS; ++slot) {
    if (getKey(action, slot) == key) {
      return true;
    }
  }
  return false;
}

std::vector<Action> KeyBindings::actionsFor(int key) const {
  std::vector<Action> result;
  if (key == KEY_NONE) {
    return result;
  }
  for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
    if (isBoundTo(static_cast<Action>(i), key)) {
      result.push_back(static_cast<Action>(i));
    }
  }
  return result;
}

std::optional<KeyBindings::Displaced> KeyBindings::assign(Action action, int slot, int key) {
  if (slot < 0 || slot >= KEY_SLOTS || !isBindable(key)) {
    return std::nullopt;
  }
  std::optional<Displaced> displaced;
  for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
    for (int other = 0; other < KEY_SLOTS; ++other) {
      if (keys[i][static_cast<std::size_t>(other)] == key && !(i == static_cast<std::size_t>(action) && other == slot)) {
        keys[i][static_cast<std::size_t>(other)] = KEY_NONE;
        // (An action's other slot having the same key is not a loss of anything: the key is only being moved.)
        if (i != static_cast<std::size_t>(action)) {
          displaced = Displaced{static_cast<Action>(i), other, key};
        }
      }
    }
  }
  keys[static_cast<std::size_t>(action)][static_cast<std::size_t>(slot)] = key;
  return displaced;
}

void KeyBindings::reset(Action action) {
  ActionInfo const &defaults = info(action);
  for (int slot = 0; slot < KEY_SLOTS; ++slot) {
    int const key = defaults.defaults[static_cast<std::size_t>(slot)];
    clear(action, slot);
    if (key != KEY_NONE) {
      assign(action, slot, key);
    }
  }
}

void KeyBindings::resetAll() {
  for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
    keys[i] = ACTIONS[i].defaults;
  }
}

bool KeyBindings::isDefault(Action action) const { return keys[static_cast<std::size_t>(action)] == info(action).defaults; }

std::string KeyBindings::describe(Action action) const {
  std::string text;
  for (int slot = 0; slot < KEY_SLOTS; ++slot) {
    std::string const name = describeSlot(action, slot);
    if (!name.empty()) {
      text += text.empty() ? name : " / " + name;
    }
  }
  return text;
}

std::string KeyBindings::labelWithKey(char const *label, Action action) const {
  std::string const keysText = describe(action);
  return keysText.empty() ? std::string(label) : std::string(label) + " (" + keysText + ")";
}

std::string KeyBindings::keyName(int key) {
  KeyName const *known = findKey(key);
  if (known == nullptr) {
    return {};
  }
  // (Before GLFW is started, or for a key with no glyph, this is null.)
  if (known->display.size() == 1 || known->key == GLFW_KEY_WORLD_1 || known->key == GLFW_KEY_WORLD_2) {
    if (char const *glyph = glfwGetKeyName(key, 0); glyph != nullptr && *glyph != '\0') {
      return upperCase(glyph);
    }
  }
  if (!known->translate) {
    return known->display;
  }
  // (Looked up as "key.Delete": the word has another meaning in the menus. A language with no row for it shows the English word.)
  std::string const lookup = "key." + known->display;
  char const *translated = Localization::translate(lookup.c_str());
  return translated == lookup.c_str() ? known->display : std::string(translated);
}

std::string KeyBindings::settingName(int key) {
  KeyName const *known = findKey(key);
  return known ? known->setting : std::string();
}

int KeyBindings::keyFromSettingName(std::string const &name) {
  for (KeyName const &known : keyNames()) {
    if (known.setting == name) {
      return known.key;
    }
  }
  return KEY_NONE;
}

bool KeyBindings::isBindable(int key) { return findKey(key) != nullptr; }

void KeyBindings::save(Settings &out) const {
  for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
    Action const action = static_cast<Action>(i);
    if (isDefault(action)) {
      continue;
    }
    std::string value;
    for (int slot = 0; slot < KEY_SLOTS; ++slot) {
      std::string name = settingName(getKey(action, slot));
      if (name.empty()) {
        name = "none";
      }
      value += slot == 0 ? name : ", " + name;
    }
    out.setString(std::string("keys.") + ACTIONS[i].id, value);
  }
}

void KeyBindings::load(Settings const &in) {
  resetAll();
  for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
    std::string const text = in.getString(std::string("keys.") + ACTIONS[i].id, "");
    if (text.empty()) {
      continue;
    }
    Action const action = static_cast<Action>(i);
    std::stringstream parts(text);
    std::string part;
    int slot = 0;
    Keys wanted = ACTIONS[i].defaults;
    while (slot < KEY_SLOTS && std::getline(parts, part, ',')) {
      part.erase(0, part.find_first_not_of(" \t"));
      part.erase(part.find_last_not_of(" \t") + 1);
      // ("none" is a slot with no key; a name nobody knows keeps the default of its slot.)
      if (part == "none") {
        wanted[static_cast<std::size_t>(slot)] = KEY_NONE;
      } else if (int const key = keyFromSettingName(part); key != KEY_NONE) {
        wanted[static_cast<std::size_t>(slot)] = key;
      }
      ++slot;
    }
    // Each key is taken from where it was (a file edited by hand may give one key twice: the later action in the list keeps it).
    for (int s = 0; s < KEY_SLOTS; ++s) {
      clear(action, s);
    }
    for (int s = 0; s < KEY_SLOTS; ++s) {
      if (wanted[static_cast<std::size_t>(s)] != KEY_NONE) {
        assign(action, s, wanted[static_cast<std::size_t>(s)]);
      }
    }
  }
}
