#include "ECS/Registry.hpp"

#include "Assert/Assert.hpp"

namespace ecs {

void Registry::destroy(Entity entity) {
  ENGINE_ASSERT(isAlive(entity), "destroy() of a dead or null entity");
  if (!isAlive(entity)) {
    return;
  }
  for (std::unique_ptr<ComponentPoolBase> const &pool : pools) {
    if (pool) {
      pool->remove(entity.index);
    }
  }
  allocator.release(entity);
}

} // namespace ecs
