#include "Edit/History.hpp"

#include <utility>

#include "Assert/Assert.hpp"
#include "Memory/Category.hpp"

namespace edit {

using serialization::Value;

std::size_t approximateBytes(Value const &value) noexcept {
  std::size_t bytes = sizeof(Value);
  switch (value.kind()) {
  case Value::Kind::String:
    bytes += value.asString()->size();
    break;
  case Value::Kind::Bytes:
    bytes += value.asBytes()->size();
    break;
  case Value::Kind::Array:
    for (Value const &element : *value.asArray()) {
      bytes += approximateBytes(element);
    }
    break;
  case Value::Kind::Object: {
    Value::Object const &object = *value.asObject();
    for (std::size_t i = 0; i < object.size(); ++i) {
      bytes += sizeof(std::string) + object.key(i).size() + approximateBytes(object.value(i));
    }
    break;
  }
  default:
    break;
  }
  return bytes;
}

std::size_t approximateBytes(Edit const &edit) noexcept {
  std::size_t bytes = sizeof(Edit) + approximateBytes(edit.before) + approximateBytes(edit.after) + edit.label.size();
  for (serialization::PathStep const &step : edit.path) {
    bytes += sizeof(serialization::PathStep) + step.key.size();
  }
  return bytes;
}

History::History(HistoryOptions options, memory::Category *category) : options_(options), category_(category) {}

History::~History() {
  if (category_ != nullptr && bytes_ != 0) {
    category_->unnote(bytes_);
  }
}

void History::account(std::size_t added, std::size_t removed) noexcept {
  ENGINE_ASSERT(removed <= bytes_ + added, "the history gives back more than it holds");
  bytes_ = bytes_ + added - removed;
  if (category_ != nullptr) {
    if (added != 0) {
      category_->note(added);
    }
    if (removed != 0) {
      category_->unnote(removed);
    }
  }
}

bool History::push(Edit edit) {
  if (edit.before == edit.after) {
    return false;
  }
  // A new edit makes what was undone unreachable: the redo stack goes, and a clean state among it with it (its id can never be the current one).
  std::size_t removed = 0;
  for (Edit const &gone : redo_) {
    removed += approximateBytes(gone);
  }
  redo_.clear();
  edit.result = ++lastId_;
  std::size_t const added = approximateBytes(edit);
  undo_.push_back(std::move(edit));
  account(added, removed);

  // Over the budget: the oldest go first. The edit just made may go too, if it alone is over (then there is nothing to undo, and the
  // state after it is the floor).
  std::size_t dropBytes = 0;
  while (bytes_ - dropBytes > options_.maxBytes && !undo_.empty()) {
    Edit const &oldest = undo_.front();
    dropBytes += approximateBytes(oldest);
    floor_ = oldest.result;
    undo_.pop_front();
    ++dropped_;
  }
  if (dropBytes != 0) {
    account(0, dropBytes);
  }
  return true;
}

void History::movedBack() {
  ENGINE_CHECK(!undo_.empty(), "movedBack with nothing to undo");
  if (undo_.empty()) {
    return;
  }
  redo_.push_back(std::move(undo_.back()));
  undo_.pop_back();
}

void History::movedForward() {
  ENGINE_CHECK(!redo_.empty(), "movedForward with nothing to redo");
  if (redo_.empty()) {
    return;
  }
  undo_.push_back(std::move(redo_.back()));
  redo_.pop_back();
}

void History::clear() {
  std::size_t removed = bytes_;
  undo_.clear();
  redo_.clear();
  floor_ = ++lastId_;
  if (removed != 0) {
    account(0, removed);
  }
}

} // namespace edit
