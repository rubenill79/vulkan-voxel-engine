#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace ecs {

/**
 * @brief Handle to an entity: the index of a slot plus the generation of that slot.
 *
 * The generation goes up every time a slot is freed, so a handle kept past its entity's destruction stays
 * dead even after the index is reused by a new entity. A handle is a plain value: copy it, keep it in a
 * component, save it. A default-constructed handle is null and never alive.
 */
struct Entity {
  static constexpr std::uint32_t nullIndex = 0xFFFFFFFFu;

  std::uint32_t index = nullIndex;
  std::uint32_t generation = 0;

  /**
   * @brief The handle that refers to no entity.
   */
  static constexpr Entity null() noexcept { return {}; }

  /**
   * @brief Check if this is the null handle.
   * @return True for the null handle. This does not say whether a non-null handle is still alive: ask the
   * registry for that.
   */
  constexpr bool isNull() const noexcept { return index == nullIndex; }

  friend constexpr bool operator==(Entity const &, Entity const &) = default;
};

} // namespace ecs

template <> struct std::hash<ecs::Entity> {
  std::size_t operator()(ecs::Entity const &entity) const noexcept {
    return std::hash<std::uint64_t>{}((std::uint64_t{entity.generation} << 32) | entity.index);
  }
};
