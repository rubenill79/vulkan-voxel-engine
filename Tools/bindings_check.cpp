// Checks the key bindings (Core/Src/KeyBindings.cpp) and the way Input reads actions through them, without a window or a GPU: the defaults, giving a key to an action,
// what that takes from another one, saving and reading back, a file edited by hand, a controller's buttons, and the choosing of a key. Exit status 0 when all is as expected.
#include <cstdio>
#include <string>

#include "Engine/Input.hpp"
#include "Engine/KeyBindings.hpp"
#include "Engine/Localization.hpp"
#include "Engine/Settings.hpp"

namespace {

int failures = 0;

void check(bool condition, std::string const &what) {
  std::printf("%s  %s\n", condition ? "ok  " : "FAIL", what.c_str());
  if (!condition) {
    ++failures;
  }
}

constexpr int KEY(Key key) { return static_cast<int>(key); }

} // namespace

int main() {
  // The defaults are what the game always had.
  {
    KeyBindings bindings;
    check(bindings.getKey(Action::MoveForward, 0) == GLFW_KEY_W && bindings.getKey(Action::MoveForward, 1) == GLFW_KEY_UP, "move forward is W and the up arrow");
    check(bindings.getKey(Action::Inventory, 0) == GLFW_KEY_I && bindings.getKey(Action::Inventory, 1) == KEY_NONE, "the inventory is I, with no second key");
    check(bindings.getKey(Action::QuickSave, 0) == GLFW_KEY_F9 && bindings.getKey(Action::QuickLoad, 0) == GLFW_KEY_F11, "quick save is F9 and quick load F11");
    bool every = true;
    for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
      every = every && bindings.isDefault(static_cast<Action>(i)) && KeyBindings::info(static_cast<Action>(i)).id != nullptr;
    }
    check(every, "every action has its defaults and a name in the settings file");
    // A key belongs to one action in the defaults.
    bool unique = true;
    for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
      for (int slot = 0; slot < KEY_SLOTS; ++slot) {
        int const key = bindings.getKey(static_cast<Action>(i), slot);
        if (key != KEY_NONE && bindings.actionsFor(key).size() != 1) {
          unique = false;
        }
      }
    }
    check(unique, "no key is the default of two actions");
  }

  // Giving a key to an action takes it from the one that had it.
  {
    KeyBindings bindings;
    std::optional<KeyBindings::Displaced> const lost = bindings.assign(Action::Shadows, 0, GLFW_KEY_I);
    check(lost && lost->action == Action::Inventory && lost->slot == 0, "I given to the shadows is taken from the inventory");
    check(bindings.getKey(Action::Inventory, 0) == KEY_NONE && bindings.getKey(Action::Shadows, 0) == GLFW_KEY_I, "the inventory has none now, the shadows have I");
    check(bindings.actionsFor(GLFW_KEY_F5).empty(), "F5 is nobody's now");
    bindings.reset(Action::Inventory);
    check(bindings.getKey(Action::Inventory, 0) == GLFW_KEY_I && bindings.getKey(Action::Shadows, 0) == KEY_NONE, "resetting the inventory takes I back from the shadows");
    check(!bindings.assign(Action::Shadows, 0, GLFW_KEY_ESCAPE) && bindings.getKey(Action::Shadows, 0) == KEY_NONE, "Escape can't be given to an action");
    // The same key in the other slot of one action is not a loss of anything.
    KeyBindings other;
    check(!other.assign(Action::MoveForward, 1, GLFW_KEY_W) && other.getKey(Action::MoveForward, 0) == KEY_NONE && other.getKey(Action::MoveForward, 1) == GLFW_KEY_W,
          "moving a key to the other slot of an action takes it from the first slot, and nobody else loses it");
    other.resetAll();
    check(other.isDefault(Action::MoveForward), "reset all");
  }

  // Saved: only what differs, by names that do not depend on the layout, and read back the same.
  {
    KeyBindings bindings;
    bindings.assign(Action::BrushShape, 0, GLFW_KEY_B);
    bindings.assign(Action::Fast, 1, GLFW_KEY_RIGHT_SHIFT);
    bindings.clear(Action::MoveForward, 1);
    Settings file;
    bindings.save(file);
    check(file.getString("keys.brushShape", "") == "B, none", "a changed action is written by names: B, none");
    check(file.getString("keys.fast", "") == "LeftShift, RightShift", "the second key is written");
    check(file.getString("keys.moveForward", "") == "W, none", "an emptied slot is written as none");
    check(!file.has("keys.inventory"), "what is as it was is not written");
    KeyBindings loaded;
    loaded.load(file);
    bool same = true;
    for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
      for (int slot = 0; slot < KEY_SLOTS; ++slot) {
        same = same && loaded.getKey(static_cast<Action>(i), slot) == bindings.getKey(static_cast<Action>(i), slot);
      }
    }
    check(same, "reading it back gives the same keys");
  }

  // A file edited by hand: nonsense is ignored, a key given twice stays with one.
  {
    Settings file;
    file.setString("keys.inventory", "Banana, X");
    file.setString("keys.brushShape", "J");
    file.setString("keys.shadows", "J, F5");
    KeyBindings loaded;
    loaded.load(file);
    check(loaded.getKey(Action::Inventory, 0) == GLFW_KEY_I && loaded.getKey(Action::Inventory, 1) == GLFW_KEY_X, "a name nobody knows keeps the default of its place");
    int owners = 0;
    for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
      owners += loaded.isBoundTo(static_cast<Action>(i), GLFW_KEY_J) ? 1 : 0;
    }
    check(owners == 1, "a key written for two actions is only one's");
  }

  // The names: the same on every machine in the file, the layout's or ours on the screen.
  {
    check(KeyBindings::settingName(GLFW_KEY_LEFT_BRACKET) == "LeftBracket" && KeyBindings::keyFromSettingName("LeftBracket") == GLFW_KEY_LEFT_BRACKET, "[ is LeftBracket in the file");
    check(KeyBindings::settingName(GLFW_KEY_F5) == "F5" && KeyBindings::keyFromSettingName("F5") == GLFW_KEY_F5, "F5 is F5");
    check(KeyBindings::keyName(GLFW_KEY_F5) == "F5", "F5 is shown as F5");
    check(KeyBindings::keyName(GLFW_KEY_LEFT_SHIFT) == "Left Shift", "the left shift key is Left Shift in English");
    check(KeyBindings::keyName(KEY_NONE).empty(), "no key has no name");
    KeyBindings bindings;
    check(bindings.describe(Action::MoveForward) == "W / Up", "move forward reads W / Up");
    check(bindings.labelWithKey("Shadows", Action::Shadows) == "Shadows (F5)", "a label with its key");
    bindings.clear(Action::Shadows, 0);
    check(bindings.labelWithKey("Shadows", Action::Shadows) == "Shadows", "a label of an action with no key has none");
  }

  // Input reads an action through the keys and through the controller, and not while a key is being chosen.
  {
    Input input;
    input.onKey(GLFW_KEY_UP, true);
    check(input.isActionDown(Action::MoveForward) && input.wasActionPressed(Action::MoveForward), "the up arrow does move forward");
    check(!input.isActionDown(Action::MoveBack), "and not move back");
    input.endFrame();
    check(input.isActionDown(Action::MoveForward) && !input.wasActionPressed(Action::MoveForward), "held, but no longer pressed this frame");
    input.onKey(GLFW_KEY_UP, false);
    check(!input.isActionDown(Action::MoveForward), "let go");
    input.getBindings().assign(Action::MoveForward, 1, GLFW_KEY_Z);
    input.onKey(GLFW_KEY_Z, true);
    check(input.isActionDown(Action::MoveForward), "a key given to an action does it");
    input.onKey(GLFW_KEY_Z, false);
    input.onKey(GLFW_KEY_UP, true);
    check(!input.isActionDown(Action::MoveForward), "and the one it had no longer does");
    input.onKey(GLFW_KEY_UP, false);

    input.onAction(Action::Inventory, true);
    check(input.isActionDown(Action::Inventory) && input.wasActionPressed(Action::Inventory), "a controller's button does the action");
    input.endFrame();
    check(input.isActionDown(Action::Inventory) && !input.wasActionPressed(Action::Inventory), "held");
    input.onAction(Action::Inventory, false);
    check(!input.isActionDown(Action::Inventory), "let go");

    input.setKeyCapture(true);
    input.onKey(GLFW_KEY_W, true);
    check(!input.isActionDown(Action::MoveForward) && !input.wasActionPressed(Action::MoveForward), "no action is done while a key is being chosen");
    check(input.takeCapturedKey() == GLFW_KEY_W && input.takeCapturedKey() == KEY_NONE, "the key pressed is what was chosen, once");
    input.setKeyCapture(false);
  }

  std::printf("%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
  return failures == 0 ? 0 : 1;
}
