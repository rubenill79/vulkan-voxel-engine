#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/Registry.hpp"

namespace {

using ecs::Entity;
using ecs::Registry;

struct Position {
  float x = 0.0f;
  float y = 0.0f;
};

struct Velocity {
  float dx = 0.0f;
  float dy = 0.0f;
};

struct Name {
  std::string text;
};

struct Marker {};

// Move-only, and counts how many instances are alive: a pool that leaks, double-destroys or keeps a
// moved-from object around shows up as a wrong count.
struct Tracked {
  static inline int live = 0;

  int value;

  explicit Tracked(int initial) : value(initial) { ++live; }
  Tracked(Tracked &&other) noexcept : value(other.value) {
    other.value = -1;
    ++live;
  }
  Tracked &operator=(Tracked &&other) noexcept {
    value = other.value;
    other.value = -1;
    return *this;
  }
  Tracked(Tracked const &) = delete;
  Tracked &operator=(Tracked const &) = delete;
  ~Tracked() { --live; }
};

template <typename... Ts> std::size_t countView(Registry &registry) {
  std::size_t count = 0;
  for (auto entry : registry.view<Ts...>()) {
    (void)entry;
    ++count;
  }
  return count;
}

} // namespace

TEST_CASE("create_gives_distinct_live_handles") {
  Registry registry;
  std::unordered_set<Entity> seen;
  std::vector<Entity> entities;
  for (int i = 0; i < 1000; ++i) {
    Entity const entity = registry.create();
    entities.push_back(entity);
    seen.insert(entity);
  }
  CHECK(seen.size() == 1000);
  CHECK(registry.aliveCount() == 1000);
  for (Entity const entity : entities) {
    CHECK(registry.isAlive(entity));
  }
  CHECK(!registry.isAlive(Entity::null()));
  CHECK(Entity::null().isNull());
  CHECK(!entities.front().isNull());
}

TEST_CASE("a_destroyed_handle_stays_dead_when_its_slot_is_reused") {
  Registry registry;
  Entity const first = registry.create();
  registry.destroy(first);
  CHECK(!registry.isAlive(first));
  CHECK(registry.aliveCount() == 0);

  Entity const second = registry.create();
  CHECK(second.index == first.index);
  CHECK(second.generation != first.generation);
  CHECK(registry.isAlive(second));
  CHECK(!registry.isAlive(first));

  // A handle forged for the generation a freed slot is waiting at is not alive either.
  registry.destroy(second);
  Entity const forged{.index = second.index, .generation = second.generation + 1};
  CHECK(!registry.isAlive(forged));
  CHECK(!registry.isAlive(second));
}

TEST_CASE("a_stale_handle_cannot_reach_the_components_of_the_slot_s_new_entity") {
  Registry registry;
  Entity const old = registry.create();
  registry.add<Position>(old, 1.0f, 2.0f);
  registry.destroy(old);

  Entity const fresh = registry.create();
  CHECK(fresh.index == old.index);
  CHECK(!registry.has<Position>(fresh));
  registry.add<Position>(fresh, 9.0f, 9.0f);

  CHECK(registry.tryGet<Position>(old) == nullptr);
  CHECK(!registry.has<Position>(old));
  CHECK(!registry.remove<Position>(old));
  CHECK(registry.has<Position>(fresh));
  CHECK(registry.get<Position>(fresh).x == 9.0f);
}

TEST_CASE("add_get_has_and_remove") {
  Registry registry;
  Entity const entity = registry.create();
  CHECK(!registry.has<Position>(entity));
  CHECK(registry.tryGet<Position>(entity) == nullptr);
  CHECK(!registry.remove<Position>(entity));

  Position &added = registry.add<Position>(entity, 3.0f, 4.0f);
  CHECK(added.x == 3.0f);
  CHECK(added.y == 4.0f);
  registry.add<Name>(entity, Name{"crane"});
  registry.add<Marker>(entity);

  CHECK(registry.has<Position>(entity));
  CHECK(registry.has<Name>(entity));
  CHECK(registry.has<Marker>(entity));
  CHECK(!registry.has<Velocity>(entity));
  CHECK(registry.get<Position>(entity).y == 4.0f);
  CHECK(registry.get<Name>(entity).text == "crane");

  registry.get<Position>(entity).x = 7.0f;
  CHECK(registry.tryGet<Position>(entity)->x == 7.0f);

  Registry const &readOnly = registry;
  CHECK(readOnly.has<Position>(entity));
  CHECK(readOnly.get<Position>(entity).x == 7.0f);
  CHECK(readOnly.tryGet<Velocity>(entity) == nullptr);

  CHECK(registry.remove<Position>(entity));
  CHECK(!registry.has<Position>(entity));
  CHECK(!registry.remove<Position>(entity));
  CHECK(registry.has<Name>(entity));
  CHECK(registry.isAlive(entity));
}

TEST_CASE("removing_components_keeps_the_others_intact") {
  // Every removal order exercises a different swap in the packed array.
  for (int removedFirst = 0; removedFirst < 5; ++removedFirst) {
    for (int removedSecond = 0; removedSecond < 5; ++removedSecond) {
      if (removedFirst == removedSecond) {
        continue;
      }
      Registry registry;
      std::vector<Entity> entities;
      for (int i = 0; i < 5; ++i) {
        Entity const entity = registry.create();
        entities.push_back(entity);
        registry.add<Position>(entity, static_cast<float>(i), static_cast<float>(10 * i));
      }
      CHECK(registry.remove<Position>(entities[removedFirst]));
      CHECK(registry.remove<Position>(entities[removedSecond]));
      for (int i = 0; i < 5; ++i) {
        bool const removed = i == removedFirst || i == removedSecond;
        CHECK(registry.has<Position>(entities[i]) == !removed);
        if (!removed) {
          CHECK(registry.get<Position>(entities[i]).x == static_cast<float>(i));
          CHECK(registry.get<Position>(entities[i]).y == static_cast<float>(10 * i));
        }
      }
      CHECK(countView<Position>(registry) == 3);
    }
  }
}

TEST_CASE("a_view_returns_exactly_the_entities_that_have_all_the_types") {
  Registry registry;
  std::vector<Entity> entities;
  for (int i = 0; i < 60; ++i) {
    Entity const entity = registry.create();
    entities.push_back(entity);
    if (i % 2 == 0) {
      registry.add<Position>(entity, static_cast<float>(i), 0.0f);
    }
    if (i % 3 == 0) {
      registry.add<Velocity>(entity, 1.0f, static_cast<float>(i));
    }
  }

  std::set<std::uint32_t> expected;
  for (int i = 0; i < 60; i += 6) {
    expected.insert(entities[i].index);
  }

  std::set<std::uint32_t> positionFirst;
  for (auto [entity, position, velocity] : registry.view<Position, Velocity>()) {
    positionFirst.insert(entity.index);
    CHECK(position.x == static_cast<float>(entity.index));
    CHECK(velocity.dy == static_cast<float>(entity.index));
    CHECK(registry.isAlive(entity));
  }
  std::set<std::uint32_t> velocityFirst;
  for (auto [entity, velocity, position] : registry.view<Velocity, Position>()) {
    velocityFirst.insert(entity.index);
    (void)velocity;
    (void)position;
  }
  CHECK(positionFirst == expected);
  CHECK(velocityFirst == expected);
  CHECK(countView<Position>(registry) == 30);
  CHECK(countView<Velocity>(registry) == 20);
  CHECK(countView<Position, Velocity, Name>(registry) == 0);
}

TEST_CASE("a_view_hands_out_live_references") {
  Registry registry;
  for (int i = 0; i < 10; ++i) {
    registry.add<Position>(registry.create(), static_cast<float>(i), 0.0f);
  }
  for (auto [entity, position] : registry.view<Position>()) {
    (void)entity;
    position.y = position.x * 2.0f;
  }
  for (auto [entity, position] : registry.view<Position>()) {
    CHECK(registry.get<Position>(entity).y == position.x * 2.0f);
  }
}

TEST_CASE("a_view_over_a_type_nobody_has_is_empty") {
  Registry registry;
  Entity const entity = registry.create();
  registry.add<Position>(entity);
  CHECK(countView<Velocity>(registry) == 0);
  CHECK(countView<Position, Velocity>(registry) == 0);
  CHECK(countView<Position>(registry) == 1);
}

TEST_CASE("components_of_other_types_can_be_added_while_a_view_runs") {
  Registry registry;
  for (int i = 0; i < 100; ++i) {
    registry.add<Position>(registry.create());
  }
  for (auto [entity, position] : registry.view<Position>()) {
    (void)position;
    registry.add<Velocity>(entity, 1.0f, 1.0f);
  }
  CHECK(countView<Velocity>(registry) == 100);
  CHECK(countView<Position, Velocity>(registry) == 100);
}

TEST_CASE("destroy_removes_every_component") {
  Registry registry;
  Entity const kept = registry.create();
  Entity const doomed = registry.create();
  registry.add<Position>(kept);
  registry.add<Velocity>(kept);
  registry.add<Position>(doomed);
  registry.add<Velocity>(doomed);
  registry.add<Name>(doomed, Name{"gone"});
  registry.add<Marker>(doomed);

  registry.destroy(doomed);

  CHECK(registry.aliveCount() == 1);
  CHECK(countView<Position>(registry) == 1);
  CHECK(countView<Velocity>(registry) == 1);
  CHECK(countView<Name>(registry) == 0);
  CHECK(countView<Marker>(registry) == 0);
  CHECK(registry.has<Position>(kept));
}

TEST_CASE("non_trivial_components_are_constructed_and_destroyed_exactly_once") {
  CHECK(Tracked::live == 0);
  {
    Registry registry;
    std::vector<Entity> entities;
    for (int i = 0; i < 100; ++i) {
      Entity const entity = registry.create();
      entities.push_back(entity);
      registry.add<Tracked>(entity, i);
      registry.add<Name>(entity, Name{std::string(40, 'a') + std::to_string(i)});
    }
    CHECK(Tracked::live == 100);

    for (int i = 0; i < 100; i += 3) {
      CHECK(registry.remove<Tracked>(entities[i]));
    }
    CHECK(Tracked::live == 66);
    for (int i = 1; i < 100; i += 3) {
      registry.destroy(entities[i]);
    }
    CHECK(Tracked::live == 33);

    for (int i = 2; i < 100; i += 3) {
      CHECK(registry.get<Tracked>(entities[i]).value == i);
      CHECK(registry.get<Name>(entities[i]).text == std::string(40, 'a') + std::to_string(i));
    }
  }
  CHECK(Tracked::live == 0);
}

TEST_CASE("a_registry_can_be_moved") {
  Registry first;
  Entity const entity = first.create();
  first.add<Position>(entity, 5.0f, 6.0f);

  Registry second = std::move(first);
  CHECK(second.isAlive(entity));
  CHECK(second.get<Position>(entity).x == 5.0f);
  CHECK(countView<Position>(second) == 1);
}

TEST_CASE("randomized_registry_operations_match_a_plain_model") {
  struct Model {
    std::optional<float> position;
    std::optional<float> velocity;
    std::optional<int> tracked;
  };

  CHECK(Tracked::live == 0);
  {
    std::mt19937_64 random(0xEC5);
    Registry registry;
    std::vector<Entity> alive;
    std::vector<Entity> dead;
    std::unordered_map<Entity, Model> model;
    int nextValue = 0;

    auto verify = [&]() {
      CHECK(registry.aliveCount() == alive.size());
      std::size_t positions = 0;
      std::size_t velocities = 0;
      std::size_t tracked = 0;
      std::size_t positionsAndVelocities = 0;
      for (Entity const entity : alive) {
        Model const &expected = model.at(entity);
        CHECK(registry.isAlive(entity));
        CHECK(registry.has<Position>(entity) == expected.position.has_value());
        CHECK(registry.has<Velocity>(entity) == expected.velocity.has_value());
        CHECK(registry.has<Tracked>(entity) == expected.tracked.has_value());
        if (expected.position) {
          CHECK(registry.get<Position>(entity).x == *expected.position);
          ++positions;
        }
        if (expected.velocity) {
          CHECK(registry.get<Velocity>(entity).dx == *expected.velocity);
          ++velocities;
        }
        if (expected.tracked) {
          CHECK(registry.get<Tracked>(entity).value == *expected.tracked);
          ++tracked;
        }
        if (expected.position && expected.velocity) {
          ++positionsAndVelocities;
        }
      }
      CHECK(countView<Position>(registry) == positions);
      CHECK(countView<Velocity>(registry) == velocities);
      CHECK(countView<Tracked>(registry) == tracked);
      CHECK(countView<Position, Velocity>(registry) == positionsAndVelocities);
      CHECK(static_cast<std::size_t>(Tracked::live) == tracked);
      for (std::size_t i = 0; i < dead.size() && i < 200; ++i) {
        CHECK(!registry.isAlive(dead[dead.size() - 1 - i]));
      }
    };

    for (int step = 0; step < 100'000; ++step) {
      unsigned const roll = static_cast<unsigned>(random() % 100);
      if (alive.empty() || roll < 15) {
        Entity const entity = registry.create();
        alive.push_back(entity);
        model[entity] = Model{};
      } else if (roll < 22) {
        std::size_t const pick = random() % alive.size();
        Entity const entity = alive[pick];
        alive[pick] = alive.back();
        alive.pop_back();
        model.erase(entity);
        registry.destroy(entity);
        dead.push_back(entity);
        CHECK(!registry.isAlive(entity));
      } else {
        Entity const entity = alive[random() % alive.size()];
        Model &expected = model.at(entity);
        bool const rewrite = random() % 4 == 0;
        switch (random() % 3) {
        case 0:
          if (!expected.position) {
            float const value = static_cast<float>(nextValue++);
            registry.add<Position>(entity, value, 0.0f);
            expected.position = value;
          } else if (rewrite) {
            float const value = static_cast<float>(nextValue++);
            registry.get<Position>(entity).x = value;
            expected.position = value;
          } else {
            CHECK(registry.remove<Position>(entity));
            expected.position.reset();
          }
          break;
        case 1:
          if (!expected.velocity) {
            float const value = static_cast<float>(nextValue++);
            registry.add<Velocity>(entity, value, 0.0f);
            expected.velocity = value;
          } else if (rewrite) {
            float const value = static_cast<float>(nextValue++);
            registry.get<Velocity>(entity).dx = value;
            expected.velocity = value;
          } else {
            CHECK(registry.remove<Velocity>(entity));
            expected.velocity.reset();
          }
          break;
        default:
          if (!expected.tracked) {
            int const value = nextValue++;
            registry.add<Tracked>(entity, value);
            expected.tracked = value;
          } else if (rewrite) {
            int const value = nextValue++;
            registry.get<Tracked>(entity).value = value;
            expected.tracked = value;
          } else {
            CHECK(registry.remove<Tracked>(entity));
            expected.tracked.reset();
          }
          break;
        }
      }
      if (step % 5000 == 0) {
        verify();
      }
    }
    verify();

    for (Entity const entity : alive) {
      registry.destroy(entity);
    }
    CHECK(registry.aliveCount() == 0);
    CHECK(countView<Position>(registry) == 0);
    CHECK(Tracked::live == 0);
  }
  CHECK(Tracked::live == 0);
}
