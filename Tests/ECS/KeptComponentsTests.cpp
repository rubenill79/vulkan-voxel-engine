// The components of mods that are not installed, kept by a load and written back by a save
// (`ECS/KeptComponents.hpp`, `LoadOptions::kept`, `SaveOptions::kept`; Docs/adr/003, question 2, and ADR 006).

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/Snapshot.hpp"
#include "Logging/Log.hpp"
#include "Serialization/Json.hpp"
#include "Support/EcsFixtures.hpp"
#include "Support/SchemaValidator.hpp"

namespace {

using namespace ecsfixtures;
using ecs::Entity;
using ecs::KeptComponent;
using ecs::KeptComponents;
using ecs::LoadOptions;
using ecs::SaveOptions;
using ecs::UnknownComponents;
using serialization::Value;

/** The component of the mod that the world of a test may or may not have installed. */
struct Furnace {
  std::int32_t fuel = 0;
  std::string recipe;
};
ENGINE_TYPE(Furnace, "somemod:Furnace", 1, ENGINE_FIELD(fuel), ENGINE_FIELD(recipe))

// Three entities: a furnace and a health, a label, and a belt of another mod with a position. The components of each
// entity are in the order the writer puts them (by name), and every component is complete, so that a world loaded from
// this text saves as exactly this value.
constexpr std::string_view documentText = R"({
  "$version": 1,
  "entities": [
    {"somemod:Furnace": {"$version": 1, "fuel": 5, "recipe": "iron"}, "test.Health": {"$version": 1, "hp": 3, "maxHp": 10}},
    {"test.Label": {"$version": 1, "text": "plain"}},
    {"othermod:Belt": {"speed": 2.5, "links": [0, 1]}, "test.Position": {"$version": 1, "x": 1.0, "y": 2.0}}
  ]
})";

Value parsed(std::string_view text) {
  auto value = serialization::parseJson(text);
  REQUIRE(value.has_value());
  return std::move(*value);
}

ecs::LoadResult load(World &world, Value const &document, LoadOptions const &options = {}) {
  return ecs::loadSnapshot(world.registry, world.components, document, options);
}

Value saved(World &world, SaveOptions const &options = {}) {
  auto snapshot = ecs::saveSnapshot(world.registry, world.components, options);
  REQUIRE(snapshot.has_value());
  return std::move(*snapshot);
}

std::vector<std::string> linesAt(logging::MemorySink const &sink, logging::Level level) {
  std::vector<std::string> lines;
  for (logging::MemorySink::Entry const &entry : sink.entries()) {
    if (entry.channel == "ecs.snapshot" && entry.level == level) {
      lines.push_back(entry.message);
    }
  }
  return lines;
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

} // namespace

TEST_CASE("a_name_with_a_prefix_a_colon_and_a_name_is_a_mods") {
  // The ends of every range of characters, in a first place and in a later one, and a second colon (the registry's
  // stable names allow any number: the prefix is up to the first).
  for (std::string_view const good : {"somemod:Furnace", "a:b", "Mod-1.x:Name_2", "m:a.b", "z:b", "A:b", "Z:b", "a0:9", "a:z",
                                      "a:Z", "a:A", "a:a", "a::b", "a:b:c", "m:_", "m:-", "m:."}) {
    CHECK_MESSAGE(ecs::isModNamespaced(good), good);
  }
  for (std::string_view const bad : {"", "engine.Health", ":x", "x:", ":", "1mod:x", "has space:x", "caf\xC3\xA9:x",
                                     "tab\t:x", "slash/x:y", "-a:b", "@:b", "[:b", "`:b", "{:b", "a/:b", "a:/",
                                     "a;:b", "a:b@", "a:b[", "a:b`", "a:b{", "a:b/",
                                     "a:b;", "a:b\x7f", "_:b", ".:b"}) {
    CHECK_FALSE_MESSAGE(ecs::isModNamespaced(bad), bad);
  }
  CHECK(ecs::isModNamespaced(std::string(126, 'a') + ":b"));  // 128 bytes
  CHECK_FALSE(ecs::isModNamespaced(std::string(127, 'a') + ":b")); // 129
}

TEST_CASE("the_kept_table_keeps_in_order_replaces_by_name_and_forgets_by_entity") {
  KeptComponents kept;
  CHECK(kept.empty());
  Entity const a{0, 1};
  Entity const b{1, 1};
  kept.add(a, KeptComponent{"m:One", Value::integer(1), 0});
  kept.add(a, KeptComponent{"m:Two", Value::integer(2), 0});
  kept.add(b, KeptComponent{"m:One", Value::integer(3), 1});
  CHECK(kept.size() == 3);
  CHECK(kept.entityCount() == 2);
  REQUIRE(kept.of(a).size() == 2);
  CHECK(kept.of(a)[0].name == "m:One");
  CHECK(kept.of(a)[1].name == "m:Two");
  CHECK(kept.of(Entity{0, 2}).empty()); // another generation of the slot is another entity
  CHECK(kept.of(Entity{9, 1}).empty());

  kept.add(a, KeptComponent{"m:One", Value::integer(10), 5}); // the same name: replaced, not added
  CHECK(kept.size() == 3);
  REQUIRE(kept.of(a).size() == 2);
  CHECK(kept.of(a)[0].data == Value::integer(10));
  CHECK(kept.of(a)[0].number == 5);

  CHECK(kept.forget(a) == 2);
  CHECK(kept.size() == 1);
  CHECK(kept.entityCount() == 1);
  CHECK(kept.forget(a) == 0);
  kept.clear();
  CHECK(kept.empty());
  CHECK(kept.entityCount() == 0);
}

TEST_CASE("a_mods_component_that_has_no_type_is_kept_with_its_entity_and_the_rest_of_the_world_loads") {
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  Value const document = parsed(documentText);
  ecs::LoadResult const result = load(world, document, options);
  REQUIRE(result.ok());
  CHECK(result.report.warnings == 0);
  CHECK(result.kept == 2);
  REQUIRE(result.entities.size() == 3);
  CHECK(kept.size() == 2);
  CHECK(kept.entityCount() == 2);

  CHECK(world.registry.tryGet<Health>(result.entities[0])->hp == 3);
  CHECK(world.registry.tryGet<Label>(result.entities[1])->text == "plain");
  CHECK(world.registry.tryGet<Position>(result.entities[2])->y == 2.0f);

  Value const &entities = *document.find("entities");
  REQUIRE(kept.of(result.entities[0]).size() == 1);
  CHECK(kept.of(result.entities[0])[0].name == "somemod:Furnace");
  CHECK(kept.of(result.entities[0])[0].data == *(*entities.asArray())[0].find("somemod:Furnace"));
  CHECK(kept.of(result.entities[0])[0].number == 0);
  CHECK(kept.of(result.entities[1]).empty());
  REQUIRE(kept.of(result.entities[2]).size() == 1);
  CHECK(kept.of(result.entities[2])[0].name == "othermod:Belt");
  CHECK(kept.of(result.entities[2])[0].number == 2);
}

TEST_CASE("a_save_writes_the_kept_components_back_in_their_place_and_without_the_table_they_are_lost") {
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  Value const document = parsed(documentText);
  REQUIRE(load(world, document, options).ok());

  SaveOptions withKept;
  withKept.kept = &kept;
  CHECK(saved(world, withKept) == document); // the same world, component by component, kept ones among them

  Value const without = saved(world);
  CHECK_FALSE(without == document);
  CHECK((*without.find("entities")->asArray())[0].find("somemod:Furnace") == nullptr);
  CHECK((*without.find("entities")->asArray())[2].find("othermod:Belt") == nullptr);
  CHECK((*without.find("entities")->asArray())[0].find("test.Health") != nullptr);
}

TEST_CASE("the_kept_data_goes_through_text_with_every_bit_it_had") {
  constexpr std::string_view text = R"({
    "$version": 1,
    "entities": [ {"m:Odd": {"big": 18446744073709551615, "low": -9223372036854775808, "pi": 3.141592653589793,
                             "tiny": 5e-324, "nested": {"list": [1, {"b": null}, [], {}], "s": "é\u0001\"\\"},
                             "flag": true}} ]
  })";
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  Value const document = parsed(text);
  REQUIRE(load(world, document, options).ok());
  SaveOptions withKept;
  withKept.kept = &kept;
  Value const back = saved(world, withKept);
  CHECK(back == document);
  serialization::JsonStyle style;
  auto const written = serialization::writeJson(back, style);
  REQUIRE(written.has_value());
  CHECK(parsed(*written) == document);
}

TEST_CASE("a_name_that_is_not_a_mods_is_still_an_unknown_component_and_the_policy_applies_to_it") {
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  Value const document =
      parsed(R"({"entities": [ {"test.Nope": {"x": 1}, "somemod:Furnace": {"fuel": 1}} ]})");
  ecs::LoadResult const refused = load(world, document, options);
  CHECK_FALSE(refused.ok());
  REQUIRE(refused.report.issues.size() == 1);
  CHECK(refused.report.issues[0].path == "$.entities[0][\"test.Nope\"]");
  CHECK(kept.empty()); // all or nothing: the mod's component is not kept when the load fails
  CHECK(refused.kept == 0);
  CHECK(world.registry.entities().empty());

  options.unknownComponents = UnknownComponents::Skip;
  ecs::LoadResult const skipped = load(world, document, options);
  CHECK(skipped.ok());
  CHECK(skipped.report.warnings == 1); // the engine-named one is skipped with a warning
  CHECK(skipped.kept == 1);            // the mod's is kept, and is not a warning
  CHECK(kept.size() == 1);
}

TEST_CASE("without_a_table_a_mods_component_is_what_it_always_was_an_error_or_a_skip") {
  World world;
  Value const document = parsed(R"({"entities": [ {"somemod:Furnace": {"fuel": 1}} ]})");
  CHECK_FALSE(load(world, document).ok());
  LoadOptions skip;
  skip.unknownComponents = UnknownComponents::Skip;
  ecs::LoadResult const skipped = load(world, document, skip);
  CHECK(skipped.ok());
  CHECK(skipped.report.warnings == 1);
  CHECK(skipped.kept == 0);
}

TEST_CASE("a_load_that_fails_for_another_reason_keeps_nothing") {
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  Value const document = parsed(R"({"entities": [
      {"somemod:Furnace": {"fuel": 1}, "test.Health": {"hp": "many"}} ]})");
  ecs::LoadResult const result = load(world, document, options);
  CHECK_FALSE(result.ok());
  CHECK(kept.empty());
  CHECK(result.kept == 0);
  CHECK(world.registry.entities().empty());
}

TEST_CASE("enable_the_mod_again_and_nothing_is_lost") {
  Value const document = parsed(documentText);

  // The world is played without the mod and saved.
  World without;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  REQUIRE(load(without, document, options).ok());
  SaveOptions withKept;
  withKept.kept = &kept;
  Value const resaved = saved(without, withKept);

  // The mod is back: its component has a type now, and the same save reads it as one.
  World with;
  REQUIRE(with.components.add<Furnace>());
  KeptComponents none;
  LoadOptions again;
  again.kept = &none;
  ecs::LoadResult const result = load(with, resaved, again);
  REQUIRE(result.ok());
  CHECK(result.kept == 1); // only the other mod's belt is still unknown
  Furnace const *furnace = with.registry.tryGet<Furnace>(result.entities[0]);
  REQUIRE(furnace != nullptr);
  CHECK(furnace->fuel == 5);
  CHECK(furnace->recipe == "iron");
}

TEST_CASE("an_entity_that_has_the_live_component_writes_that_one_and_the_kept_one_is_dropped_with_a_warning") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  World world;
  REQUIRE(world.components.add<Furnace>());
  KeptComponents kept;
  Entity const e = world.registry.create();
  Entity const other = world.registry.create();
  kept.add(e, KeptComponent{"somemod:Furnace", parsed(R"({"fuel": 5, "recipe": "stale"})"), 0});
  kept.add(other, KeptComponent{"somemod:Furnace", parsed(R"({"fuel": 7, "recipe": "kept"})"), 1});
  world.registry.add<Furnace>(e, Furnace{9, "live"});
  SaveOptions options;
  options.kept = &kept;
  Value const document = saved(world, options);
  Value const &list = *document.find("entities");
  Value const &first = *(*list.asArray())[0].find("somemod:Furnace");
  CHECK(*first.find("fuel") == Value::integer(9));
  CHECK(*first.find("recipe") == Value::string("live"));
  CHECK((*list.asArray())[0].asObject()->size() == 1); // the live one only: the kept one is not written beside it
  // The other entity has no live furnace, so what was kept for it is written even though the type is registered now.
  Value const &second = *(*list.asArray())[1].find("somemod:Furnace");
  CHECK(*second.find("fuel") == Value::integer(7));
  CHECK((*list.asArray())[1].asObject()->size() == 1);
  std::vector<std::string> const warnings = linesAt(*sink, logging::Level::Warning);
  REQUIRE(warnings.size() == 1);
  CHECK(contains(warnings[0], "1 kept component(s) were left out"));
}

TEST_CASE("the_data_of_an_entity_that_was_destroyed_is_not_written_and_not_given_to_a_new_one_in_its_slot") {
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  ecs::LoadResult const result = load(world, parsed(documentText), options);
  REQUIRE(result.ok());
  Entity const furnaceOwner = result.entities[0];
  kept.add(furnaceOwner, KeptComponent{"somemod:Extra", Value::integer(1), 0}); // two kept components on this entity
  world.registry.destroy(furnaceOwner);
  Entity const newcomer = world.registry.create(); // takes the slot with a new generation
  CHECK(newcomer.index == furnaceOwner.index);

  SaveOptions withKept;
  withKept.kept = &kept;
  Value const document = saved(world, withKept);
  std::string text;
  {
    serialization::JsonStyle style;
    style.pretty = false;
    text = *serialization::writeJson(document, style);
  }
  CHECK_FALSE(contains(text, "somemod:Furnace")); // not for the dead entity, and not for the newcomer
  CHECK(contains(text, "othermod:Belt"));
  CHECK(kept.of(newcomer).empty());

  CHECK(kept.size() == 3);
  CHECK(kept.prune(world.registry) == 2); // both of the dead entity's, counted as components and not as entities
  CHECK(kept.size() == 1);
  CHECK(kept.of(furnaceOwner).empty());
  CHECK(kept.of(result.entities[2]).size() == 1); // the live entity's belt is still there
  CHECK(kept.entityCount() == 1);
  CHECK(kept.prune(world.registry) == 0);
}

TEST_CASE("kept_data_of_an_entity_that_is_no_longer_at_its_position_is_written_but_the_log_says_so") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  ecs::LoadResult const result = load(world, parsed(documentText), options);
  REQUIRE(result.ok());
  SaveOptions withKept;
  withKept.kept = &kept;

  // Nothing moved: the numbers inside the opaque data still mean what they meant.
  static_cast<void>(saved(world, withKept));
  CHECK(linesAt(*sink, logging::Level::Warning).empty());

  // The label's entity is gone, so the belt's entity is the second one now: its data may mention numbers that shifted.
  world.registry.destroy(result.entities[1]);
  static_cast<void>(saved(world, withKept));
  std::vector<std::string> const warnings = linesAt(*sink, logging::Level::Warning);
  REQUIRE(warnings.size() == 1);
  CHECK(contains(warnings[0], "1 kept component(s) belong to entities that are not at the position"));

  // A chosen list: the belt's entity first, the furnace's second, so both are elsewhere.
  Entity const order[] = {result.entities[2], result.entities[0]};
  auto const listed = ecs::saveSnapshot(world.registry, world.components, order, withKept);
  REQUIRE(listed.has_value());
  std::vector<std::string> const more = linesAt(*sink, logging::Level::Warning);
  REQUIRE(more.size() == 2);
  CHECK(contains(more[1], "2 kept component(s) belong to entities"));
}

TEST_CASE("a_load_says_which_mods_it_kept_something_of_on_the_log") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  REQUIRE(load(world, parsed(documentText), options).ok());
  std::vector<std::string> const lines = linesAt(*sink, logging::Level::Info);
  REQUIRE(lines.size() == 1);
  CHECK(contains(lines[0], "kept 2 component(s)"));
  CHECK(contains(lines[0], "(othermod, somemod)"));
}

TEST_CASE("a_load_with_a_table_that_keeps_nothing_says_nothing") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  World world;
  KeptComponents kept;
  LoadOptions options;
  options.kept = &kept;
  ecs::LoadResult const result = load(world, parsed(R"({"entities": [ {"test.Label": {"text": "x"}} ]})"), options);
  REQUIRE(result.ok());
  CHECK(result.kept == 0);
  CHECK(kept.empty());
  CHECK(linesAt(*sink, logging::Level::Info).empty());
}

TEST_CASE("the_schema_of_a_snapshot_checks_the_components_it_knows_and_lets_a_mods_through") {
  World world;
  world.components.add<Furnace>();
  Value const schema = ecs::snapshotSchema(world.components);
  support::SchemaValidator const validator(schema);

  // A saved world is valid, whatever the registered components are.
  Entity const e = world.registry.create();
  world.registry.add<Health>(e, Health{4, 10});
  world.registry.add<Sprite>(e, Sprite{{"Textures/a.png"}, {{"Textures/b.png"}}, 2.0f});
  world.registry.add<Furnace>(e, Furnace{3, "gold"});
  Entity const f = world.registry.create();
  world.registry.add<Target>(f, Target{e});
  world.registry.add<Chain>(f, Chain{{e, f}, e});
  Value const document = saved(world);
  CHECK(validator.validate(document).empty());

  // The kept components of mods that are not installed are there without a type, and valid.
  CHECK(validator.accepts(parsed(documentText)));
  CHECK(validator.accepts(parsed(R"({"entities": [ {"m:a": 1, "m2.x-y:b:c": [], "M:_": null} ]})")));
  CHECK(validator.accepts(parsed(R"({"entities": [ {"$comment": "the format's own", "test.Label": {"text": "x"}} ]})")));

  struct Case {
    std::string_view text;
    std::string_view where;
  };
  Case const cases[] = {
      {R"({"entities": [ {"test.Nope": {}} ]})", "$.entities[0].test.Nope"},      // an engine name that is no component
      {R"({"entities": [ {"test.Health": {"hp": "many"}} ]})", "$.entities[0].test.Health.hp"},
      {R"({"entities": [ {"test.Health": {"hp": 3000000000}} ]})", "$.entities[0].test.Health.hp"},
      {R"({"entities": [ {"test.Target": {"who": -1}} ]})", "$.entities[0].test.Target.who"},
      {R"({"entities": [ 5 ]})", "$.entities[0]"},
      {R"({"entities": [ {"1mod:Furnace": {}} ]})", "$.entities[0].1mod:Furnace"}, // a prefix starts with a letter
      {R"({"entities": [ {"mod:": {}} ]})", "$.entities[0].mod:"},                 // and the name is not empty
      {R"({"entities": [ {"mod:Fur nace": {}} ]})", "$.entities[0].mod:Fur nace"},  // and all of it is a stable name's
      {R"({"entities": {}})", "$.entities"},
      {R"({"$version": 2, "entities": []})", "$.$version"},
      {R"({"$version": 0, "entities": []})", "$.$version"},
      {R"({"entities": [], "assets": [5]})", "$.assets[0]"},
      {R"({"entities": [], "assets": "x"})", "$.assets"},
      {R"({"assets": []})", "$"}, // "entities" is required
      {R"([])", "$"},
  };
  for (Case const &c : cases) {
    INFO("document " << c.text);
    auto const problems = validator.validate(parsed(c.text));
    REQUIRE_FALSE(problems.empty());
    bool atThePlace = false;
    for (std::string const &problem : problems) {
      atThePlace = atThePlace || problem.starts_with(c.where);
    }
    CHECK(atThePlace);
  }
}
