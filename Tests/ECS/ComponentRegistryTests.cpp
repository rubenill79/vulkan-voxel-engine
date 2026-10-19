#include <cstdint>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/ComponentRegistry.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Registry.hpp"
#include "Support/EcsFixtures.hpp"

namespace {

using namespace ecsfixtures;
using ecs::ComponentInfo;
using ecs::ComponentRegistry;
using ecs::Entity;
using ecs::Registry;

// Two different structs that claim one stable name.
struct ClashA {
  std::int32_t a = 0;
};
ENGINE_TYPE(ClashA, "test.Clash", 1, ENGINE_FIELD(a))

struct ClashB {
  float b = 0;
};
ENGINE_TYPE(ClashB, "test.Clash", 1, ENGINE_FIELD(b))

std::vector<std::string> namesOf(ComponentRegistry const &components) {
  std::vector<std::string> names;
  for (ComponentInfo const *info : components.all()) {
    names.emplace_back(info->name);
  }
  return names;
}

} // namespace

TEST_CASE("components_are_found_by_their_stable_names") {
  World world;
  ComponentInfo const *health = world.components.find("test.Health");
  REQUIRE(health != nullptr);
  CHECK(health->name == "test.Health");
  CHECK(health->type == &serialization::typeOf<Health>());
  CHECK(world.components.find("test.Nope") == nullptr);
  CHECK(world.components.find("Health") == nullptr);
  CHECK(world.components.size() == 7);
}

TEST_CASE("a_component_is_also_found_by_its_c_plus_plus_type_and_only_if_it_was_added") {
  serialization::TypeRegistry types;
  ComponentRegistry components(types);
  CHECK(components.find<Health>() == nullptr);
  CHECK(components.add<Health>());
  ComponentInfo const *byType = components.find<Health>();
  REQUIRE(byType != nullptr);
  CHECK(byType == components.find("test.Health"));
  CHECK(components.find<Position>() == nullptr);
}

TEST_CASE("the_list_of_components_is_sorted_by_name_whatever_the_order_of_adding") {
  serialization::TypeRegistry first;
  ComponentRegistry forwards(first);
  forwards.add<Position>();
  forwards.add<Health>();
  forwards.add<Label>();
  serialization::TypeRegistry second;
  ComponentRegistry backwards(second);
  backwards.add<Label>();
  backwards.add<Health>();
  backwards.add<Position>();
  std::vector<std::string> const expected{"test.Health", "test.Label", "test.Position"};
  CHECK(namesOf(forwards) == expected);
  CHECK(namesOf(backwards) == expected);
}

TEST_CASE("adding_a_component_again_is_fine_and_keeps_one_entry") {
  serialization::TypeRegistry types;
  ComponentRegistry components(types);
  CHECK(components.add<Health>());
  ComponentInfo const *before = components.find("test.Health");
  CHECK(components.add<Health>());
  CHECK(components.size() == 1);
  CHECK(components.find("test.Health") == before);
}

TEST_CASE("a_name_used_by_two_component_types_is_refused") {
  serialization::TypeRegistry types;
  ComponentRegistry components(types);
  CHECK(components.add<ClashA>());
  CHECK_FALSE(components.add<ClashB>());
  CHECK(components.size() == 1);
  ComponentInfo const *kept = components.find("test.Clash");
  REQUIRE(kept != nullptr);
  CHECK(kept->type == &serialization::typeOf<ClashA>());
  CHECK(components.find<ClashB>() == nullptr);
}

TEST_CASE("adding_a_component_registers_its_type_with_the_type_registry") {
  serialization::TypeRegistry types;
  ComponentRegistry components(types);
  CHECK(types.find("test.Health") == nullptr);
  components.add<Health>();
  CHECK(types.find("test.Health") != nullptr);
  CHECK(&components.types() == &types);
}

TEST_CASE("a_component_made_by_name_has_the_structs_defaults_and_is_the_one_the_typed_registry_sees") {
  World world;
  Entity const entity = world.registry.create();
  ComponentInfo const *info = world.components.find("test.Health");
  REQUIRE(info != nullptr);
  void *made = info->add(world.registry, entity);
  REQUIRE(made != nullptr);
  REQUIRE(world.registry.has<Health>(entity));
  CHECK(made == &world.registry.get<Health>(entity));
  CHECK(world.registry.get<Health>(entity).hp == 10);
  CHECK(world.registry.get<Health>(entity).maxHp == 10);
}

TEST_CASE("a_component_made_by_name_is_filled_through_the_descriptor") {
  World world;
  Entity const entity = world.registry.create();
  ComponentInfo const *info = world.components.find("test.Position");
  void *made = info->add(world.registry, entity);
  auto const document = serialization::parseJson(R"({"x": 3.5, "y": -2})");
  REQUIRE(document.has_value());
  CHECK(serialization::readObject(*info->type, made, *document).ok());
  CHECK(world.registry.get<Position>(entity).x == 3.5f);
  CHECK(world.registry.get<Position>(entity).y == -2.0f);
}

TEST_CASE("find_reaches_the_component_and_is_null_for_an_entity_without_one_or_a_dead_one") {
  World world;
  Entity const with = world.registry.create();
  Entity const without = world.registry.create();
  Entity const gone = world.registry.create();
  world.registry.add<Health>(with);
  world.registry.add<Health>(gone);
  world.registry.destroy(gone);
  ComponentInfo const *info = world.components.find("test.Health");
  CHECK(info->find(world.registry, with) == &world.registry.get<Health>(with));
  CHECK(info->find(world.registry, without) == nullptr);
  CHECK(info->find(world.registry, gone) == nullptr);
  CHECK(info->find(world.registry, Entity{}) == nullptr);
  Registry const &constant = world.registry;
  CHECK(info->findConst(constant, with) == &constant.get<Health>(with));
  CHECK(info->findConst(constant, without) == nullptr);
  CHECK(info->findConst(constant, gone) == nullptr);
}

TEST_CASE("remove_by_name_takes_the_component_off_and_says_whether_there_was_one") {
  World world;
  Entity const entity = world.registry.create();
  Entity const other = world.registry.create();
  world.registry.add<Health>(entity);
  world.registry.add<Health>(other);
  ComponentInfo const *info = world.components.find("test.Health");
  CHECK(info->remove(world.registry, entity));
  CHECK_FALSE(world.registry.has<Health>(entity));
  CHECK(world.registry.has<Health>(other));
  CHECK_FALSE(info->remove(world.registry, entity));
  world.registry.destroy(other);
  CHECK_FALSE(info->remove(world.registry, other));
}

TEST_CASE("a_marker_component_with_no_members_is_registered_and_reached_by_name") {
  World world;
  Entity const entity = world.registry.create();
  ComponentInfo const *info = world.components.find("test.Selected");
  REQUIRE(info != nullptr);
  CHECK(info->type->structure().fields.empty());
  CHECK(info->add(world.registry, entity) != nullptr);
  CHECK(world.registry.has<Selected>(entity));
}
