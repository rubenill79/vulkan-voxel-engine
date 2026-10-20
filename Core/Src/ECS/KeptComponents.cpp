#include "ECS/KeptComponents.hpp"

#include <utility>

namespace ecs {

bool isModNamespaced(std::string_view name) noexcept {
  constexpr std::size_t maxNameBytes = 128; // the length of a stable name (Serialization/Registry.cpp)
  if (name.empty() || name.size() > maxNameBytes) {
    return false;
  }
  char const first = name.front();
  if (!((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z'))) {
    return false;
  }
  for (char const c : name) {
    bool const plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                       c == '.' || c == '-' || c == ':';
    if (!plain) {
      return false;
    }
  }
  // A mod's prefix and its name are both there: the first character is a letter, so `at` is at least 1 and `mod:` alone is
  // no more than a stable name could be, but not a mod's.
  std::size_t const at = name.find(':');
  return at != std::string_view::npos && at + 1 < name.size();
}

void KeptComponents::add(Entity entity, KeptComponent component) {
  std::vector<KeptComponent> &kept = byEntity_[entity];
  for (KeptComponent &existing : kept) {
    if (existing.name == component.name) {
      existing = std::move(component);
      return;
    }
  }
  kept.push_back(std::move(component));
  ++count_;
}

std::span<KeptComponent const> KeptComponents::of(Entity entity) const noexcept {
  auto const found = byEntity_.find(entity);
  return found == byEntity_.end() ? std::span<KeptComponent const>() : std::span<KeptComponent const>(found->second);
}

std::size_t KeptComponents::forget(Entity entity) {
  auto const found = byEntity_.find(entity);
  if (found == byEntity_.end()) {
    return 0;
  }
  std::size_t const removed = found->second.size();
  count_ -= removed;
  byEntity_.erase(found);
  return removed;
}

std::size_t KeptComponents::prune(Registry const &registry) {
  std::size_t removed = 0;
  for (auto it = byEntity_.begin(); it != byEntity_.end();) {
    if (registry.isAlive(it->first)) {
      ++it;
    } else {
      removed += it->second.size();
      it = byEntity_.erase(it);
    }
  }
  count_ -= removed;
  return removed;
}

void KeptComponents::clear() noexcept {
  byEntity_.clear();
  count_ = 0;
}

} // namespace ecs
