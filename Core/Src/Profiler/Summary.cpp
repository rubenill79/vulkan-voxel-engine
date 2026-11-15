#include "Profiler/Summary.hpp"

#include <algorithm>
#include <format>
#include <string_view>
#include <unordered_map>

#include "Assert/Assert.hpp"

namespace profiler {

namespace {

/** The nearest-rank percentile of durations that are sorted: the smallest value that `percent` of them are at or below. */
std::uint64_t percentile(std::vector<std::uint64_t> const &sorted, std::uint64_t percent) {
  std::uint64_t const rank = (sorted.size() * percent + 99) / 100; // ceil(n * percent / 100), at least 1 for n > 0
  return sorted[static_cast<std::size_t>(std::max<std::uint64_t>(rank, 1) - 1)];
}

double milliseconds(std::uint64_t ns) { return static_cast<double>(ns) * 1e-6; }

/** `text` padded with spaces on the right to `width` (not `{:<{}}`: libstdc++ 16's dynamic widths do not compile with clang). */
std::string padRight(std::string_view text, std::size_t width) {
  std::string padded(text);
  if (padded.size() < width) {
    padded.append(width - padded.size(), ' ');
  }
  return padded;
}

} // namespace

Summary summarize(Capture const &capture) {
  Summary summary;
  summary.droppedZones = capture.droppedZones;

  // One row per name, whatever index it has: a capture made by hand may list a name twice.
  std::unordered_map<std::string_view, std::size_t> rowOfName;
  std::vector<std::size_t> rowOfIndex(capture.names.size());
  for (std::size_t i = 0; i < capture.names.size(); ++i) {
    auto const [row, added] = rowOfName.try_emplace(capture.names[i], summary.zones.size());
    if (added) {
      summary.zones.push_back({.name = capture.names[i]});
    }
    rowOfIndex[i] = row->second;
  }

  // The zones of a thread nest, and they are by begin with the outer first, so a stack finds each zone's parent: a zone
  // that began before the top of the stack ended is inside it, and a zone that began after is next to it.
  struct Open {
    std::uint64_t end;
    std::uint64_t duration;
    std::uint64_t inside; // the durations of the zones directly inside it so far
    std::size_t row;
  };
  bool anyZone = false;
  std::uint64_t first = 0;
  std::uint64_t last = 0;
  // The GPU's tracks are summed like the threads' (their zones nest the same way) and come after them, marked.
  std::vector<ThreadTrack const *> tracks;
  tracks.reserve(capture.threads.size() + capture.gpuTracks.size());
  for (ThreadTrack const &thread : capture.threads) {
    tracks.push_back(&thread);
  }
  for (ThreadTrack const &gpu : capture.gpuTracks) {
    tracks.push_back(&gpu);
  }
  for (std::size_t t = 0; t < tracks.size(); ++t) {
    ThreadTrack const &thread = *tracks[t];
    ThreadStats &stats = summary.threads.emplace_back();
    stats.name = thread.name;
    stats.id = thread.id;
    stats.gpu = t >= capture.threads.size();
    stats.droppedZones = thread.dropped;
    std::vector<Open> stack;
    auto const close = [&] {
      Open const done = stack.back();
      stack.pop_back();
      summary.zones[done.row].selfNs += done.duration - std::min(done.inside, done.duration);
      if (!stack.empty()) {
        stack.back().inside += done.duration;
      }
    };
    for (ZoneRecord const &zone : thread.zones) {
      bool const known = zone.name < capture.names.size();
      ENGINE_CHECK(known, std::format("a zone of thread {} has the name index {} and the capture has {} names", thread.id,
                                      zone.name, capture.names.size()));
      if (!known) {
        continue;
      }
      while (!stack.empty() && stack.back().end <= zone.beginNs) {
        close();
      }
      std::uint64_t const duration = zone.endNs >= zone.beginNs ? zone.endNs - zone.beginNs : 0;
      ZoneStats &row = summary.zones[rowOfIndex[zone.name]];
      ++row.count;
      row.totalNs += duration;
      row.maxNs = std::max(row.maxNs, duration);
      ++stats.zones;
      if (stack.empty()) {
        stats.busyNs += duration;
      }
      stack.push_back({zone.endNs, duration, 0, rowOfIndex[zone.name]});
      first = anyZone ? std::min(first, zone.beginNs) : zone.beginNs;
      last = anyZone ? std::max(last, zone.endNs) : zone.endNs;
      anyZone = true;
    }
    while (!stack.empty()) {
      close();
    }
  }
  summary.spanNs = last > first ? last - first : 0;

  std::ranges::sort(summary.zones, [](ZoneStats const &a, ZoneStats const &b) {
    if (a.selfNs != b.selfNs) {
      return a.selfNs > b.selfNs;
    }
    if (a.totalNs != b.totalNs) {
      return a.totalNs > b.totalNs;
    }
    return a.name < b.name;
  });
  std::erase_if(summary.zones, [](ZoneStats const &row) { return row.count == 0; }); // a name no zone used

  if (!capture.frames.empty()) {
    std::vector<std::uint64_t> durations;
    durations.reserve(capture.frames.size());
    std::uint64_t sum = 0;
    for (FrameRecord const &frame : capture.frames) {
      durations.push_back(frame.endNs >= frame.beginNs ? frame.endNs - frame.beginNs : 0);
      sum += durations.back();
    }
    std::ranges::sort(durations);
    summary.frames.count = durations.size();
    summary.frames.minNs = durations.front();
    summary.frames.maxNs = durations.back();
    summary.frames.meanNs = sum / durations.size();
    summary.frames.p50Ns = percentile(durations, 50);
    summary.frames.p99Ns = percentile(durations, 99);
  }
  return summary;
}

std::string formatSummary(Summary const &summary, std::size_t maxZones) {
  std::uint64_t zoneCount = 0;
  for (ThreadStats const &thread : summary.threads) {
    zoneCount += thread.zones;
  }
  std::string text = std::format("profile: {} threads, {} zones over {:.1f} ms, {} frames", summary.threads.size(), zoneCount,
                                 milliseconds(summary.spanNs), summary.frames.count);
  if (summary.droppedZones > 0) {
    text += std::format("\n{} older zones were overwritten before this capture (raise profiler.capacity)",
                        summary.droppedZones);
  }
  if (summary.frames.count > 0) {
    FrameStats const &frames = summary.frames;
    text += std::format("\nframes: mean {:.2f} ms, min {:.2f}, p50 {:.2f}, p99 {:.2f}, max {:.2f}", milliseconds(frames.meanNs),
                        milliseconds(frames.minNs), milliseconds(frames.p50Ns), milliseconds(frames.p99Ns),
                        milliseconds(frames.maxNs));
  }

  if (!summary.threads.empty()) {
    text += "\nthreads (the share of the capture each spent in zones):";
    std::size_t width = 0;
    for (ThreadStats const &thread : summary.threads) {
      width = std::max(width, thread.name.size());
    }
    for (ThreadStats const &thread : summary.threads) {
      double const share = summary.spanNs > 0 ? 100.0 * static_cast<double>(thread.busyNs) / static_cast<double>(summary.spanNs) : 0.0;
      text += std::format("\n  {} {:5.1f}%  {} zones", padRight(thread.name, width), share, thread.zones);
    }
  }

  if (!summary.zones.empty()) {
    text += "\nzones, by the time of their own:";
    std::size_t width = 4;
    std::size_t const shown = std::min(maxZones, summary.zones.size());
    for (std::size_t i = 0; i < shown; ++i) {
      width = std::max(width, summary.zones[i].name.size());
    }
    text += std::format("\n  {} {:>9} {:>10} {:>10} {:>10} {:>10}", padRight("name", width), "count", "total ms", "self ms",
                        "mean us", "max us");
    for (std::size_t i = 0; i < shown; ++i) {
      ZoneStats const &zone = summary.zones[i];
      text += std::format("\n  {} {:>9} {:>10.3f} {:>10.3f} {:>10.2f} {:>10.2f}", padRight(zone.name, width), zone.count,
                          milliseconds(zone.totalNs), milliseconds(zone.selfNs),
                          static_cast<double>(zone.totalNs) * 1e-3 / static_cast<double>(zone.count),
                          static_cast<double>(zone.maxNs) * 1e-3);
    }
    if (shown < summary.zones.size()) {
      text += std::format("\n  ... and {} more", summary.zones.size() - shown);
    }
  }
  return text;
}

} // namespace profiler
