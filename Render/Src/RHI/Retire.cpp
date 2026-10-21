#include "RHI/Retire.hpp"

#include <algorithm>

namespace rhi {

Retirer::~Retirer() { drain(); }

void Retirer::retire(Deleter deleter) {
  Node *const node = new Node{nullptr, frame_.load(std::memory_order_acquire), std::move(deleter)};
  node->next = head_.load(std::memory_order_relaxed);
  while (!head_.compare_exchange_weak(node->next, node, std::memory_order_release, std::memory_order_relaxed)) {
  }
  retired_.fetch_add(1, std::memory_order_relaxed);
}

std::size_t Retirer::collect(std::uint64_t completed) {
  std::lock_guard lock(collectMutex_);

  // The stack is newest first; the pending list is oldest first, so that things are freed in the order they were retired.
  Node *list = head_.exchange(nullptr, std::memory_order_acquire);
  std::size_t const before = pending_.size();
  for (Node *node = list; node != nullptr; node = node->next) {
    pending_.push_back(node);
  }
  std::reverse(pending_.begin() + static_cast<std::ptrdiff_t>(before), pending_.end());

  std::size_t freed = 0;
  std::size_t kept = 0;
  for (std::size_t i = 0; i < pending_.size(); ++i) {
    Node *const node = pending_[i];
    if (node->stamp <= completed) {
      node->deleter();
      delete node; // the deleter's captures end here, after the call
      ++freed;
    } else {
      pending_[kept++] = node;
    }
  }
  pending_.resize(kept);
  freed_.fetch_add(freed, std::memory_order_relaxed);
  return freed;
}

Retirer::Counters Retirer::counters() const noexcept {
  // freed first: a thing is retired before it can be freed, so read in this order pending cannot come out negative.
  Counters counters;
  counters.freed = freed_.load(std::memory_order_relaxed);
  counters.retired = retired_.load(std::memory_order_relaxed);
  counters.pending = counters.retired - counters.freed;
  return counters;
}

} // namespace rhi
