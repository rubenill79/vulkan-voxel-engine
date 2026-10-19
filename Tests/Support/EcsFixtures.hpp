#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Assets/AssetRef.hpp"
#include "ECS/ComponentRegistry.hpp"
#include "ECS/Entity.hpp"
#include "ECS/EntityType.hpp"
#include "ECS/Registry.hpp"
#include "Serialization/Registry.hpp"
#include "Serialization/Type.hpp"

/** Components described for the snapshot tests: plain numbers, entity references in every container, asset references. */
namespace ecsfixtures {

struct Texture; // a label for AssetRef, never defined

struct Position {
  float x = 0;
  float y = 0;
};
ENGINE_TYPE(Position, "test.Position", 1, ENGINE_FIELD(x), ENGINE_FIELD(y))

struct Health {
  std::int32_t hp = 10;
  std::int32_t maxHp = 10;
};
ENGINE_TYPE(Health, "test.Health", 1, ENGINE_FIELD(hp), ENGINE_FIELD(maxHp))

/** A reference to one other entity. */
struct Target {
  ecs::Entity who;
};
ENGINE_TYPE(Target, "test.Target", 1, ENGINE_FIELD(who))

/** References inside containers: a sequence and an optional. */
struct Chain {
  std::vector<ecs::Entity> links;
  std::optional<ecs::Entity> backup;
};
ENGINE_TYPE(Chain, "test.Chain", 1, ENGINE_FIELD(links), ENGINE_FIELD(backup))

struct Sprite {
  assets::AssetRef<Texture> texture;
  std::vector<assets::AssetRef<Texture>> extras;
  float scale = 1;
};
ENGINE_TYPE(Sprite, "test.Sprite", 1, ENGINE_FIELD(texture), ENGINE_FIELD(extras), ENGINE_FIELD(scale))

/** A marker: no members. */
struct Selected {};
ENGINE_TYPE(Selected, "test.Selected", 1)

struct Label {
  std::string text;
};
ENGINE_TYPE(Label, "test.Label", 1, ENGINE_FIELD(text))

/** A registry of components with every fixture type registered, as an application would make it. */
struct World {
  serialization::TypeRegistry types;
  ecs::ComponentRegistry components{types};
  ecs::Registry registry;

  World() {
    components.add<Position>();
    components.add<Health>();
    components.add<Target>();
    components.add<Chain>();
    components.add<Sprite>();
    components.add<Selected>();
    components.add<Label>();
  }
};

} // namespace ecsfixtures
