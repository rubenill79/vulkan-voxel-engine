#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

#include "Assert/Assert.hpp"
#include "Edit/History.hpp"
#include "Serialization/Access.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

/**
 * @file
 * A document: a working copy of a described value that a person edits (Docs/adr/013-inspector-and-undo.md, sections A to C and E).
 *
 * A loaded resource is shared and read-only, so it is never edited in place: the editor edits a *copy*, with a history and a
 * revision. The program that owns the document polls `revision()` and rebuilds what it derives from the value when it has gone
 * up (there are no callbacks). **Every write is `serialization::setValue` by path**, whoever asks (the inspector, undo, redo, the
 * console), so there is one code path for doing, undoing and redoing. A document belongs to one thread, the one that made it
 * (`adoptCurrentThread()` hands it over).
 */
namespace edit {

/** @brief What `Document::set` did. */
struct SetOutcome {
  /** @brief The value was written (it may have been the value the place already had). */
  bool applied = false;
  /** @brief The place now holds something other than it did: the revision went up. */
  bool changed = false;
  /** @brief Why it was refused, as a sentence with the path (empty when `applied`). */
  std::string message;
};

/** @brief What `Document::sync` found. */
enum class SyncResult : std::uint8_t {
  /** The resource's version is the one the copy was made from (or older). */
  Unchanged,
  /** The copy was clean and has been replaced by the resource's value; the history is gone. */
  Replaced,
  /**
   * The resource holds what the copy holds (the same edit made elsewhere: the copy is now clean), or what the document itself saved earlier
   * (our own save coming back, possibly after the person went on editing: the copy keeps its edits). Nothing is lost either way.
   */
  Adopted,
  /** The copy has unsaved edits and the file changed: the copy is left as it is and the person is asked (`conflict()`). */
  Conflict,
};

struct DocumentOptions {
  HistoryOptions history;
  /** @brief Where the history's bytes are counted (`editor.history`), or none. */
  memory::Category *category = nullptr;
};

/**
 * @brief What a save is made of: the text for the file, the state of the history it is of, and the value it holds (so that the import of
 * this very save, arriving after the person has gone on editing, is recognized as ours and not as somebody else's change).
 */
struct SaveSnapshot {
  std::string text;
  std::uint64_t state = 0;
  serialization::Value value;
};

class Document {
public:
  /**
   * @brief A document holding `value`, clean, as it was made from version `baseVersion` of the resource at `path`.
   * @param name What a window calls it ("demo.scene.json").
   * @param path The virtual path a save writes, or empty if it cannot be saved.
   */
  template <class T>
  static std::unique_ptr<Document> make(std::string name, T value, std::string path = {}, std::uint64_t baseVersion = 0, DocumentOptions options = {}) {
    static_assert(std::is_copy_assignable_v<T>, "a document's type must be copy assignable: a reload replaces the copy");
    return std::unique_ptr<Document>(new Document(std::move(name), std::move(path), serialization::typeOf<T>(), std::make_unique<TypedStorage<T>>(std::move(value)), baseVersion, options));
  }

  Document(Document const &) = delete;
  Document &operator=(Document const &) = delete;
  ~Document();

  std::string const &name() const noexcept { return name_; }
  std::string const &path() const noexcept { return path_; }
  serialization::TypeDesc const &type() const noexcept { return *type_; }
  /** @brief The value, to read: valid until the next change of the document (a set on a sequence may move it). */
  void const *object() const noexcept { return storage_->object(); }
  template <class T> T const &get() const noexcept {
    ENGINE_ASSERT(&serialization::typeOf<T>() == type_, "the document holds another type");
    return *static_cast<T const *>(storage_->object());
  }

  /** @name Changing it. Each is on the owner thread. @{ */

  /**
   * @brief Write `value` into the place at `path`. Outside a gesture it is one entry of the history (`label` names it in a menu); inside one it
   * is part of the gesture's. Nothing changes if the place cannot be reached or the value is not right for it.
   */
  SetOutcome set(serialization::Path const &path, serialization::Value const &value, std::string label = {});

  /**
   * @brief Group the sets that follow into one entry of the history, until `endGesture`: a drag of a slider, a text box being typed in. The
   * values are applied at once; the entry's `before` is what the place held when the gesture began and its `after` what it holds at the end,
   * and a gesture that ends where it began records nothing. A gesture is about one place; a set of another ends it and starts the next.
   */
  void beginGesture(std::string label = {});
  void endGesture();
  bool inGesture() const noexcept { return inGesture_; }

  /** @brief Take back the last edit (a gesture in progress ends first). False if there is nothing to undo, or the history could not be applied (it is then cleared). */
  bool undo();
  bool redo();
  bool canUndo() const noexcept { return history_.canUndo() || gestureHasChange(); }
  bool canRedo() const noexcept { return history_.canRedo() && !inGesture_; }
  /** @brief The label of the edit undo would take back and of the one redo would apply again: "Undo <label>". Empty when none. */
  std::string undoLabel() const;
  std::string redoLabel() const;
  /** @} */

  /** @brief Goes up by one every time the value changes (a set that changed it, an undo, a redo, a replacement). */
  std::uint64_t revision() const noexcept { return revision_; }
  /** @brief The value has been changed since it was loaded or saved (and undoing back to that state makes it clean again). */
  bool dirty() const noexcept { return history_.dirty() || gestureHasChange(); }
  /** @brief Why the last `set` was refused, until one is applied. */
  std::string const &lastRefusal() const noexcept { return lastRefusal_; }
  History const &history() const noexcept { return history_; }

  /** @name Saving. @{ */

  /** @brief The whole value as the text of a JSON file, and the state it is of. A gesture in progress ends first. Fails if the value cannot be written (a NaN). */
  std::expected<SaveSnapshot, std::string> prepareSave();
  /**
   * @brief The file now holds `snapshot`: its state is the clean one (the document is clean if it is still in it), and its value is remembered
   * so that `sync` knows our own save when it comes back. At most `maxPendingSaves` are remembered.
   */
  void markSaved(SaveSnapshot snapshot);
  static constexpr std::size_t maxPendingSaves = 8;
  /** @} */

  /** @name The resource the copy was made from (ADR 013, section E). @{ */

  /** @brief The version of the resource the copy was last made equal to. */
  std::uint64_t baseVersion() const noexcept { return baseVersion_; }
  /**
   * @brief Compare the resource (an object of this document's type, at `version`) with the copy. See `SyncResult`. Call it each frame with the
   * resource's current value: nothing happens while `version` is the base.
   */
  SyncResult sync(void const *resource, std::uint64_t version);
  template <class T> SyncResult sync(T const &resource, std::uint64_t version) {
    ENGINE_ASSERT(&serialization::typeOf<T>() == type_, "the resource is of another type");
    return sync(static_cast<void const *>(&resource), version);
  }
  /** @brief The file changed under unsaved edits and the person has not chosen yet. */
  bool conflict() const noexcept { return conflict_; }
  /** @brief The version of the file that is in conflict (the newest seen). */
  std::uint64_t conflictVersion() const noexcept { return conflictVersion_; }
  /** @brief Take the file: the copy becomes the resource's value, the history goes. */
  void resolveReload(void const *resource, std::uint64_t version);
  template <class T> void resolveReload(T const &resource, std::uint64_t version) {
    ENGINE_ASSERT(&serialization::typeOf<T>() == type_, "the resource is of another type");
    resolveReload(static_cast<void const *>(&resource), version);
  }
  /** @brief Keep the copy: the change on disk is acknowledged (and will be written over by the next save). */
  void resolveKeepMine();
  /** @} */

  /** @brief Hand the document to the calling thread. */
  void adoptCurrentThread() noexcept { owner_ = std::this_thread::get_id(); }

private:
  struct Storage {
    virtual ~Storage() = default;
    virtual void *object() noexcept = 0;
    virtual void const *object() const noexcept = 0;
    virtual void assign(void const *other) = 0;
  };
  template <class T> struct TypedStorage final : Storage {
    explicit TypedStorage(T v) : value(std::move(v)) {}
    void *object() noexcept override { return &value; }
    void const *object() const noexcept override { return &value; }
    void assign(void const *other) override { value = *static_cast<T const *>(other); }
    T value;
  };

  struct Gesture {
    bool has = false;
    serialization::Path path;
    serialization::Value before;
    serialization::Value after;
    std::string label;
  };

  Document(std::string name, std::string path, serialization::TypeDesc const &type, std::unique_ptr<Storage> storage, std::uint64_t baseVersion,
           DocumentOptions options);

  bool gestureHasChange() const noexcept { return gesture_.has && gesture_.before != gesture_.after; }
  void checkOwner() const;
  void closeGesture();
  /** The first error of a report, or its count, as a sentence. */
  static std::string describe(serialization::ReadReport const &report);

  std::string name_;
  std::string path_;
  serialization::TypeDesc const *type_;
  std::unique_ptr<Storage> storage_;
  History history_;
  std::uint64_t revision_ = 0;
  std::uint64_t baseVersion_;
  bool conflict_ = false;
  std::uint64_t conflictVersion_ = 0;
  /** The values of the saves whose import has not been seen yet, the oldest first. */
  std::deque<serialization::Value> pendingSaves_;
  bool inGesture_ = false;
  std::string gestureLabel_;
  Gesture gesture_;
  std::string lastRefusal_;
  std::thread::id owner_;
};

} // namespace edit
