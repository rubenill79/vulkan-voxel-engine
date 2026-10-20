#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ECS/Entity.hpp"
#include "ECS/Registry.hpp"
#include "Serialization/Value.hpp"

namespace ecs {

/**
 * @brief Whether a component name is a mod's: `somemod:Furnace`, a prefix, a colon and a name, in the characters that stable
 * names are made of (Docs/adr/003-reflection-and-serialization.md). The engine's own are `engine.Name` and have no colon.
 */
bool isModNamespaced(std::string_view name) noexcept;

/** @brief One component of an entity that this program has no type for, as the document it came from had it. */
struct KeptComponent {
  std::string name;
  /** @brief What the document said, untouched: the program cannot read it, so it cannot have changed it. */
  serialization::Value data;
  /** @brief The entity's number in the document it was read from (its position in the array). */
  std::size_t number = 0;
};

/**
 * @brief The components of mods that are not installed, kept so that a save writes them back: Docs/adr/003, question 2.
 *
 * A player who plays a world without a mod that put components on its entities would lose them for good the moment the
 * world was saved. So `loadSnapshot` can keep a mod-namespaced component it has no type for (`LoadOptions::kept`), and
 * `saveSnapshot` writes the kept ones back with the entity (`SaveOptions::kept`): enable the mod again and nothing is
 * lost. It is a table of the program's own, beside the registry and not a component, so that nothing in the ECS knows about
 * it and an entity without kept data costs nothing; it is keyed by the entity's handle, so the data of an entity that was
 * destroyed is never written for a new one in its slot (`prune` forgets it).
 *
 * **The limit:** the data is opaque, so the program cannot tell which numbers in it are entities. A document numbers its
 * entities by position, and a number inside kept data means the entity at that position *in the document it was read from*;
 * if the world is saved with its entities in other positions (one before it was destroyed) it means another entity now.
 * `saveSnapshot` says so on the log (the channel `ecs.snapshot`) when it writes the kept data of an entity that moved. A
 * mod that wants its components to survive being missing should not store entity references in them, or should store
 * its own stable ids. Asset paths inside kept data are not in the snapshot's `"assets"` list either.
 *
 * Not thread-safe.
 */
class KeptComponents {
public:
  /** @brief Keep a component for an entity; one with the same name that was kept for it is replaced. */
  void add(Entity entity, KeptComponent component);

  /** @brief What is kept for this entity, in the order it was added (none: an empty span). Valid until the next change. */
  std::span<KeptComponent const> of(Entity entity) const noexcept;

  /** @brief Forget everything kept for this entity; how many components that was. */
  std::size_t forget(Entity entity);

  /** @brief Forget what is kept for entities that are no longer alive; how many components that was. */
  std::size_t prune(Registry const &registry);

  /** @brief How many components are kept in all, and for how many entities. */
  std::size_t size() const noexcept { return count_; }
  std::size_t entityCount() const noexcept { return byEntity_.size(); }
  bool empty() const noexcept { return count_ == 0; }

  void clear() noexcept;

private:
  std::unordered_map<Entity, std::vector<KeptComponent>> byEntity_;
  std::size_t count_ = 0;
};

} // namespace ecs
