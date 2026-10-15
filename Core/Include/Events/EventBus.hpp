#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "Events/Subscription.hpp"

namespace events {

namespace detail {

/**
 * @brief Hand out the next event type id. Ids are process-wide and dense, so a bus keeps its listener lists
 * in a plain array indexed by them. (The component type ids of the ECS use the same trick; the helper is
 * duplicated rather than shared until a third place needs it.)
 */
inline std::size_t nextEventTypeId() noexcept {
  static std::atomic<std::size_t> counter{0};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

/**
 * @brief The id of an event type: assigned on first use, the same for every bus.
 */
template <typename E> std::size_t eventTypeId() noexcept {
  static std::size_t const id = nextEventTypeId();
  return id;
}

/**
 * @brief The type-erased face of the listeners of one event type.
 */
class ChannelBase {
public:
  virtual ~ChannelBase() = default;

  /**
   * @brief Stop calling a listener. It stays in storage until the next sweep() so that a dispatch that is
   * running keeps valid indices and never destroys a listener that is in the middle of a call.
   * @param id The listener's id.
   * @return True if there was an active listener with that id.
   */
  virtual bool deactivate(std::uint64_t id) noexcept = 0;

  /**
   * @brief Destroy the deactivated listeners.
   */
  virtual void sweep() = 0;

  bool sweepPending = false;
};

/**
 * @brief The listeners of one event type, in subscription order.
 */
template <typename E> class Channel final : public ChannelBase {
public:
  using Listener = std::move_only_function<void(E const &)>;

  struct Entry {
    std::uint64_t id;
    // Behind a pointer so that growing the list while a listener runs does not move the running object.
    std::unique_ptr<Listener> listener;
    bool active;
  };

  bool deactivate(std::uint64_t id) noexcept override {
    for (Entry &entry : entries) {
      if (entry.id == id && entry.active) {
        entry.active = false;
        return true;
      }
    }
    return false;
  }

  void sweep() override {
    std::erase_if(entries, [](Entry const &entry) { return !entry.active; });
    sweepPending = false;
  }

  std::vector<Entry> entries;
};

/**
 * @brief Everything a bus owns, kept behind a shared pointer so that subscriptions can watch it weakly.
 */
struct BusState {
  /**
   * @brief Register a listener for an event type.
   * @return The listener's id.
   */
  template <typename E, typename F> std::uint64_t add(F &&listener) {
    std::size_t const index = eventTypeId<E>();
    if (index >= channels.size()) {
      channels.resize(index + 1);
    }
    if (!channels[index]) {
      channels[index] = std::make_unique<Channel<E>>();
    }
    auto &channel = static_cast<Channel<E> &>(*channels[index]);
    std::uint64_t const id = nextListenerId++;
    channel.entries.push_back({id, std::make_unique<typename Channel<E>::Listener>(std::forward<F>(listener)), true});
    return id;
  }

  /**
   * @brief Queue an event for the next dispatch.
   * @tparam E The event type, which picks the listeners.
   * @param event What to store: moved in if it is an rvalue, copied otherwise.
   */
  template <typename E, typename Argument> void enqueue(Argument &&event) {
    queue.push_back([this, held = E(std::forward<Argument>(event))]() { deliver<E>(held); });
  }

  /**
   * @brief Call the listeners of an event type, in subscription order, with an event.
   *
   * Listeners that subscribe while this runs are not called for this event, and listeners that are
   * deactivated while it runs are skipped for the rest of it.
   */
  template <typename E> void deliver(E const &event) {
    std::size_t const index = eventTypeId<E>();
    if (index >= channels.size() || !channels[index]) {
      return;
    }
    auto &channel = static_cast<Channel<E> &>(*channels[index]);
    std::size_t const count = channel.entries.size();
    for (std::size_t i = 0; i < count; ++i) {
      // A listener may subscribe (the list grows, so an entry reference would dangle) or unsubscribe (the
      // entry is only marked, and erased after the dispatch), so look the entry up again each time.
      if (!channel.entries[i].active) {
        continue;
      }
      typename Channel<E>::Listener *const listener = channel.entries[i].listener.get();
      (*listener)(event);
    }
  }

  void unsubscribe(std::size_t channel, std::uint64_t id) noexcept;
  void dispatch();

  std::vector<std::unique_ptr<ChannelBase>> channels;
  std::vector<std::move_only_function<void()>> queue;
  std::uint64_t nextListenerId = 1;
  int dispatching = 0;
  bool sweepNeeded = false;
};

} // namespace detail

/**
 * @brief Lets one part of the engine tell the others that something happened, without knowing who listens.
 *
 * An event is any plain struct (copyable or just movable); listeners are subscribed per event type and get
 * the event by const reference. Delivery is queued: publish() only stores the event, and dispatch() delivers
 * everything stored, at one defined point of the frame, so what happens does not depend on who published
 * first or from where.
 *
 * Order is deterministic: events are delivered in the order they were published, across types too, and each
 * event goes to its listeners in the order they subscribed.
 *
 * Re-entrancy: an event published from inside a listener waits for the next dispatch(), so a listener that
 * republishes cannot loop. A listener subscribed during a dispatch hears the events delivered after it
 * subscribed. A listener unsubscribed during a dispatch is not called again in it. Calling dispatch() from
 * inside a listener is a bug (debug builds assert).
 *
 * Not thread-safe: one thread at a time may use a bus. Listeners must not throw.
 */
class EventBus {
public:
  EventBus() : state(std::make_shared<detail::BusState>()) {}

  EventBus(EventBus const &) = delete;
  EventBus &operator=(EventBus const &) = delete;

  /**
   * Movable: subscriptions follow the bus. A moved-from bus is empty and may only be destroyed or assigned.
   */
  EventBus(EventBus &&) noexcept = default;
  EventBus &operator=(EventBus &&) noexcept = default;

  /**
   * @brief Listen for an event type.
   * @tparam E The event type.
   * @param listener Anything callable with `E const &`. It is stored in the bus.
   * @return The subscription. Keep it: the listener is removed when it is destroyed.
   */
  template <typename E, typename F> [[nodiscard]] Subscription subscribe(F &&listener) {
    static_assert(std::is_object_v<E> && !std::is_const_v<E>, "an event type must be a plain, non-const object type");
    static_assert(std::is_invocable_v<std::decay_t<F> &, E const &>, "a listener must be callable with `E const &`");
    std::uint64_t const id = state->template add<E>(std::forward<F>(listener));
    return Subscription(state, detail::eventTypeId<E>(), id);
  }

  /**
   * @brief Store an event for the next dispatch().
   * @param event The event, by value or moved in. Its type picks the listeners.
   */
  template <typename E> void publish(E &&event) {
    using Event = std::remove_cvref_t<E>;
    static_assert(std::is_object_v<Event> && std::is_move_constructible_v<Event>,
                  "an event type must be a movable object type");
    state->template enqueue<Event>(std::forward<E>(event));
    // (Event is given explicitly and the argument is deduced, so that lvalues are copied, not rejected.)
  }

  /**
   * @brief Deliver every event published so far, in order, to the listeners.
   */
  void dispatch() { state->dispatch(); }

  /**
   * @brief Count the events waiting for the next dispatch().
   */
  std::size_t pendingCount() const noexcept { return state->queue.size(); }

private:
  std::shared_ptr<detail::BusState> state;
};

} // namespace events
