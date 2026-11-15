#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file
 * The profiler: where the time of a run goes, zone by zone and thread by thread.
 *
 * A **zone** is a stretch of code with a name: `ENGINE_ZONE("world.mesh");` at the top of a scope times the scope. Zones
 * go into a ring of fixed size owned by the thread that made them (no lock, no allocation once the thread has its ring),
 * so any thread may record, the job system's workers included; the job system records every job it runs as a zone of the
 * job's label. `capture()` copies what the rings hold while the program goes on; `summarize` (`Summary.hpp`) and
 * `writeChromeTrace` (`Trace.hpp`) turn a capture into numbers and into a file Perfetto or `chrome://tracing` opens.
 *
 * Like the log it is global, because a zone has to be writable from anywhere, and it is off until `setEnabled(true)`
 * (the cvar `profiler.enabled`). Off, a zone costs one relaxed atomic load. A profiler never takes part in what the
 * program computes: nothing here is an input to deterministic code.
 */
namespace profiler {

/**
 * @brief The profiler's clock: nanoseconds from an arbitrary start, never going back, the same on every thread. Zones and
 * the job system read it; a capture must not mix in another clock.
 */
inline std::uint64_t now() noexcept {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

namespace detail {
inline std::atomic<bool> enabledFlag{false};
} // namespace detail

/** @brief Whether zones are being recorded. One relaxed atomic load, which is what a zone costs while this is false. */
inline bool enabled() noexcept { return detail::enabledFlag.load(std::memory_order_relaxed); }

/**
 * @brief Start or stop recording. A zone decides when it begins: one that began while recording is recorded when it ends,
 * even if recording was stopped meanwhile, and one that began while stopped is never recorded.
 */
inline void setEnabled(bool on) noexcept { detail::enabledFlag.store(on, std::memory_order_relaxed); }

/** @brief The smallest and largest number of zones a thread's ring may hold, and what it holds unless told otherwise. */
inline constexpr std::size_t minEventsPerThread = 256;
inline constexpr std::size_t maxEventsPerThread = std::size_t{1} << 24;
inline constexpr std::size_t defaultEventsPerThread = std::size_t{1} << 16;
/** @brief How many threads may have a ring at once, unless told otherwise. */
inline constexpr std::size_t defaultMaxThreads = 256;
/** @brief How many frame boundaries are kept. */
inline constexpr std::size_t maxFrameMarks = 8192;

/**
 * @brief How the profiler's memory is set aside. It applies to the rings made after `configure` (a thread gets its ring
 * when it records its first zone), so call it at start-up, before the threads that matter have recorded anything.
 */
struct Config {
  /**
   * How many zones a thread's ring holds, rounded up to a power of two and held between `minEventsPerThread` and
   * `maxEventsPerThread`. Each costs 24 bytes. The ring keeps the newest ones, and a capture of a full ring has one
   * fewer than this (the slot the thread is about to write cannot be trusted).
   */
  std::size_t eventsPerThread = defaultEventsPerThread;
  /**
   * How many threads may have a ring. A thread that ends keeps its ring (so that a capture still shows what it did) until
   * `clear()` or until a new thread needs the room; a thread that finds none records nothing and is counted in
   * `Capture::droppedZones`.
   */
  std::size_t maxThreads = defaultMaxThreads;
};

/** @brief Set the configuration (see `Config`). The values are put in range, not refused. */
void configure(Config const &config);

/** @brief The configuration in force (the values as they were put in range). */
Config config();

/**
 * @brief Add a zone whose begin and end were read from `now()` by the caller (the job system, which times its jobs anyway).
 *
 * Does nothing about `enabled()`: the caller decides. The zones of one thread have to nest properly (a zone is inside
 * another or after it, never across its end), which holds for anything that runs on the thread one thing at a time.
 * @param name What to call it. Must stay valid for the life of the program: use a string literal.
 * @param beginNs `now()` when it began.
 * @param endNs `now()` when it ended, not before `beginNs`.
 */
void record(char const *name, std::uint64_t beginNs, std::uint64_t endNs) noexcept;

/**
 * @brief A track of work that no thread did: the GPU's (Docs/adr/012-input-ui-and-gpu-timing.md, section F). What is on it was timed by someone
 * else and arrives after the fact, already in `now()`'s time, so unlike a thread's zones it is written from one place (the renderer's readback of its
 * timestamps) under a lock, and a capture shows it beside the threads (`Capture::gpuTracks`).
 */
using GpuTrack = std::uint32_t;
/** @brief What `gpuTrack` returns when there is no room for another track, and what `recordGpu` ignores. */
inline constexpr GpuTrack noGpuTrack = ~GpuTrack{0};
/** @brief How many GPU tracks there may be (one for each queue that is timed). */
inline constexpr std::size_t maxGpuTracks = 8;

/**
 * @brief The track called `name`, made if it is new (the same name is the same track). Its ring holds `Config::eventsPerThread` zones, as made now.
 * `clear()` forgets the tracks with their zones, so a number is only good until then: whoever records asks again each time it does (a lookup
 * under one lock, a few dozen nanoseconds, once for a frame's worth of zones).
 * @return `noGpuTrack` when `maxGpuTracks` tracks exist.
 */
GpuTrack gpuTrack(std::string_view name);

/**
 * @brief Add a zone to a GPU track. The times are in `now()`'s clock (the caller converted them from the device's), `endNs` not before `beginNs`;
 * the zones of a track nest properly and are added in the order of their begin, the outer one first, as one frame's are. Does nothing about
 * `enabled()`: the caller decides. A full ring keeps the newest.
 * @param name Must stay valid for the life of the program, as for `record`.
 */
void recordGpu(GpuTrack track, char const *name, std::uint64_t beginNs, std::uint64_t endNs) noexcept;

/**
 * @brief Times the scope it is in, and records it as a zone when the scope ends (while the profiler is enabled).
 *
 * Use it through `ENGINE_ZONE`. It is not copyable or movable: it belongs to the scope.
 */
class Zone {
public:
  /** @param name What to call the zone: a string literal, or something else that lives as long as the program. */
  explicit Zone(char const *name) noexcept : name_(enabled() ? name : nullptr), begin_(name_ != nullptr ? now() : 0) {}
  Zone(Zone const &) = delete;
  Zone &operator=(Zone const &) = delete;
  ~Zone() {
    if (name_ != nullptr) {
      record(name_, begin_, now());
    }
  }

private:
  char const *name_;
  std::uint64_t begin_;
};

/**
 * @brief Say that a frame begins here, and the previous one ends. Call it once per frame, at the same place (the
 * application's `tick`). Does nothing while the profiler is disabled. The newest `maxFrameMarks` boundaries are kept.
 */
void markFrame() noexcept;

/** @brief Forget what was recorded: zones, frame boundaries, the rings of threads that have ended and the GPU's tracks. Recording goes on. */
void clear();

/** @brief One zone that was recorded. */
struct ZoneRecord {
  std::uint64_t beginNs = 0;
  std::uint64_t endNs = 0;
  /** @brief An index into `Capture::names`. */
  std::uint32_t name = 0;
};

/** @brief What one thread recorded. */
struct ThreadTrack {
  /** @brief The name the thread had when it recorded its first zone (`Worker 3`), or `thread N` if it had none. */
  std::string name;
  /** @brief A number that tells the threads of a run apart (1, 2, ...), in the order they first recorded. */
  std::uint32_t id = 0;
  /** @brief False once the thread has ended. */
  bool alive = true;
  /** @brief How many zones the ring overwrote before this capture (the oldest ones). */
  std::uint64_t dropped = 0;
  /**
   * @brief The zones, by `beginNs`; of two that begin together, the longer (the outer) first. Properly nested, so a zone
   * contains the ones that follow it until its `endNs`.
   */
  std::vector<ZoneRecord> zones;
};

/** @brief The time between two frame boundaries. */
struct FrameRecord {
  /** @brief How many frames were marked before this one since the program began. */
  std::uint64_t index = 0;
  std::uint64_t beginNs = 0;
  std::uint64_t endNs = 0;
};

/**
 * @brief A copy of what the profiler holds, kept apart from it: plain data, so the summary and the export are functions of
 * it and a test can make one by hand.
 */
struct Capture {
  /** @brief The names of the zones, each once. */
  std::vector<std::string> names;
  /** @brief By `ThreadTrack::id`. */
  std::vector<ThreadTrack> threads;
  /**
   * @brief The GPU's tracks, in the order they were made; a track's `id` is its number plus one and `alive` is true. Their zones are in `now()`'s
   * time, like the threads', so one trace shows both.
   */
  std::vector<ThreadTrack> gpuTracks;
  /** @brief The frames that ended, oldest first. */
  std::vector<FrameRecord> frames;
  /** @brief Zones lost to the rings' wrap-around (`ThreadTrack::dropped`, added up) and to threads that had no ring. */
  std::uint64_t droppedZones = 0;

  /** @brief How many zones there are, all threads and GPU tracks together. */
  std::size_t zoneCount() const noexcept {
    std::size_t count = 0;
    for (ThreadTrack const &thread : threads) {
      count += thread.zones.size();
    }
    for (ThreadTrack const &track : gpuTracks) {
      count += track.zones.size();
    }
    return count;
  }
  /** @brief Whether there is nothing in it: no zone and no frame. */
  bool empty() const noexcept { return zoneCount() == 0 && frames.empty(); }
};

/**
 * @brief Copy what the rings and the frame boundaries hold now, while the program goes on recording.
 *
 * A zone that has not ended is not in it yet. A ring is read while its thread may be writing: what a write could have
 * touched is left out (and counted as dropped), never returned half written. Takes a lock that is also taken by a thread's
 * first zone and by `clear`, not by recording.
 */
Capture capture();

/** @brief What the profiler is holding, cheaply (no copy of the zones). */
struct Stats {
  bool enabled = false;
  /** @brief Threads that have a ring and are running, and threads that ended and whose ring is kept. */
  std::size_t liveThreads = 0;
  std::size_t endedThreads = 0;
  /** @brief Zones the rings hold, and zones they have lost since `clear`. */
  std::uint64_t zonesHeld = 0;
  std::uint64_t zonesDropped = 0;
  /** @brief Frames that ended and are held. */
  std::uint64_t frames = 0;
  /** @brief How many zones a ring made now would hold. */
  std::size_t eventsPerThread = 0;
};

Stats stats();

} // namespace profiler

#define ENGINE_PROFILER_JOIN_(a, b) a##b
#define ENGINE_PROFILER_JOIN(a, b) ENGINE_PROFILER_JOIN_(a, b)

/**
 * @brief Time the rest of the enclosing scope as a zone called `name`, a string literal such as `"world.mesh"`: the area,
 * a dot, what it does. Cheap enough for a call that runs thousands of times a frame, not for a loop's body. One to a line
 * (the line number makes the variable's name); to time two stretches of a scope, give each a scope of its own.
 */
#define ENGINE_ZONE(name) ::profiler::Zone ENGINE_PROFILER_JOIN(engineZone, __LINE__)(name)
