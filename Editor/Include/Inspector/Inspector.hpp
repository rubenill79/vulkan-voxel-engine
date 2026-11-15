#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

#include <imgui.h>

#include "Edit/Document.hpp"
#include "Edit/Localizer.hpp"
#include "Edit/Walk.hpp"

/**
 * @file
 * The inspector: the walker's rows drawn as ImGui widgets (Docs/adr/013-inspector-and-undo.md, sections C and D).
 *
 * `Inspector::draw` goes through a document's value with `edit::walk` and draws, for each row, the widget that the row's kind asks for. **A widget
 * never writes to the value.** What it wants changed is collected while the walk goes on, as commands over a path (`Set`, add or remove an element,
 * and so on), and handed to the document in order when the walk is over: a change of the structure (a sequence that grows, an entry removed) would
 * otherwise move the memory the walk is reading. A drag is one gesture, from its first change to the frame when no item is active any more, and so
 * one entry of the history; a text box commits when it loses the keyboard after an edit; a checkbox, a choice and a button are entries of their own.
 *
 * The ImGui ids of the rows are the path (a tree node's id is its label and a row's id is its label under the node), so an item that is being
 * dragged keeps its id while the rows around it change, and the same field of two documents is told apart by the id the caller pushes.
 */
namespace editor {

struct InspectorOptions {
  /** @brief Where tooltips come from (the key itself when null). Must outlive the inspector. */
  edit::Localizer const *localizer = nullptr;
  /** @brief Whether the asset database knows this virtual path: shown beside an asset row. Null: not shown. */
  std::function<bool(std::string_view)> assetKnown;
  /** @brief How many entries of a sequence or a map are drawn at a time (the rest are a page away; a clipper would need a row height known in advance). */
  std::size_t rowsPerPage = edit::defaultWindowRows;
  /**
   * @brief Told where each item was drawn this frame, for a script that drives the UI (the tests): the row's path as `serialization::formatPath`
   * writes it (`$.objects[3].scale`) and, for a button or a box that belongs to a row, `#remove`, `#up`, `#down`, `#add`, `#key`, `#prev` or
   * `#next` after it, with the rectangle on the screen. Null: nothing is formatted.
   */
  std::function<void(std::string const &, ImVec2, ImVec2)> onItem;
};

/** @brief What one `draw` did, for the tests and the budgets. */
struct DrawResult {
  /** @brief Rows and groups that were drawn (a group that is collapsed counts, what is inside it does not). */
  std::size_t rows = 0;
  /** @brief Commands handed to the document (a set the document refused counts: `document.lastRefusal()` says why). */
  std::size_t edits = 0;
};

class Inspector {
public:
  explicit Inspector(InspectorOptions options = {});
  ~Inspector();
  Inspector(Inspector const &) = delete;
  Inspector &operator=(Inspector const &) = delete;

  /**
   * @brief Draw the rows of `document` into the current ImGui window and apply what the widgets asked for. Call it between `ImGui::Begin` and
   * `ImGui::End`, on the thread that owns the document. A gesture that no item holds any more is ended at the end of the call.
   */
  DrawResult draw(edit::Document &document);

  /**
   * @brief End a gesture that nothing holds (no item is active). `draw` does it itself; the owner of a window that is collapsed or hidden calls it, so
   * that a drag that was cut short by closing the window is still an entry of the history.
   */
  void settle(edit::Document &document);

  /** @brief Forget the pages and the half-typed text kept for the rows (the document was replaced by another). */
  void reset();

  /** @brief How many sequences and maps are on a page other than the first, and how many boxes hold text that is not committed yet (for the tests). */
  std::size_t pagesKept() const noexcept { return pages_.size(); }
  std::size_t textsKept() const noexcept { return texts_.size(); }

private:
  class Drawer;

  InspectorOptions options_;
  edit::IdentityLocalizer identity_;
  /** The page of each sequence and map that has more rows than a page, by the row's ImGui id. */
  std::unordered_map<std::uint32_t, std::size_t> pages_;
  /** The text of each box that is being typed in, by the box's ImGui id: it is committed when the box is left. */
  std::unordered_map<std::uint32_t, std::string> texts_;
  /** The key being typed for a new entry of each map. */
  std::unordered_map<std::uint32_t, std::string> newKeys_;
};

} // namespace editor
