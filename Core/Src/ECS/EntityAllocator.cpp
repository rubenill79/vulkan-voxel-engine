#include "ECS/EntityAllocator.hpp"

#include "Assert/Assert.hpp"

namespace ecs {

Entity EntityAllocator::create() {
  std::uint32_t index;
  if (!freeIndices.empty()) {
    index = freeIndices.back();
    freeIndices.pop_back();
  } else {
    ENGINE_ASSERT(slots.size() < Entity::nullIndex, "out of entity slots");
    index = static_cast<std::uint32_t>(slots.size());
    slots.emplace_back();
  }
  slots[index].alive = true;
  ++alive;
  return Entity{.index = index, .generation = slots[index].generation};
}

void EntityAllocator::release(Entity entity) {
  ENGINE_ASSERT(isAlive(entity), "release() of a dead or null entity");
  Slot &slot = slots[entity.index];
  slot.alive = false;
  ++slot.generation;
  freeIndices.push_back(entity.index);
  --alive;
}

bool EntityAllocator::isAlive(Entity entity) const noexcept {
  return entity.index < slots.size() && slots[entity.index].alive && slots[entity.index].generation == entity.generation;
}

Entity EntityAllocator::handleAt(std::uint32_t index) const noexcept {
  ENGINE_ASSERT(index < slots.size() && slots[index].alive);
  return Entity{.index = index, .generation = slots[index].generation};
}

std::vector<Entity> EntityAllocator::liveEntities() const {
  std::vector<Entity> result;
  result.reserve(alive);
  for (std::size_t index = 0; index < slots.size(); ++index) {
    if (slots[index].alive) {
      result.push_back(Entity{.index = static_cast<std::uint32_t>(index), .generation = slots[index].generation});
    }
  }
  return result;
}

} // namespace ecs
