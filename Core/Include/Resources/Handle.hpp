#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace resources {

/**
 * @brief Non-owning handle to a resource in a ResourceCache<T>: the index of a slot plus its generation.
 *
 * A handle does not keep the resource loaded. It stays valid while at least one Ref to the resource exists (and
 * through hot reloads, which replace the data in place); the generation goes up when the last Ref is released,
 * so every handle taken before that is dead from then on, even though the cache may keep the data around until
 * the next collect(). A handle is a plain value: copy it, keep it in a component. A default-constructed handle
 * is null and never alive. T only tells handles of different resource types apart.
 */
template <typename T> struct Handle {
  static constexpr std::uint32_t nullIndex = 0xFFFFFFFFu;

  std::uint32_t index = nullIndex;
  std::uint32_t generation = 0;

  /**
   * @brief The handle that refers to no resource.
   */
  static constexpr Handle null() noexcept { return {}; }

  /**
   * @brief Check if this is the null handle.
   * @return True for the null handle. This does not say whether a non-null handle is still alive: ask the cache
   * for that.
   */
  constexpr bool isNull() const noexcept { return index == nullIndex; }

  friend constexpr bool operator==(Handle const &, Handle const &) = default;
};

} // namespace resources

template <typename T> struct std::hash<resources::Handle<T>> {
  std::size_t operator()(resources::Handle<T> const &handle) const noexcept {
    return std::hash<std::uint64_t>{}((std::uint64_t{handle.generation} << 32) | handle.index);
  }
};
