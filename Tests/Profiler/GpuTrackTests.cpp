#include <atomic>
#include <cstdint>
#include <expected>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Profiler/Profiler.hpp"
#include "Profiler/Summary.hpp"
#include "Profiler/Trace.hpp"
#include "Serialization/Json.hpp"
#include "Support/ProfilerSession.hpp"

using profiler::Capture;
using profiler::ThreadTrack;

namespace {

ThreadTrack const *trackNamed(Capture const &capture, std::string_view name) {
  for (ThreadTrack const &track : capture.gpuTracks) {
    if (track.name == name) {
      return &track;
    }
  }
  return nullptr;
}

std::vector<std::string> namesOf(Capture const &capture, ThreadTrack const &track) {
  std::vector<std::string> names;
  for (profiler::ZoneRecord const &zone : track.zones) {
    names.push_back(capture.names[zone.name]);
  }
  return names;
}

} // namespace

TEST_CASE("a_gpu_track_is_made_once_for_a_name_and_the_tracks_are_numbered_in_the_order_they_were_made") {
  support::ProfilerSession session;
  profiler::GpuTrack const first = profiler::gpuTrack("test.gpu.first");
  profiler::GpuTrack const second = profiler::gpuTrack("test.gpu.second");
  CHECK(first == 0);
  CHECK(second == 1);
  CHECK(profiler::gpuTrack("test.gpu.first") == first);
  CHECK(profiler::gpuTrack("test.gpu.second") == second);
  CHECK(profiler::gpuTrack("test.gpu.first") != second);
}

TEST_CASE("only_a_few_gpu_tracks_may_exist_and_a_zone_for_a_track_that_does_not_exist_is_ignored") {
  support::ProfilerSession session;
  for (std::size_t i = 0; i < profiler::maxGpuTracks; ++i) {
    CHECK(profiler::gpuTrack("test.gpu.many." + std::to_string(i)) == i);
  }
  CHECK(profiler::gpuTrack("test.gpu.many.one-too-many") == profiler::noGpuTrack);
  CHECK(profiler::gpuTrack("test.gpu.many.3") == 3); // a name that exists is still found
  profiler::recordGpu(profiler::noGpuTrack, "ignored", 1, 2);
  profiler::recordGpu(static_cast<profiler::GpuTrack>(profiler::maxGpuTracks), "ignored", 1, 2);
  Capture const capture = profiler::capture();
  CHECK(capture.gpuTracks.size() == profiler::maxGpuTracks);
  CHECK(capture.zoneCount() == 0);
  CHECK(capture.empty());
}

TEST_CASE("zones_recorded_on_a_gpu_track_come_back_in_a_capture_with_their_times_and_the_track_name") {
  support::ProfilerSession session;
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.times");
  profiler::recordGpu(track, "gpu.frame", 1'000, 9'000);
  profiler::recordGpu(track, "gpu.pass.scene", 1'000, 6'000);
  profiler::recordGpu(track, "gpu.pass.present", 6'000, 9'000);
  Capture const capture = profiler::capture();
  REQUIRE(capture.gpuTracks.size() == 1);
  ThreadTrack const &gpu = capture.gpuTracks[0];
  CHECK(gpu.name == "test.gpu.times");
  CHECK(gpu.id == 1);
  CHECK(gpu.alive);
  CHECK(gpu.dropped == 0);
  REQUIRE(gpu.zones.size() == 3);
  CHECK(namesOf(capture, gpu) == std::vector<std::string>{"gpu.frame", "gpu.pass.scene", "gpu.pass.present"});
  CHECK(gpu.zones[0].beginNs == 1'000);
  CHECK(gpu.zones[0].endNs == 9'000);
  CHECK(gpu.zones[2].beginNs == 6'000);
  CHECK(gpu.zones[2].endNs == 9'000);
  // The GPU is not a thread: no CPU thread's track holds these zones. (Not `threads.empty()`: in a run of the whole program other tests have
  // given threads rings, and a ring with no zones is still a track.)
  for (ThreadTrack const &thread : capture.threads) {
    CHECK(thread.zones.empty());
  }
  CHECK(capture.zoneCount() == 3);
  CHECK_FALSE(capture.empty());
}

TEST_CASE("a_gpu_track_ids_are_its_number_plus_one_and_a_name_is_one_name_with_the_threads_zones") {
  support::ProfilerSession session;
  profiler::GpuTrack const a = profiler::gpuTrack("test.gpu.a");
  profiler::GpuTrack const b = profiler::gpuTrack("test.gpu.b");
  static char const sharedName[] = "test.gpu.shared name";
  profiler::recordGpu(a, sharedName, 10, 20);
  profiler::recordGpu(b, "test.gpu.shared name", 30, 40);
  profiler::record("test.gpu.shared name", 50, 60);
  Capture const capture = profiler::capture();
  REQUIRE(capture.gpuTracks.size() == 2);
  CHECK(capture.gpuTracks[0].id == 1);
  CHECK(capture.gpuTracks[1].id == 2);
  REQUIRE(capture.threads.size() == 1);
  // The same text from a thread and from two tracks is one name.
  CHECK(capture.names.size() == 1);
  CHECK(capture.gpuTracks[0].zones[0].name == capture.gpuTracks[1].zones[0].name);
  CHECK(capture.gpuTracks[0].zones[0].name == capture.threads[0].zones[0].name);
}

TEST_CASE("the_zones_of_a_gpu_track_come_out_by_begin_with_the_longer_one_first_and_a_zone_that_ends_before_it_begins_is_left_out") {
  support::ProfilerSession session;
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.order");
  // Added as one frame adds them (the frame, then its passes), the next frame after, and a zone with its times the wrong way round.
  profiler::recordGpu(track, "frame", 100, 400);
  profiler::recordGpu(track, "pass a", 100, 250);
  profiler::recordGpu(track, "pass b", 250, 400);
  profiler::recordGpu(track, "broken", 500, 499);
  profiler::recordGpu(track, "frame", 500, 800);
  profiler::recordGpu(track, "pass a", 500, 800);
  Capture const capture = profiler::capture();
  ThreadTrack const *const gpu = trackNamed(capture, "test.gpu.order");
  REQUIRE(gpu != nullptr);
  CHECK(namesOf(capture, *gpu) == std::vector<std::string>{"frame", "pass a", "pass b", "frame", "pass a"});
}

TEST_CASE("a_gpu_zone_with_no_name_is_left_out_and_one_that_ends_where_it_began_is_kept") {
  support::ProfilerSession session;
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.edges");
  profiler::recordGpu(track, nullptr, 10, 20); // a name is followed to be copied into the capture: a null one would end the program
  profiler::recordGpu(track, "instant", 30, 30);
  profiler::recordGpu(track, "after", 40, 50);
  Capture const capture = profiler::capture();
  ThreadTrack const *const gpu = trackNamed(capture, "test.gpu.edges");
  REQUIRE(gpu != nullptr);
  CHECK(namesOf(capture, *gpu) == std::vector<std::string>{"instant", "after"});
  REQUIRE(gpu->zones.size() == 2);
  CHECK(gpu->zones[0].beginNs == 30);
  CHECK(gpu->zones[0].endNs == 30);
}

TEST_CASE("a_zone_that_began_with_a_longer_one_is_sorted_after_it_even_when_it_was_added_first") {
  support::ProfilerSession session;
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.ties");
  profiler::recordGpu(track, "inner", 100, 200);
  profiler::recordGpu(track, "outer", 100, 300);
  Capture const capture = profiler::capture();
  ThreadTrack const *const gpu = trackNamed(capture, "test.gpu.ties");
  REQUIRE(gpu != nullptr);
  CHECK(namesOf(capture, *gpu) == std::vector<std::string>{"outer", "inner"});
}

TEST_CASE("a_full_gpu_ring_keeps_the_newest_zones_and_counts_the_others_as_dropped") {
  support::ProfilerSession session;
  profiler::configure({.eventsPerThread = 256});
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.ring");
  for (std::uint64_t i = 0; i < 300; ++i) {
    profiler::recordGpu(track, "zone", i * 10, i * 10 + 5);
  }
  Capture const capture = profiler::capture();
  ThreadTrack const *const gpu = trackNamed(capture, "test.gpu.ring");
  REQUIRE(gpu != nullptr);
  // Unlike a thread's ring, a GPU ring is written under a lock and can be read to its last slot.
  REQUIRE(gpu->zones.size() == 256);
  CHECK(gpu->dropped == 44);
  CHECK(capture.droppedZones == 44);
  CHECK(gpu->zones.front().beginNs == 44 * 10);
  CHECK(gpu->zones.back().beginNs == 299 * 10);
}

TEST_CASE("clear_forgets_the_gpu_tracks_with_their_zones_and_a_track_asked_for_again_starts_empty") {
  support::ProfilerSession session;
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.clear");
  profiler::recordGpu(track, "zone", 1, 2);
  profiler::clear();
  CHECK(profiler::capture().gpuTracks.empty());
  profiler::recordGpu(track, "zone", 3, 4); // the old number is no track now
  CHECK(profiler::capture().gpuTracks.empty());
  profiler::GpuTrack const again = profiler::gpuTrack("test.gpu.clear");
  profiler::recordGpu(again, "zone", 5, 6);
  Capture const capture = profiler::capture();
  ThreadTrack const *const gpu = trackNamed(capture, "test.gpu.clear");
  REQUIRE(gpu != nullptr);
  REQUIRE(gpu->zones.size() == 1);
  CHECK(gpu->zones[0].beginNs == 5);
}

TEST_CASE("a_capture_taken_while_a_thread_records_on_a_gpu_track_never_returns_a_zone_that_is_torn") {
  support::ProfilerSession session;
  profiler::configure({.eventsPerThread = 256});
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.torn");
  std::atomic<bool> stop{false};
  std::atomic<std::uint64_t> written{0};
  std::thread writer([&] {
    // A zone is `begin = n`, `end = n + 7`; a torn one would have a begin and an end of different zones.
    for (std::uint64_t n = 0; !stop.load(std::memory_order_relaxed); ++n) {
      profiler::recordGpu(track, "zone", n, n + 7);
      written.store(n + 1, std::memory_order_relaxed);
    }
  });
  // The captures start with the ring being written, not before the writer has begun (a thread takes a while to start).
  while (written.load(std::memory_order_relaxed) < 1000) {
    std::this_thread::yield();
  }
  std::uint64_t checked = 0;
  for (int round = 0; round < 200; ++round) {
    Capture const capture = profiler::capture();
    for (ThreadTrack const &gpu : capture.gpuTracks) {
      for (profiler::ZoneRecord const &zone : gpu.zones) {
        CHECK(zone.endNs == zone.beginNs + 7);
        ++checked;
      }
    }
  }
  stop.store(true);
  writer.join();
  CHECK(checked > 0);
}

TEST_CASE("a_summary_adds_up_the_gpu_tracks_like_threads_and_marks_them") {
  support::ProfilerSession session;
  profiler::GpuTrack const track = profiler::gpuTrack("test.gpu.summary");
  profiler::recordGpu(track, "gpu.frame", 0, 10'000'000);
  profiler::recordGpu(track, "gpu.pass.scene", 0, 6'000'000);
  profiler::recordGpu(track, "gpu.pass.present", 6'000'000, 9'000'000);
  profiler::record("cpu.zone", 0, 2'000'000);
  profiler::Summary const summary = profiler::summarize(profiler::capture());
  REQUIRE(summary.threads.size() == 2);
  CHECK_FALSE(summary.threads[0].gpu);
  CHECK(summary.threads[1].gpu);
  CHECK(summary.threads[1].name == "test.gpu.summary");
  CHECK(summary.threads[1].zones == 3);
  CHECK(summary.threads[1].busyNs == 10'000'000); // only the outermost zone counts
  auto const find = [&](std::string_view name) -> profiler::ZoneStats const * {
    for (profiler::ZoneStats const &zone : summary.zones) {
      if (zone.name == name) {
        return &zone;
      }
    }
    return nullptr;
  };
  profiler::ZoneStats const *const frame = find("gpu.frame");
  REQUIRE(frame != nullptr);
  CHECK(frame->totalNs == 10'000'000);
  CHECK(frame->selfNs == 1'000'000); // less the two passes in it
  profiler::ZoneStats const *const scene = find("gpu.pass.scene");
  REQUIRE(scene != nullptr);
  CHECK(scene->selfNs == 6'000'000);
  CHECK(summary.spanNs == 10'000'000);
  std::string const text = profiler::formatSummary(summary);
  CHECK(text.find("test.gpu.summary") != std::string::npos);
  CHECK(text.find("gpu.pass.scene") != std::string::npos);
}

TEST_CASE("a_trace_puts_the_gpu_tracks_in_a_process_of_their_own_from_the_same_origin_as_the_threads") {
  Capture capture;
  capture.names = {"cpu.zone", "gpu.frame"};
  ThreadTrack cpu;
  cpu.name = "main";
  cpu.id = 1;
  cpu.zones = {{5'000, 9'000, 0}};
  capture.threads.push_back(cpu);
  ThreadTrack gpu;
  gpu.name = "GPU";
  gpu.id = 3; // not the CPU thread's number: the events of the track are told from the thread's by it
  gpu.zones = {{2'000, 8'000, 1}}; // earlier than every CPU zone: the origin is the GPU's
  capture.gpuTracks.push_back(gpu);
  std::ostringstream out;
  profiler::writeChromeTrace(capture, out, {.processName = "game"});
  std::string const text = out.str();
  std::expected<serialization::Value, serialization::Issue> const document = serialization::parseJson(text, serialization::ParseLimits::trusted());
  REQUIRE(document.has_value());
  serialization::Value const *const events = document->find("traceEvents");
  REQUIRE(events != nullptr);
  REQUIRE(events->isArray());
  bool sawProcess = false;
  bool sawThread = false;
  bool sawSort = false;
  bool sawZone = false;
  for (serialization::Value const &event : *events->asArray()) {
    std::string const phase = *event.find("ph")->asString();
    std::int64_t const pid = *event.find("pid")->asInt64();
    if (phase == "M" && *event.find("name")->asString() == "process_name" && pid == 2) {
      sawProcess = *event.find("args")->find("name")->asString() == "GPU";
    } else if (phase == "M" && *event.find("name")->asString() == "thread_name" && pid == 2) {
      sawThread = *event.find("args")->find("name")->asString() == "GPU" && *event.find("tid")->asInt64() == 3;
    } else if (phase == "M" && *event.find("name")->asString() == "thread_sort_index" && pid == 2) {
      sawSort = *event.find("args")->find("sort_index")->asInt64() == 3 && *event.find("tid")->asInt64() == 3;
    } else if (phase == "X" && pid == 2) {
      sawZone = *event.find("name")->asString() == "gpu.frame" && *event.find("cat")->asString() == "gpu" && *event.find("ts")->asReal() == 0.0 &&
                *event.find("dur")->asReal() == 6.0 && *event.find("tid")->asInt64() == 3;
    } else if (phase == "X") {
      CHECK(pid == 1);
      CHECK(*event.find("ts")->asReal() == 3.0); // 5,000 ns less the origin of 2,000
    }
  }
  CHECK(sawProcess);
  CHECK(sawThread);
  CHECK(sawSort);
  CHECK(sawZone);
}

TEST_CASE("a_trace_without_gpu_tracks_has_no_gpu_process") {
  Capture capture;
  capture.names = {"zone"};
  ThreadTrack cpu;
  cpu.name = "main";
  cpu.id = 1;
  cpu.zones = {{1, 2, 0}};
  capture.threads.push_back(cpu);
  std::ostringstream out;
  profiler::writeChromeTrace(capture, out, {});
  CHECK(out.str().find("\"GPU\"") == std::string::npos);
  CHECK(out.str().find("\"pid\":2") == std::string::npos);
}
