#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "Serialization/Access.hpp"
#include "Serialization/Value.hpp"

namespace memory {
class Category;
}

/**
 * @file
 * What a document remembers so that a person can take an edit back (Docs/adr/013-inspector-and-undo.md, section B).
 *
 * An edit is *a path and two values*: what the place held and what it holds now. The history is pure data and applies nothing:
 * the document does the `setValue`, and tells the history what it did. It is bounded by bytes (not by a count: an edit of a big
 * sequence is not an edit of a bool), and it knows the state in which the document was last clean, so that undoing back to a
 * saved state shows the document clean again.
 */
namespace edit {

/** @brief One change of one place. `before` and `after` are written the way `serialization::getValue` writes them. */
struct Edit {
  serialization::Path path;
  serialization::Value before;
  serialization::Value after;
  /** @brief What a person would call it in a menu: "Undo scale". */
  std::string label;
  /** @brief The state the document is in after this edit (set by `History::push`; unique for the life of the history). */
  std::uint64_t result = 0;
};

/** @brief An estimate of the memory a `Value` holds, its nodes and its text, for the history's budget. Never 0. */
std::size_t approximateBytes(serialization::Value const &value) noexcept;
/** @brief The same for an edit: its two values, its path and its label. */
std::size_t approximateBytes(Edit const &edit) noexcept;

struct HistoryOptions {
  /** @brief When the edits held pass this many bytes, the oldest are dropped. */
  std::size_t maxBytes = std::size_t{32} << 20;
};

class History {
public:
  /**
   * @param category Where the bytes held are counted (`Category::note` and `unnote`: the values are not allocated through it), or none.
   */
  explicit History(HistoryOptions options = {}, memory::Category *category = nullptr);
  ~History();
  History(History const &) = delete;
  History &operator=(History const &) = delete;

  /**
   * @brief Record an edit that has just been applied. The redo stack is gone. An edit whose `before` equals its `after` is not recorded.
   * @return Whether it was recorded.
   */
  bool push(Edit edit);

  bool canUndo() const noexcept { return !undo_.empty(); }
  bool canRedo() const noexcept { return !redo_.empty(); }
  /** @brief The edit that undo would take back, or null. */
  Edit const *nextUndo() const noexcept { return undo_.empty() ? nullptr : &undo_.back(); }
  /** @brief The edit that redo would apply again, or null. */
  Edit const *nextRedo() const noexcept { return redo_.empty() ? nullptr : &redo_.back(); }
  /** @brief The document took back `nextUndo()`: it moves to the redo stack. */
  void movedBack();
  /** @brief The document applied `nextRedo()` again: it moves back to the undo stack. */
  void movedForward();

  /** @brief Forget everything; the state afterwards is a new one, so what was clean is not clean any more. */
  void clear();

  /** @brief The id of the state the document is in: the one after the newest edit not undone. */
  std::uint64_t state() const noexcept { return undo_.empty() ? floor_ : undo_.back().result; }
  /** @brief Make `state` the clean one (the document was saved or loaded in it). */
  void markClean(std::uint64_t state) noexcept { clean_ = state; }
  std::uint64_t cleanState() const noexcept { return clean_; }
  /** @brief The document is not in its clean state. A clean state that has been dropped is never reached again. */
  bool dirty() const noexcept { return state() != clean_; }

  std::size_t undoCount() const noexcept { return undo_.size(); }
  std::size_t redoCount() const noexcept { return redo_.size(); }
  /** @brief The bytes of every edit held, both stacks. */
  std::size_t bytes() const noexcept { return bytes_; }
  /** @brief How many edits were dropped for being over the budget, since the history was made. */
  std::uint64_t dropped() const noexcept { return dropped_; }
  HistoryOptions const &options() const noexcept { return options_; }

private:
  void account(std::size_t added, std::size_t removed) noexcept;

  HistoryOptions options_;
  memory::Category *category_;
  /** The oldest first: edits are dropped from the front. */
  std::deque<Edit> undo_;
  /** The next to redo last. */
  std::vector<Edit> redo_;
  /** The state before the oldest edit held (0 at the start; the state after the newest dropped one later). */
  std::uint64_t floor_ = 0;
  std::uint64_t clean_ = 0;
  std::uint64_t lastId_ = 0;
  std::size_t bytes_ = 0;
  std::uint64_t dropped_ = 0;
};

} // namespace edit
