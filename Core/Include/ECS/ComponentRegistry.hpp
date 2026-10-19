#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "ECS/Entity.hpp"
#include "ECS/EntityType.hpp"
#include "ECS/Registry.hpp"
#include "Serialization/Registry.hpp"
#include "Serialization/Type.hpp"

namespace ecs {

/**
 * @brief One registered component type, as code that does not know the C++ type uses it: a name, a descriptor, and the
 * operations of the ECS on it, made while the type was still known.
 *
 * `find`, `add` and `remove` take a `Registry` and an entity and act on the pool of this type, so the caller needs
 * no `T`: a pointer to the component comes back, to be read or written through `type` with `serialization::readObject`
 * and `writeObject`. The same rules as the templates they wrap: `add` needs a live entity that has none of this type
 * (debug builds assert), and a pointer is valid until a component of this type is added or removed.
 */
struct ComponentInfo {
  /** @brief The stable name (`game.Health`): the descriptor's own, which is what files and mods use. */
  std::string_view name;
  serialization::TypeDesc const *type = nullptr;
  /** @brief The entity's component, or null if the entity is dead or has none. */
  void *(*find)(Registry &registry, Entity entity) noexcept = nullptr;
  void const *(*findConst)(Registry const &registry, Entity entity) noexcept = nullptr;
  /** @brief Attach a default-made component (the struct's default member initialisers) and return it to be filled. */
  void *(*add)(Registry &registry, Entity entity) = nullptr;
  /** @brief Take the component off; false if the entity was dead or had none. */
  bool (*remove)(Registry &registry, Entity entity) = nullptr;
};

namespace detail {

template <class T> ComponentInfo makeComponentInfo() {
  ComponentInfo info;
  info.type = &serialization::typeOf<T>();
  info.find = [](Registry &registry, Entity entity) noexcept -> void * { return registry.tryGet<T>(entity); };
  info.findConst = [](Registry const &registry, Entity entity) noexcept -> void const * {
    return registry.tryGet<T>(entity);
  };
  info.add = [](Registry &registry, Entity entity) -> void * { return &registry.add<T>(entity); };
  info.remove = [](Registry &registry, Entity entity) { return registry.remove<T>(entity); };
  return info;
}

} // namespace detail

/**
 * @brief The component types of a program by their stable names: Docs/adr/006-world-snapshots.md.
 *
 * Made by the application next to the `serialization::TypeRegistry` it is given (no global); a layer adds its own
 * components with `add<T>()` at start-up, and a snapshot (`Snapshot.hpp`), the editor's inspector and mod data then find
 * a component by the name written in a file. Adding is for start-up: once nothing is added any more, reads from several
 * threads are fine. It does not own components, only knows how to reach them in any `Registry`.
 */
class ComponentRegistry {
public:
  /** @brief `types` must outlive this: the component types are added to it, and reading finds migrations in it. */
  explicit ComponentRegistry(serialization::TypeRegistry &types) noexcept : types_(&types) {}

  /**
   * @brief Register `T`, a described struct (`ENGINE_TYPE`) that is default constructible, under its stable name.
   *
   * It is added to the `TypeRegistry` too, with every struct and enum reachable from it, all or nothing: a name used by two
   * types or a bad field is logged on the channel `serialization` and refused (false). Adding a type again is fine.
   */
  template <class T> bool add() {
    static_assert(serialization::typeOf<T>().kind == serialization::Kind::Struct,
                  "a component is a struct described with ENGINE_TYPE");
    static_assert(std::is_default_constructible_v<T>,
                  "a component is made by name as a default one and then filled, so it must be default constructible");
    return add(detail::makeComponentInfo<T>());
  }

  /** @brief The component with this name, or null. The pointer stays valid as long as this registry lives. */
  ComponentInfo const *find(std::string_view name) const noexcept;

  /** @brief The registration of `T`, or null if it was not added. */
  template <class T> ComponentInfo const *find() const noexcept {
    ComponentInfo const *found = find(serialization::typeOf<T>().structure().name);
    return found != nullptr && found->type == &serialization::typeOf<T>() ? found : nullptr;
  }

  /** @brief Every component, sorted by name (the order does not depend on the order of adding). */
  std::vector<ComponentInfo const *> all() const;

  std::size_t size() const noexcept { return components_.size(); }

  serialization::TypeRegistry const &types() const noexcept { return *types_; }

private:
  bool add(ComponentInfo info);

  serialization::TypeRegistry *types_;
  std::map<std::string, ComponentInfo, std::less<>> components_;
};

} // namespace ecs
