#include "Workspace/Workspace.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>
#include <span>
#include <thread>
#include <utility>

#include <imgui.h>

#include "Assert/Assert.hpp"
#include "Edit/LayerFile.hpp"
#include "Input/Binding.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"

namespace editor {

namespace {

logging::Channel const channel{"editor"};

/** A shortcut that a binding spells, for a menu item: the first binding in force, or nothing. */
std::string shortcutText(input::ActionMap const &actions, input::ActionId id) {
  std::span<input::Binding const> const bindings = actions.bindings(id);
  return bindings.empty() ? std::string() : input::formatBinding(bindings.front());
}

} // namespace

/** What a save job leaves for the frame that started it. The job holds it by a shared pointer, so it may outlive the workspace. */
struct Workspace::SaveJob {
  std::filesystem::path layerDirectory;
  std::string path;
  std::string text;
  std::mutex mutex;
  bool done = false;
  std::string error; // empty: written
};

struct Workspace::Entry {
  std::uint32_t id = 0;
  edit::Document *document = nullptr;
  DocumentHooks hooks;
  Inspector inspector;
  bool visible = true;
  /** `focus` asked for this window to be the focused one: the next frame's `Begin` does it. */
  bool focusRequested = false;
  std::shared_ptr<SaveJob> pending;
  edit::SaveSnapshot snapshot;
  std::string error;

  Entry(std::uint32_t id_, edit::Document &document_, DocumentHooks hooks_, InspectorOptions options)
      : id(id_), document(&document_), hooks(std::move(hooks_)), inspector(std::move(options)) {}
};

Workspace::Workspace(app::Application &application, WorkspaceOptions options) : application_(application), options_(std::move(options)) {
  using input::keyBinding;
  using input::Key;
  using input::Modifiers;
  input::ActionMap &actions = application_.actions();
  auto const make = [&](char const *name, std::vector<input::Binding> defaults) {
    input::ActionDesc desc;
    desc.defaults = std::move(defaults);
    std::expected<input::ActionId, std::string> id = actions.registerAction(name, std::move(desc));
    if (!id) {
      logging::error(channel, "the action {} could not be registered: {}", name, id.error());
      return input::ActionId{};
    }
    return *id;
  };
  undo_ = make(undoActionName, {keyBinding(Key::Z, Modifiers::Control)});
  redo_ = make(redoActionName, {keyBinding(Key::Y, Modifiers::Control), keyBinding(Key::Z, Modifiers::Control | Modifiers::Shift)});
  save_ = make(saveActionName, {keyBinding(Key::S, Modifiers::Control)});
}

Workspace::~Workspace() = default;

Workspace::Entry *Workspace::find(edit::Document const &document) const {
  auto const found = std::ranges::find_if(entries_, [&](std::unique_ptr<Entry> const &entry) { return entry->document == &document; });
  return found == entries_.end() ? nullptr : found->get();
}

void Workspace::add(edit::Document &document, DocumentHooks hooks) {
  if (find(document) != nullptr) {
    logging::warning(channel, "{} is already in the workspace", document.name());
    return;
  }
  InspectorOptions inspector;
  inspector.localizer = options_.localizer;
  inspector.assetKnown = options_.assetKnown;
  inspector.rowsPerPage = options_.rowsPerPage;
  inspector.onItem = options_.onItem;
  entries_.push_back(std::make_unique<Entry>(nextId_++, document, std::move(hooks), std::move(inspector)));
  if (focused_ == nullptr) {
    focused_ = entries_.back().get();
  }
}

void Workspace::remove(edit::Document const &document) {
  Entry *const entry = find(document);
  if (entry == nullptr) {
    return;
  }
  if (focused_ == entry) {
    focused_ = nullptr;
  }
  std::erase_if(entries_, [&](std::unique_ptr<Entry> const &each) { return each.get() == entry; });
  if (focused_ == nullptr && !entries_.empty()) {
    focused_ = entries_.front().get();
  }
}

edit::Document *Workspace::focused() const noexcept { return focused_ == nullptr ? nullptr : focused_->document; }

void Workspace::focus(edit::Document const &document) {
  if (Entry *const entry = find(document)) {
    focused_ = entry;
    entry->focusRequested = true;
  }
}

bool Workspace::visible(edit::Document const &document) const {
  Entry const *const entry = find(document);
  return entry != nullptr && entry->visible;
}

void Workspace::setVisible(edit::Document const &document, bool visible) {
  if (Entry *const entry = find(document)) {
    entry->visible = visible;
  }
}

bool Workspace::saving(edit::Document const &document) const {
  Entry const *const entry = find(document);
  return entry != nullptr && entry->pending != nullptr;
}

std::string Workspace::saveError(edit::Document const &document) const {
  Entry const *const entry = find(document);
  return entry == nullptr ? std::string() : entry->error;
}

bool Workspace::beginSave(Entry &entry) {
  edit::Document &document = *entry.document;
  if (entry.pending != nullptr) {
    return false;
  }
  if (document.path().empty()) {
    entry.error = std::format("{} has no path to be saved to", document.name());
    return false;
  }
  std::expected<edit::SaveSnapshot, std::string> snapshot = document.prepareSave();
  if (!snapshot) {
    entry.error = snapshot.error();
    logging::warning(channel, "{} cannot be saved: {}", document.name(), entry.error);
    return false;
  }
  auto job = std::make_shared<SaveJob>();
  job->layerDirectory = application_.editorLayerDirectory();
  job->path = document.path();
  job->text = snapshot->text;
  entry.snapshot = std::move(*snapshot);
  entry.pending = job;
  entry.error.clear();
  application_.jobs().submit(
      [job]() noexcept {
        std::expected<std::filesystem::path, std::string> const written = edit::saveToLayer(job->layerDirectory, job->path, job->text);
        std::lock_guard lock(job->mutex);
        job->error = written ? std::string() : written.error();
        job->done = true;
      },
      jobs::Priority::Background, "editor save");
  return true;
}

bool Workspace::save(edit::Document &document) {
  Entry *const entry = find(document);
  return entry != nullptr && beginSave(*entry);
}

void Workspace::poll(Entry &entry) {
  if (entry.pending == nullptr) {
    return;
  }
  std::string error;
  {
    std::lock_guard lock(entry.pending->mutex);
    if (!entry.pending->done) {
      return;
    }
    error = entry.pending->error;
  }
  entry.pending.reset();
  if (!error.empty()) {
    entry.error = error;
    logging::warning(channel, "saving {} failed: {}", entry.document->path(), error);
    return;
  }
  entry.document->markSaved(std::move(entry.snapshot));
  entry.snapshot = {};
  logging::info(channel, "saved {} to the editor layer", entry.document->path());
  // The file is new to the file system's index: look again, so that the asset database reimports it and the resource reloads.
  application_.rescanFiles();
}

void Workspace::waitForSaves() {
  for (;;) {
    bool any = false;
    for (std::unique_ptr<Entry> const &entry : entries_) {
      poll(*entry);
      any = any || entry->pending != nullptr;
    }
    if (!any) {
      return;
    }
    application_.jobs().runQueued();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

namespace {

/** Whether a key of the action went down this frame. Raw: the UI's capture flag is not asked (see `Workspace::update`). */
bool triggered(input::ActionMap const &actions, input::InputState const &state, input::ActionId id) {
  if (!id.valid()) {
    return false;
  }
  std::span<input::Binding const> const bindings = actions.bindings(id);
  return std::ranges::any_of(bindings, [&](input::Binding const &binding) { return input::pressed(state, binding); });
}

} // namespace

void Workspace::update() {
  for (std::unique_ptr<Entry> const &entry : entries_) {
    poll(*entry);
  }
  edit::Document *const document = focused();
  if (document == nullptr) {
    return;
  }
  // The shortcuts are the player's own bindings, read raw. `ActionMap::pressed` would ask the UI's capture flag, which ImGui raises whenever a
  // window has the keyboard's navigation focus (an inspector that was clicked, always): Ctrl+Z would never work there. What really takes the keys is
  // a text box (its own undo runs, `WantTextInput`), an item being dragged or held (`IsAnyItemActive`) and a game that has the cursor captured.
  input::InputState const &state = application_.input();
  if (state.cursorCaptured() || ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive()) {
    return;
  }
  input::ActionMap const &actions = application_.actions();
  // Ctrl+Shift+Z is also Ctrl+Z (a binding may be held with more modifiers than it names): redo wins.
  if (triggered(actions, state, redo_)) {
    document->redo();
  } else if (triggered(actions, state, undo_)) {
    document->undo();
  }
  if (triggered(actions, state, save_)) {
    save(*document);
  }
}

std::string Workspace::undoText(edit::Document const *document) {
  std::string const label = document != nullptr ? document->undoLabel() : std::string();
  return label.empty() ? std::string("Undo") : "Undo " + label;
}

std::string Workspace::redoText(edit::Document const *document) {
  std::string const label = document != nullptr ? document->redoLabel() : std::string();
  return label.empty() ? std::string("Redo") : "Redo " + label;
}

std::string Workspace::windowTitle(edit::Document const &document, std::uint32_t id) {
  return std::format("{}{}###inspector.{}", document.name(), document.dirty() ? " *" : "", id);
}

void Workspace::report(std::string const &what) const {
  if (options_.onItem) {
    options_.onItem(what, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  }
}

std::string Workspace::shortcut(input::ActionId id) const { return shortcutText(application_.actions(), id); }

void Workspace::drawMenu() {
  bool const open = ImGui::BeginMenu("Edit");
  report("menu.edit");
  if (!open) {
    return;
  }
  edit::Document *const document = focused();
  std::string const undo = undoText(document);
  std::string const redo = redoText(document);
  std::string const undoKeys = shortcut(undo_);
  std::string const redoKeys = shortcut(redo_);
  std::string const saveKeys = shortcut(save_);
  bool const undone = ImGui::MenuItem(undo.c_str(), undoKeys.c_str(), false, document != nullptr && document->canUndo());
  report("menu.undo");
  if (undone) {
    document->undo();
  }
  bool const redone = ImGui::MenuItem(redo.c_str(), redoKeys.c_str(), false, document != nullptr && document->canRedo());
  report("menu.redo");
  if (redone) {
    document->redo();
  }
  ImGui::Separator();
  bool const savable = document != nullptr && !document->path().empty() && document->dirty() && !saving(*document);
  bool const saved = ImGui::MenuItem("Save", saveKeys.c_str(), false, savable);
  report("menu.save");
  if (saved) {
    save(*document);
  }
  if (!entries_.empty()) {
    ImGui::Separator();
    for (std::unique_ptr<Entry> const &entry : entries_) {
      std::string const name = std::format("Inspect {}###inspect.{}", entry->document->name(), entry->id);
      ImGui::MenuItem(name.c_str(), nullptr, &entry->visible);
      report(std::format("menu.inspect.{}", entry->id));
    }
  }
  ImGui::EndMenu();
}

void Workspace::drawBanner(Entry &entry) {
  edit::Document &document = *entry.document;
  if (!document.conflict()) {
    return;
  }
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.8f, 0.3f, 1.0f));
  ImGui::TextWrapped("%s changed on disk, and this copy has edits that are not saved.", document.path().empty() ? document.name().c_str() : document.path().c_str());
  ImGui::PopStyleColor();
  bool const reload = ImGui::Button("Reload");
  report("reload");
  if (reload) {
    if (entry.hooks.reload) {
      entry.hooks.reload(document);
      entry.inspector.reset();
    }
  }
  ImGui::SameLine();
  bool const keep = ImGui::Button("Keep mine");
  report("keep-mine");
  if (keep) {
    document.resolveKeepMine();
  }
  ImGui::Separator();
}

void Workspace::drawToolbar(Entry &entry) {
  edit::Document &document = *entry.document;
  ImGui::BeginDisabled(!document.canUndo());
  bool const undone = ImGui::Button("Undo");
  report("toolbar.undo");
  if (undone) {
    document.undo();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!document.canRedo());
  bool const redone = ImGui::Button("Redo");
  report("toolbar.redo");
  if (redone) {
    document.redo();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  bool const busy = entry.pending != nullptr;
  ImGui::BeginDisabled(document.path().empty() || !document.dirty() || busy);
  bool const saved = ImGui::Button("Save");
  report("toolbar.save");
  if (saved) {
    beginSave(entry);
  }
  ImGui::EndDisabled();
  if (busy) {
    ImGui::SameLine();
    ImGui::TextDisabled("saving...");
  }
  if (!entry.error.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
    ImGui::TextWrapped("%s", entry.error.c_str());
    ImGui::PopStyleColor();
  }
  if (!document.lastRefusal().empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.3f, 1.0f));
    ImGui::TextWrapped("not applied: %s", document.lastRefusal().c_str());
    ImGui::PopStyleColor();
  }
}

void Workspace::drawWindow(Entry &entry) {
  edit::Document &document = *entry.document;
  std::string const title = windowTitle(document, entry.id);
  bool open = true;
  if (entry.focusRequested) {
    entry.focusRequested = false;
    ImGui::SetNextWindowFocus();
  }
  bool const shown = ImGui::Begin(title.c_str(), &open);
  if (!open) {
    entry.visible = false;
  }
  if (shown) {
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
      focused_ = &entry;
    }
    drawBanner(entry);
    drawToolbar(entry);
    ImGui::Separator();
    entry.inspector.draw(document);
  } else {
    entry.inspector.settle(document);
  }
  ImGui::End();
}

void Workspace::drawWindows() {
  for (std::unique_ptr<Entry> const &entry : entries_) {
    if (entry->visible) {
      drawWindow(*entry);
    } else {
      entry->inspector.settle(*entry->document);
    }
  }
}

} // namespace editor
