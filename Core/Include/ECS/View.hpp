#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <tuple>

#include "ECS/ComponentPool.hpp"
#include "ECS/Entity.hpp"
#include "ECS/EntityAllocator.hpp"

namespace ecs {

/**
 * @brief The entities that have every one of a set of component types, to iterate with a range-for:
 *
 *     for (auto [entity, position, velocity] : registry.view<Position, Velocity>()) { ... }
 *
 * It walks the smallest of the pools and skips the entities that lack one of the others. The component
 * references are live: changing a value through them changes the component. Adding or removing components
 * of the viewed types while a view exists is a bug (debug builds assert); adding or removing other types
 * is fine. Make views with Registry::view and keep them only as long as the loop.
 */
template <typename... Ts> class View {
  static_assert(sizeof...(Ts) > 0, "a view needs at least one component type");

public:
  class Iterator {
  public:
    using difference_type = std::ptrdiff_t;
    using value_type = std::tuple<Entity, Ts &...>;

    Iterator() = default;

    value_type operator*() const {
      std::uint32_t const index = view->driver[position];
      return std::apply([&](auto *...pool) { return value_type(view->entities->handleAt(index), pool->get(index)...); },
                        view->pools);
    }

    Iterator &operator++() {
      ++position;
      skipUnmatched();
      return *this;
    }

    Iterator operator++(int) {
      Iterator previous = *this;
      ++*this;
      return previous;
    }

    friend bool operator==(Iterator const &a, Iterator const &b) noexcept { return a.position == b.position; }

  private:
    friend class View;

    Iterator(View const *owner, std::size_t start) : view(owner), position(start) { skipUnmatched(); }

    void skipUnmatched() {
      while (position < view->driver.size() && !view->matches(view->driver[position])) {
        ++position;
      }
    }

    View const *view = nullptr;
    std::size_t position = 0;
  };

  /**
   * @brief Make a view over the given pools. Use Registry::view instead of calling this.
   * @param entityAllocator The registry's entities, to turn slot indices back into handles.
   * @param poolList The pool of every viewed component type.
   */
  View(EntityAllocator const &entityAllocator, std::tuple<ComponentPool<Ts> *...> poolList)
      : entities(&entityAllocator), pools(poolList) {
    driver = std::get<0>(pools)->entityIndices();
    std::apply(
        [this](auto *...pool) {
          auto const consider = [this](auto *candidate) {
            if (candidate->size() < driver.size()) {
              driver = candidate->entityIndices();
            }
          };
          (consider(pool), ...);
          (pool->beginIteration(), ...);
        },
        pools);
  }

  ~View() {
    std::apply([](auto *...pool) { (pool->endIteration(), ...); }, pools);
  }

  View(View const &) = delete;
  View &operator=(View const &) = delete;

  Iterator begin() const { return Iterator(this, 0); }
  Iterator end() const { return Iterator(this, driver.size()); }

private:
  bool matches(std::uint32_t index) const noexcept {
    return std::apply([index](auto *...pool) { return (pool->contains(index) && ...); }, pools);
  }

  EntityAllocator const *entities;
  std::tuple<ComponentPool<Ts> *...> pools;
  std::span<std::uint32_t const> driver;
};

} // namespace ecs
