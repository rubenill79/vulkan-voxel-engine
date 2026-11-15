#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "App/Application.hpp"
#include "Edit/Document.hpp"
#include "Input/Actions.hpp"
#include "Inspector/Inspector.hpp"

/**
 * @file
 * The editor's documents, its Edit menu and its actions (Docs/adr/013-inspector-and-undo.md, sections E to G). A program adds the documents it
 * edits; the workspace gives each an Inspector window, shows the conflict banner when the file changed under unsaved edits, runs `edit.undo`,
 * `edit.redo` and `edit.save` on the **focused** document (the one whose window was last focused), and writes a save into the editor layer on a
 * Background job. It never owns a document and never touches a resource: what a *Reload* does is the program's hook.
 */
namespace editor {

struct WorkspaceOptions {
  /** @brief Tooltips (the key itself when null). Must outlive the workspace. */
  edit::Localizer const *localizer = nullptr;
  /** @brief Whether the asset database knows a virtual path (shown beside an asset row). Null: not shown. */
  std::function<bool(std::string_view)> assetKnown;
  std::size_t rowsPerPage = edit::defaultWindowRows;
  /** @brief For a script that drives the UI (the tests): where each item was drawn, by the inspector's names (`$.scale`) and the workspace's own (`reload`, `keep-mine`, `toolbar.undo`, `toolbar.redo`, `toolbar.save`, `menu.edit`, `menu.undo`, `menu.redo`, `menu.save`, `menu.inspect.<n>`). */
  std::function<void(std::string const &, ImVec2, ImVec2)> onItem;
};

/** @brief What the program does for a document that the workspace cannot. */
struct DocumentHooks {
  /** @brief The conflict banner's *Reload*: take the resource's present value into the document (`document.resolveReload(resource, version)`). */
  std::function<void(edit::Document &)> reload;
};

class Workspace {
public:
  static constexpr char const *undoActionName = "edit.undo";
  static constexpr char const *redoActionName = "edit.redo";
  static constexpr char const *saveActionName = "edit.save";

  /** @brief Registers the three actions with their default keys (Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z, Ctrl+S); a player's bindings win over them. */
  explicit Workspace(app::Application &application, WorkspaceOptions options = {});
  ~Workspace();
  Workspace(Workspace const &) = delete;
  Workspace &operator=(Workspace const &) = delete;

  /** @brief Show `document` in a window of its own. It must outlive its place here (`remove` it first). The first one added is the focused one. */
  void add(edit::Document &document, DocumentHooks hooks = {});
  void remove(edit::Document const &document);
  std::size_t count() const noexcept { return entries_.size(); }

  edit::Document *focused() const noexcept;
  void focus(edit::Document const &document);

  /** @brief Whether the window of a document is shown (the Edit menu toggles it). */
  bool visible(edit::Document const &document) const;
  void setVisible(edit::Document const &document, bool visible);

  /**
   * @brief Once a frame, before the windows: install the saves that finished (the document becomes clean, the files are looked at again so that
   * the asset database sees the new file) and run the actions this frame's keys triggered, on the focused document.
   */
  void update();

  /** @brief What the Edit menu's items say for a document: `Undo` and the label of the edit it would take back (`Undo objects[2].scale`), `Redo` likewise. */
  static std::string undoText(edit::Document const *document);
  static std::string redoText(edit::Document const *document);
  /** @brief The title of a document's window: its name, a star while it has changes that are not saved, and the id (after `###`) that keeps the window when the title changes. */
  static std::string windowTitle(edit::Document const &document, std::uint32_t id);

  /** @brief The Edit menu, to be called inside a menu bar (`ImGui::BeginMainMenuBar` or `BeginMenuBar`). */
  void drawMenu();
  /** @brief One window for each document that is shown. */
  void drawWindows();

  /**
   * @brief Write the document to the editor layer on a Background job. False when it cannot be saved: it has no path, a save of it is still
   * running, or its value cannot be written (the reason is `saveError`).
   */
  bool save(edit::Document &document);
  bool saving(edit::Document const &document) const;
  /** @brief Why the last save of this document failed, until a save works; empty if it did not fail. */
  std::string saveError(edit::Document const &document) const;
  /** @brief Wait for the saves that are running and install them (the program is ending, or a test): never from a frame. */
  void waitForSaves();

private:
  struct Entry;
  struct SaveJob;

  Entry *find(edit::Document const &document) const;
  void poll(Entry &entry);
  bool beginSave(Entry &entry);
  void drawWindow(Entry &entry);
  void drawBanner(Entry &entry);
  void drawToolbar(Entry &entry);
  void report(std::string const &what) const;
  std::string shortcut(input::ActionId id) const;

  app::Application &application_;
  WorkspaceOptions options_;
  input::ActionId undo_;
  input::ActionId redo_;
  input::ActionId save_;
  std::vector<std::unique_ptr<Entry>> entries_;
  Entry *focused_ = nullptr;
  std::uint32_t nextId_ = 1;
};

} // namespace editor
