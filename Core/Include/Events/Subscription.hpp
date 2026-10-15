#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace events {

class EventBus;

namespace detail {
struct BusState;
}

/**
 * @brief A listener's registration on an EventBus: destroying it, or calling reset(), removes the listener.
 *
 * Keep it as long as the listener should hear events, typically as a member of whatever owns the listener.
 * It is move-only. It watches the bus weakly, so one that outlives its bus is harmless.
 */
class Subscription {
public:
  Subscription() = default;
  ~Subscription() { reset(); }

  Subscription(Subscription const &) = delete;
  Subscription &operator=(Subscription const &) = delete;

  Subscription(Subscription &&other) noexcept
      : state(std::move(other.state)), channel(other.channel), id(std::exchange(other.id, 0)) {}

  Subscription &operator=(Subscription &&other) noexcept {
    if (this != &other) {
      reset();
      state = std::move(other.state);
      channel = other.channel;
      id = std::exchange(other.id, 0);
    }
    return *this;
  }

  /**
   * @brief Remove the listener from the bus. Does nothing if it is already removed or the bus is gone.
   *
   * Called from inside a listener during a dispatch, the removal takes effect at once: the listener is not
   * called again for the rest of that dispatch, and is destroyed when the dispatch ends.
   */
  void reset() noexcept;

  /**
   * @brief Check if the listener is still registered.
   * @return False for an empty or reset subscription and once the bus is gone.
   */
  bool isActive() const noexcept { return id != 0 && !state.expired(); }

private:
  friend class EventBus;

  Subscription(std::weak_ptr<detail::BusState> busState, std::size_t channelIndex, std::uint64_t listenerId) noexcept
      : state(std::move(busState)), channel(channelIndex), id(listenerId) {}

  std::weak_ptr<detail::BusState> state;
  std::size_t channel = 0;
  std::uint64_t id = 0;
};

} // namespace events
