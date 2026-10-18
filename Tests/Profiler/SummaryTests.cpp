#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Profiler/Profiler.hpp"
#include "Profiler/Summary.hpp"

using profiler::Capture;
using profiler::FrameRecord;
using profiler::Summary;
using profiler::ThreadTrack;
using profiler::ZoneRecord;
using profiler::ZoneStats;

namespace {

constexpr std::uint64_t ms = 1'000'000; // nanoseconds

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

ThreadTrack thread(std::string name, std::uint32_t id, std::vector<ZoneRecord> zones) {
  ThreadTrack track;
  track.name = std::move(name);
  track.id = id;
  track.zones = std::move(zones);
  return track;
}

/** The zones of a capture are listed by begin, the outer first: the helpers below are written in that order. */
ZoneStats const *row(Summary const &summary, std::string_view name) {
  for (ZoneStats const &zone : summary.zones) {
    if (zone.name == name) {
      return &zone;
    }
  }
  return nullptr;
}

std::vector<std::string> order(Summary const &summary) {
  std::vector<std::string> names;
  for (ZoneStats const &zone : summary.zones) {
    names.push_back(zone.name);
  }
  return names;
}

/** Frames one after the other, of the given lengths. */
std::vector<FrameRecord> frames(std::vector<std::uint64_t> const &lengths) {
  std::vector<FrameRecord> result;
  std::uint64_t at = 1000;
  for (std::uint64_t length : lengths) {
    result.push_back({.index = result.size(), .beginNs = at, .endNs = at + length});
    at += length;
  }
  return result;
}

std::atomic<int> reportedFailures{0};
void countFailure(assertion::Failure const &) { reportedFailures.fetch_add(1); }

} // namespace

TEST_CASE("the_self_time_of_a_zone_is_its_duration_less_the_zones_inside_it") {
  Capture capture;
  capture.names = {"outer", "inner", "other"};
  capture.threads.push_back(thread("main", 1,
                                   {{0, 100 * ms, 0},
                                    {10 * ms, 30 * ms, 1},
                                    {40 * ms, 50 * ms, 1},
                                    {60 * ms, 70 * ms, 2}}));
  Summary const summary = profiler::summarize(capture);

  REQUIRE(summary.zones.size() == 3);
  CHECK(order(summary) == std::vector<std::string>{"outer", "inner", "other"});
  CHECK(row(summary, "outer")->count == 1);
  CHECK(row(summary, "outer")->totalNs == 100 * ms);
  CHECK(row(summary, "outer")->selfNs == 60 * ms);
  CHECK(row(summary, "outer")->maxNs == 100 * ms);
  CHECK(row(summary, "inner")->count == 2);
  CHECK(row(summary, "inner")->totalNs == 30 * ms);
  CHECK(row(summary, "inner")->selfNs == 30 * ms);
  CHECK(row(summary, "inner")->maxNs == 20 * ms);
  CHECK(row(summary, "other")->selfNs == 10 * ms);
  REQUIRE(summary.threads.size() == 1);
  CHECK(summary.threads[0].zones == 4);
  CHECK(summary.threads[0].busyNs == 100 * ms); // only the outermost zone counts: the others are inside it
  CHECK(summary.spanNs == 100 * ms);
}

TEST_CASE("each_level_of_nesting_gets_only_the_time_that_is_its_own") {
  Capture capture;
  capture.names = {"a", "b", "c"};
  capture.threads.push_back(thread("main", 1, {{0, 100 * ms, 0}, {10 * ms, 90 * ms, 1}, {20 * ms, 50 * ms, 2}}));
  Summary const summary = profiler::summarize(capture);
  CHECK(row(summary, "a")->selfNs == 20 * ms);
  CHECK(row(summary, "b")->selfNs == 50 * ms);
  CHECK(row(summary, "c")->selfNs == 30 * ms);
  CHECK(row(summary, "a")->selfNs + row(summary, "b")->selfNs + row(summary, "c")->selfNs == summary.threads[0].busyNs);
  CHECK(order(summary) == std::vector<std::string>{"b", "c", "a"});
}

TEST_CASE("a_zone_that_begins_when_another_ends_is_next_to_it_and_not_inside_it") {
  Capture capture;
  capture.names = {"a", "b", "zero"};
  capture.threads.push_back(thread("main", 1, {{0, 10 * ms, 0}, {10 * ms, 20 * ms, 1}, {20 * ms, 20 * ms, 2}}));
  Summary const summary = profiler::summarize(capture);
  CHECK(row(summary, "a")->selfNs == 10 * ms);
  CHECK(row(summary, "b")->selfNs == 10 * ms);
  CHECK(row(summary, "zero")->count == 1);
  CHECK(row(summary, "zero")->selfNs == 0);
  CHECK(summary.threads[0].busyNs == 20 * ms);
}

TEST_CASE("the_zones_of_several_threads_add_up_by_name_and_each_thread_has_its_own_line") {
  Capture capture;
  capture.names = {"x", "y"};
  capture.droppedZones = 7;
  capture.threads.push_back(thread("one", 1, {{0, 10 * ms, 0}}));
  capture.threads.push_back(thread("two", 2, {{5 * ms, 25 * ms, 0}, {8 * ms, 12 * ms, 1}}));
  capture.threads[1].dropped = 7;
  Summary const summary = profiler::summarize(capture);

  CHECK(row(summary, "x")->count == 2);
  CHECK(row(summary, "x")->totalNs == 30 * ms);
  CHECK(row(summary, "x")->selfNs == 10 * ms + 16 * ms);
  CHECK(row(summary, "y")->selfNs == 4 * ms);
  REQUIRE(summary.threads.size() == 2);
  CHECK(summary.threads[0].name == "one");
  CHECK(summary.threads[0].busyNs == 10 * ms);
  CHECK(summary.threads[1].busyNs == 20 * ms);
  CHECK(summary.threads[1].droppedZones == 7);
  CHECK(summary.spanNs == 25 * ms); // from the first begin of any thread to the last end of any
  CHECK(summary.droppedZones == 7);
}

TEST_CASE("rows_are_ordered_by_self_time_then_total_time_then_name") {
  Capture capture;
  capture.names = {"b", "a", "c", "d", "p", "q", "r"};
  capture.threads.push_back(thread("main", 1,
                                   {{0, 10 * ms, 0},       // b: self 10, total 10
                                    {20 * ms, 30 * ms, 1}, // a: the same
                                    {40 * ms, 50 * ms, 2}, // c: the same
                                    {60 * ms, 65 * ms, 3}, // d: self 5
                                    {100 * ms, 130 * ms, 4}, // p: self 20, total 30 (q inside)
                                    {110 * ms, 120 * ms, 5},
                                    {200 * ms, 220 * ms, 6}})); // r: self 20, total 20
  Summary const summary = profiler::summarize(capture);
  // p and r have 20 ms of their own, p more in all; then the four with 10 ms (by name), then d.
  CHECK(order(summary) == std::vector<std::string>{"p", "r", "a", "b", "c", "q", "d"});
}

TEST_CASE("frame_times_use_the_nearest_rank_for_the_percentiles") {
  Capture capture;
  capture.frames = frames({5 * ms, 1 * ms, 9 * ms, 3 * ms});
  profiler::FrameStats stats = profiler::summarize(capture).frames;
  CHECK(stats.count == 4);
  CHECK(stats.minNs == 1 * ms);
  CHECK(stats.maxNs == 9 * ms);
  CHECK(stats.meanNs == 4'500'000);
  CHECK(stats.p50Ns == 3 * ms); // the 2nd of 1, 3, 5, 9
  CHECK(stats.p99Ns == 9 * ms);

  std::vector<std::uint64_t> lengths;
  for (std::uint64_t i = 1; i <= 100; ++i) {
    lengths.push_back(i * ms);
  }
  capture.frames = frames(lengths);
  stats = profiler::summarize(capture).frames;
  CHECK(stats.count == 100);
  CHECK(stats.p50Ns == 50 * ms);
  CHECK(stats.p99Ns == 99 * ms);
  CHECK(stats.meanNs == 50'500'000);

  // 99 * 99 leaves a remainder of 1: the rank is rounded up, not to the nearest.
  lengths.clear();
  for (std::uint64_t i = 1; i <= 99; ++i) {
    lengths.push_back(i * ms);
  }
  capture.frames = frames(lengths);
  stats = profiler::summarize(capture).frames;
  CHECK(stats.p99Ns == 99 * ms);
  CHECK(stats.p50Ns == 50 * ms);

  capture.frames = frames({7 * ms});
  stats = profiler::summarize(capture).frames;
  CHECK(stats.minNs == 7 * ms);
  CHECK(stats.p50Ns == 7 * ms);
  CHECK(stats.p99Ns == 7 * ms);
  CHECK(stats.maxNs == 7 * ms);

  capture.frames.clear();
  stats = profiler::summarize(capture).frames;
  CHECK(stats.count == 0);
  CHECK(stats.p99Ns == 0);
  CHECK(stats.maxNs == 0);
}

TEST_CASE("the_mean_of_a_zone_is_its_total_over_its_count_and_the_longest_is_the_longest") {
  Capture capture;
  capture.names = {"pair"};
  capture.threads.push_back(thread("main", 1, {{0, 1 * ms, 0}, {5 * ms, 8 * ms, 0}}));
  std::string const text = profiler::formatSummary(profiler::summarize(capture));
  std::size_t const at = text.find("\n  pair");
  REQUIRE(at != std::string::npos);
  std::string const line = text.substr(at, text.find('\n', at + 1) - at);
  CHECK(contains(line, "4.000"));    // total ms, and self ms
  CHECK(contains(line, "2000.00"));  // mean: 4 ms over 2 zones
  CHECK(contains(line, "3000.00"));  // the longest
}

TEST_CASE("a_name_listed_twice_is_one_row_and_a_name_no_zone_uses_has_none") {
  Capture capture;
  capture.names = {"same", "same", "unused"};
  capture.threads.push_back(thread("main", 1, {{0, 10 * ms, 0}, {20 * ms, 30 * ms, 1}}));
  Summary const summary = profiler::summarize(capture);
  REQUIRE(summary.zones.size() == 1);
  CHECK(summary.zones[0].name == "same");
  CHECK(summary.zones[0].count == 2);
  CHECK(summary.zones[0].totalNs == 20 * ms);
}

TEST_CASE("a_zone_with_a_name_the_capture_does_not_have_is_reported_and_left_out") {
  assertion::ScopedHandler const handler(&countFailure);
  reportedFailures = 0;
  Capture capture;
  capture.names = {"good", "also good"};
  capture.threads.push_back(thread("main", 1, {{0, 10 * ms, 0}, {20 * ms, 30 * ms, 7}, {40 * ms, 45 * ms, 1}}));
  Summary const summary = profiler::summarize(capture);
  CHECK(reportedFailures == 1);
  CHECK(summary.zones.size() == 2);
  CHECK(summary.threads[0].zones == 2);
  CHECK(summary.threads[0].busyNs == 15 * ms);
}

TEST_CASE("an_empty_capture_summarizes_to_nothing") {
  Summary const summary = profiler::summarize(Capture{});
  CHECK(summary.zones.empty());
  CHECK(summary.threads.empty());
  CHECK(summary.spanNs == 0);
  CHECK(summary.frames.count == 0);
  CHECK(summary.droppedZones == 0);
  CHECK(contains(profiler::formatSummary(summary), "profile: 0 threads, 0 zones"));

  Capture lonely;
  lonely.threads.push_back(thread("idle", 1, {}));
  CHECK(profiler::summarize(lonely).threads.size() == 1);
  CHECK(profiler::summarize(lonely).threads[0].busyNs == 0);
}

TEST_CASE("the_text_gives_the_frames_the_threads_and_the_zones_and_cuts_the_rows_it_is_told_to") {
  Capture capture;
  capture.names = {"outer", "inner"};
  capture.droppedZones = 3;
  capture.threads.push_back(thread("main", 1, {{1000, 1000 + 10 * ms, 0}, {1000 + 2 * ms, 1000 + 4 * ms, 1}}));
  capture.frames = frames({5 * ms, 5 * ms});
  std::string const text = profiler::formatSummary(profiler::summarize(capture));

  CHECK(contains(text, "profile: 1 threads, 2 zones over 10.0 ms, 2 frames"));
  CHECK(contains(text, "3 older zones were overwritten before this capture (raise profiler.capacity)"));
  CHECK(contains(text, "frames: mean 5.00 ms, min 5.00, p50 5.00, p99 5.00, max 5.00"));
  CHECK(contains(text, "main 100.0%  2 zones"));
  CHECK(contains(text, "outer"));
  CHECK(contains(text, "inner"));
  CHECK_FALSE(text.ends_with('\n'));
  // outer: 10 ms in all, 8 ms of its own; inner: 2 ms
  std::size_t const outerRow = text.find("\n  outer");
  REQUIRE(outerRow != std::string::npos);
  std::string const outerLine = text.substr(outerRow, text.find('\n', outerRow + 1) - outerRow);
  CHECK(contains(outerLine, "10.000"));
  CHECK(contains(outerLine, "8.000"));
  CHECK(contains(outerLine, "10000.00")); // the mean and the longest, in microseconds

  std::string const cut = profiler::formatSummary(profiler::summarize(capture), 1);
  CHECK(contains(cut, "\n  outer"));
  CHECK_FALSE(contains(cut, "\n  inner"));
  CHECK(contains(cut, "... and 1 more"));
  CHECK_FALSE(contains(text, "... and"));

  capture.droppedZones = 0;
  capture.frames.clear();
  std::string const quiet = profiler::formatSummary(profiler::summarize(capture));
  CHECK_FALSE(contains(quiet, "overwritten"));
  CHECK_FALSE(contains(quiet, "frames: "));
}
