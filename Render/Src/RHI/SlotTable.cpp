#include "RHI/SlotTable.hpp"

#include "Assert/Assert.hpp"

namespace rhi {

SlotTable::SlotTable(std::uint32_t capacity) : capacity_(capacity) {
  ENGINE_CHECK(capacity < Slot::none, "a slot table cannot hold the index that means none");
}

std::optional<Slot> SlotTable::acquire() {
  std::lock_guard lock(mutex_);
  std::uint32_t index = 0;
  if (!freed_.empty()) {
    index = freed_.back();
    freed_.pop_back();
  } else if (nextFresh_ < capacity_) {
    index = nextFresh_++;
    entries_.emplace_back();
  } else {
    return std::nullopt;
  }
  Entry &entry = entries_[index];
  entry.state = State::Live;
  ++live_;
  return Slot{index, entry.generation};
}

bool SlotTable::isLive(Slot slot) const {
  std::lock_guard lock(mutex_);
  return slot.index < entries_.size() && entries_[slot.index].state == State::Live && entries_[slot.index].generation == slot.generation;
}

bool SlotTable::release(Slot slot) {
  std::lock_guard lock(mutex_);
  if (slot.index >= entries_.size()) {
    return false;
  }
  Entry &entry = entries_[slot.index];
  if (entry.state != State::Live || entry.generation != slot.generation) {
    return false;
  }
  entry.state = State::Releasing;
  ++entry.generation;
  --live_;
  ++releasing_;
  return true;
}

bool SlotTable::reclaim(std::uint32_t index) {
  std::lock_guard lock(mutex_);
  if (index >= entries_.size() || entries_[index].state != State::Releasing) {
    return false;
  }
  entries_[index].state = State::Free;
  freed_.push_back(index);
  --releasing_;
  return true;
}

SlotTable::Counts SlotTable::counts() const {
  std::lock_guard lock(mutex_);
  return Counts{live_, releasing_, static_cast<std::uint32_t>(freed_.size()) + (capacity_ - nextFresh_)};
}

} // namespace rhi
