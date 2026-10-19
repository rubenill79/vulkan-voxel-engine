#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

#include "Assert/Assert.hpp"
#include "ECS/ComponentPool.hpp"
#include "ECS/Entity.hpp"
#include "ECS/EntityAllocator.hpp"
#include "ECS/View.hpp"

namespace ecs {

namespace detail {

/**
 * @brief Hand out the next component type id. Ids are process-wide and dense, so a registry can keep its
 * pools in a plain array indexed by them.
 */
inline std::size_t nextComponentTypeId() noexcept {
  static std::atomic<std::size_t> counter{0};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

/**
 * @brief The id of a component type: assigned on first use, the same for every registry.
 */
template <typename T> std::size_t componentTypeId() noexcept {
  static std::size_t const id = nextComponentTypeId();
  return id;
}

} // namespace detail

/**
 * @brief Owns entities and their components.
 *
 * An entity is an identity (a generational handle) with no data of its own; what it is comes from the
 * components attached to it, at most one of each type. Components are plain structs held in packed
 * per-type pools, refer to other entities by handle and carry no behaviour: behaviour lives in systems,
 * which are functions that walk a view. A component type is any nothrow-movable struct and needs no
 * registration.
 *
 * Not thread-safe: one thread at a time may use a registry, and reading and writing the same registry from
 * different threads needs the caller's own synchronisation. References to components are invalidated by
 * adding or removing a component of the same type, and by destroying an entity that has one.
 */
class Registry {
public:
  Registry() = default;
  ~Registry() = default;

  Registry(Registry const &) = delete;
  Registry &operator=(Registry const &) = delete;
  Registry(Registry &&) noexcept = default;
  Registry &operator=(Registry &&) noexcept = default;

  /**
   * @brief Make a new entity with no components.
   * @return Its handle.
   */
  [[nodiscard]] Entity create() { return allocator.create(); }

  /**
   * @brief Destroy an entity and all of its components. Every handle to it becomes dead.
   * @param entity A live entity.
   */
  void destroy(Entity entity);

  /**
   * @brief Check if a handle refers to a live entity.
   * @param entity Any handle.
   */
  bool isAlive(Entity entity) const noexcept { return allocator.isAlive(entity); }

  /**
   * @brief Count the entities that are alive.
   */
  std::size_t aliveCount() const noexcept { return allocator.aliveCount(); }

  /**
   * @brief The entities that are alive, in slot order. A copy, so it may be walked while entities are made and destroyed
   * (a snapshot, the editor's entity list).
   */
  std::vector<Entity> entities() const { return allocator.liveEntities(); }

  /**
   * @brief Attach a component to a live entity that has none of this type.
   * @tparam T The component type.
   * @param entity A live entity.
   * @param args Arguments the component is constructed from.
   * @return The new component.
   */
  template <typename T, typename... Args> T &add(Entity entity, Args &&...args) {
    ENGINE_ASSERT(isAlive(entity), "add() on a dead or null entity");
    return pool<T>().emplace(entity.index, std::forward<Args>(args)...);
  }

  /**
   * @brief Get a component the entity is known to have.
   * @tparam T The component type.
   * @param entity A live entity that has a component of this type.
   */
  template <typename T> T &get(Entity entity) {
    ENGINE_ASSERT(isAlive(entity), "get() on a dead or null entity");
    ComponentPool<T> *found = findPool<T>();
    ENGINE_ASSERT(found != nullptr && found->contains(entity.index), "the entity has no component of this type");
    return found->get(entity.index);
  }

  template <typename T> T const &get(Entity entity) const {
    ENGINE_ASSERT(isAlive(entity), "get() on a dead or null entity");
    ComponentPool<T> const *found = findPool<T>();
    ENGINE_ASSERT(found != nullptr && found->contains(entity.index), "the entity has no component of this type");
    return found->get(entity.index);
  }

  /**
   * @brief Get a component if the entity is alive and has one.
   * @tparam T The component type.
   * @param entity Any handle.
   * @return The component, or nullptr if the entity is dead or has none of this type.
   */
  template <typename T> T *tryGet(Entity entity) noexcept {
    if (!isAlive(entity)) {
      return nullptr;
    }
    ComponentPool<T> *found = findPool<T>();
    return found != nullptr ? found->tryGet(entity.index) : nullptr;
  }

  template <typename T> T const *tryGet(Entity entity) const noexcept {
    if (!isAlive(entity)) {
      return nullptr;
    }
    ComponentPool<T> const *found = findPool<T>();
    return found != nullptr ? found->tryGet(entity.index) : nullptr;
  }

  /**
   * @brief Check if an entity is alive and has a component of a type.
   * @tparam T The component type.
   * @param entity Any handle.
   */
  template <typename T> bool has(Entity entity) const noexcept { return tryGet<T>(entity) != nullptr; }

  /**
   * @brief Take a component of a type off an entity.
   * @tparam T The component type.
   * @param entity Any handle.
   * @return True if the entity was alive and had one.
   */
  template <typename T> bool remove(Entity entity) {
    if (!has<T>(entity)) {
      return false;
    }
    findPool<T>()->remove(entity.index);
    return true;
  }

  /**
   * @brief Iterate the entities that have all of the given component types.
   * @tparam Ts The component types, at least one.
   * @return A view to use in a range-for; see View.
   */
  template <typename... Ts> View<Ts...> view() {
    return View<Ts...>(allocator, std::tuple<ComponentPool<Ts> *...>{&pool<Ts>()...});
  }

private:
  template <typename T> ComponentPool<T> &pool() {
    std::size_t const id = detail::componentTypeId<T>();
    if (id >= pools.size()) {
      pools.resize(id + 1);
    }
    if (!pools[id]) {
      pools[id] = std::make_unique<ComponentPool<T>>();
    }
    return static_cast<ComponentPool<T> &>(*pools[id]);
  }

  template <typename T> ComponentPool<T> *findPool() const noexcept {
    std::size_t const id = detail::componentTypeId<T>();
    if (id >= pools.size() || !pools[id]) {
      return nullptr;
    }
    return static_cast<ComponentPool<T> *>(pools[id].get());
  }

  EntityAllocator allocator;
  std::vector<std::unique_ptr<ComponentPoolBase>> pools;
};

} // namespace ecs
