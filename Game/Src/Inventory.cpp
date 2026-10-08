#include "Inventory.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace {

// A saved inventory cannot hold more kinds than this (a damaged count would otherwise ask for gigabytes).
constexpr uint32_t MAX_SAVED_KINDS = 1'000'000;

} // namespace

uint32_t Inventory::add(uint32_t kind, uint32_t count) {
  uint32_t &held = items[kind];
  uint32_t const added = std::min(count, MAX_COUNT - std::min(held, MAX_COUNT));
  held += added;
  if (held == 0) {
    items.erase(kind);
  }
  return added;
}

uint32_t Inventory::remove(uint32_t kind, uint32_t count) {
  auto found = items.find(kind);
  if (found == items.end()) {
    return 0;
  }
  uint32_t const taken = std::min(count, found->second);
  found->second -= taken;
  if (found->second == 0) {
    items.erase(found);
  }
  return taken;
}

bool Inventory::has(ItemCounts const &needed) const {
  // (The same item twice is asked for the sum.)
  std::map<uint32_t, uint64_t> total;
  for (auto const &[kind, count] : needed) {
    total[kind] += count;
  }
  return std::ranges::all_of(total, [this](auto const &item) { return count(item.first) >= item.second; });
}

bool Inventory::take(ItemCounts const &needed) {
  if (!has(needed)) {
    return false;
  }
  for (auto const &[kind, count] : needed) {
    remove(kind, count);
  }
  return true;
}

void Inventory::give(ItemCounts const &given) {
  for (auto const &[kind, count] : given) {
    add(kind, count);
  }
}

uint32_t Inventory::count(uint32_t kind) const {
  auto found = items.find(kind);
  return found == items.end() ? 0 : found->second;
}

void Inventory::write(BinaryWriter &out, Props const &props) const {
  auto const &kinds = props.getKinds();
  out.writeU32(static_cast<uint32_t>(items.size()));
  for (auto const &[kind, count] : items) {
    out.writeString(kind < kinds.size() ? kinds[kind].id : std::string());
    out.writeU32(count);
  }
}

void Inventory::read(BinaryReader &in, uint32_t version, Props const &props) {
  if (version != SAVE_VERSION) {
    throw std::runtime_error("the saved inventory has an unknown format!");
  }
  // Everything is read before anything is changed.
  std::map<uint32_t, uint32_t> loaded;
  uint32_t const count = in.readU32();
  if (count > MAX_SAVED_KINDS) {
    throw std::runtime_error("the saved inventory is damaged (too many kinds of item)");
  }
  for (uint32_t i = 0; i < count; ++i) {
    std::string const id = in.readString();
    uint32_t const held = in.readU32();
    std::optional<uint32_t> kind = props.findKind(id);
    if (kind && props.getKinds()[*kind].machine.role == Role::Item && held > 0) {
      uint32_t &total = loaded[*kind];
      total = std::min(MAX_COUNT, total + std::min(held, MAX_COUNT));
    }
  }
  items = std::move(loaded);
}
