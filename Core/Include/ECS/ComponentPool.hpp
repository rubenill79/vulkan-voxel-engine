#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "Assert/Assert.hpp"

namespace ecs {

/**
 * @brief The type-erased face of a component pool, so that the registry can keep the pools of every
 * component type in one list and strip an entity from all of them without knowing their types.
 */
class ComponentPoolBase {
public:
  virtual ~ComponentPoolBase() = default;

  /**
   * @brief Remove the component of an entity, if it has one.
   * @param entityIndex Slot index of the entity.
   */
  virtual void remove(std::uint32_t entityIndex) = 0;
};

/**
 * @brief Storage for all the components of one type: a sparse set.
 *
 * The components sit packed in one array, in no particular order, so iterating them is a linear walk; a
 * second array says which entity owns each, and a sparse array indexed by entity slot says where an
 * entity's component is. Adding, removing and looking up are all constant time. Removing moves the last
 * component into the hole, so references to components of this type are invalidated by adding or removing
 * a component of this type, and by nothing else.
 *
 * Components must be nothrow-movable: that is what lets the removal be exception-free, and a component
 * that cannot be moved cheaply is a poor fit for packed storage anyway.
 */
template <typename T> class ComponentPool final : public ComponentPoolBase {
  static_assert(std::is_object_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>,
                "a component type must be a plain, non-const object type");
  static_assert(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>,
                "a component type must be nothrow move constructible and assignable");

public:
  /**
   * @brief Add a component to an entity that does not have one of this type.
   * @param entityIndex Slot index of the entity.
   * @param args Arguments the component is constructed from.
   * @return The new component.
   */
  template <typename... Args> T &emplace(std::uint32_t entityIndex, Args &&...args) {
    ENGINE_ASSERT(iterating == 0, "adding a component to a pool that a view is iterating");
    ENGINE_ASSERT(!contains(entityIndex), "the entity already has a component of this type");
    if (entityIndex >= sparse.size()) {
      sparse.resize(std::size_t{entityIndex} + 1, absent);
    }
    components.emplace_back(std::forward<Args>(args)...);
    try {
      dense.push_back(entityIndex);
    } catch (...) {
      components.pop_back();
      throw;
    }
    sparse[entityIndex] = static_cast<std::uint32_t>(dense.size() - 1);
    return components.back();
  }

  void remove(std::uint32_t entityIndex) override {
    if (!contains(entityIndex)) {
      return;
    }
    ENGINE_ASSERT(iterating == 0, "removing a component from a pool that a view is iterating");
    std::size_t const position = sparse[entityIndex];
    std::size_t const last = dense.size() - 1;
    if (position != last) {
      dense[position] = dense[last];
      components[position] = std::move(components[last]);
      sparse[dense[position]] = static_cast<std::uint32_t>(position);
    }
    dense.pop_back();
    components.pop_back();
    sparse[entityIndex] = absent;
  }

  /**
   * @brief Check if an entity has a component in this pool.
   * @param entityIndex Slot index of the entity.
   */
  bool contains(std::uint32_t entityIndex) const noexcept {
    return entityIndex < sparse.size() && sparse[entityIndex] != absent;
  }

  /**
   * @brief Get the component of an entity that has one.
   * @param entityIndex Slot index of the entity.
   */
  T &get(std::uint32_t entityIndex) noexcept {
    ENGINE_ASSERT(contains(entityIndex));
    return components[sparse[entityIndex]];
  }

  T const &get(std::uint32_t entityIndex) const noexcept {
    ENGINE_ASSERT(contains(entityIndex));
    return components[sparse[entityIndex]];
  }

  /**
   * @brief Get the component of an entity, or nothing.
   * @param entityIndex Slot index of the entity.
   * @return The component, or nullptr if the entity has none.
   */
  T *tryGet(std::uint32_t entityIndex) noexcept {
    return contains(entityIndex) ? &components[sparse[entityIndex]] : nullptr;
  }

  T const *tryGet(std::uint32_t entityIndex) const noexcept {
    return contains(entityIndex) ? &components[sparse[entityIndex]] : nullptr;
  }

  /**
   * @brief Count the components in the pool.
   */
  std::size_t size() const noexcept { return dense.size(); }

  /**
   * @brief Get the slot indices of the entities that have a component here, in storage order.
   */
  std::span<std::uint32_t const> entityIndices() const noexcept { return dense; }

  /**
   * @brief Called by a view that starts walking this pool. While any view is walking it, adding or
   * removing a component of this type is a bug (debug builds assert).
   */
  void beginIteration() noexcept { ++iterating; }

  /**
   * @brief Called by a view that stops walking this pool.
   */
  void endIteration() noexcept {
    ENGINE_ASSERT(iterating > 0);
    --iterating;
  }

private:
  static constexpr std::uint32_t absent = 0xFFFFFFFFu;

  std::vector<std::uint32_t> sparse;
  std::vector<std::uint32_t> dense;
  std::vector<T> components;
  int iterating = 0;
};

} // namespace ecs
