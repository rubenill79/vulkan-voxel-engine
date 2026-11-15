// The editor's workspace (Docs/adr/013-inspector-and-undo.md, sections E to G): the actions on the focused document, the keys that a text box
// takes for itself, a save that is written on a job into the editor layer and seen by the file system and the asset database, the conflict
// banner and its two answers, the toolbar and the Edit menu. Run on a headless ImGui context and a real `app::Application` with no files of the game.

#include <chrono>
#include <format>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include "App/Application.hpp"
#include "EditorHarness.hpp"
#include "Input/Events.hpp"
#include "Serialization/Access.hpp"
#include "Support/TempDir.hpp"
#include "Workspace/Workspace.hpp"

using namespace editortest;
using serialization::Value;

namespace {

serialization::Path parsed(std::string_view text) {
  auto result = serialization::parsePath(text);
  REQUIRE(result.has_value());
  return std::move(*result);
}

/** The application the workspace runs in: no game files, the editor layer mounted, a state folder of its own. */
struct AppHolder {
  AppHolder() {
    app::Options options;
    options.application = "editortest";
    options.stateDirectory = dir.at("state");
    options.consoleLevel = logging::Level::Off;
    options.installCrashHandler = false;
    options.environmentVariable = "ENGINE_EDITOR_TEST_CVARS";
    auto created = app::Application::create(std::move(options));
    REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error()));
    application = std::move(*created);
    auto mounted = application->mountEditorLayer();
    REQUIRE_MESSAGE(mounted.has_value(), "the editor layer did not mount");
  }

  support::TempDir dir;
  std::unique_ptr<app::Application> application;
};

/** The editor as a program runs it each frame: tick, the UI's frame, the workspace's update, the menu bar and the windows. */
class Studio : private AppHolder, public Screen {
public:
  Studio() : AppHolder(), Screen(&application->input()), workspace(*application, options()) {}

  app::Application &app() { return *application; }

  /** A key with the modifiers held, pressed in one frame and let go in the next. */
  void chord(input::Key key, input::Modifiers modifiers) {
    using input::ButtonAction;
    using input::Key;
    using input::Modifiers;
    if (contains(modifiers, Modifiers::Control)) {
      application->bus().publish(input::KeyEvent{Key::LeftControl, ButtonAction::Press, Modifiers::Control});
    }
    if (contains(modifiers, Modifiers::Shift)) {
      application->bus().publish(input::KeyEvent{Key::LeftShift, ButtonAction::Press, modifiers});
    }
    application->bus().publish(input::KeyEvent{key, ButtonAction::Press, modifiers});
    frame();
    application->bus().publish(input::KeyEvent{key, ButtonAction::Release, modifiers});
    if (contains(modifiers, Modifiers::Shift)) {
      application->bus().publish(input::KeyEvent{Key::LeftShift, ButtonAction::Release, Modifiers::Control});
    }
    if (contains(modifiers, Modifiers::Control)) {
      application->bus().publish(input::KeyEvent{Key::LeftControl, ButtonAction::Release, Modifiers::None});
    }
    frame();
  }

  editor::Workspace workspace;

private:
  editor::WorkspaceOptions options() {
    editor::WorkspaceOptions result;
    result.onItem = recorder();
    return result;
  }

  void begin() override { application->tick(); }

  void draw() override {
    workspace.update();
    if (ImGui::BeginMainMenuBar()) {
      workspace.drawMenu();
      ImGui::EndMainMenuBar();
    }
    workspace.drawWindows();
  }
};

using input::Key;
using input::Modifiers;

} // namespace

TEST_CASE("workspace: the three actions are registered with their keys, and a second workspace finds them") {
  Studio studio;
  input::ActionMap &actions = studio.app().actions();
  auto const undo = actions.find(editor::Workspace::undoActionName);
  auto const redo = actions.find(editor::Workspace::redoActionName);
  auto const save = actions.find(editor::Workspace::saveActionName);
  REQUIRE(undo.has_value());
  REQUIRE(redo.has_value());
  REQUIRE(save.has_value());
  REQUIRE(actions.defaults(*undo).size() == 1);
  CHECK(input::formatBinding(actions.defaults(*undo)[0]) == "Control+Z");
  REQUIRE(actions.defaults(*redo).size() == 2);
  CHECK(input::formatBinding(actions.defaults(*redo)[0]) == "Control+Y");
  CHECK(input::formatBinding(actions.defaults(*redo)[1]) == "Control+Shift+Z");
  REQUIRE(actions.defaults(*save).size() == 1);
  CHECK(input::formatBinding(actions.defaults(*save)[0]) == "Control+S");

  editor::Workspace second(studio.app());
  CHECK(actions.find(editor::Workspace::undoActionName) == undo);
}

TEST_CASE("workspace: Ctrl+Z undoes, Ctrl+Y and Ctrl+Shift+Z redo, each on the focused document and only that") {
  Studio studio;
  auto first = makePanel();
  auto other = makePanel();
  studio.workspace.add(*first);
  studio.workspace.add(*other);
  REQUIRE(studio.workspace.focused() == first.get());
  studio.frames(3);
  // ImGui gives the focus to the window that appeared last: the first document is focused by asking for it.
  studio.workspace.focus(*first);
  studio.frames(2);
  REQUIRE(studio.workspace.focused() == first.get());

  CHECK(first->set(parsed("$.scale"), Value::real(2.0)).applied);
  CHECK(first->set(parsed("$.count"), Value::integer(5)).applied);
  CHECK(other->set(parsed("$.count"), Value::integer(8)).applied);

  studio.chord(Key::Z, Modifiers::Control);
  CHECK(first->get<Panel>().count == 3);
  CHECK(first->get<Panel>().scale == 2.0f);
  CHECK(other->get<Panel>().count == 8); // not the focused one
  CHECK(first->history().redoCount() == 1);

  // Ctrl+Shift+Z is Ctrl+Z held with another key: redo wins, and undo does not also run.
  studio.chord(Key::Z, Modifiers::Control | Modifiers::Shift);
  CHECK(first->get<Panel>().count == 5);
  CHECK(first->history().undoCount() == 2);
  CHECK(first->history().redoCount() == 0);
  // With nothing to redo it does nothing (and does not undo).
  studio.chord(Key::Z, Modifiers::Control | Modifiers::Shift);
  CHECK(first->history().undoCount() == 2);
  CHECK(first->get<Panel>().count == 5);

  studio.chord(Key::Z, Modifiers::Control);
  studio.chord(Key::Z, Modifiers::Control);
  CHECK_FALSE(first->dirty());
  CHECK(first->get<Panel>().scale == 1.0f);
  studio.chord(Key::Y, Modifiers::Control);
  CHECK(first->get<Panel>().scale == 2.0f);

  studio.workspace.focus(*other);
  studio.frames(2);
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(other->get<Panel>().count == 3);
  CHECK(first->get<Panel>().scale == 2.0f);
}

TEST_CASE("workspace: while a text box has the keyboard, Ctrl+Z is the box's and does not reach the history") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK(document->set(parsed("$.scale"), Value::real(2.0)).applied);
  studio.frames(2);
  REQUIRE(studio.has("$.title"));

  studio.click(studio.item("$.title").left(20));
  studio.tap(ImGuiKey_End);
  studio.type("abc");
  studio.frames(3);
  REQUIRE(ImGui::GetIO().WantTextInput);
  REQUIRE(studio.app().input().uiWantsKeyboard());
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(document->get<Panel>().scale == 2.0f);
  CHECK(document->history().undoCount() == 1);
  CHECK(document->history().redoCount() == 0);

  // Leave the box (Enter commits the text), and now the same keys reach the document: the text first, then the scale.
  studio.tap(ImGuiKey_Enter);
  studio.frames(3);
  CHECK(document->get<Panel>().title == "panelabc");
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(document->get<Panel>().title == "panel");
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(document->get<Panel>().scale == 1.0f);
}

TEST_CASE("workspace: the first document added is the focused one, a removed one gives the focus up, and focus picks one") {
  Studio studio;
  auto a = makePanel();
  auto b = makePanel();
  CHECK(studio.workspace.focused() == nullptr);
  studio.workspace.add(*a);
  studio.workspace.add(*b);
  CHECK(studio.workspace.count() == 2);
  CHECK(studio.workspace.focused() == a.get());
  studio.workspace.focus(*b);
  CHECK(studio.workspace.focused() == b.get());
  studio.workspace.remove(*b);
  CHECK(studio.workspace.count() == 1);
  CHECK(studio.workspace.focused() == a.get());
  studio.workspace.remove(*a);
  CHECK(studio.workspace.focused() == nullptr);
  studio.frames(2); // nothing to draw, and nothing breaks
}

TEST_CASE("workspace: a window that is hidden draws nothing and a shown one comes back") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK(studio.workspace.visible(*document));
  CHECK(studio.has("$.scale"));
  studio.workspace.setVisible(*document, false);
  studio.frames(2);
  CHECK_FALSE(studio.has("$.scale"));
  CHECK_FALSE(studio.workspace.visible(*document));
  studio.workspace.setVisible(*document, true);
  studio.frames(2);
  CHECK(studio.has("$.scale"));
}

TEST_CASE("workspace: a save is written into the editor layer on a job, the file system sees it, and the document is clean when it is installed") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(2);
  CHECK(document->set(parsed("$.scale"), Value::real(2.5)).applied);
  CHECK(document->dirty());
  CHECK_FALSE(studio.app().files().exists("ui/panel.json"));

  REQUIRE(studio.workspace.save(*document));
  CHECK(studio.workspace.saving(*document));
  CHECK(studio.workspace.save(*document) == false); // one at a time
  studio.workspace.waitForSaves();
  CHECK_FALSE(studio.workspace.saving(*document));
  CHECK(studio.workspace.saveError(*document).empty());
  CHECK_FALSE(document->dirty());

  REQUIRE(studio.app().files().exists("ui/panel.json"));
  auto bytes = studio.app().files().read("ui/panel.json");
  REQUIRE(bytes.has_value());
  std::string const text(reinterpret_cast<char const *>(bytes->data()), bytes->size());
  auto expected = document->prepareSave();
  REQUIRE(expected.has_value());
  CHECK(text == expected->text);
  CHECK(std::filesystem::exists(studio.app().editorLayerDirectory() / "ui" / "panel.json"));
}

TEST_CASE("workspace: an edit made while the save runs is not lost, and the document stays dirty") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(2);
  CHECK(document->set(parsed("$.scale"), Value::real(2.0)).applied);
  REQUIRE(studio.workspace.save(*document));
  CHECK(document->set(parsed("$.count"), Value::integer(7)).applied);
  studio.workspace.waitForSaves();
  CHECK(document->dirty());
  CHECK(document->get<Panel>().count == 7);
  // Undoing the edit made after the save brings the document back to what the file holds: clean again.
  CHECK(document->undo());
  CHECK_FALSE(document->dirty());
}

TEST_CASE("workspace: a save that cannot be written says why, and the document stays dirty") {
  Studio studio;
  auto escaping = edit::Document::make<Panel>("escape.json", Panel{}, "../escape.json", 1);
  studio.workspace.add(*escaping);
  CHECK(escaping->set(parsed("$.count"), Value::integer(4)).applied);
  REQUIRE(studio.workspace.save(*escaping));
  studio.workspace.waitForSaves();
  CHECK_FALSE(studio.workspace.saving(*escaping));
  CHECK_FALSE(studio.workspace.saveError(*escaping).empty());
  CHECK(escaping->dirty());
  CHECK_FALSE(std::filesystem::exists(studio.app().editorLayerDirectory().parent_path() / "escape.json"));

  auto nameless = edit::Document::make<Panel>("nameless", Panel{}, "", 1);
  studio.workspace.add(*nameless);
  CHECK(nameless->set(parsed("$.count"), Value::integer(4)).applied);
  CHECK_FALSE(studio.workspace.save(*nameless));
  CHECK_FALSE(studio.workspace.saveError(*nameless).empty());
  studio.workspace.remove(*escaping);
  studio.workspace.remove(*nameless);
}

TEST_CASE("workspace: Ctrl+S saves the focused document") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK(document->set(parsed("$.scale"), Value::real(3.0)).applied);
  studio.chord(Key::S, Modifiers::Control);
  CHECK(studio.workspace.saving(*document));
  studio.workspace.waitForSaves();
  CHECK_FALSE(document->dirty());
  CHECK(studio.app().files().exists("ui/panel.json"));
}

TEST_CASE("workspace: a file that changed under unsaved edits shows a banner, and Keep mine leaves the copy as it is") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK_FALSE(studio.has("reload"));
  CHECK_FALSE(studio.has("keep-mine"));

  CHECK(document->set(parsed("$.count"), Value::integer(9)).applied);
  Panel onDisk;
  onDisk.scale = 4.0f;
  REQUIRE(document->sync(onDisk, 2) == edit::SyncResult::Conflict);
  studio.frames(3);
  REQUIRE(studio.has("reload"));
  REQUIRE(studio.has("keep-mine"));

  studio.click(studio.item("keep-mine").center());
  CHECK_FALSE(document->conflict());
  CHECK(document->get<Panel>().count == 9);
  CHECK(document->get<Panel>().scale == 1.0f);
  CHECK(document->dirty());
  studio.frames(2);
  CHECK_FALSE(studio.has("reload"));
}

TEST_CASE("workspace: Reload takes the file's value through the program's hook, and the history goes with it") {
  Studio studio;
  auto document = makePanel();
  Panel onDisk;
  onDisk.scale = 4.0f;
  onDisk.title = "from disk";
  editor::DocumentHooks hooks;
  hooks.reload = [&](edit::Document &which) { which.resolveReload(onDisk, 2); };
  studio.workspace.add(*document, hooks);
  studio.frames(3);
  CHECK(document->set(parsed("$.count"), Value::integer(9)).applied);
  REQUIRE(document->sync(onDisk, 2) == edit::SyncResult::Conflict);
  studio.frames(3);

  studio.click(studio.item("reload").center());
  CHECK_FALSE(document->conflict());
  CHECK(document->get<Panel>().scale == 4.0f);
  CHECK(document->get<Panel>().title == "from disk");
  CHECK(document->get<Panel>().count == 3);
  CHECK_FALSE(document->dirty());
  CHECK(document->history().undoCount() == 0);
  CHECK(document->baseVersion() == 2);
}

TEST_CASE("workspace: the toolbar's Undo, Redo and Save act on their own document") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK(document->set(parsed("$.count"), Value::integer(9)).applied);
  studio.frames(2);

  studio.click(studio.item("toolbar.undo").center());
  CHECK(document->get<Panel>().count == 3);
  studio.frames(2);
  studio.click(studio.item("toolbar.redo").center());
  CHECK(document->get<Panel>().count == 9);
  studio.frames(2);
  studio.click(studio.item("toolbar.save").center());
  CHECK(studio.workspace.saving(*document));
  studio.workspace.waitForSaves();
  CHECK_FALSE(document->dirty());
  studio.frames(3);
  // Clean: the Save button is off, and a click on it starts nothing.
  studio.click(studio.item("toolbar.save").center());
  CHECK_FALSE(studio.workspace.saving(*document));
}

TEST_CASE("workspace: the Edit menu names the edit that undo and redo would do, and its items act") {
  CHECK(editor::Workspace::undoText(nullptr) == "Undo");
  CHECK(editor::Workspace::redoText(nullptr) == "Redo");
  {
    Studio studio;
    auto document = makePanel();
    studio.workspace.add(*document);
    CHECK(editor::Workspace::undoText(document.get()) == "Undo");
    CHECK(document->set(parsed("$.scale"), Value::real(2.0), "scale").applied);
    CHECK(editor::Workspace::undoText(document.get()) == "Undo scale");
    CHECK(editor::Workspace::redoText(document.get()) == "Redo");
    CHECK(document->undo());
    CHECK(editor::Workspace::redoText(document.get()) == "Redo scale");
    CHECK(document->redo());

    studio.frames(3);
    REQUIRE(studio.has("menu.edit"));
    studio.click(studio.item("menu.edit").center());
    studio.frames(2);
    REQUIRE(studio.has("menu.undo"));
    REQUIRE(studio.has("menu.redo"));
    REQUIRE(studio.has("menu.save"));
    studio.click(studio.item("menu.undo").center());
    CHECK(document->get<Panel>().scale == 1.0f);
  }
}

// ---- What the mutation pass of the drawn half found that nothing had looked at (ADR 013, "Result") ----------------------------------------------

namespace {

Panel withManyItems(std::size_t count) {
  Panel panel;
  for (std::size_t i = 0; i < count; ++i) {
    panel.items.push_back(Item{std::format("item{}", i), static_cast<std::int32_t>(i)});
  }
  return panel;
}

/** Open the Edit menu if it is not open (a click on an item that is off leaves it open; one on an item that is on closes it). */
void openEditMenu(Studio &studio) {
  studio.frames(2);
  if (!studio.has("menu.undo")) {
    studio.click(studio.item("menu.edit").center());
    studio.frames(2);
  }
}

} // namespace

TEST_CASE("workspace: a document added twice is in the workspace once, and one that was never added is nowhere") {
  Studio studio;
  auto document = makePanel();
  auto stranger = makePanel();
  studio.workspace.add(*document);
  studio.workspace.add(*document);
  CHECK(studio.workspace.count() == 1);
  CHECK_FALSE(studio.workspace.visible(*stranger));
  CHECK_FALSE(studio.workspace.saving(*stranger));
  CHECK(studio.workspace.saveError(*stranger).empty());
  CHECK_FALSE(studio.workspace.save(*stranger));
  studio.workspace.setVisible(*stranger, false);
  studio.workspace.focus(*stranger);
  studio.workspace.remove(*stranger);
  CHECK(studio.workspace.count() == 1);
  CHECK(studio.workspace.focused() == document.get());
  CHECK(studio.workspace.visible(*document));
}

TEST_CASE("workspace: a window's title is the document's name, a star while it has unsaved changes, and an id that outlives the title") {
  auto document = makePanel();
  CHECK(editor::Workspace::windowTitle(*document, 7) == "panel.json###inspector.7");
  CHECK(document->set(parsed("$.count"), Value::integer(4)).applied);
  CHECK(editor::Workspace::windowTitle(*document, 7) == "panel.json *###inspector.7");
  CHECK(document->undo());
  CHECK(editor::Workspace::windowTitle(*document, 12) == "panel.json###inspector.12");
}

TEST_CASE("workspace: a document whose value cannot be written is refused with the reason, and a save that works clears it at once") {
  Studio studio;
  Panel broken;
  broken.scale = std::numeric_limits<float>::quiet_NaN();
  auto document = makePanel(broken);
  studio.workspace.add(*document);
  CHECK_FALSE(studio.workspace.save(*document));
  CHECK_FALSE(studio.workspace.saving(*document));
  CHECK_FALSE(studio.workspace.saveError(*document).empty());

  document->resolveReload(Panel{}, 2); // the file has a value that can be written
  CHECK(document->set(parsed("$.count"), Value::integer(4)).applied);
  REQUIRE(studio.workspace.save(*document));
  CHECK(studio.workspace.saveError(*document).empty()); // not "until the save is over": the old reason goes when a save starts
  studio.workspace.waitForSaves();
  CHECK_FALSE(document->dirty());
}

TEST_CASE("workspace: the shortcuts do nothing while an item is held, nor while the game has the cursor") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK(document->set(parsed("$.count"), Value::integer(5)).applied);
  studio.frames(2);

  // The mouse is down on a drag: no text box has the keyboard, but an item is active, and Ctrl+Z is not for the history.
  studio.hover(studio.item("$.scale").center());
  studio.press();
  studio.frames(3);
  REQUIRE(ImGui::IsAnyItemActive());
  REQUIRE_FALSE(ImGui::GetIO().WantTextInput);
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(document->get<Panel>().count == 5);
  studio.release();
  studio.frames(2);
  studio.click(ImVec2(790, 590)); // a click on a drag that did not move is a text box: leave it
  studio.frames(2);
  REQUIRE_FALSE(ImGui::IsAnyItemActive());

  // The game has the cursor: the keys are the game's.
  studio.app().bus().publish(input::CursorCaptureChanged{true});
  studio.frames(2);
  REQUIRE(studio.app().input().cursorCaptured());
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(document->get<Panel>().count == 5);
  studio.app().bus().publish(input::CursorCaptureChanged{false});
  studio.frames(2);
  studio.chord(Key::Z, Modifiers::Control);
  CHECK(document->get<Panel>().count == 3);
}

TEST_CASE("workspace: each frame installs the saves that have finished, with no one waiting for them") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(2);
  CHECK(document->set(parsed("$.count"), Value::integer(6)).applied);
  REQUIRE(studio.workspace.save(*document));
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (studio.workspace.saving(*document) && std::chrono::steady_clock::now() < deadline) {
    studio.app().jobs().runQueued();
    studio.frame();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK_FALSE(studio.workspace.saving(*document));
  CHECK_FALSE(document->dirty());
  CHECK(studio.app().files().exists("ui/panel.json"));
}

TEST_CASE("workspace: the Edit menu's Redo and Save act, Save is off when there is nothing to save, and each window has an item that shows it again") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  CHECK(document->set(parsed("$.scale"), Value::real(2.0)).applied);
  CHECK(document->undo());

  openEditMenu(studio);
  studio.click(studio.item("menu.redo").center());
  CHECK(document->get<Panel>().scale == 2.0f);

  openEditMenu(studio);
  studio.click(studio.item("menu.save").center());
  CHECK(studio.workspace.saving(*document));
  studio.workspace.waitForSaves();
  CHECK_FALSE(document->dirty());

  // Clean now: the item is off, and a click on it starts no save.
  openEditMenu(studio);
  studio.click(studio.item("menu.save").center());
  CHECK_FALSE(studio.workspace.saving(*document));

  // The window's own item hides it and shows it again.
  openEditMenu(studio);
  REQUIRE(studio.has("menu.inspect.1"));
  studio.click(studio.item("menu.inspect.1").center());
  CHECK_FALSE(studio.workspace.visible(*document));
  openEditMenu(studio);
  studio.click(studio.item("menu.inspect.1").center());
  CHECK(studio.workspace.visible(*document));
}

TEST_CASE("workspace: a document with no path cannot be saved from the menu or from the toolbar, and says nothing about it") {
  Studio studio;
  auto nameless = edit::Document::make<Panel>("nameless", Panel{}, "", 1);
  studio.workspace.add(*nameless);
  studio.frames(3);
  CHECK(nameless->set(parsed("$.count"), Value::integer(4)).applied);
  studio.frames(2);
  openEditMenu(studio);
  studio.click(studio.item("menu.save").center());
  CHECK(studio.workspace.saveError(*nameless).empty()); // the item is off: nothing was asked
  studio.click(ImVec2(790, 590)); // an open menu takes the first click for itself: close it
  studio.frames(2);
  REQUIRE_FALSE(studio.has("menu.undo"));
  studio.click(studio.item("toolbar.save").center());
  CHECK(studio.workspace.saveError(*nameless).empty());
  CHECK_FALSE(studio.workspace.saving(*nameless));
  // Asked for in code, it is refused with the reason.
  CHECK_FALSE(studio.workspace.save(*nameless));
  CHECK_FALSE(studio.workspace.saveError(*nameless).empty());
  studio.workspace.remove(*nameless);
}

TEST_CASE("workspace: after Reload the inspector is back on the first page") {
  Studio studio;
  auto document = edit::Document::make<Panel>("panel.json", withManyItems(250), "ui/panel.json", 1);
  Panel onDisk = withManyItems(250);
  editor::DocumentHooks hooks;
  hooks.reload = [&](edit::Document &which) { which.resolveReload(onDisk, 2); };
  studio.workspace.add(*document, hooks);
  studio.frames(3);
  studio.click(studio.item("$.items#next").center());
  studio.frames(2);
  REQUIRE(studio.has("$.items[100]"));
  REQUIRE_FALSE(studio.has("$.items[0]"));

  CHECK(document->set(parsed("$.count"), Value::integer(9)).applied);
  Panel changed = withManyItems(250);
  changed.scale = 4.0f;
  REQUIRE(document->sync(changed, 2) == edit::SyncResult::Conflict);
  studio.frames(3);
  studio.click(studio.item("reload").center());
  studio.frames(2);
  CHECK(studio.has("$.items[0]"));
  CHECK_FALSE(studio.has("$.items[100]"));
}

TEST_CASE("workspace: a click in a window makes its document the focused one, and the close button hides it") {
  Studio studio;
  auto first = makePanel();
  auto second = makePanel();
  studio.workspace.add(*first);
  studio.workspace.add(*second);
  studio.frames(3);
  ImGuiWindow *const firstWindow = ImGui::FindWindowByName("###inspector.1");
  ImGuiWindow *const secondWindow = ImGui::FindWindowByName("###inspector.2");
  REQUIRE(firstWindow != nullptr);
  REQUIRE(secondWindow != nullptr);
  // The windows open on top of each other: put the second beside the first.
  ImGui::SetWindowPos("###inspector.1", ImVec2(0, 0));
  ImGui::SetWindowPos("###inspector.2", ImVec2(firstWindow->Size.x + 20.0f, 0));
  studio.frames(2);
  studio.workspace.focus(*first);
  studio.frames(2);
  REQUIRE(studio.workspace.focused() == first.get());

  // A click in the other window's title bar: its document is the focused one from then on, and the first's request for the focus is over.
  float const bar = ImGui::GetFrameHeight() * 0.5f;
  studio.click(ImVec2(secondWindow->Pos.x + 40.0f, secondWindow->Pos.y + bar));
  studio.frames(2);
  CHECK(studio.workspace.focused() == second.get());
  studio.frames(3);
  CHECK(studio.workspace.focused() == second.get());

  // Its close button: the document stays, the window goes.
  ImGuiStyle const &style = ImGui::GetStyle();
  ImVec2 const closeButton(secondWindow->Pos.x + secondWindow->Size.x - style.FramePadding.x - ImGui::GetFontSize() * 0.5f, secondWindow->Pos.y + style.FramePadding.y + ImGui::GetFontSize() * 0.5f);
  studio.click(closeButton);
  studio.frames(2);
  CHECK_FALSE(studio.workspace.visible(*second));
  CHECK(studio.workspace.visible(*first));
  CHECK(studio.workspace.count() == 2);
}

TEST_CASE("workspace: a gesture that was open when its window was collapsed or hidden is ended") {
  Studio studio;
  auto document = makePanel();
  studio.workspace.add(*document);
  studio.frames(3);
  document->beginGesture("scale");
  CHECK(document->set(parsed("$.scale"), Value::real(2.0)).applied);
  REQUIRE(document->inGesture());
  ImGui::SetWindowCollapsed("###inspector.1", true);
  studio.frames(2);
  CHECK_FALSE(document->inGesture());

  ImGui::SetWindowCollapsed("###inspector.1", false);
  studio.frames(3);
  document->beginGesture("count");
  CHECK(document->set(parsed("$.count"), Value::integer(4)).applied);
  REQUIRE(document->inGesture());
  studio.workspace.setVisible(*document, false);
  studio.frames(2);
  CHECK_FALSE(document->inGesture());
  CHECK(document->history().undoCount() == 2);
}
