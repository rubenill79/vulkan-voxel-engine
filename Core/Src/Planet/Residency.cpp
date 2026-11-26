#include "Planet/Residency.hpp"

#include <algorithm>

namespace planet {

void Residency::insert(TileKey key, std::uint64_t bytes, std::uint64_t frame) {
  auto const [at, added] = entries_.try_emplace(key);
  if (!added) {
    bytes_ -= at->second.bytes;
  }
  at->second.bytes = bytes;
  at->second.frame = frame;
  bytes_ += bytes;
}

bool Residency::touch(TileKey key, std::uint64_t frame) {
  auto const at = entries_.find(key);
  if (at == entries_.end()) {
    return false;
  }
  at->second.frame = std::max(at->second.frame, frame);
  return true;
}

bool Residency::erase(TileKey key) {
  auto const at = entries_.find(key);
  if (at == entries_.end()) {
    return false;
  }
  bytes_ -= at->second.bytes;
  entries_.erase(at);
  return true;
}

std::uint64_t Residency::lastUsed(TileKey key) const {
  auto const at = entries_.find(key);
  return at == entries_.end() ? 0 : at->second.frame;
}

std::vector<TileKey> Residency::evict(std::uint64_t budgetBytes, std::uint64_t currentFrame, std::function<bool(TileKey)> const &keep) {
  std::vector<TileKey> dropped;
  if (bytes_ <= budgetBytes) {
    return dropped;
  }
  struct Candidate {
    std::uint64_t frame;
    TileKey key;
  };
  std::vector<Candidate> candidates;
  for (auto const &[key, entry] : entries_) {
    if (entry.frame >= currentFrame || (keep && keep(key))) {
      continue;
    }
    candidates.push_back({entry.frame, key});
  }
  std::stable_sort(candidates.begin(), candidates.end(), [](Candidate const &a, Candidate const &b) { return a.frame != b.frame ? a.frame < b.frame : a.key < b.key; });
  for (Candidate const &candidate : candidates) {
    if (bytes_ <= budgetBytes) {
      break;
    }
    erase(candidate.key);
    dropped.push_back(candidate.key);
  }
  return dropped;
}

} // namespace planet
