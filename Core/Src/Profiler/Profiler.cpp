#include "Profiler/Profiler.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <memory>
#include <mutex>
#include <ranges>
#include <unordered_map>

#include "Logging/Log.hpp"
#include "Platform/Thread.hpp"

namespace profiler {

namespace {

logging::Channel const channel{"profiler"};

/**
 * One zone in a ring. The fields are atomics so that a capture may read a slot while its thread writes it without that
 * being a data race; every access is relaxed, and the order comes from the fences in `push` and `copyWindow`.
 */
struct Slot {
  std::atomic<std::uint64_t> begin{0};
  std::atomic<std::uint64_t> end{0};
  std::atomic<char const *> name{nullptr};
};

/** What `copyWindow` read from a ring: the newest zones that were safe, oldest first (the order they ended in). */
struct RawZone {
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
  char const *name = nullptr;
};

/**
 * The ring of one thread. Only that thread writes it (`push`); `capture` and `stats` read it under the registry's lock,
 * without stopping the writer.
 *
 * Zone number n lives in slot n % capacity, and `head` is how many zones have been published. A reader copies the zones it
 * wants, then looks at `head` again: the writer, at most one zone ahead of what it published, can only have been writing
 * slot (head % capacity), and every slot it wrote since the first look is a zone older than `head - capacity + 1`, so the
 * reader keeps only the zones newer than that. (This is a seqlock whose sequence number is the zone count.)
 */
struct ThreadBuffer {
  ThreadBuffer(std::size_t capacity_, std::uint32_t serial_, std::string name_)
      : slots(std::make_unique<Slot[]>(capacity_)), capacity(capacity_), serial(serial_), name(std::move(name_)) {}

  /** The thread's own: publish a zone. */
  void push(char const *zoneName, std::uint64_t begin, std::uint64_t end) noexcept {
    std::uint64_t const n = head.load(std::memory_order_relaxed);
    Slot &slot = slots[n & (capacity - 1)];
    // Whoever sees what is stored below also sees the `head` store of the zone before (that is what lets a reader trust
    // `head` after reading slots): the stores may not move up past it. Free on x86.
    std::atomic_thread_fence(std::memory_order_release);
    slot.begin.store(begin, std::memory_order_relaxed);
    slot.end.store(end, std::memory_order_relaxed);
    slot.name.store(zoneName, std::memory_order_relaxed);
    head.store(n + 1, std::memory_order_release);
  }

  /**
   * The reader's: copy the zones from `clearedUpTo` on that cannot have been overwritten, oldest first. `lost` is how many
   * zones since `clearedUpTo` are gone (overwritten, or too close to the writer to trust).
   */
  std::vector<RawZone> copyWindow(std::uint64_t &lost) const {
    std::uint64_t const published = head.load(std::memory_order_acquire);
    std::uint64_t const first = std::max<std::uint64_t>(clearedUpTo, published > capacity ? published - capacity : 0);
    std::vector<RawZone> zones(static_cast<std::size_t>(published - first));
    for (std::uint64_t n = first; n < published; ++n) {
      Slot const &slot = slots[n & (capacity - 1)];
      zones[static_cast<std::size_t>(n - first)] = {slot.begin.load(std::memory_order_relaxed),
                                                    slot.end.load(std::memory_order_relaxed),
                                                    slot.name.load(std::memory_order_relaxed)};
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    std::uint64_t const after = head.load(std::memory_order_relaxed);
    // Zone `after - capacity` may be the one being overwritten, and every older one has been.
    std::uint64_t const trusted = std::max<std::uint64_t>(first, after >= capacity ? after - capacity + 1 : 0);
    // (The writer may have gone past everything that was copied.)
    zones.erase(zones.begin(), zones.begin() + static_cast<std::ptrdiff_t>(std::min<std::uint64_t>(trusted - first, zones.size())));
    lost = trusted - clearedUpTo;
    return zones;
  }

  std::unique_ptr<Slot[]> slots;
  std::size_t capacity; // a power of two
  std::uint32_t serial;
  std::string name;
  alignas(64) std::atomic<std::uint64_t> head{0};
  alignas(64) std::atomic<bool> alive{true};
  /** The reader's (registry lock): zones before this number were cleared. */
  std::uint64_t clearedUpTo = 0;
};

struct FrameMark {
  std::uint64_t index = 0;
  std::uint64_t ns = 0;
};

/**
 * The ring of a GPU track. Its zones come from one place and are rare (a few dozen a frame), so a lock does for writer and reader both:
 * zone number n is in `zones[n % capacity]`, `count` is how many were ever added.
 */
struct GpuRing {
  GpuRing(std::string name_, std::size_t capacity_) : name(std::move(name_)), zones(capacity_), capacity(capacity_) {}
  std::string name;
  std::vector<RawZone> zones;
  std::size_t capacity;
  std::uint64_t count = 0;
};

/** Everything the profiler keeps. Made on first use and never destroyed: a thread that ends after `main` still uses it. */
struct Registry {
  std::mutex mutex; // the rings, the configuration and the serial numbers
  std::vector<std::unique_ptr<ThreadBuffer>> buffers;
  Config config;
  std::uint32_t nextSerial = 1;
  std::atomic<std::uint64_t> droppedUnbuffered{0};
  std::atomic<bool> warnedAboutLimit{false};

  std::mutex gpuMutex; // the GPU tracks, with their zones
  std::vector<std::unique_ptr<GpuRing>> gpuRings;

  std::mutex frameMutex;
  std::array<FrameMark, maxFrameMarks> marks{};
  std::uint64_t markCount = 0;  // boundaries ever marked: number i is in marks[i % maxFrameMarks]
  std::uint64_t markedFrom = 0; // the ones before this number were cleared
};

Registry &registry() {
  static Registry *const instance = new Registry;
  return *instance;
}

enum class LocalState : std::uint8_t {
  Fresh,     // no ring yet
  Recording, // `localBuffer` is the thread's ring
  Refused,   // no ring for this thread, and none will be asked for again
};

// Plain data on purpose: the hot path reads these, and they stay usable while the thread's other thread_locals are
// being destroyed.
thread_local ThreadBuffer *localBuffer = nullptr;
thread_local LocalState localState = LocalState::Fresh;

/** Lets the ring go when its thread ends: a later zone from this thread (a destructor of another thread_local) is dropped. */
struct LocalGuard {
  ThreadBuffer *buffer = nullptr;
  ~LocalGuard() {
    localBuffer = nullptr;
    localState = LocalState::Refused;
    if (buffer != nullptr) {
      buffer->alive.store(false, std::memory_order_release); // the last thing it does with the ring
    }
  }
};

/** The slow path of `record`: the thread's first zone. Returns null if the thread gets no ring. */
ThreadBuffer *acquireBuffer() noexcept {
  if (localState != LocalState::Fresh) {
    return nullptr;
  }
  Registry &state = registry();
  ThreadBuffer *buffer = nullptr;
  try {
    std::string const threadName(platform::currentThreadName());
    std::lock_guard lock(state.mutex);
    auto const make = [&state, &threadName] {
      std::uint32_t const serial = state.nextSerial++;
      return std::make_unique<ThreadBuffer>(state.config.eventsPerThread, serial,
                                            threadName.empty() ? std::format("thread {}", serial) : threadName);
    };
    if (state.buffers.size() < state.config.maxThreads) {
      state.buffers.push_back(make());
      buffer = state.buffers.back().get();
    } else {
      // Full: a thread that has ended gives up its ring, the oldest one first.
      std::unique_ptr<ThreadBuffer> *oldest = nullptr;
      for (std::unique_ptr<ThreadBuffer> &candidate : state.buffers) {
        if (!candidate->alive.load(std::memory_order_acquire) && (oldest == nullptr || candidate->serial < (*oldest)->serial)) {
          oldest = &candidate;
        }
      }
      if (oldest != nullptr) {
        *oldest = make();
        buffer = oldest->get();
      }
    }
  } catch (...) {
    buffer = nullptr; // out of memory: this thread records nothing
  }
  if (buffer == nullptr) {
    localState = LocalState::Refused;
    if (!state.warnedAboutLimit.exchange(true)) {
      logging::warning(channel, "a thread got no ring, so its zones are not recorded: {} threads already have one",
                       state.config.maxThreads);
    }
    return nullptr;
  }
  thread_local LocalGuard guard;
  guard.buffer = buffer;
  localBuffer = buffer;
  localState = LocalState::Recording;
  return buffer;
}

} // namespace

void configure(Config const &config) {
  Registry &state = registry();
  std::lock_guard lock(state.mutex);
  state.config.eventsPerThread =
      std::bit_ceil(std::clamp(config.eventsPerThread, minEventsPerThread, maxEventsPerThread));
  state.config.maxThreads = std::max<std::size_t>(config.maxThreads, 1);
}

Config config() {
  Registry &state = registry();
  std::lock_guard lock(state.mutex);
  return state.config;
}

void record(char const *name, std::uint64_t beginNs, std::uint64_t endNs) noexcept {
  ThreadBuffer *buffer = localBuffer;
  if (buffer == nullptr) {
    buffer = acquireBuffer();
    if (buffer == nullptr) {
      registry().droppedUnbuffered.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
  buffer->push(name, beginNs, endNs);
}

GpuTrack gpuTrack(std::string_view name) {
  Registry &state = registry();
  // The ring's size is the configuration's, read under the lock that guards it; the two locks are never held together.
  std::size_t capacity = 0;
  {
    std::lock_guard lock(state.mutex);
    capacity = state.config.eventsPerThread;
  }
  std::lock_guard lock(state.gpuMutex);
  for (std::size_t i = 0; i < state.gpuRings.size(); ++i) {
    if (state.gpuRings[i]->name == name) {
      return static_cast<GpuTrack>(i);
    }
  }
  if (state.gpuRings.size() >= maxGpuTracks) {
    return noGpuTrack;
  }
  state.gpuRings.push_back(std::make_unique<GpuRing>(std::string(name), capacity));
  return static_cast<GpuTrack>(state.gpuRings.size() - 1);
}

void recordGpu(GpuTrack track, char const *name, std::uint64_t beginNs, std::uint64_t endNs) noexcept {
  Registry &state = registry();
  std::lock_guard lock(state.gpuMutex);
  if (track >= state.gpuRings.size()) {
    return; // `noGpuTrack`, or a track that does not exist
  }
  GpuRing &ring = *state.gpuRings[track];
  ring.zones[static_cast<std::size_t>(ring.count % ring.capacity)] = {beginNs, endNs, name};
  ++ring.count;
}

void markFrame() noexcept {
  if (!enabled()) {
    return;
  }
  std::uint64_t const ns = now();
  Registry &state = registry();
  std::lock_guard lock(state.frameMutex);
  state.marks[state.markCount % maxFrameMarks] = {state.markCount, ns};
  ++state.markCount;
}

void clear() {
  Registry &state = registry();
  {
    std::lock_guard lock(state.mutex);
    for (std::unique_ptr<ThreadBuffer> &buffer : state.buffers) {
      buffer->clearedUpTo = buffer->head.load(std::memory_order_acquire);
    }
    // The rings of threads that have ended go, which frees their memory and their places.
    std::erase_if(state.buffers,
                  [](std::unique_ptr<ThreadBuffer> const &buffer) { return !buffer->alive.load(std::memory_order_acquire); });
    state.droppedUnbuffered.store(0, std::memory_order_relaxed);
    state.warnedAboutLimit.store(false, std::memory_order_relaxed);
  }
  {
    // The GPU's tracks go with their zones (and their memory): whoever records on one asks `gpuTrack` for its number each time.
    std::lock_guard lock(state.gpuMutex);
    state.gpuRings.clear();
  }
  std::lock_guard lock(state.frameMutex);
  state.markedFrom = state.markCount;
}

Capture capture() {
  struct RawThread {
    ThreadTrack track;
    std::vector<RawZone> zones;
  };
  std::vector<RawThread> raw;
  Capture result;
  Registry &state = registry();
  {
    std::lock_guard lock(state.mutex);
    raw.reserve(state.buffers.size());
    for (std::unique_ptr<ThreadBuffer> const &buffer : state.buffers) {
      RawThread &thread = raw.emplace_back();
      thread.track.name = buffer->name;
      thread.track.id = buffer->serial;
      thread.track.alive = buffer->alive.load(std::memory_order_acquire);
      thread.zones = buffer->copyWindow(thread.track.dropped);
    }
    result.droppedZones = state.droppedUnbuffered.load(std::memory_order_relaxed);
  }

  // The zone names are read only now, from zones that `copyWindow` vouched for: a pointer of a slot that was being
  // overwritten is never followed. Two literals with the same text, from two files, are one name.
  std::unordered_map<char const *, std::uint32_t> byPointer;
  std::unordered_map<std::string, std::uint32_t> byText;
  auto const nameIndex = [&](char const *name) {
    if (auto const known = byPointer.find(name); known != byPointer.end()) {
      return known->second;
    }
    std::string text(name);
    auto [slot, added] = byText.try_emplace(text, static_cast<std::uint32_t>(result.names.size()));
    if (added) {
      result.names.push_back(std::move(text));
    }
    byPointer.emplace(name, slot->second);
    return slot->second;
  };
  std::ranges::sort(raw, {}, [](RawThread const &thread) { return thread.track.id; });
  result.threads.reserve(raw.size());
  for (RawThread &thread : raw) {
    // Zones come in the order they ended in, the inner ones first. Reversed and then stably sorted by begin (longer
    // first), two zones with the same begin and end come out outer first, as the clock's tick makes them possible.
    thread.track.zones.reserve(thread.zones.size());
    for (RawZone const &zone : std::views::reverse(thread.zones)) {
      if (zone.name != nullptr && zone.end >= zone.begin) {
        thread.track.zones.push_back({zone.begin, zone.end, nameIndex(zone.name)});
      }
    }
    std::ranges::stable_sort(thread.track.zones, [](ZoneRecord const &a, ZoneRecord const &b) {
      return a.beginNs != b.beginNs ? a.beginNs < b.beginNs : a.endNs > b.endNs;
    });
    result.droppedZones += thread.track.dropped;
    result.threads.push_back(std::move(thread.track));
  }

  // The GPU's tracks: copied whole under their lock (no writer can be in the middle of a zone), named and sorted like a thread's.
  std::vector<RawThread> rawGpu;
  {
    std::lock_guard lock(state.gpuMutex);
    rawGpu.reserve(state.gpuRings.size());
    for (std::size_t i = 0; i < state.gpuRings.size(); ++i) {
      GpuRing const &ring = *state.gpuRings[i];
      RawThread &track = rawGpu.emplace_back();
      track.track.name = ring.name;
      track.track.id = static_cast<std::uint32_t>(i + 1);
      // A clear takes the whole ring away (`gpuRings.clear()`), so a ring that exists starts at zone 0: what the wrap overwrote is what was dropped.
      std::uint64_t const first = ring.count > ring.capacity ? ring.count - ring.capacity : 0;
      track.track.dropped = first;
      track.zones.reserve(static_cast<std::size_t>(ring.count - first));
      for (std::uint64_t n = first; n < ring.count; ++n) {
        track.zones.push_back(ring.zones[static_cast<std::size_t>(n % ring.capacity)]);
      }
    }
  }
  result.gpuTracks.reserve(rawGpu.size());
  for (RawThread &gpu : rawGpu) {
    // Added in the order of their begin with the outer one first, so there is nothing to reverse; the stable sort only puts a zone
    // that began at the same moment as a longer one after it.
    gpu.track.zones.reserve(gpu.zones.size());
    for (RawZone const &zone : gpu.zones) {
      if (zone.name != nullptr && zone.end >= zone.begin) {
        gpu.track.zones.push_back({zone.begin, zone.end, nameIndex(zone.name)});
      }
    }
    std::ranges::stable_sort(gpu.track.zones, [](ZoneRecord const &a, ZoneRecord const &b) {
      return a.beginNs != b.beginNs ? a.beginNs < b.beginNs : a.endNs > b.endNs;
    });
    result.droppedZones += gpu.track.dropped;
    result.gpuTracks.push_back(std::move(gpu.track));
  }

  std::lock_guard lock(state.frameMutex);
  std::uint64_t const oldest = std::max<std::uint64_t>(
      state.markedFrom, state.markCount > maxFrameMarks ? state.markCount - maxFrameMarks : 0);
  for (std::uint64_t i = oldest; i + 1 < state.markCount; ++i) {
    result.frames.push_back({i, state.marks[i % maxFrameMarks].ns, state.marks[(i + 1) % maxFrameMarks].ns});
  }
  return result;
}

Stats stats() {
  Stats result;
  result.enabled = enabled();
  Registry &state = registry();
  {
    std::lock_guard lock(state.mutex);
    result.eventsPerThread = state.config.eventsPerThread;
    result.zonesDropped = state.droppedUnbuffered.load(std::memory_order_relaxed);
    for (std::unique_ptr<ThreadBuffer> const &buffer : state.buffers) {
      (buffer->alive.load(std::memory_order_acquire) ? result.liveThreads : result.endedThreads) += 1;
      std::uint64_t const written = buffer->head.load(std::memory_order_acquire) - buffer->clearedUpTo;
      std::uint64_t const room = buffer->capacity - 1; // what a capture of a full ring returns
      result.zonesHeld += std::min(written, room);
      result.zonesDropped += written - std::min(written, room);
    }
  }
  std::lock_guard lock(state.frameMutex);
  std::uint64_t const oldest = std::max<std::uint64_t>(
      state.markedFrom, state.markCount > maxFrameMarks ? state.markCount - maxFrameMarks : 0);
  result.frames = state.markCount > oldest + 1 ? state.markCount - oldest - 1 : 0;
  return result;
}

} // namespace profiler
