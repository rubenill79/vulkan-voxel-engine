#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include "ECS/ComponentRegistry.hpp"
#include "ECS/Entity.hpp"
#include "ECS/KeptComponents.hpp"
#include "ECS/Registry.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Schema.hpp"
#include "Serialization/Value.hpp"

/**
 * @brief A set of entities and their components as a document, and back: Docs/adr/006-world-snapshots.md.
 *
 * @code
 * { "$version": 1,
 *   "entities": [ { "game.Health": {"$version": 1, "hp": 10}, "game.Target": {"$version": 1, "who": 1} },
 *                 { "game.Position": {"$version": 1, "x": 2.5, "y": 0.0} } ],
 *   "assets": ["Textures/stone.png"] }
 * @endcode
 *
 * An entity is an object of components by their registered names (sorted), each written as its described type is, so each
 * carries its own version and migrates by itself. **An entity's number in the document is its position in the array**,
 * and that is what an `Entity` field holds in the file (`null` for the null handle and for a handle whose entity is gone):
 * the handles of one run mean nothing in another, so loading makes new entities and remaps the numbers. `"assets"` lists
 * the virtual paths that any component's `assets::AssetRef` holds, sorted and without repeats, for tools that do not have
 * the component types; it is made on saving and not read on loading.
 *
 * The text is `serialization::writeJson` and `parseJson` of the `Value`, so a snapshot saved twice is the same text.
 */
namespace ecs {

/** @brief The version of the layout above, in the document's `"$version"`. */
inline constexpr std::uint32_t snapshotVersion = 1;

struct SaveOptions {
  /**
   * @brief The components of mods that are not installed, to be written back with their entities (`KeptComponents.hpp`);
   * none if null. The data of an entity that is not in the snapshot is not written, and where an entity has a live
   * component of the same name, the live one is written and the kept one is dropped, with a warning on the log.
   */
  KeptComponents const *kept = nullptr;
};

/**
 * @brief Every live entity of the registry, in slot order.
 *
 * Fails, with the path of the component that did it, on a component that cannot be written (a NaN, an enum value with no
 * name) and on an `Entity` field that holds a live entity that is not in the snapshot: the document would have lost it.
 */
std::expected<serialization::Value, serialization::Issue> saveSnapshot(Registry const &registry,
                                                                       ComponentRegistry const &components,
                                                                       SaveOptions const &options = {});

/**
 * @brief These entities, in this order (an entity's position is its number in the document). Each must be alive and
 * appear once, or the result is an error at `$.entities[i]`; the other failures are the first overload's.
 */
std::expected<serialization::Value, serialization::Issue> saveSnapshot(Registry const &registry,
                                                                       ComponentRegistry const &components,
                                                                       std::span<Entity const> entities,
                                                                       SaveOptions const &options = {});

/** @brief What to do with a component name that is not registered. */
enum class UnknownComponents : std::uint8_t {
  Error, ///< The load fails (the default: a world that loses data silently is the worst case).
  Skip,  ///< A warning, and the component is left out (the data of a mod that is not installed).
};

struct LoadOptions {
  /** @brief What to do with an unregistered component name that is not a mod's (see `kept` for the mod's). */
  UnknownComponents unknownComponents = UnknownComponents::Error;
  /**
   * @brief Where to keep the components of mods that are not installed, if the program wants them kept: a component whose
   * name is a mod's (`isModNamespaced`: `somemod:Furnace`) and has no registered type is then neither an error nor skipped,
   * but its data is added here, for the entity made for it, to be written back by `saveSnapshot`. It is added only if the
   * whole load succeeds. A name that is not a mod's follows `unknownComponents`: a typo in an engine component's name is an
   * error, not a mod to keep.
   */
  KeptComponents *kept = nullptr;
  /** @brief How many issues to keep, the depth and the memory budget; `registry` and `references` are set by the load. */
  serialization::ReadOptions read;
};

struct LoadResult {
  /** @brief The live entity made for each number of the document, in order; empty if the load failed. */
  std::vector<Entity> entities;
  /** @brief The virtual paths the components' asset references hold, sorted, without repeats; empty if it failed. */
  std::vector<std::string> assets;
  /** @brief How many components this load added to `LoadOptions::kept`. */
  std::size_t kept = 0;
  /** @brief What was wrong, with paths like `$.entities[3]["game.Target"].who` and offsets in the text. */
  serialization::ReadReport report;

  /** @brief No errors; warnings (an unknown field, a skipped component) leave a loaded world. */
  bool ok() const noexcept { return report.ok(); }
};

/**
 * @brief Make the entities of a document in `registry` and give them their components.
 *
 * **All or nothing**: if the document has any error, the entities made so far are destroyed (the registry is as it was but
 * for the generations of the slots used, and `entities` is empty), and every error is in the report. It adds to the
 * registry and never clears it. Entities are made for the whole array first, so an `Entity` field may point forward.
 * Call it where adding components is allowed: not while a view is being walked.
 */
LoadResult loadSnapshot(Registry &registry, ComponentRegistry const &components, serialization::Value const &document,
                        LoadOptions const &options = {});

/**
 * @brief The JSON Schema (draft-07) of a snapshot document for the components that are registered: the object with its
 * `"entities"` array (each entity an object of components by their names, each checked against its type's schema) and the
 * `"assets"` list, for an editor to complete and check a world file as it is typed.
 *
 * It is `serialization::jsonSchema`'s (`Serialization/Schema.hpp`: what it allows beyond the reader, what it only
 * annotates) applied to the components, plus these: an entity may not have a key that is no registered component, with
 * two exceptions, a key starting with `$` (the format's own) and a name with a colon in it (`somemod:Furnace`, the
 * component of a mod that may not be installed, whose data is not checked); whether the load keeps such a component or
 * refuses it is the load's option and not something a schema can say.
 */
serialization::Value snapshotSchema(ComponentRegistry const &components);

} // namespace ecs
