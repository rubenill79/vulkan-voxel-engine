#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/CommandBuffer.hpp"
#include "ECS/Registry.hpp"

namespace {

using ecs::CommandBuffer;
using ecs::Entity;
using ecs::Registry;

struct Health {
  int hp = 10;
};

struct Name {
  std::string text;
};

struct Marker {};

/** Move-only, and counts the instances alive, so that a payload leaked or destroyed twice shows as a wrong count. */
struct Counted {
  static inline int live = 0;

  int value;

  explicit Counted(int initial) : value(initial) { ++live; }
  Counted(Counted &&other) noexcept : value(other.value) {
    other.value = -1;
    ++live;
  }
  Counted &operator=(Counted &&other) noexcept {
    value = other.value;
    other.value = -1;
    return *this;
  }
  Counted(Counted const &) = delete;
  Counted &operator=(Counted const &) = delete;
  ~Counted() { --live; }
};

} // namespace

TEST_CASE("a_system_destroys_the_entities_it_found_after_its_loop_and_nothing_changes_before") {
  Registry registry;
  std::vector<Entity> all;
  for (int hp : {5, 0, 7, -2, 0}) {
    Entity const entity = registry.create();
    registry.add<Health>(entity, Health{hp});
    all.push_back(entity);
  }
  CommandBuffer commands;
  for (auto [entity, health] : registry.view<Health>()) {
    if (health.hp <= 0) {
      commands.destroy(entity);
    }
  }
  CHECK(commands.size() == 3);
  CHECK(registry.aliveCount() == 5); // nothing happens until apply
  CommandBuffer::Result const result = commands.apply(registry);
  CHECK(result.applied == 3);
  CHECK(result.skipped == 0);
  CHECK(registry.aliveCount() == 2);
  CHECK(registry.isAlive(all[0]));
  CHECK_FALSE(registry.isAlive(all[1]));
  CHECK(registry.isAlive(all[2]));
  CHECK_FALSE(registry.isAlive(all[3]));
  CHECK_FALSE(registry.isAlive(all[4]));
}

TEST_CASE("a_system_adds_a_component_to_the_entities_it_found_after_its_loop") {
  Registry registry;
  Entity const a = registry.create();
  Entity const b = registry.create();
  registry.add<Health>(a);
  registry.add<Health>(b);
  CommandBuffer commands;
  for (auto [entity, health] : registry.view<Health>()) {
    static_cast<void>(health);
    commands.set<Name>(entity, Name{"found"});
  }
  commands.apply(registry);
  CHECK(registry.get<Name>(a).text == "found");
  CHECK(registry.get<Name>(b).text == "found");
}

TEST_CASE("set_adds_a_component_or_replaces_the_one_the_entity_has") {
  Registry registry;
  Entity const fresh = registry.create();
  Entity const has = registry.create();
  registry.add<Name>(has, Name{"old"});
  CommandBuffer commands;
  commands.set<Name>(fresh, Name{"new"});
  commands.set<Name>(has, Name{"replaced"});
  CommandBuffer::Result const result = commands.apply(registry);
  CHECK(result.applied == 2);
  CHECK(registry.get<Name>(fresh).text == "new");
  CHECK(registry.get<Name>(has).text == "replaced");
}

TEST_CASE("remove_takes_a_component_off_and_a_missing_one_is_not_an_error") {
  Registry registry;
  Entity const with = registry.create();
  Entity const without = registry.create();
  registry.add<Health>(with);
  registry.add<Marker>(with);
  CommandBuffer commands;
  commands.remove<Health>(with);
  commands.remove<Health>(without);
  CommandBuffer::Result const result = commands.apply(registry);
  CHECK(result.applied == 2);
  CHECK(result.skipped == 0);
  CHECK_FALSE(registry.has<Health>(with));
  CHECK(registry.has<Marker>(with));
}

TEST_CASE("commands_run_in_the_order_they_were_recorded") {
  Registry registry;
  Entity const entity = registry.create();
  CommandBuffer commands;
  commands.set<Name>(entity, Name{"first"});
  commands.set<Name>(entity, Name{"second"});
  commands.remove<Name>(entity);
  commands.set<Name>(entity, Name{"last"});
  commands.apply(registry);
  CHECK(registry.get<Name>(entity).text == "last");
}

TEST_CASE("a_command_for_an_entity_that_is_gone_is_skipped_and_counted") {
  Registry registry;
  Entity const gone = registry.create();
  Entity const stays = registry.create();
  CommandBuffer commands;
  commands.destroy(gone);
  commands.destroy(gone);                        // another system found the same dead enemy
  commands.set<Name>(gone, Name{"too late"});    // and a later command for it
  commands.remove<Health>(gone);
  commands.set<Name>(stays, Name{"fine"});
  CommandBuffer::Result const result = commands.apply(registry);
  CHECK(result.applied == 2);
  CHECK(result.skipped == 3);
  CHECK(registry.get<Name>(stays).text == "fine");
}

TEST_CASE("a_command_recorded_for_a_destroyed_entity_does_not_hit_the_newcomer_in_its_slot") {
  Registry registry;
  Entity const old = registry.create();
  CommandBuffer commands;
  commands.destroy(old);
  commands.set<Name>(old, Name{"for the old one"});
  registry.destroy(old);
  Entity const newcomer = registry.create();
  REQUIRE(newcomer.index == old.index);
  CommandBuffer::Result const result = commands.apply(registry);
  CHECK(result.skipped == 2);
  CHECK(registry.isAlive(newcomer));
  CHECK_FALSE(registry.has<Name>(newcomer));
}

TEST_CASE("apply_empties_the_buffer_so_a_second_apply_does_nothing") {
  Registry registry;
  Entity const entity = registry.create();
  CommandBuffer commands;
  commands.set<Name>(entity, Name{"once"});
  CHECK_FALSE(commands.empty());
  commands.apply(registry);
  CHECK(commands.empty());
  CHECK(commands.size() == 0);
  registry.get<Name>(entity).text = "changed";
  CommandBuffer::Result const second = commands.apply(registry);
  CHECK(second.applied == 0);
  CHECK(second.skipped == 0);
  CHECK(registry.get<Name>(entity).text == "changed");
}

TEST_CASE("a_move_only_component_is_moved_into_the_registry_once") {
  Registry registry;
  Entity const entity = registry.create();
  {
    CommandBuffer commands;
    commands.set<Counted>(entity, Counted{4});
    CHECK(Counted::live == 1);
    commands.apply(registry);
  }
  CHECK(Counted::live == 1);
  CHECK(registry.get<Counted>(entity).value == 4);
  registry.destroy(entity);
  CHECK(Counted::live == 0);
}

TEST_CASE("components_held_by_commands_that_are_cleared_or_never_applied_are_destroyed") {
  Registry registry;
  Entity const entity = registry.create();
  {
    CommandBuffer commands;
    commands.set<Counted>(entity, Counted{1});
    commands.set<Counted>(entity, Counted{2});
    CHECK(Counted::live == 2);
    commands.clear();
    CHECK(Counted::live == 0);
    CHECK(commands.empty());
    commands.set<Counted>(entity, Counted{3});
    CHECK(Counted::live == 1);
  } // destroyed with a command pending
  CHECK(Counted::live == 0);
  CHECK_FALSE(registry.has<Counted>(entity));
}

TEST_CASE("a_skipped_set_destroys_the_component_it_held") {
  Registry registry;
  Entity const entity = registry.create();
  CommandBuffer commands;
  commands.destroy(entity);
  commands.set<Counted>(entity, Counted{9});
  commands.apply(registry);
  CHECK(Counted::live == 0);
}

TEST_CASE("a_moved_buffer_keeps_its_commands_and_the_source_is_empty") {
  Registry registry;
  Entity const entity = registry.create();
  CommandBuffer first;
  first.set<Name>(entity, Name{"moved"});
  CommandBuffer second = std::move(first);
  CHECK(second.size() == 1);
  second.apply(registry);
  CHECK(registry.get<Name>(entity).text == "moved");
}

TEST_CASE("an_entity_made_while_a_view_walks_gets_its_components_from_the_buffer") {
  Registry registry;
  Entity const spawner = registry.create();
  registry.add<Health>(spawner);
  CommandBuffer commands;
  std::vector<Entity> spawned;
  for (auto [entity, health] : registry.view<Health>()) {
    static_cast<void>(entity);
    static_cast<void>(health);
    Entity const child = registry.create(); // allowed during a view
    spawned.push_back(child);
    commands.set<Health>(child, Health{3});
  }
  commands.apply(registry);
  REQUIRE(spawned.size() == 1);
  CHECK(registry.get<Health>(spawned[0]).hp == 3);
}
