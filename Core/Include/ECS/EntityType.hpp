#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "ECS/Entity.hpp"
#include "Serialization/Reference.hpp"
#include "Serialization/Type.hpp"

/**
 * @brief `ecs::Entity` as a described type, so that a component may hold one: Docs/adr/006-world-snapshots.md.
 *
 * In a document an entity is `null` (the null handle) or the number of an entity in that document, which the
 * `serialization::ReferenceContext` of a snapshot makes and resolves. Include this header where a described struct has an
 * `Entity` as a field (`ComponentRegistry.hpp` does).
 */
namespace serialization {

namespace detail {

constexpr TypeDesc entityDesc() {
  static_assert(sizeof(ecs::Entity) == 8 && std::is_trivially_copyable_v<ecs::Entity>,
                "the walker moves an entity as 8 bytes");
  static_assert(std::bit_cast<std::uint64_t>(ecs::Entity{}) == nullEntityBits,
                "the null entity's bits are what the serialization layer calls null");
  static_assert(isNullEntity(std::bit_cast<std::uint64_t>(ecs::Entity{ecs::Entity::nullIndex, 7})) &&
                    !isNullEntity(std::bit_cast<std::uint64_t>(ecs::Entity{0, 0})),
                "a handle is null by its index alone, as Entity::isNull says");
  static_assert(std::bit_cast<std::uint64_t>(ecs::Entity{0x01234567u, 0x89abcdefu}) == 0x89abcdef01234567ull,
                "a handle is (generation << 32) | index in memory, as the reference context is told");
  TypeDesc desc;
  desc.kind = Kind::Entity;
  desc.bytes = 8;
  desc.size = static_cast<std::uint32_t>(sizeof(ecs::Entity));
  return desc;
}

} // namespace detail

template <> struct Leaf<ecs::Entity> {
  static constexpr TypeDesc value = detail::entityDesc();
};

} // namespace serialization
