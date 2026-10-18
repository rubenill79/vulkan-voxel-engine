#include "Events/EventBus.hpp"

#include "Assert/Assert.hpp"
#include "Profiler/Profiler.hpp"

namespace events {

void Subscription::reset() noexcept {
  if (id != 0) {
    if (std::shared_ptr<detail::BusState> const bus = state.lock()) {
      bus->unsubscribe(channel, id);
    }
  }
  state.reset();
  id = 0;
}

namespace detail {

void BusState::unsubscribe(std::size_t channel, std::uint64_t id) noexcept {
  if (channel >= channels.size() || !channels[channel]) {
    return;
  }
  ChannelBase &target = *channels[channel];
  if (!target.deactivate(id)) {
    return;
  }
  if (dispatching == 0) {
    target.sweep();
  } else {
    target.sweepPending = true;
    sweepNeeded = true;
  }
}

void BusState::dispatch() {
  ENGINE_ASSERT(dispatching == 0, "dispatch() called from inside a listener");
  if (dispatching != 0) {
    return;
  }
  ENGINE_ZONE("events.dispatch");

  // Events published while this runs go into the (now empty) queue, so they wait for the next dispatch.
  std::vector<std::move_only_function<void()>> batch;
  batch.swap(queue);

  // Restores the counter and destroys the listeners that were unsubscribed during the dispatch, also if a
  // listener throws (which it must not; the events after it in the batch are then dropped).
  struct Scope {
    BusState &bus;
    explicit Scope(BusState &owner) : bus(owner) { ++bus.dispatching; }
    ~Scope() {
      --bus.dispatching;
      if (bus.dispatching == 0 && bus.sweepNeeded) {
        bus.sweepNeeded = false;
        for (std::unique_ptr<ChannelBase> const &channel : bus.channels) {
          if (channel && channel->sweepPending) {
            channel->sweep();
          }
        }
      }
    }
  } const scope(*this);

  for (std::move_only_function<void()> &deliver : batch) {
    deliver();
  }
}

} // namespace detail

} // namespace events
