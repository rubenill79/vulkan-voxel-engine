#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace resources {

/**
 * @brief The identity of an asset, as a resource cache sees it.
 *
 * An opaque value: the cache only compares and hashes it. The asset database gives each asset the hash of its virtual
 * path (`assets::idOf`, ADR 005), so a mod's file that replaces the base game's has the same id; a cache keeps
 * working if a later decision changes how ids are made. The same id in two caches of different resource types names
 * two unrelated resources.
 */
struct AssetId {
  std::uint64_t value = 0;

  friend constexpr bool operator==(AssetId const &, AssetId const &) = default;
};

} // namespace resources

template <> struct std::hash<resources::AssetId> {
  std::size_t operator()(resources::AssetId const &id) const noexcept { return std::hash<std::uint64_t>{}(id.value); }
};
