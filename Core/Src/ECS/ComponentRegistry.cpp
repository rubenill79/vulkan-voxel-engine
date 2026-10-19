#include "ECS/ComponentRegistry.hpp"

#include <utility>

namespace ecs {

bool ComponentRegistry::add(ComponentInfo info) {
  if (!types_->add(*info.type)) {
    return false;
  }
  info.name = info.type->structure().name;
  // The type registry refuses a second struct under a name, so a name that is here already is this same type.
  components_.emplace(std::string(info.name), info);
  return true;
}

ComponentInfo const *ComponentRegistry::find(std::string_view name) const noexcept {
  auto const found = components_.find(name);
  return found == components_.end() ? nullptr : &found->second;
}

std::vector<ComponentInfo const *> ComponentRegistry::all() const {
  std::vector<ComponentInfo const *> result;
  result.reserve(components_.size());
  for (auto const &entry : components_) { // a map: already in name order
    result.push_back(&entry.second);
  }
  return result;
}

} // namespace ecs
