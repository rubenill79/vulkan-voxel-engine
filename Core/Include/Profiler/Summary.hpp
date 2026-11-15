#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Profiler/Profiler.hpp"

namespace profiler {

/** @brief What one zone name added up to in a capture. */
struct ZoneStats {
  std::string name;
  std::uint64_t count = 0;
  /** @brief The sum of the durations. A zone that contains one of its own name (recursion) is counted twice. */
  std::uint64_t totalNs = 0;
  /** @brief The time of the zone itself: its duration less the zones inside it. The self times of all zones of a thread
   * add up to the time the thread was in a zone. */
  std::uint64_t selfNs = 0;
  std::uint64_t maxNs = 0;
};

/** @brief What one thread did in a capture. */
struct ThreadStats {
  std::string name;
  std::uint32_t id = 0;
  /** @brief A GPU track and not a thread (`Capture::gpuTracks`): its `id` is a number among the GPU's, not among the threads'. */
  bool gpu = false;
  std::uint64_t zones = 0;
  /** @brief The time the thread was inside a zone that no other zone contains: the sum of the outermost durations. */
  std::uint64_t busyNs = 0;
  std::uint64_t droppedZones = 0;
};

/** @brief The frame times of a capture: percentiles are the nearest rank. All zero when there is no frame. */
struct FrameStats {
  std::uint64_t count = 0;
  std::uint64_t minNs = 0;
  std::uint64_t meanNs = 0;
  std::uint64_t p50Ns = 0;
  std::uint64_t p99Ns = 0;
  std::uint64_t maxNs = 0;
};

/** @brief A capture reduced to the numbers one reads first. */
struct Summary {
  /** @brief By self time, the largest first (then by total time, then by name). */
  std::vector<ZoneStats> zones;
  /** @brief By `ThreadTrack::id`, the threads first and then the GPU's tracks. */
  std::vector<ThreadStats> threads;
  FrameStats frames;
  /** @brief From the first zone's begin to the last one's end, over all threads: the time `busyNs` is a share of. */
  std::uint64_t spanNs = 0;
  std::uint64_t droppedZones = 0;
};

/**
 * @brief Add up a capture: per zone name, per thread, and the frame times.
 *
 * Nesting is found from the times, so it relies on what a capture promises (zones by begin, outer first, properly nested).
 * A zone with a name index outside `Capture::names` fails `ENGINE_CHECK` and is left out.
 */
Summary summarize(Capture const &capture);

/**
 * @brief The summary as text for the console and the log: the frame times, each thread's share of the capture, and the
 * zones with the most time of their own.
 * @param maxZones How many zone rows to write (the rest are counted in a last line).
 */
std::string formatSummary(Summary const &summary, std::size_t maxZones = 20);

} // namespace profiler
