#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace resources {

/**
 * @brief The identity of an asset, as a resource cache sees it.
 *
 * An opaque value: the cache only compares and hashes it. It is 64 bits for now; the asset database of the plan
 * (A10) will mint stable GUIDs, and what a cache keeps does not change when it does. The same id in two caches
 * of different resource types names two unrelated resources.
 */
struct AssetId {
  std::uint64_t value = 0;

  friend constexpr bool operator==(AssetId const &, AssetId const &) = default;
};

} // namespace resources

template <> struct std::hash<resources::AssetId> {
  std::size_t operator()(resources::AssetId const &id) const noexcept { return std::hash<std::uint64_t>{}(id.value); }
};
