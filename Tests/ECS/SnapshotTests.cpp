#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/Snapshot.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Serialization/Json.hpp"
#include "Support/EcsFixtures.hpp"

namespace {

using namespace ecsfixtures;
using ecs::Entity;
using ecs::LoadOptions;
using ecs::LoadResult;
using ecs::UnknownComponents;
using serialization::Issue;
using serialization::Severity;
using serialization::Value;

// Version 2 of its data renamed "def" to "defense"; the migration is added by the test that needs it.
struct Armor {
  std::int32_t defense = 0;
};
ENGINE_TYPE(Armor, "test.Armor", 2, ENGINE_FIELD(defense))

Value saved(World &world) {
  auto snapshot = ecs::saveSnapshot(world.registry, world.components);
  REQUIRE(snapshot.has_value());
  return std::move(*snapshot);
}

std::string compact(Value const &value) {
  serialization::JsonStyle style;
  style.pretty = false;
  auto text = serialization::writeJson(value, style);
  REQUIRE(text.has_value());
  return std::move(*text);
}

Value parsed(std::string_view text) {
  auto value = serialization::parseJson(text);
  REQUIRE(value.has_value());
  return std::move(*value);
}

/**
 * Three entities with every kind of component:
 *   0: Health 7/10, Position (2.5, -1), Target -> 1
 *   1: Label "rock", Sprite (stone.png, extras a.png, scale 0.5), Selected
 *   2: Chain {0, 1, 2}, backup 1
 */
std::array<Entity, 3> fill(World &world) {
  ecs::Registry &registry = world.registry;
  std::array<Entity, 3> e{registry.create(), registry.create(), registry.create()};
  registry.add<Position>(e[0], Position{2.5f, -1.0f});
  registry.add<Health>(e[0], Health{7, 10});
  registry.add<Target>(e[0], Target{e[1]});
  registry.add<Sprite>(e[1], Sprite{{"Textures/stone.png"}, {{"Textures/a.png"}}, 0.5f});
  registry.add<Label>(e[1], Label{"rock"});
  registry.add<Selected>(e[1]);
  registry.add<Chain>(e[2], Chain{{e[0], e[1], e[2]}, e[1]});
  return e;
}

LoadResult load(World &world, std::string_view text, LoadOptions const &options = {}) {
  return ecs::loadSnapshot(world.registry, world.components, parsed(text), options);
}

std::string firstIssue(LoadResult const &result, std::string_view text = {}) {
  REQUIRE_FALSE(result.report.issues.empty());
  return serialization::format(result.report.issues.front(), "world.json", text);
}

} // namespace

// ---- Saving ----------------------------------------------------------------------------------------------------------

TEST_CASE("an_empty_world_saves_as_a_versioned_empty_entity_list") {
  World world;
  Value const document = saved(world);
  CHECK(document == parsed(R"({"$version": 1, "entities": []})"));
}

TEST_CASE("a_snapshot_has_the_documented_layout") {
  World world;
  fill(world);
  Value const expected = parsed(R"({
    "$version": 1,
    "entities": [
      {"test.Health": {"$version": 1, "hp": 7, "maxHp": 10},
       "test.Position": {"$version": 1, "x": 2.5, "y": -1.0},
       "test.Target": {"$version": 1, "who": 1}},
      {"test.Label": {"$version": 1, "text": "rock"},
       "test.Selected": {"$version": 1},
       "test.Sprite": {"$version": 1, "texture": "Textures/stone.png", "extras": ["Textures/a.png"], "scale": 0.5}},
      {"test.Chain": {"$version": 1, "links": [0, 1, 2], "backup": 1}}
    ],
    "assets": ["Textures/a.png", "Textures/stone.png"]
  })");
  CHECK(saved(world) == expected);
}

TEST_CASE("components_are_written_sorted_by_name_not_in_the_order_they_were_added") {
  World world;
  Entity const entity = world.registry.create();
  world.registry.add<Target>(entity);
  world.registry.add<Position>(entity);
  world.registry.add<Health>(entity);
  Value const document = saved(world);
  Value::Object const &components = *document.find("entities")->asArray()->front().asObject();
  REQUIRE(components.size() == 3);
  CHECK(components.key(0) == "test.Health");
  CHECK(components.key(1) == "test.Position");
  CHECK(components.key(2) == "test.Target");
}

TEST_CASE("an_entity_with_no_components_is_an_empty_object_and_keeps_its_number") {
  World world;
  Entity const bare = world.registry.create();
  Entity const other = world.registry.create();
  world.registry.add<Target>(other, Target{bare});
  Value const document = saved(world);
  CHECK(document == parsed(R"({"$version": 1, "entities": [{}, {"test.Target": {"$version": 1, "who": 0}}]})"));
}

TEST_CASE("every_live_entity_is_saved_in_slot_order_and_a_destroyed_one_leaves_no_gap_in_the_numbers") {
  World world;
  Entity const a = world.registry.create();
  Entity const b = world.registry.create();
  Entity const c = world.registry.create();
  world.registry.add<Label>(a, Label{"a"});
  world.registry.add<Label>(b, Label{"b"});
  world.registry.add<Label>(c, Label{"c"});
  world.registry.add<Target>(c, Target{a});
  world.registry.destroy(b);
  CHECK(saved(world) == parsed(R"({"$version": 1, "entities": [
    {"test.Label": {"$version": 1, "text": "a"}},
    {"test.Label": {"$version": 1, "text": "c"}, "test.Target": {"$version": 1, "who": 0}}]})"));
}

TEST_CASE("a_chosen_list_of_entities_is_saved_in_the_order_given") {
  World world;
  auto const e = fill(world);
  world.registry.remove<Target>(e[0]);
  std::array<Entity, 2> const chosen{e[1], e[0]};
  auto snapshot = ecs::saveSnapshot(world.registry, world.components, chosen);
  REQUIRE(snapshot.has_value());
  Value::Array const &list = *snapshot->find("entities")->asArray();
  REQUIRE(list.size() == 2);
  CHECK(list[0].find("test.Label") != nullptr);
  CHECK(list[1].find("test.Health") != nullptr);
}

TEST_CASE("a_reference_to_a_destroyed_entity_is_saved_as_null") {
  World world;
  Entity const holder = world.registry.create();
  Entity const target = world.registry.create();
  world.registry.add<Target>(holder, Target{target});
  world.registry.add<Chain>(holder, Chain{{target, holder}, target});
  world.registry.destroy(target);
  Value const document = saved(world);
  CHECK(document == parsed(R"({"$version": 1, "entities": [{
    "test.Chain": {"$version": 1, "links": [null, 0], "backup": null},
    "test.Target": {"$version": 1, "who": null}}]})"));
}

TEST_CASE("a_reference_to_a_slot_reused_by_a_newer_entity_is_saved_as_null_not_as_the_newcomer") {
  World world;
  Entity const holder = world.registry.create();
  Entity const old = world.registry.create();
  world.registry.add<Target>(holder, Target{old});
  world.registry.destroy(old);
  Entity const newcomer = world.registry.create();
  REQUIRE(newcomer.index == old.index);
  world.registry.add<Label>(newcomer, Label{"new"});
  Value const document = saved(world);
  Value::Array const &list = *document.find("entities")->asArray();
  REQUIRE(list.size() == 2);
  CHECK(*list[0].find("test.Target")->find("who") == Value());
}

TEST_CASE("a_reference_to_a_live_entity_outside_the_snapshot_is_an_error_naming_where") {
  World world;
  auto const e = fill(world);
  std::array<Entity, 1> const only{e[0]}; // its Target refers to e[1]
  auto snapshot = ecs::saveSnapshot(world.registry, world.components, only);
  REQUIRE_FALSE(snapshot.has_value());
  CHECK(snapshot.error().severity == Severity::Error);
  CHECK(snapshot.error().path == R"($.entities[0]["test.Target"].who)");
  CHECK(snapshot.error().message.find("not in the snapshot") != std::string::npos);
}

TEST_CASE("a_dead_entity_in_the_list_is_an_error_at_its_position") {
  World world;
  Entity const live = world.registry.create();
  Entity const dead = world.registry.create();
  world.registry.destroy(dead);
  std::array<Entity, 2> const list{live, dead};
  auto snapshot = ecs::saveSnapshot(world.registry, world.components, list);
  REQUIRE_FALSE(snapshot.has_value());
  CHECK(snapshot.error().path == "$.entities[1]");
  std::array<Entity, 1> const nulls{Entity{}};
  CHECK_FALSE(ecs::saveSnapshot(world.registry, world.components, nulls).has_value());
}

TEST_CASE("an_entity_listed_twice_is_an_error_naming_the_first_place") {
  World world;
  Entity const a = world.registry.create();
  Entity const b = world.registry.create();
  std::array<Entity, 3> const list{a, b, a};
  auto snapshot = ecs::saveSnapshot(world.registry, world.components, list);
  REQUIRE_FALSE(snapshot.has_value());
  CHECK(snapshot.error().path == "$.entities[2]");
  CHECK(snapshot.error().message.find("also at 0") != std::string::npos);
}

TEST_CASE("a_component_that_cannot_be_written_is_an_error_with_the_whole_path") {
  World world;
  Entity const filler = world.registry.create();
  Entity const entity = world.registry.create();
  static_cast<void>(filler);
  world.registry.add<Position>(entity, Position{std::numeric_limits<float>::quiet_NaN(), 0.0f});
  auto snapshot = ecs::saveSnapshot(world.registry, world.components);
  REQUIRE_FALSE(snapshot.has_value());
  CHECK(snapshot.error().path == R"($.entities[1]["test.Position"].x)");
}

TEST_CASE("the_asset_paths_are_listed_sorted_without_repeats_and_an_empty_reference_is_null") {
  World world;
  Entity const a = world.registry.create();
  Entity const b = world.registry.create();
  world.registry.add<Sprite>(a, Sprite{{"b.png"}, {{"a.png"}, {"b.png"}, {}}, 1.0f});
  world.registry.add<Sprite>(b, Sprite{{}, {{"c.png"}}, 1.0f});
  Value const document = saved(world);
  CHECK(*document.find("assets") == parsed(R"(["a.png", "b.png", "c.png"])"));
  Value const &second = document.find("entities")->asArray()->at(1);
  CHECK(*second.find("test.Sprite")->find("texture") == Value());
  CHECK(*document.find("entities")->asArray()->at(0).find("test.Sprite")->find("extras") ==
        parsed(R"(["a.png", "b.png", null])"));
}

TEST_CASE("a_world_with_no_asset_references_has_no_assets_key") {
  World world;
  Entity const entity = world.registry.create();
  world.registry.add<Health>(entity);
  CHECK(saved(world).find("assets") == nullptr);
}

TEST_CASE("saving_twice_gives_the_same_text") {
  World world;
  fill(world);
  CHECK(compact(saved(world)) == compact(saved(world)));
}

// ---- Loading ---------------------------------------------------------------------------------------------------------

TEST_CASE("a_round_trip_gives_the_same_text_and_the_same_components") {
  World source;
  fill(source);
  std::string const text = compact(saved(source));

  World target;
  LoadResult const result = load(target, text);
  REQUIRE(result.ok());
  REQUIRE(result.entities.size() == 3);
  CHECK(compact(saved(target)) == text);

  ecs::Registry &r = target.registry;
  Entity const e0 = result.entities[0];
  Entity const e1 = result.entities[1];
  Entity const e2 = result.entities[2];
  CHECK(r.get<Health>(e0).hp == 7);
  CHECK(r.get<Health>(e0).maxHp == 10);
  CHECK(r.get<Position>(e0).x == 2.5f);
  CHECK(r.get<Position>(e0).y == -1.0f);
  CHECK(r.get<Target>(e0).who == e1);
  CHECK(r.get<Label>(e1).text == "rock");
  CHECK(r.get<Sprite>(e1).texture.path == "Textures/stone.png");
  REQUIRE(r.get<Sprite>(e1).extras.size() == 1);
  CHECK(r.get<Sprite>(e1).extras[0].path == "Textures/a.png");
  CHECK(r.get<Sprite>(e1).scale == 0.5f);
  CHECK(r.has<Selected>(e1));
  CHECK(r.get<Chain>(e2).links == std::vector<Entity>{e0, e1, e2});
  CHECK(r.get<Chain>(e2).backup == std::optional<Entity>(e1));
  CHECK_FALSE(r.has<Health>(e1));
  CHECK_FALSE(r.has<Target>(e2));
  CHECK(result.assets == std::vector<std::string>{"Textures/a.png", "Textures/stone.png"});
}

TEST_CASE("loading_makes_new_entities_and_remaps_references_whatever_slots_the_registry_has_free") {
  World source;
  fill(source);
  std::string const text = compact(saved(source));

  World target;
  // A registry with a history: slots in use, slots freed and reused under new generations.
  std::vector<Entity> before;
  for (int i = 0; i < 5; ++i) {
    before.push_back(target.registry.create());
  }
  target.registry.destroy(before[1]);
  target.registry.destroy(before[3]);
  LoadResult const result = load(target, text);
  REQUIRE(result.ok());
  REQUIRE(result.entities.size() == 3);
  CHECK(target.registry.aliveCount() == 3 + 3);
  CHECK(target.registry.get<Target>(result.entities[0]).who == result.entities[1]);
  CHECK(target.registry.get<Chain>(result.entities[2]).links[0] == result.entities[0]);
  for (Entity const entity : result.entities) {
    CHECK(target.registry.isAlive(entity));
  }
  // The entities that were there are untouched.
  CHECK(target.registry.isAlive(before[0]));
  CHECK(target.registry.isAlive(before[2]));
  CHECK(target.registry.isAlive(before[4]));
}

TEST_CASE("a_reference_may_point_forward_in_the_document") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"test.Target": {"$version": 1, "who": 1}}, {"test.Label": {"$version": 1, "text": "later"}}]})");
  REQUIRE(result.ok());
  CHECK(world.registry.get<Target>(result.entities[0]).who == result.entities[1]);
}

TEST_CASE("a_reference_that_is_null_loads_as_the_null_handle_and_a_missing_one_keeps_the_default") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"test.Target": {"$version": 1, "who": null}, "test.Chain": {"$version": 1, "links": [null], "backup": null}},
    {"test.Target": {"$version": 1}}]})");
  REQUIRE(result.ok());
  CHECK(world.registry.get<Target>(result.entities[0]).who.isNull());
  REQUIRE(world.registry.get<Chain>(result.entities[0]).links.size() == 1);
  CHECK(world.registry.get<Chain>(result.entities[0]).links[0].isNull());
  CHECK_FALSE(world.registry.get<Chain>(result.entities[0]).backup.has_value());
  CHECK(world.registry.get<Target>(result.entities[1]).who.isNull());
}

TEST_CASE("loading_into_a_registry_that_has_entities_adds_and_never_clears") {
  World world;
  Entity const existing = world.registry.create();
  world.registry.add<Label>(existing, Label{"mine"});
  LoadResult const result = load(world, R"({"$version": 1, "entities": [{"test.Label": {"$version": 1, "text": "x"}}]})");
  REQUIRE(result.ok());
  CHECK(world.registry.aliveCount() == 2);
  CHECK(world.registry.get<Label>(existing).text == "mine");
  CHECK(result.entities[0] != existing);
}

TEST_CASE("a_snapshot_without_a_version_is_taken_as_current") {
  World world;
  LoadResult const result = load(world, R"({"entities": [{"test.Label": {"text": "x"}}]})");
  CHECK(result.ok());
  CHECK(result.entities.size() == 1);
}

TEST_CASE("an_empty_entity_list_loads_nothing_and_is_ok") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": []})");
  CHECK(result.ok());
  CHECK(result.entities.empty());
  CHECK(world.registry.aliveCount() == 0);
}

TEST_CASE("an_entity_object_may_carry_keys_that_start_with_a_dollar_which_are_the_formats_own") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"$note": "ignored", "test.Label": {"$version": 1, "text": "x"}}]})");
  CHECK(result.ok());
  CHECK(result.report.warnings == 0);
}

TEST_CASE("an_older_version_of_a_component_is_migrated_on_load_through_the_type_registry") {
  World world;
  world.components.add<Armor>();
  world.types.addMigration("test.Armor", 1, [](Value &object, std::string &) {
    Value::Object renamed;
    Value::Object const &old = *object.asObject();
    for (std::size_t i = 0; i < old.size(); ++i) {
      renamed.add(old.key(i) == "def" ? std::string("defense") : old.key(i), old.value(i));
    }
    object = Value::object(std::move(renamed));
    return true;
  });
  LoadResult const result = load(world, R"({"$version": 1, "entities": [{"test.Armor": {"$version": 1, "def": 5}}]})");
  REQUIRE(result.ok());
  CHECK(world.registry.get<Armor>(result.entities[0]).defense == 5);
}

TEST_CASE("a_component_version_newer_than_this_build_is_an_error_with_the_whole_path") {
  World world;
  LoadResult const result =
      load(world, R"({"$version": 1, "entities": [{"test.Health": {"$version": 9, "hp": 1}}]})");
  CHECK_FALSE(result.ok());
  REQUIRE_FALSE(result.report.issues.empty());
  CHECK(result.report.issues.front().path == R"($.entities[0]["test.Health"]["$version"])");
  CHECK(world.registry.aliveCount() == 0);
}

// ---- A bad file ------------------------------------------------------------------------------------------------------

TEST_CASE("a_document_that_is_not_an_object_is_an_error_and_makes_nothing") {
  World world;
  LoadResult const result = load(world, "[]");
  CHECK_FALSE(result.ok());
  CHECK(result.entities.empty());
  CHECK(result.report.issues.front().path == "$");
  CHECK(world.registry.aliveCount() == 0);
}

TEST_CASE("a_document_without_an_entity_array_is_an_error") {
  World world;
  LoadResult const missing = load(world, R"({"$version": 1})");
  CHECK_FALSE(missing.ok());
  CHECK(missing.report.issues.front().path == "$.entities");
  CHECK(missing.report.issues.front().message.find("needs") != std::string::npos);
  LoadResult const wrong = load(world, R"({"$version": 1, "entities": {}})");
  CHECK_FALSE(wrong.ok());
  CHECK(wrong.report.issues.front().path == "$.entities");
  CHECK(wrong.report.issues.front().message.find("array") != std::string::npos);
}

TEST_CASE("a_snapshot_version_newer_than_this_build_or_not_a_version_is_an_error") {
  World world;
  LoadResult const newer = load(world, R"({"$version": 2, "entities": []})");
  CHECK_FALSE(newer.ok());
  CHECK(newer.report.issues.front().path == R"($["$version"])");
  CHECK(newer.report.issues.front().message.find("newer") != std::string::npos);
  for (char const *wrong : {R"({"$version": 0, "entities": []})", R"({"$version": "1", "entities": []})",
                            R"({"$version": 1.0, "entities": []})", R"({"$version": true, "entities": []})",
                            R"({"$version": -1, "entities": []})", R"({"$version": null, "entities": []})"}) {
    INFO(wrong);
    LoadResult const result = load(world, wrong);
    CHECK_FALSE(result.ok());
    REQUIRE_FALSE(result.report.issues.empty());
    CHECK(result.report.issues.front().message == "the version must be a whole number from 1");
  }
  LoadResult const huge = load(world, R"({"$version": 4294967296, "entities": []})");
  CHECK_FALSE(huge.ok());
  CHECK(huge.report.issues.front().message.find("newer") != std::string::npos);
  CHECK(load(world, R"({"$version": 1, "entities": []})").ok());
}

TEST_CASE("an_unknown_key_in_the_document_is_a_warning_and_the_asset_list_is_not_read") {
  World world;
  LoadResult const result =
      load(world, R"({"$version": 1, "entities": [], "extra": 1, "assets": ["not/looked/at.png"], "$note": 1})");
  CHECK(result.ok());
  CHECK(result.report.warnings == 1);
  CHECK(result.report.errors == 0);
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].severity == Severity::Warning);
  CHECK(result.report.issues[0].path == "$.extra");
  CHECK(result.assets.empty());
}

TEST_CASE("an_entity_that_is_not_an_object_is_an_error_at_its_position") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [{}, 3]})");
  CHECK_FALSE(result.ok());
  CHECK(result.report.issues.front().path == "$.entities[1]");
  CHECK(world.registry.aliveCount() == 0);
}

TEST_CASE("an_unknown_component_is_an_error_names_itself_and_loads_nothing") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"test.Label": {"text": "x"}}, {"test.Nope": {}}]})");
  CHECK_FALSE(result.ok());
  CHECK(result.entities.empty());
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].severity == Severity::Error);
  CHECK(result.report.issues[0].path == R"($.entities[1]["test.Nope"])");
  CHECK(result.report.issues[0].message.find("\"test.Nope\"") != std::string::npos);
  CHECK(world.registry.aliveCount() == 0);
}

TEST_CASE("an_unknown_component_can_be_skipped_with_a_warning_and_the_rest_loads") {
  World world;
  LoadOptions options;
  options.unknownComponents = UnknownComponents::Skip;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"test.Label": {"text": "x"}, "somemod:Furnace": {"heat": 3}}]})", options);
  REQUIRE(result.ok());
  CHECK(result.report.warnings == 1);
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].severity == Severity::Warning);
  CHECK(result.report.issues[0].message.find("skipped") != std::string::npos);
  REQUIRE(result.entities.size() == 1);
  CHECK(world.registry.get<Label>(result.entities[0]).text == "x");
}

TEST_CASE("a_component_listed_twice_for_one_entity_is_an_error") {
  World world;
  Value::Object components;
  components.add("test.Label", parsed(R"({"text": "a"})"));
  components.add("test.Label", parsed(R"({"text": "b"})"));
  Value::Array list;
  list.push_back(Value::object(std::move(components)));
  Value::Object root;
  root.add("entities", Value::array(std::move(list)));
  LoadResult const result = ecs::loadSnapshot(world.registry, world.components, Value::object(std::move(root)));
  CHECK_FALSE(result.ok());
  REQUIRE_FALSE(result.report.issues.empty());
  CHECK(result.report.issues[0].message.find("twice") != std::string::npos);
  CHECK(world.registry.aliveCount() == 0);
}

TEST_CASE("a_reference_to_an_entity_the_snapshot_does_not_have_is_reported_where_it_is_in_the_text") {
  World world;
  std::string const text = "{\n  \"$version\": 1,\n  \"entities\": [\n    {\"test.Target\": {\"who\": 5}}\n  ]\n}\n";
  LoadResult const result = load(world, text);
  CHECK_FALSE(result.ok());
  CHECK(firstIssue(result, text) ==
        "world.json:4:29: error: $.entities[0][\"test.Target\"].who: there is no entity 5 in this snapshot, which has 1");
  CHECK(world.registry.aliveCount() == 0);
}

TEST_CASE("a_reference_in_a_container_is_checked_too_and_a_negative_number_is_refused") {
  World world;
  LoadResult const beyond = load(world, R"({"entities": [{"test.Chain": {"links": [0, 7]}}]})");
  CHECK_FALSE(beyond.ok());
  CHECK(beyond.report.issues.front().path == R"($.entities[0]["test.Chain"].links[1])");
  LoadResult const negative = load(world, R"({"entities": [{"test.Target": {"who": -1}}]})");
  CHECK_FALSE(negative.ok());
  LoadResult const wrongKind = load(world, R"({"entities": [{"test.Target": {"who": "0"}}]})");
  CHECK_FALSE(wrongKind.ok());
}

TEST_CASE("a_wrong_value_inside_a_component_is_reported_with_the_whole_path_and_its_line_and_column") {
  World world;
  std::string const text =
      "{\n  \"$version\": 1,\n  \"entities\": [\n    {\"test.Health\": {\"hp\": \"ten\"}}\n  ]\n}\n";
  LoadResult const result = load(world, text);
  CHECK_FALSE(result.ok());
  CHECK(firstIssue(result, text) ==
        "world.json:4:28: error: $.entities[0][\"test.Health\"].hp: expected an integer, found a string");
}

TEST_CASE("a_failed_load_leaves_the_registry_as_it_was_and_the_next_entity_takes_the_first_slot_it_used") {
  World world;
  for (int i = 0; i < 3; ++i) {
    world.registry.add<Label>(world.registry.create(), Label{"kept"});
  }
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"test.Sprite": {"texture": "Textures/x.png"}}, {"test.Label": {"text": "a"}}, {}, {"test.Nope": {}}, {}]})");
  CHECK_FALSE(result.ok());
  CHECK(result.entities.empty());
  CHECK(result.assets.empty());
  CHECK(world.registry.aliveCount() == 3);
  std::size_t labels = 0;
  for (auto entry : world.registry.view<Label>()) {
    static_cast<void>(entry);
    ++labels;
  }
  CHECK(labels == 3);
  std::size_t sprites = 0;
  for (auto entry : world.registry.view<Sprite>()) {
    static_cast<void>(entry);
    ++sprites;
  }
  CHECK(sprites == 0);
  // The five made were destroyed last first, so the slot of the first of them is the next one handed out.
  CHECK(world.registry.create().index == 3);
}

TEST_CASE("every_error_of_a_failed_load_is_reported_not_only_the_first") {
  World world;
  LoadResult const result = load(world, R"({"$version": 1, "entities": [
    {"test.Health": {"hp": "a"}}, {"test.Nope": {}}, {"test.Position": {"x": true, "y": false}}, 4]})");
  CHECK_FALSE(result.ok());
  CHECK(result.report.errors == 5);
  CHECK(result.report.issues.size() == 5);
  CHECK(result.report.issues[0].path == R"($.entities[0]["test.Health"].hp)");
  CHECK(result.report.issues[1].path == R"($.entities[1]["test.Nope"])");
  CHECK(result.report.issues[2].path == R"($.entities[2]["test.Position"].x)");
  CHECK(result.report.issues[3].path == R"($.entities[2]["test.Position"].y)");
  CHECK(result.report.issues[4].path == "$.entities[3]");
}

TEST_CASE("the_issue_limit_keeps_the_first_issues_and_counts_the_rest_whether_they_come_from_components_or_the_load") {
  World world;
  LoadOptions options;
  options.read.maxIssues = 2;
  LoadResult const fromComponents = load(world, R"({"entities": [
    {"test.Health": {"hp": "a"}}, {"test.Health": {"hp": "b"}}, {"test.Health": {"hp": "c"}},
    {"test.Health": {"hp": "d"}}, {"test.Health": {"hp": "e"}}]})", options);
  CHECK(fromComponents.report.errors == 5);
  CHECK(fromComponents.report.issues.size() == 2);
  CHECK(fromComponents.report.suppressed() == 3);
  CHECK(fromComponents.report.issues[1].path == R"($.entities[1]["test.Health"].hp)");
  LoadResult const fromTheLoad = load(world, R"({"entities": [
    {"test.A": {}}, {"test.B": {}}, {"test.C": {}}, {"test.D": {}}]})", options);
  CHECK(fromTheLoad.report.errors == 4);
  CHECK(fromTheLoad.report.issues.size() == 2);
  CHECK(fromTheLoad.report.suppressed() == 2);
}

// ---- The same bits everywhere ----------------------------------------------------------------------------------------

namespace {

/** A world made from a seed and its text. Odd pieces register their components in the opposite order. */
std::string seededWorldText(std::uint64_t seed, std::size_t piece) {
  serialization::TypeRegistry types;
  ecs::ComponentRegistry components(types);
  if (piece % 2 == 0) {
    components.add<Position>();
    components.add<Health>();
    components.add<Target>();
    components.add<Chain>();
    components.add<Sprite>();
    components.add<Selected>();
    components.add<Label>();
  } else {
    components.add<Label>();
    components.add<Selected>();
    components.add<Sprite>();
    components.add<Chain>();
    components.add<Target>();
    components.add<Health>();
    components.add<Position>();
  }
  ecs::Registry registry;
  math::Stream random(seed, piece);
  std::size_t const count = 4 + static_cast<std::size_t>(random.below(std::uint64_t{8}));
  std::vector<Entity> entities;
  for (std::size_t i = 0; i < count; ++i) {
    entities.push_back(registry.create());
  }
  static constexpr std::array<char const *, 3> textures{"Textures/a.png", "Textures/b.png", "Textures/c.png"};
  auto const pick = [&] { return entities[static_cast<std::size_t>(random.below(static_cast<std::uint64_t>(count)))]; };
  for (Entity const entity : entities) {
    if (random.below(std::uint64_t{2}) == 0) {
      registry.add<Position>(entity, Position{random.nextFloat(), random.nextFloat()});
    }
    if (random.below(std::uint64_t{2}) == 0) {
      registry.add<Health>(entity, Health{static_cast<std::int32_t>(random.below(std::uint64_t{100})), 100});
    }
    if (random.below(std::uint64_t{2}) == 0) {
      registry.add<Target>(entity, Target{pick()});
    }
    if (random.below(std::uint64_t{2}) == 0) {
      registry.add<Chain>(entity, Chain{{pick(), pick()}, pick()});
    }
    if (random.below(std::uint64_t{2}) == 0) {
      registry.add<Sprite>(entity, Sprite{{textures[random.below(std::uint64_t{3})]}, {}, random.nextFloat()});
    }
    if (random.below(std::uint64_t{2}) == 0) {
      registry.add<Selected>(entity);
    }
  }
  auto snapshot = ecs::saveSnapshot(registry, components);
  if (!snapshot) {
    return "save failed";
  }
  serialization::JsonStyle style;
  style.pretty = false;
  auto text = serialization::writeJson(*snapshot, style);
  return text ? *text : "write failed";
}

std::uint64_t digestOf(std::vector<std::string> const &texts) {
  math::Hasher64 total;
  for (std::string const &text : texts) {
    math::Hasher64 piece;
    piece.update(text.data(), text.size());
    total.add(piece.digest());
  }
  return total.digest();
}

} // namespace

TEST_CASE("snapshots_of_worlds_built_in_parallel_have_the_same_hash_at_any_thread_count") {
  constexpr std::size_t pieces = 24;
  constexpr std::uint64_t seed = 20261019;
  std::vector<std::string> reference(pieces);
  for (std::size_t i = 0; i < pieces; ++i) {
    reference[i] = seededWorldText(seed, i);
  }
  std::uint64_t const expected = digestOf(reference);
  for (unsigned workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    std::vector<std::string> texts(pieces);
    pool.parallelFor(pieces, 1, [&texts](std::size_t first, std::size_t last) noexcept {
      for (std::size_t i = first; i < last; ++i) {
        texts[i] = seededWorldText(seed, i);
      }
    });
    INFO("workers " << workers);
    CHECK(digestOf(texts) == expected);
  }
  // A golden value: these 24 worlds, saved as compact JSON (first pinned 2026-10-19 with the snapshot format). Change it
  // only with a stated reason, such as a change of the format.
  CHECK(expected == 11674766355784432399ull);
}

TEST_CASE("a_snapshot_loaded_and_saved_again_is_the_same_text_for_worlds_of_every_shape") {
  for (std::size_t piece = 0; piece < 12; ++piece) {
    std::string const text = seededWorldText(77, piece);
    World target;
    LoadResult const result = load(target, text);
    INFO("piece " << piece);
    REQUIRE(result.ok());
    CHECK(compact(saved(target)) == text);
  }
}

// ---- More of a bad file ----------------------------------------------------------------------------------------------

TEST_CASE("a_warning_inside_a_component_is_counted_and_reported_with_the_whole_path_and_the_load_still_succeeds") {
  World world;
  LoadResult const result = load(world, R"({"entities": [{"test.Health": {"hp": 3, "armour": 2}}]})");
  CHECK(result.ok());
  CHECK(result.report.warnings == 1);
  CHECK(result.report.errors == 0);
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].severity == Severity::Warning);
  CHECK(result.report.issues[0].path == R"($.entities[0]["test.Health"].armour)");
  REQUIRE(result.entities.size() == 1);
  CHECK(world.registry.get<Health>(result.entities[0]).hp == 3);
}

TEST_CASE("the_number_of_the_last_entity_is_valid_and_the_one_after_it_is_not") {
  World world;
  CHECK(load(world, R"({"entities": [{"test.Target": {"who": 1}}, {}]})").ok());
  LoadResult const beyond = load(world, R"({"entities": [{"test.Target": {"who": 2}}, {}]})");
  CHECK_FALSE(beyond.ok());
  CHECK(beyond.report.issues.front().message.find("no entity 2") != std::string::npos);
  CHECK_FALSE(load(world, R"({"entities": [{"test.Target": {"who": 1}}]})").ok());
}

TEST_CASE("an_unknown_component_and_an_entity_that_is_not_an_object_are_reported_where_they_are_in_the_text") {
  World world;
  std::string const text = "{\n  \"entities\": [\n    {\"test.Nope\": {}},\n    7\n  ]\n}\n";
  LoadResult const result = load(world, text);
  CHECK_FALSE(result.ok());
  REQUIRE(result.report.issues.size() == 2);
  CHECK(serialization::format(result.report.issues[0], "world.json", text) ==
        "world.json:3:19: error: $.entities[0][\"test.Nope\"]: no component named \"test.Nope\" is registered");
  CHECK(serialization::format(result.report.issues[1], "world.json", text) ==
        "world.json:4:5: error: $.entities[1]: an entity is an object of components by name");
}

TEST_CASE("a_snapshot_version_error_and_an_unknown_key_are_reported_where_they_are_in_the_text") {
  World world;
  std::string const newer = "{\n  \"$version\": 2,\n  \"entities\": []\n}\n";
  LoadResult const tooNew = load(world, newer);
  REQUIRE_FALSE(tooNew.report.issues.empty());
  CHECK(serialization::format(tooNew.report.issues[0], "world.json", newer) ==
        "world.json:2:15: error: $[\"$version\"]: the snapshot is version 2, newer than the 1 this build reads");
  std::string const extra = "{\n  \"entities\": [],\n  \"extra\": true\n}\n";
  LoadResult const warned = load(world, extra);
  REQUIRE(warned.report.issues.size() == 1);
  CHECK(serialization::format(warned.report.issues[0], "world.json", extra) ==
        "world.json:3:12: warning: $.extra: a snapshot has no \"extra\" (ignored)");
}

TEST_CASE("a_saved_snapshot_read_back_from_its_pretty_text_is_the_same_world") {
  World source;
  fill(source);
  auto text = serialization::writeJson(saved(source));
  REQUIRE(text.has_value());
  World target;
  LoadResult const result = load(target, *text);
  REQUIRE(result.ok());
  CHECK(result.report.warnings == 0);
  CHECK(compact(saved(target)) == compact(saved(source)));
}
