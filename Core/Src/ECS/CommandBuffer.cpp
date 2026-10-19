#include "ECS/CommandBuffer.hpp"

namespace ecs {

CommandBuffer::Result CommandBuffer::apply(Registry &registry) {
  // Taken out first, so that the buffer is empty whatever happens while the commands run.
  std::vector<Command> commands = std::move(commands_);
  commands_.clear();
  Result result;
  for (Command &command : commands) {
    if (!registry.isAlive(command.entity)) {
      ++result.skipped;
      continue;
    }
    ++result.applied;
    if (command.destroy) {
      registry.destroy(command.entity);
    } else if (command.remove != nullptr) {
      command.remove(registry, command.entity);
    } else {
      command.payload->apply(registry, command.entity);
    }
  }
  return result;
}

} // namespace ecs
