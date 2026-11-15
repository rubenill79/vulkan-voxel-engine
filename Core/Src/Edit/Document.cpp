#include "Edit/Document.hpp"

#include <format>

#include "Logging/Log.hpp"
#include "Serialization/Json.hpp"

namespace edit {

namespace {

logging::Channel const channel{"edit"};

using serialization::Path;
using serialization::Value;

std::string defaultLabel(Path const &path) { return serialization::formatPath(path); }

} // namespace

Document::Document(std::string name, std::string path, serialization::TypeDesc const &type, std::unique_ptr<Storage> storage, std::uint64_t baseVersion,
                   DocumentOptions options)
    : name_(std::move(name)), path_(std::move(path)), type_(&type), storage_(std::move(storage)), history_(options.history, options.category),
      baseVersion_(baseVersion), owner_(std::this_thread::get_id()) {}

Document::~Document() = default;

void Document::checkOwner() const { ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "a document is used by the thread that owns it"); }

std::string Document::describe(serialization::ReadReport const &report) {
  for (serialization::Issue const &issue : report.issues) {
    if (issue.severity == serialization::Severity::Error) {
      std::string text = std::format("{}: {}", issue.path, issue.message);
      if (report.errors > 1) {
        text += std::format(" (and {} more)", report.errors - 1);
      }
      return text;
    }
  }
  return report.errors == 0 ? std::string() : std::format("{} errors", report.errors);
}

SetOutcome Document::set(Path const &path, Value const &value, std::string label) {
  checkOwner();
  serialization::SetResult result = serialization::setValue(*type_, storage_->object(), path, value);
  if (!result.applied) {
    lastRefusal_ = describe(result.report);
    if (lastRefusal_.empty()) {
      lastRefusal_ = std::format("{}: the value was refused", serialization::formatPath(path));
    }
    return SetOutcome{false, false, lastRefusal_};
  }
  lastRefusal_.clear();
  // What the place holds now is what a redo must write: a patch of a struct, an integer read into a float and the like make it other than `value`.
  std::expected<Value, serialization::Issue> now = serialization::getValue(*type_, storage_->object(), path);
  Value after = now ? std::move(*now) : value;
  if (result.previous == after) {
    return SetOutcome{true, false, {}};
  }
  ++revision_;
  if (label.empty()) {
    label = defaultLabel(path);
  }
  if (!inGesture_) {
    history_.push(Edit{path, std::move(result.previous), std::move(after), std::move(label), 0});
    return SetOutcome{true, true, {}};
  }
  if (gesture_.has && gesture_.path != path) {
    closeGesture(); // a gesture is about one place; another place begins the next entry
  }
  if (!gesture_.has) {
    gesture_.has = true;
    gesture_.path = path;
    gesture_.before = std::move(result.previous);
    gesture_.label = gestureLabel_.empty() ? std::move(label) : gestureLabel_;
  }
  gesture_.after = std::move(after);
  return SetOutcome{true, true, {}};
}

void Document::beginGesture(std::string label) {
  checkOwner();
  endGesture();
  inGesture_ = true;
  gestureLabel_ = std::move(label);
}

void Document::closeGesture() {
  if (gesture_.has && gesture_.before != gesture_.after) {
    history_.push(Edit{std::move(gesture_.path), std::move(gesture_.before), std::move(gesture_.after), std::move(gesture_.label), 0});
  }
  gesture_ = Gesture{};
}

void Document::endGesture() {
  checkOwner();
  if (!inGesture_) {
    return;
  }
  closeGesture();
  inGesture_ = false;
}

bool Document::undo() {
  checkOwner();
  endGesture();
  Edit const *edit = history_.nextUndo();
  if (edit == nullptr) {
    return false;
  }
  serialization::SetResult const result = serialization::setValue(*type_, storage_->object(), edit->path, edit->before);
  if (!result.applied) {
    // The value is not what the history expects (it cannot happen while only the history and sets change it): the history is no longer to be trusted.
    lastRefusal_ = describe(result.report);
    logging::warning(channel, "cannot undo {} in {}: {}; the history of the document is cleared", edit->label, name_, lastRefusal_);
    history_.clear();
    return false;
  }
  history_.movedBack();
  ++revision_;
  return true;
}

bool Document::redo() {
  checkOwner();
  if (inGesture_) {
    return false;
  }
  Edit const *edit = history_.nextRedo();
  if (edit == nullptr) {
    return false;
  }
  serialization::SetResult const result = serialization::setValue(*type_, storage_->object(), edit->path, edit->after);
  if (!result.applied) {
    lastRefusal_ = describe(result.report);
    logging::warning(channel, "cannot redo {} in {}: {}; the history of the document is cleared", edit->label, name_, lastRefusal_);
    history_.clear();
    return false;
  }
  history_.movedForward();
  ++revision_;
  return true;
}

std::string Document::undoLabel() const {
  if (gestureHasChange()) {
    return gesture_.label;
  }
  Edit const *edit = history_.nextUndo();
  return edit == nullptr ? std::string() : edit->label;
}

std::string Document::redoLabel() const {
  Edit const *edit = history_.nextRedo();
  return edit == nullptr || inGesture_ ? std::string() : edit->label;
}

std::expected<SaveSnapshot, std::string> Document::prepareSave() {
  checkOwner();
  endGesture();
  std::expected<Value, serialization::Issue> value = serialization::writeObject(*type_, storage_->object());
  if (!value) {
    return std::unexpected(std::format("{}: {}", value.error().path, value.error().message));
  }
  std::expected<std::string, serialization::Issue> text = serialization::writeJson(*value);
  if (!text) {
    return std::unexpected(std::format("{}: {}", text.error().path, text.error().message));
  }
  if (text->empty() || text->back() != '\n') {
    text->push_back('\n');
  }
  return SaveSnapshot{std::move(*text), history_.state(), std::move(*value)};
}

void Document::markSaved(SaveSnapshot snapshot) {
  history_.markClean(snapshot.state);
  pendingSaves_.push_back(std::move(snapshot.value));
  while (pendingSaves_.size() > maxPendingSaves) {
    pendingSaves_.pop_front();
  }
}

SyncResult Document::sync(void const *resource, std::uint64_t version) {
  checkOwner();
  if (version <= baseVersion_) {
    return SyncResult::Unchanged;
  }
  if (conflict_ && version == conflictVersion_ && dirty()) {
    return SyncResult::Conflict; // already asked about this one, and the edits are still there
  }
  std::expected<Value, serialization::Issue> const theirs = serialization::writeObject(*type_, resource);
  if (theirs) {
    // Our own save coming back, however many edits ago: not somebody else's change. The saves before it are seen too.
    for (std::size_t i = 0; i < pendingSaves_.size(); ++i) {
      if (pendingSaves_[i] == *theirs) {
        pendingSaves_.erase(pendingSaves_.begin(), pendingSaves_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        baseVersion_ = version;
        conflict_ = false;
        return SyncResult::Adopted;
      }
    }
  }
  std::expected<Value, serialization::Issue> const mine = serialization::writeObject(*type_, storage_->object());
  if (theirs && mine && *theirs == *mine) {
    baseVersion_ = version;
    conflict_ = false;
    history_.markClean(history_.state());
    return SyncResult::Adopted;
  }
  if (!dirty()) {
    storage_->assign(resource);
    gesture_ = Gesture{};
    history_.clear();
    history_.markClean(history_.state());
    pendingSaves_.clear(); // the file holds something else now: an older save of ours will not come
    baseVersion_ = version;
    conflict_ = false;
    ++revision_;
    return SyncResult::Replaced;
  }
  conflict_ = true;
  conflictVersion_ = version;
  return SyncResult::Conflict;
}

void Document::resolveReload(void const *resource, std::uint64_t version) {
  checkOwner();
  storage_->assign(resource);
  gesture_ = Gesture{};
  history_.clear();
  history_.markClean(history_.state());
  pendingSaves_.clear();
  baseVersion_ = version;
  conflict_ = false;
  ++revision_;
}

void Document::resolveKeepMine() {
  checkOwner();
  ENGINE_ASSERT(conflict_, "there is no conflict to resolve");
  baseVersion_ = conflictVersion_;
  conflict_ = false;
}

} // namespace edit
