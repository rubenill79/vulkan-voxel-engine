#pragma once

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "ECS/Entity.hpp"
#include "ECS/Registry.hpp"

namespace ecs {

/**
 * @brief Changes to entities and their components, recorded while a view is walked and applied after the loop:
 * Docs/adr/006-world-snapshots.md.
 *
 * A view forbids adding or removing a component of the types it walks, and destroying an entity, while it runs (debug builds
 * assert); the commonest thing a system does is exactly that, so it records the change here and calls `apply` after
 * the loop:
 *
 * @code
 * ecs::CommandBuffer commands;
 * for (auto [entity, health] : registry.view<Health>()) {
 *   if (health.hp <= 0) commands.destroy(entity);
 * }
 * commands.apply(registry);
 * @endcode
 *
 * `apply` runs the commands in the order they were recorded and empties the buffer. A command whose entity is not alive when
 * its turn comes (destroyed by an earlier command, or by anything else since it was recorded) is skipped and counted,
 * which is what two systems that both destroy the same dead enemy need. There is no `create`: making an entity is
 * allowed while a view runs (the entity table is read by index), so a system makes its entities directly and records the
 * components it gives them. Not thread safe: one buffer for each thread that records. Applying while a view is still
 * walking is the same mistake as doing the change by hand, and asserts the same way.
 *
 * A `set` allocates for the component it holds; `destroy` and `remove` do not (one allocation for each `set` is the price
 * of keeping any component type, and it is a measured follow-up if a real system shows it).
 */
class CommandBuffer {
public:
  /** @brief What `apply` did. */
  struct Result {
    /** @brief Commands run on a live entity (a `remove` of a component the entity did not have counts). */
    std::size_t applied = 0;
    /** @brief Commands whose entity was no longer alive. */
    std::size_t skipped = 0;
  };

  CommandBuffer() = default;
  ~CommandBuffer() = default;

  CommandBuffer(CommandBuffer const &) = delete;
  CommandBuffer &operator=(CommandBuffer const &) = delete;
  CommandBuffer(CommandBuffer &&) noexcept = default;
  CommandBuffer &operator=(CommandBuffer &&) noexcept = default;

  /** @brief Destroy the entity and all of its components. */
  void destroy(Entity entity) {
    Command &command = commands_.emplace_back();
    command.entity = entity;
    command.destroy = true;
  }

  /** @brief Give the entity the component, or replace the one it has. */
  template <typename T> void set(Entity entity, T component) {
    static_assert(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>,
                  "a component type must be nothrow move constructible and assignable");
    std::unique_ptr<Payload> payload = std::make_unique<SetPayload<T>>(std::move(component));
    Command &command = commands_.emplace_back();
    command.entity = entity;
    command.payload = std::move(payload);
  }

  /** @brief Take the component off the entity, if it has one. */
  template <typename T> void remove(Entity entity) {
    Command &command = commands_.emplace_back();
    command.entity = entity;
    command.remove = [](Registry &registry, Entity target) { registry.remove<T>(target); };
  }

  /** @brief Run every command on the registry, in order, and empty the buffer. */
  Result apply(Registry &registry);

  /** @brief Drop the commands without running them (the components they hold are destroyed). */
  void clear() noexcept { commands_.clear(); }

  std::size_t size() const noexcept { return commands_.size(); }
  bool empty() const noexcept { return commands_.empty(); }

private:
  struct Payload {
    virtual ~Payload() = default;
    virtual void apply(Registry &registry, Entity entity) = 0;
  };

  template <typename T> struct SetPayload final : Payload {
    explicit SetPayload(T &&component) noexcept : value(std::move(component)) {}

    void apply(Registry &registry, Entity entity) override {
      if (T *existing = registry.tryGet<T>(entity)) {
        *existing = std::move(value);
      } else {
        registry.add<T>(entity, std::move(value));
      }
    }

    T value;
  };

  /** @brief One command: a destroy, a remove (a function of the type) or a set (a payload holding the component). */
  struct Command {
    Entity entity;
    bool destroy = false;
    void (*remove)(Registry &registry, Entity entity) = nullptr;
    std::unique_ptr<Payload> payload;
  };

  std::vector<Command> commands_;
};

} // namespace ecs
