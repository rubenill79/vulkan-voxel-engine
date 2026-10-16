#include <cstddef>
#include <memory>
#include <random>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Events/EventBus.hpp"

namespace {

using events::EventBus;
using events::Subscription;

struct Ping {
  int value;
};

struct Pong {
  int value;
};

struct Other {
  int value;
};

// Only used by one test, so that its type id is higher than the ones of the types used before it: the bus
// has to grow its list of channels while a dispatch is running.
struct Fresh {
  int value;
};

// Move-only: neither the event nor its storage in the queue may need a copy.
struct Payload {
  std::unique_ptr<int> data;
};

struct Record {
  int listener;
  int type;
  int value;

  bool operator==(Record const &) const = default;
};

template <typename E> Subscription listen(EventBus &bus, int listener, int type, std::vector<Record> &log) {
  return bus.subscribe<E>([&log, listener, type](E const &event) { log.push_back({listener, type, event.value}); });
}

} // namespace

TEST_CASE("nothing_is_delivered_before_dispatch") {
  EventBus bus;
  int calls = 0;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &) { ++calls; });

  bus.publish(Ping{1});
  CHECK(calls == 0);
  CHECK(bus.pendingCount() == 1);

  bus.dispatch();
  CHECK(calls == 1);
  CHECK(bus.pendingCount() == 0);

  bus.dispatch();
  CHECK(calls == 1);
}

TEST_CASE("listeners_are_called_in_subscription_order") {
  EventBus bus;
  std::vector<int> order;
  Subscription a = bus.subscribe<Ping>([&](Ping const &) { order.push_back(1); });
  Subscription b = bus.subscribe<Ping>([&](Ping const &) { order.push_back(2); });
  Subscription c = bus.subscribe<Ping>([&](Ping const &) { order.push_back(3); });

  bus.publish(Ping{0});
  bus.dispatch();

  CHECK((order == std::vector<int>{1, 2, 3}));
}

TEST_CASE("events_are_delivered_in_publish_order_across_types") {
  EventBus bus;
  std::vector<Record> log;
  Subscription ping = listen<Ping>(bus, 1, 0, log);
  Subscription pong = listen<Pong>(bus, 2, 1, log);

  bus.publish(Ping{10});
  bus.publish(Pong{20});
  bus.publish(Ping{30});
  bus.publish(Pong{40});
  bus.dispatch();

  CHECK((log == std::vector<Record>{{1, 0, 10}, {2, 1, 20}, {1, 0, 30}, {2, 1, 40}}));
}

TEST_CASE("a_listener_only_hears_its_own_type") {
  EventBus bus;
  int pings = 0;
  int pongs = 0;
  Subscription ping = bus.subscribe<Ping>([&](Ping const &) { ++pings; });
  Subscription pong = bus.subscribe<Pong>([&](Pong const &) { ++pongs; });

  bus.publish(Ping{1});
  bus.publish(Ping{2});
  bus.publish(Pong{3});
  bus.dispatch();

  CHECK(pings == 2);
  CHECK(pongs == 1);
}

TEST_CASE("an_event_nobody_listens_to_is_dropped") {
  EventBus bus;
  bus.publish(Ping{1});
  bus.publish(Other{2});
  bus.dispatch();
  CHECK(bus.pendingCount() == 0);

  // A type that had a listener once, and has none now.
  {
    Subscription gone = bus.subscribe<Ping>([](Ping const &) {});
  }
  bus.publish(Ping{3});
  bus.dispatch();
  CHECK(bus.pendingCount() == 0);
}

TEST_CASE("events_can_be_published_as_lvalues_const_or_not") {
  EventBus bus;
  std::vector<int> seen;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &event) { seen.push_back(event.value); });

  Ping mutableEvent{1};
  Ping const constEvent{2};
  bus.publish(mutableEvent);
  bus.publish(constEvent);
  mutableEvent.value = 99; // the queue holds a copy, taken at publish time
  bus.dispatch();

  CHECK((seen == std::vector<int>{1, 2}));
}

TEST_CASE("destroying_a_subscription_removes_the_listener") {
  EventBus bus;
  int calls = 0;
  {
    Subscription subscription = bus.subscribe<Ping>([&](Ping const &) { ++calls; });
    CHECK(subscription.isActive());
    bus.publish(Ping{1});
    bus.dispatch();
    CHECK(calls == 1);
  }
  bus.publish(Ping{2});
  bus.dispatch();
  CHECK(calls == 1);
}

TEST_CASE("reset_removes_the_listener_and_can_be_repeated") {
  EventBus bus;
  int calls = 0;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &) { ++calls; });

  subscription.reset();
  subscription.reset();
  CHECK(!subscription.isActive());

  bus.publish(Ping{1});
  bus.dispatch();
  CHECK(calls == 0);
}

TEST_CASE("an_event_published_before_unsubscribing_is_not_delivered_afterwards") {
  EventBus bus;
  int calls = 0;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &) { ++calls; });

  bus.publish(Ping{1});
  subscription.reset();
  bus.dispatch();

  CHECK(calls == 0);
}

TEST_CASE("publish_inside_a_listener_waits_for_the_next_dispatch") {
  EventBus bus;
  std::vector<int> seen;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &event) {
    seen.push_back(event.value);
    if (event.value < 2) {
      bus.publish(Ping{event.value + 1});
    }
  });

  bus.publish(Ping{0});
  bus.dispatch();
  CHECK((seen == std::vector<int>{0}));
  CHECK(bus.pendingCount() == 1);

  bus.dispatch();
  CHECK((seen == std::vector<int>{0, 1}));

  bus.dispatch();
  CHECK((seen == std::vector<int>{0, 1, 2}));
  CHECK(bus.pendingCount() == 0);
}

TEST_CASE("a_listener_that_always_republishes_cannot_loop_a_dispatch") {
  EventBus bus;
  int calls = 0;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &event) {
    ++calls;
    bus.publish(Ping{event.value});
  });

  bus.publish(Ping{1});
  bus.dispatch();

  CHECK(calls == 1);
  CHECK(bus.pendingCount() == 1);
}

TEST_CASE("unsubscribing_another_listener_during_a_dispatch_takes_effect_at_once") {
  EventBus bus;
  std::vector<int> calls;
  Subscription second;
  Subscription first = bus.subscribe<Ping>([&](Ping const &) {
    calls.push_back(1);
    second.reset();
  });
  second = bus.subscribe<Ping>([&](Ping const &) { calls.push_back(2); });
  Subscription third = bus.subscribe<Ping>([&](Ping const &) { calls.push_back(3); });

  bus.publish(Ping{0});
  bus.publish(Ping{0});
  bus.dispatch();

  // The second listener is skipped for the rest of the dispatch, including the second event.
  CHECK((calls == std::vector<int>{1, 3, 1, 3}));
  CHECK(!second.isActive());
}

TEST_CASE("a_listener_can_unsubscribe_itself_and_is_destroyed_after_the_dispatch") {
  EventBus bus;
  std::weak_ptr<int> watcher;
  Subscription subscription;
  int calls = 0;
  bool aliveAfterReset = false;
  {
    std::shared_ptr<int> token = std::make_shared<int>(1);
    watcher = token;
    subscription = bus.subscribe<Ping>([&, token](Ping const &) {
      ++calls;
      subscription.reset();
      // The closure is still being executed, so it must still exist (its copy of the token is alive).
      aliveAfterReset = token.use_count() > 0 && !watcher.expired();
    });
  }
  CHECK(!watcher.expired());

  bus.publish(Ping{1});
  bus.publish(Ping{2});
  bus.dispatch();

  CHECK(calls == 1);
  CHECK(aliveAfterReset);
  CHECK(watcher.expired());
}

TEST_CASE("a_listener_subscribed_during_a_dispatch_hears_only_later_events") {
  EventBus bus;
  std::vector<Subscription> late;
  std::vector<int> lateSeen;
  bool subscribed = false;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &) {
    if (!subscribed) {
      subscribed = true;
      late.push_back(bus.subscribe<Ping>([&](Ping const &event) { lateSeen.push_back(event.value); }));
    }
  });

  bus.publish(Ping{1});
  bus.publish(Ping{2});
  bus.publish(Ping{3});
  bus.dispatch();

  CHECK((lateSeen == std::vector<int>{2, 3}));
}

TEST_CASE("subscribing_to_a_new_type_during_a_dispatch_works") {
  EventBus bus;
  std::vector<Subscription> late;
  std::vector<int> seen;
  Subscription subscription = bus.subscribe<Ping>([&](Ping const &) {
    late.push_back(bus.subscribe<Fresh>([&](Fresh const &event) { seen.push_back(event.value); }));
  });

  bus.publish(Ping{1});
  bus.publish(Fresh{10});
  bus.dispatch();
  CHECK((seen == std::vector<int>{10}));

  bus.publish(Fresh{20});
  bus.dispatch();
  CHECK((seen == std::vector<int>{10, 20}));
}

TEST_CASE("a_moved_subscription_keeps_the_listener") {
  EventBus bus;
  int calls = 0;
  Subscription original = bus.subscribe<Ping>([&](Ping const &) { ++calls; });

  Subscription moved = std::move(original);
  CHECK(!original.isActive());
  CHECK(moved.isActive());
  original.reset(); // harmless: it holds nothing now

  bus.publish(Ping{1});
  bus.dispatch();
  CHECK(calls == 1);
}

TEST_CASE("assigning_over_a_subscription_removes_its_old_listener") {
  EventBus bus;
  int oldCalls = 0;
  int newCalls = 0;
  Subscription target = bus.subscribe<Ping>([&](Ping const &) { ++oldCalls; });
  Subscription source = bus.subscribe<Ping>([&](Ping const &) { ++newCalls; });

  target = std::move(source);

  bus.publish(Ping{1});
  bus.dispatch();
  CHECK(oldCalls == 0);
  CHECK(newCalls == 1);
}

TEST_CASE("a_subscription_that_outlives_the_bus_is_harmless") {
  std::weak_ptr<int> watcher;
  Subscription subscription;
  {
    EventBus bus;
    std::shared_ptr<int> token = std::make_shared<int>(1);
    watcher = token;
    subscription = bus.subscribe<Ping>([token](Ping const &) { (void)token; });
    CHECK(subscription.isActive());
  }
  // The bus took the listener, and its closure, with it.
  CHECK(watcher.expired());
  CHECK(!subscription.isActive());
  subscription.reset();
}

TEST_CASE("a_moved_bus_keeps_its_listeners_and_subscriptions") {
  EventBus first;
  int calls = 0;
  Subscription subscription = first.subscribe<Ping>([&](Ping const &) { ++calls; });
  first.publish(Ping{1});

  EventBus second = std::move(first);
  CHECK(subscription.isActive());
  CHECK(second.pendingCount() == 1);

  second.dispatch();
  CHECK(calls == 1);

  subscription.reset();
  second.publish(Ping{2});
  second.dispatch();
  CHECK(calls == 1);
}

TEST_CASE("move_only_events_and_listeners_work") {
  EventBus bus;
  int sum = 0;
  Subscription subscription = bus.subscribe<Payload>([&sum, owned = std::make_unique<int>(3)](Payload const &event) {
    sum += *event.data + *owned;
  });

  bus.publish(Payload{std::make_unique<int>(7)});
  bus.publish(Payload{std::make_unique<int>(1)});
  bus.dispatch();

  CHECK(sum == (7 + 3) + (1 + 3));
}

// A random mix of subscribing, unsubscribing (by reset and by destruction), publishing and dispatching,
// checked against a plain model: the calls the bus makes must be exactly the ones the rules predict, in
// the same order.
TEST_CASE("randomized_event_bus_operations_match_a_plain_model") {
  struct Live {
    int id;
    int type;
    Subscription subscription;
  };

  std::mt19937 rng(0xEB5);
  EventBus bus;
  std::vector<Record> actual;
  std::vector<Record> expected;
  std::vector<Live> live; // in subscription order
  std::vector<std::pair<int, int>> queued; // (type, value) in publish order
  int nextId = 1;
  int nextValue = 1;
  bool ok = true;

  auto dispatchAndCompare = [&]() {
    for (auto const &[type, value] : queued) {
      for (Live const &listener : live) {
        if (listener.type == type) {
          expected.push_back({listener.id, type, value});
        }
      }
    }
    queued.clear();
    bus.dispatch();
    if (actual != expected) {
      ok = false;
    }
    actual.clear();
    expected.clear();
  };

  for (int step = 0; step < 20000 && ok; ++step) {
    unsigned const operation = rng() % 10;
    if (operation < 3) {
      int const type = static_cast<int>(rng() % 3);
      int const id = nextId++;
      Subscription subscription = type == 0   ? listen<Ping>(bus, id, type, actual)
                                  : type == 1 ? listen<Pong>(bus, id, type, actual)
                                              : listen<Other>(bus, id, type, actual);
      live.push_back({id, type, std::move(subscription)});
    } else if (operation < 5) {
      if (!live.empty()) {
        std::size_t const index = rng() % live.size();
        if ((rng() & 1u) != 0) {
          live[index].subscription.reset();
        }
        live.erase(live.begin() + static_cast<std::ptrdiff_t>(index));
      }
    } else if (operation < 8) {
      int const type = static_cast<int>(rng() % 3);
      int const value = nextValue++;
      if (type == 0) {
        bus.publish(Ping{value});
      } else if (type == 1) {
        bus.publish(Pong{value});
      } else {
        bus.publish(Other{value});
      }
      queued.emplace_back(type, value);
    } else {
      dispatchAndCompare();
    }
  }
  if (ok) {
    dispatchAndCompare();
  }

  CHECK(ok);
  CHECK(bus.pendingCount() == 0);
}
