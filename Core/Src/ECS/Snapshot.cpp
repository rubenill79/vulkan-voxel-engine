#include "ECS/Snapshot.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"
#include "Serialization/Reference.hpp"

namespace ecs {

namespace {

using serialization::Issue;
using serialization::Severity;
using serialization::Value;

logging::Channel const channel{"ecs.snapshot"};

/** @brief `$.entities[3]["game.Health"]`: where a component of an entity is in the document. */
std::string componentPath(std::size_t entity, std::string_view component) {
  std::string path = "$";
  serialization::appendPathKey(path, "entities");
  serialization::appendPathIndex(path, entity);
  serialization::appendPathKey(path, component);
  return path;
}

std::string entityPath(std::size_t entity) {
  std::string path = "$";
  serialization::appendPathKey(path, "entities");
  serialization::appendPathIndex(path, entity);
  return path;
}

/** @brief A path from walking one component alone (`$.who`) put under the component's place (`$.entities[3][...].who`). */
std::string joinPath(std::string const &prefix, std::string const &inner) {
  return inner.size() > 1 ? prefix + inner.substr(1) : prefix;
}

std::size_t offsetOf(Value const &value) noexcept {
  return value.offset() != Value::noOffset ? value.offset() : Issue::noOffset;
}

// ---- Saving -----------------------------------------------------------------------------------------------------------

/** @brief Numbers the entities of a snapshot being saved and collects the asset paths. */
class SaveReferences final : public serialization::ReferenceContext {
public:
  explicit SaveReferences(Registry const &registry) : registry_(registry) {}

  void assign(Entity entity, std::size_t number) { numbers_.emplace(entity, number); }
  std::optional<std::size_t> numberOf(Entity entity) const {
    auto const found = numbers_.find(entity);
    return found == numbers_.end() ? std::nullopt : std::optional<std::size_t>(found->second);
  }
  std::set<std::string> const &assets() const noexcept { return assets_; }

  std::expected<std::optional<std::uint64_t>, std::string> writeEntity(std::uint64_t handle) override {
    Entity const entity = std::bit_cast<Entity>(handle);
    if (std::optional<std::size_t> const number = numberOf(entity)) {
      return std::optional<std::uint64_t>(*number);
    }
    if (!registry_.isAlive(entity)) {
      return std::optional<std::uint64_t>(); // its entity is gone: it already refers to nothing, so null
    }
    return std::unexpected(std::format("refers to the entity {{index {}, generation {}}}, which is alive but is not in "
                                       "the snapshot",
                                       entity.index, entity.generation));
  }

  std::expected<std::uint64_t, std::string> readEntity(std::uint64_t) override {
    return std::unexpected(std::string("a snapshot that is being saved does not read entities"));
  }

  void noteAsset(std::string const &path) override { assets_.insert(path); }

private:
  Registry const &registry_;
  std::unordered_map<Entity, std::size_t> numbers_;
  std::set<std::string> assets_;
};

/**
 * @brief An entity's components with the kept ones put among them, still sorted by name. A kept component whose name the
 * entity has live is left out (counted in `dropped`); one for an entity at another position than it was read at is written
 * but counted in `moved`.
 */
Value::Object withKept(Value::Object &&written, std::span<KeptComponent const> kept, std::size_t position,
                       std::size_t &dropped, std::size_t &moved) {
  struct Entry {
    std::string_view name;
    Value const *data;
  };
  std::vector<Entry> all;
  all.reserve(written.size() + kept.size());
  for (std::size_t m = 0; m < written.size(); ++m) {
    all.push_back({written.key(m), &written.value(m)});
  }
  for (KeptComponent const &component : kept) {
    if (written.find(component.name) != nullptr) {
      ++dropped;
      continue;
    }
    if (component.number != position) {
      ++moved;
    }
    all.push_back({component.name, &component.data});
  }
  std::ranges::sort(all, [](Entry const &a, Entry const &b) { return a.name < b.name; });
  Value::Object merged;
  for (Entry const &entry : all) {
    merged.add(std::string(entry.name), *entry.data);
  }
  return merged;
}

// ---- Loading ----------------------------------------------------------------------------------------------------------

/** @brief Resolves the numbers of the document being loaded to the entities made for them, and collects asset paths. */
class LoadReferences final : public serialization::ReferenceContext {
public:
  explicit LoadReferences(std::vector<Entity> const &entities) : entities_(entities) {}

  std::set<std::string> const &assets() const noexcept { return assets_; }

  std::expected<std::optional<std::uint64_t>, std::string> writeEntity(std::uint64_t) override {
    return std::unexpected(std::string("a snapshot that is being loaded does not write entities"));
  }

  std::expected<std::uint64_t, std::string> readEntity(std::uint64_t number) override {
    if (number >= entities_.size()) {
      return std::unexpected(std::format("there is no entity {} in this snapshot, which has {}", number,
                                         entities_.size()));
    }
    return std::bit_cast<std::uint64_t>(entities_[static_cast<std::size_t>(number)]);
  }

  void noteAsset(std::string const &path) override { assets_.insert(path); }

private:
  std::vector<Entity> const &entities_;
  std::set<std::string> assets_;
};

/** @brief The report of a load, with room for the issues that the load itself finds and for those of each component. */
class Collector {
public:
  explicit Collector(serialization::ReadReport &report, std::size_t maxIssues) : report_(report), maxIssues_(maxIssues) {}

  void note(Severity severity, std::string path, std::size_t offset, std::string message) {
    (severity == Severity::Error ? report_.errors : report_.warnings) += 1;
    if (report_.issues.size() < maxIssues_) {
      Issue issue;
      issue.severity = severity;
      issue.path = std::move(path);
      issue.offset = offset;
      issue.message = std::move(message);
      report_.issues.push_back(std::move(issue));
    }
  }

  /** @brief Take in what reading one component found, its paths put under `prefix`. */
  void merge(serialization::ReadReport &&inner, std::string const &prefix) {
    report_.errors += inner.errors;
    report_.warnings += inner.warnings;
    for (Issue &issue : inner.issues) {
      if (report_.issues.size() >= maxIssues_) {
        break;
      }
      issue.path = joinPath(prefix, issue.path);
      report_.issues.push_back(std::move(issue));
    }
  }

private:
  serialization::ReadReport &report_;
  std::size_t maxIssues_;
};

} // namespace

std::expected<Value, Issue> saveSnapshot(Registry const &registry, ComponentRegistry const &components,
                                         SaveOptions const &options) {
  std::vector<Entity> const entities = registry.entities();
  return saveSnapshot(registry, components, entities, options);
}

std::expected<Value, Issue> saveSnapshot(Registry const &registry, ComponentRegistry const &components,
                                         std::span<Entity const> entities, SaveOptions const &saveOptions) {
  ENGINE_ZONE("snapshot.save");
  SaveReferences references(registry);
  for (std::size_t i = 0; i < entities.size(); ++i) {
    Issue issue;
    issue.path = entityPath(i);
    if (!registry.isAlive(entities[i])) {
      issue.message = "this is not a live entity";
      return std::unexpected(std::move(issue));
    }
    if (std::optional<std::size_t> const first = references.numberOf(entities[i])) {
      issue.message = std::format("this entity is in the list twice (also at {})", *first);
      return std::unexpected(std::move(issue));
    }
    references.assign(entities[i], i);
  }

  std::vector<ComponentInfo const *> const types = components.all();
  serialization::WriteOptions options;
  options.references = &references;
  Value::Array list;
  list.reserve(entities.size());
  std::size_t droppedKept = 0;
  std::size_t movedKept = 0;
  for (std::size_t i = 0; i < entities.size(); ++i) {
    Value::Object members;
    for (ComponentInfo const *type : types) {
      void const *component = type->findConst(registry, entities[i]);
      if (component == nullptr) {
        continue;
      }
      std::expected<Value, Issue> written = serialization::writeObject(*type->type, component, options);
      if (!written) {
        Issue issue = std::move(written.error());
        issue.path = joinPath(componentPath(i, type->name), issue.path);
        return std::unexpected(std::move(issue));
      }
      members.add(std::string(type->name), std::move(*written));
    }
    if (saveOptions.kept != nullptr) {
      std::span<KeptComponent const> const kept = saveOptions.kept->of(entities[i]);
      if (!kept.empty()) {
        members = withKept(std::move(members), kept, i, droppedKept, movedKept);
      }
    }
    list.push_back(Value::object(std::move(members)));
  }
  if (droppedKept > 0) {
    logging::warning(channel, "{} kept component(s) were left out of the snapshot: their entity has a live component of "
                              "the same name, which is written instead",
                     droppedKept);
  }
  if (movedKept > 0) {
    logging::warning(channel, "{} kept component(s) belong to entities that are not at the position they had in the "
                              "document they were read from: an entity number inside their data now stands for another "
                              "entity",
                     movedKept);
  }

  Value::Object root;
  root.add(std::string(serialization::versionKey), Value::integer(snapshotVersion));
  root.add("entities", Value::array(std::move(list)));
  if (!references.assets().empty()) {
    Value::Array paths;
    for (std::string const &path : references.assets()) {
      paths.push_back(Value::string(path));
    }
    root.add("assets", Value::array(std::move(paths)));
  }
  return Value::object(std::move(root));
}

LoadResult loadSnapshot(Registry &registry, ComponentRegistry const &components, Value const &document,
                        LoadOptions const &options) {
  ENGINE_ZONE("snapshot.load");
  LoadResult result;
  Collector problems(result.report, options.read.maxIssues);
  std::string const root = "$";

  Value::Object const *members = document.asObject();
  if (members == nullptr) {
    problems.note(Severity::Error, root, offsetOf(document), "a snapshot is an object with an \"entities\" array");
    return result;
  }
  if (Value const *version = document.find(serialization::versionKey)) {
    std::optional<std::uint64_t> const found = version->asUInt64();
    std::string path = root;
    serialization::appendPathKey(path, serialization::versionKey);
    if (!found || *found == 0) {
      problems.note(Severity::Error, path, offsetOf(*version), "the version must be a whole number from 1");
      return result;
    }
    if (*found > snapshotVersion) {
      problems.note(Severity::Error, path, offsetOf(*version),
                    std::format("the snapshot is version {}, newer than the {} this build reads", *found,
                                snapshotVersion));
      return result;
    }
  }
  for (std::size_t m = 0; m < members->size(); ++m) {
    std::string const &key = members->key(m);
    if (key != "entities" && key != "assets" && (key.empty() || key[0] != '$')) {
      std::string path = root;
      serialization::appendPathKey(path, key);
      problems.note(Severity::Warning, std::move(path), offsetOf(members->value(m)),
                    std::format("a snapshot has no \"{}\" (ignored)", key.substr(0, 40)));
    }
  }

  Value const *entityList = document.find("entities");
  if (entityList == nullptr || !entityList->isArray()) {
    std::string path = root;
    serialization::appendPathKey(path, "entities");
    problems.note(Severity::Error, std::move(path), offsetOf(entityList != nullptr ? *entityList : document),
                  entityList == nullptr ? "a snapshot needs an \"entities\" array"
                                        : "the entities of a snapshot are an array");
    return result;
  }

  // Every entity first, so that a reference may point forward; the components come after.
  Value::Array const &list = *entityList->asArray();
  std::vector<Entity> made;
  made.reserve(list.size());
  for (std::size_t i = 0; i < list.size(); ++i) {
    made.push_back(registry.create());
  }

  struct PendingKept {
    Entity entity;
    KeptComponent component;
  };
  std::vector<PendingKept> pendingKept;

  LoadReferences references(made);
  serialization::ReadOptions read = options.read;
  read.registry = &components.types();
  read.references = &references;
  for (std::size_t i = 0; i < list.size(); ++i) {
    Value::Object const *componentsOf = list[i].asObject();
    if (componentsOf == nullptr) {
      problems.note(Severity::Error, entityPath(i), offsetOf(list[i]),
                    "an entity is an object of components by name");
      continue;
    }
    for (std::size_t c = 0; c < componentsOf->size(); ++c) {
      std::string const &name = componentsOf->key(c);
      if (!name.empty() && name[0] == '$') {
        continue; // the format's own
      }
      Value const &data = componentsOf->value(c);
      std::string const path = componentPath(i, name);
      ComponentInfo const *type = components.find(name);
      if (type == nullptr) {
        if (options.kept != nullptr && isModNamespaced(name)) {
          pendingKept.push_back({made[i], KeptComponent{name, data, i}});
          continue;
        }
        bool const skip = options.unknownComponents == UnknownComponents::Skip;
        problems.note(skip ? Severity::Warning : Severity::Error, path, offsetOf(data),
                      std::format("no component named \"{}\" is registered{}", name.substr(0, 40),
                                  skip ? " (skipped)" : ""));
        continue;
      }
      if (type->find(registry, made[i]) != nullptr) {
        problems.note(Severity::Error, path, offsetOf(data), "this entity has the component twice");
        continue;
      }
      void *component = type->add(registry, made[i]);
      problems.merge(serialization::readObject(*type->type, component, data, read), path);
    }
  }

  if (!result.report.ok()) {
    for (std::size_t i = made.size(); i-- > 0;) { // last first, so the next entity made takes the first slot again
      registry.destroy(made[i]);
    }
    return result;
  }
  result.entities = std::move(made);
  result.assets.assign(references.assets().begin(), references.assets().end());
  if (!pendingKept.empty()) {
    std::set<std::string> mods;
    for (PendingKept &pending : pendingKept) {
      mods.insert(pending.component.name.substr(0, pending.component.name.find(':')));
      options.kept->add(pending.entity, std::move(pending.component));
    }
    result.kept = pendingKept.size();
    std::string names;
    for (std::string const &mod : mods) {
      names += names.empty() ? mod : ", " + mod;
    }
    logging::info(channel, "kept {} component(s) of mods that are not installed ({}); a save writes them back",
                  result.kept, names);
  }
  return result;
}

Value snapshotSchema(ComponentRegistry const &components) {
  serialization::SchemaBuilder builder;
  Value::Object byName;
  for (ComponentInfo const *type : components.all()) {
    byName.add(std::string(type->name), builder.schemaOf(*type->type));
  }
  // Keys that need no schema: the format's own (`$comment`), and the components of mods (`somemod:Furnace`), which may be
  // there without the mod being installed.
  Value::Object patterns;
  patterns.add("^\\$", Value::object());
  patterns.add("^[A-Za-z][A-Za-z0-9_.-]*:[A-Za-z0-9_.:-]+$", Value::object()); // what isModNamespaced accepts
  Value::Object entity;
  entity.add("type", Value::string("object"));
  entity.add("properties", Value::object(std::move(byName)));
  entity.add("patternProperties", Value::object(std::move(patterns)));
  entity.add("additionalProperties", Value::boolean(false));

  Value::Object version;
  version.add("type", Value::string("integer"));
  version.add("minimum", Value::integer(1));
  version.add("maximum", Value::unsignedInteger(snapshotVersion));
  Value::Object entities;
  entities.add("type", Value::string("array"));
  entities.add("items", Value::object(std::move(entity)));
  Value::Object assets;
  assets.add("type", Value::string("array"));
  Value::Object path;
  path.add("type", Value::string("string"));
  assets.add("items", Value::object(std::move(path)));
  Value::Object properties;
  properties.add(std::string(serialization::versionKey), Value::object(std::move(version)));
  properties.add("entities", Value::object(std::move(entities)));
  properties.add("assets", Value::object(std::move(assets)));

  Value::Array required;
  required.push_back(Value::string("entities"));
  Value::Object root;
  root.add("type", Value::string("object"));
  root.add("properties", Value::object(std::move(properties)));
  root.add("required", Value::array(std::move(required)));
  return builder.finish(Value::object(std::move(root)), "ecs snapshot");
}

} // namespace ecs
