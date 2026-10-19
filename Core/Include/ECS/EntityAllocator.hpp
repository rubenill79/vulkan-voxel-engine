#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ECS/Entity.hpp"

namespace ecs {

/**
 * @brief Hands out entity handles and tracks which of them are alive.
 *
 * Freed slots are reused last-in first-out, each time under a new generation. It knows nothing about
 * components: the registry strips an entity's components before it releases the slot.
 */
class EntityAllocator {
public:
  /**
   * @brief Make a new live entity, reusing a freed slot when there is one.
   * @return Its handle.
   */
  [[nodiscard]] Entity create();

  /**
   * @brief Free the slot of a live entity. Every handle to it becomes dead.
   * @param entity A live entity.
   */
  void release(Entity entity);

  /**
   * @brief Check if a handle refers to a live entity.
   * @param entity Any handle, including the null handle and handles of destroyed entities.
   * @return True if the entity exists and this is its current generation.
   */
  bool isAlive(Entity entity) const noexcept;

  /**
   * @brief Get the handle of the live entity that occupies a slot.
   * @param index A slot index whose entity is alive.
   * @return The entity's handle.
   */
  Entity handleAt(std::uint32_t index) const noexcept;

  /**
   * @brief The handles of the entities that are alive, in slot order (the order does not depend on how the slots were
   * reused, only on which slot each entity is in).
   */
  std::vector<Entity> liveEntities() const;

  /**
   * @brief Count the entities that are alive.
   */
  std::size_t aliveCount() const noexcept { return alive; }

private:
  struct Slot {
    std::uint32_t generation = 0;
    bool alive = false;
  };

  std::vector<Slot> slots;
  std::vector<std::uint32_t> freeIndices;
  std::size_t alive = 0;
};

} // namespace ecs
