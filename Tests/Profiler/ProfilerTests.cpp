#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <latch>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Events/EventBus.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Platform/Thread.hpp"
#include "Profiler/Profiler.hpp"
#include "Support/ProfilerSession.hpp"
#include "VFS/Source.hpp"
#include "VFS/Vfs.hpp"

using profiler::Capture;
using profiler::ThreadTrack;
using profiler::ZoneRecord;
using support::ProfilerSession;
using support::waitForTheClock;

namespace {

/** How many zones of one thread have this name. */
std::size_t countOn(Capture const &capture, ThreadTrack const &thread, std::string_view name) {
  auto const found = std::ranges::find(capture.names, name);
  if (found == capture.names.end()) {
    return 0;
  }
  auto const index = static_cast<std::uint32_t>(found - capture.names.begin());
  return static_cast<std::size_t>(std::ranges::count(thread.zones, index, &ZoneRecord::name));
}

/** How many zones have this name, all threads together. */
std::size_t countNamed(Capture const &capture, std::string_view name) {
  std::size_t count = 0;
  for (ThreadTrack const &thread : capture.threads) {
    count += countOn(capture, thread, name);
  }
  return count;
}

ThreadTrack const *trackNamed(Capture const &capture, std::string_view name) {
  auto const found = std::ranges::find(capture.threads, name, &ThreadTrack::name);
  return found == capture.threads.end() ? nullptr : &*found;
}

/** The track that has a zone of this name (the first, if several do). */
ThreadTrack const *trackWith(Capture const &capture, std::string_view zone) {
  auto const found = std::ranges::find(capture.names, zone);
  if (found == capture.names.end()) {
    return nullptr;
  }
  auto const index = static_cast<std::uint32_t>(found - capture.names.begin());
  for (ThreadTrack const &thread : capture.threads) {
    if (std::ranges::count(thread.zones, index, &ZoneRecord::name) > 0) {
      return &thread;
    }
  }
  return nullptr;
}

std::vector<std::string> namesIn(Capture const &capture, ThreadTrack const &track) {
  std::vector<std::string> names;
  for (ZoneRecord const &zone : track.zones) {
    names.push_back(capture.names[zone.name]);
  }
  return names;
}

/** Runs `body` on a thread of its own, named, and waits for the thread to end. */
template <typename Body> void onThread(char const *name, Body &&body) {
  std::thread thread([name, &body] {
    platform::setCurrentThreadName(name);
    body();
  });
  thread.join();
}

/** A test that waits for something that never happens must fail, not hang. */
template <typename Predicate> bool waitUntil(Predicate &&done) {
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!done()) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::yield();
  }
  return true;
}

} // namespace

TEST_CASE("zones_are_not_recorded_while_the_profiler_is_off") {
  ProfilerSession::reset();
  CHECK_FALSE(profiler::enabled());
  {
    ENGINE_ZONE("test.off");
  }
  profiler::markFrame();
  profiler::markFrame();
  jobs::JobSystem pool(0);
  jobs::JobGroup group;
  pool.submit(group, []() noexcept {}, jobs::Priority::Normal, "test.job_while_off");
  pool.wait(group);
  CHECK(profiler::capture().empty());
  CHECK(profiler::stats().zonesHeld == 0);
  CHECK_FALSE(profiler::stats().enabled);
}

TEST_CASE("a_zone_is_recorded_with_its_name_and_the_time_it_took") {
  ProfilerSession const session;
  std::uint64_t const before = profiler::now();
  {
    ENGINE_ZONE("test.sleep");
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  std::uint64_t const after = profiler::now();

  Capture const capture = profiler::capture();
  REQUIRE(capture.zoneCount() == 1);
  REQUIRE(capture.names.size() == 1);
  CHECK(capture.names[0] == "test.sleep");
  ThreadTrack const *track = trackWith(capture, "test.sleep");
  REQUIRE(track != nullptr);
  CHECK(track->alive);
  REQUIRE(track->zones.size() == 1);
  ZoneRecord const zone = track->zones[0];
  CHECK(zone.beginNs >= before);
  CHECK(zone.endNs <= after);
  CHECK(zone.endNs - zone.beginNs >= 3'000'000); // (a sleep can come back a little early on a coarse timer)
  CHECK(profiler::stats().zonesHeld == 1);
}

TEST_CASE("zones_nest_by_time_and_the_capture_lists_the_outer_one_first") {
  ProfilerSession const session;
  {
    ENGINE_ZONE("test.outer");
    waitForTheClock();
    {
      ENGINE_ZONE("test.first");
      waitForTheClock();
    }
    waitForTheClock();
    {
      ENGINE_ZONE("test.second");
      waitForTheClock();
    }
    waitForTheClock();
  }
  Capture const capture = profiler::capture();
  ThreadTrack const *track = trackWith(capture, "test.outer");
  REQUIRE(track != nullptr);
  CHECK(namesIn(capture, *track) == std::vector<std::string>{"test.outer", "test.first", "test.second"});
  std::vector<ZoneRecord> const &zones = track->zones;
  REQUIRE(zones.size() == 3);
  for (std::size_t inner : {1u, 2u}) {
    CHECK(zones[inner].beginNs > zones[0].beginNs);
    CHECK(zones[inner].endNs < zones[0].endNs);
  }
  CHECK(zones[1].endNs < zones[2].beginNs);
}

TEST_CASE("zones_that_begin_together_come_out_longest_first_and_equal_ones_outer_first") {
  ProfilerSession const session;
  // What a coarse clock makes possible: the inner zone ends first, so it is recorded first, with the outer's times.
  profiler::record("test.inner", 10, 20);
  profiler::record("test.outer", 10, 20);
  profiler::record("test.short", 30, 40);
  profiler::record("test.long", 30, 50);
  profiler::record("test.early", 5, 5);
  Capture const capture = profiler::capture();
  ThreadTrack const *track = trackWith(capture, "test.early");
  REQUIRE(track != nullptr);
  CHECK(namesIn(capture, *track) ==
        std::vector<std::string>{"test.early", "test.outer", "test.inner", "test.long", "test.short"});
}

TEST_CASE("a_zone_that_ends_before_it_begins_is_left_out_of_a_capture") {
  ProfilerSession const session;
  profiler::record("test.backwards", 20, 10); // not a thing a clock can make: a reader must not trust it
  profiler::record("test.forwards", 10, 20);
  Capture const capture = profiler::capture();
  CHECK(countNamed(capture, "test.backwards") == 0);
  CHECK(countNamed(capture, "test.forwards") == 1);
}

TEST_CASE("two_zones_in_one_scope_are_two_zones_of_their_own") {
  ProfilerSession const session;
  {
    ENGINE_ZONE("test.macro_a");
    ENGINE_ZONE("test.macro_b");
  }
  Capture const capture = profiler::capture();
  CHECK(countNamed(capture, "test.macro_a") == 1);
  CHECK(countNamed(capture, "test.macro_b") == 1);
}

TEST_CASE("a_zone_decides_when_it_begins_so_switching_the_profiler_inside_it_leaves_it_whole") {
  ProfilerSession const session;
  {
    ENGINE_ZONE("test.on_then_off");
    profiler::setEnabled(false);
  }
  {
    ENGINE_ZONE("test.off_then_on");
    profiler::setEnabled(true);
  }
  Capture const capture = profiler::capture();
  CHECK(countNamed(capture, "test.on_then_off") == 1);
  CHECK(countNamed(capture, "test.off_then_on") == 0);
  ThreadTrack const *track = trackWith(capture, "test.on_then_off");
  REQUIRE(track != nullptr);
  CHECK(track->zones[0].endNs >= track->zones[0].beginNs);
}

TEST_CASE("two_names_with_the_same_text_are_one_name") {
  ProfilerSession const session;
  std::string const first = "test.same";
  std::string const second = std::string("test.") + "same"; // another address, the same text
  profiler::record(first.c_str(), 1, 2);
  profiler::record(second.c_str(), 3, 4);
  profiler::record(first.c_str(), 5, 6);
  Capture const capture = profiler::capture();
  CHECK(capture.names == std::vector<std::string>{"test.same"});
  ThreadTrack const *track = trackWith(capture, "test.same");
  REQUIRE(track != nullptr);
  CHECK(track->zones.size() == 3);
}

TEST_CASE("the_ring_keeps_the_newest_zones_and_counts_the_ones_it_overwrote") {
  ProfilerSession const session;
  profiler::configure({.eventsPerThread = 256}); // for the rings made from now on: this thread's is new
  onThread("test-ring", [] {
    for (std::uint64_t i = 0; i < 1000; ++i) {
      profiler::record("test.ring", i * 10, i * 10 + 5);
    }
  });
  Capture const capture = profiler::capture();
  ThreadTrack const *track = trackNamed(capture, "test-ring");
  REQUIRE(track != nullptr);
  // A ring of 256 slots has 255 that a capture can trust: the one the thread is about to write is not.
  REQUIRE(track->zones.size() == 255);
  CHECK(track->zones.front().beginNs == (1000 - 255) * 10);
  CHECK(track->zones.back().beginNs == 999 * 10);
  CHECK(track->dropped == 1000 - 255);
  CHECK(capture.droppedZones == 1000 - 255);

  profiler::Stats const stats = profiler::stats();
  CHECK(stats.zonesHeld == 255);
  CHECK(stats.zonesDropped == 1000 - 255);
}

TEST_CASE("the_ring_size_is_rounded_up_to_a_power_of_two_and_held_in_range") {
  ProfilerSession const session;
  auto const sizeFor = [](std::size_t wanted) {
    profiler::configure({.eventsPerThread = wanted});
    return profiler::config().eventsPerThread;
  };
  CHECK(sizeFor(1000) == 1024);
  CHECK(sizeFor(1024) == 1024);
  CHECK(sizeFor(1025) == 2048);
  CHECK(sizeFor(0) == profiler::minEventsPerThread);
  CHECK(sizeFor(1) == profiler::minEventsPerThread);
  CHECK(sizeFor(profiler::minEventsPerThread) == profiler::minEventsPerThread);
  CHECK(sizeFor(profiler::maxEventsPerThread) == profiler::maxEventsPerThread);
  CHECK(sizeFor(std::size_t{1} << 40) == profiler::maxEventsPerThread);
  CHECK(profiler::stats().eventsPerThread == profiler::maxEventsPerThread);

  profiler::configure({.maxThreads = 0});
  CHECK(profiler::config().maxThreads == 1);
  profiler::configure({.maxThreads = 7});
  CHECK(profiler::config().maxThreads == 7);
}

TEST_CASE("clear_forgets_the_zones_and_a_ring_that_has_wrapped_starts_afresh") {
  ProfilerSession const session;
  profiler::configure({.eventsPerThread = 256});
  std::latch recorded(1);
  std::atomic<bool> go{false};
  std::thread thread([&] {
    platform::setCurrentThreadName("test-clear");
    for (std::uint64_t i = 0; i < 1000; ++i) {
      profiler::record("test.before", i, i + 1);
    }
    recorded.count_down();
    while (!go.load()) {
      std::this_thread::yield();
    }
    for (std::uint64_t i = 0; i < 3; ++i) {
      profiler::record("test.after", 2000 + i, 2000 + i + 1);
    }
  });
  // A failed REQUIRE below must not leave the thread waiting for a joiner that will never come.
  struct Release {
    std::atomic<bool> &go;
    std::thread &thread;
    ~Release() {
      go.store(true);
      if (thread.joinable()) {
        thread.join();
      }
    }
  } const release{go, thread};
  recorded.wait();
  Capture const full = profiler::capture();
  REQUIRE(trackNamed(full, "test-clear") != nullptr);
  CHECK(trackNamed(full, "test-clear")->zones.size() == 255);

  profiler::clear();
  Capture const emptied = profiler::capture();
  REQUIRE(trackNamed(emptied, "test-clear") != nullptr); // the thread is still there; what it did is not
  CHECK(trackNamed(emptied, "test-clear")->zones.empty());
  CHECK(trackNamed(emptied, "test-clear")->dropped == 0);
  CHECK(emptied.droppedZones == 0);
  CHECK(profiler::stats().zonesHeld == 0);

  go.store(true);
  thread.join();
  Capture const later = profiler::capture();
  ThreadTrack const *track = trackNamed(later, "test-clear");
  REQUIRE(track != nullptr);
  CHECK(namesIn(later, *track) == std::vector<std::string>{"test.after", "test.after", "test.after"});
  CHECK(track->dropped == 0);
}

TEST_CASE("the_zones_of_a_thread_that_ended_stay_until_clear") {
  ProfilerSession const session;
  onThread("test-ended", [] {
    for (std::uint64_t i = 0; i < 3; ++i) {
      profiler::record("test.ended", i * 10, i * 10 + 5);
    }
  });
  Capture const capture = profiler::capture();
  ThreadTrack const *track = trackNamed(capture, "test-ended");
  REQUIRE(track != nullptr);
  CHECK_FALSE(track->alive);
  CHECK(track->zones.size() == 3);
  CHECK(profiler::stats().endedThreads == 1);

  profiler::clear();
  CHECK(trackNamed(profiler::capture(), "test-ended") == nullptr);
  CHECK(profiler::stats().endedThreads == 0);
}

TEST_CASE("a_thread_without_a_name_is_called_thread_and_its_number") {
  ProfilerSession const session;
  std::thread([] { profiler::record("test.unnamed", 1, 2); }).join();
  Capture const capture = profiler::capture();
  ThreadTrack const *track = trackWith(capture, "test.unnamed");
  REQUIRE(track != nullptr);
  CHECK(track->name == std::format("thread {}", track->id));
  CHECK(track->id >= 1);
}

TEST_CASE("threads_beyond_the_limit_record_nothing_and_a_thread_that_ended_gives_its_ring_up") {
  ProfilerSession const session;
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);

  profiler::record("test.limit_main", 1, 2); // this thread has a ring of its own, whichever tests ran before
  profiler::Stats const before = profiler::stats();
  profiler::configure({.maxThreads = before.liveThreads + before.endedThreads + 2});

  // Four threads alive at once, one after the other: two find a place for a ring, the other two do not.
  std::latch gate(1);
  std::atomic<int> recorded{0};
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([&gate, &recorded, i] {
      platform::setCurrentThreadName(std::format("test-limit-{}", i));
      profiler::record("test.limit", 10, 20);
      profiler::record("test.limit", 30, 40);
      recorded.fetch_add(1);
      gate.wait();
    });
    REQUIRE(waitUntil([&] { return recorded.load() == i + 1; }));
  }
  Capture capture = profiler::capture();
  CHECK(countNamed(capture, "test.limit") == 4);
  CHECK(capture.droppedZones == 4); // every zone of the two threads without a ring is counted
  CHECK(profiler::stats().zonesDropped == 4);
  CHECK(trackNamed(capture, "test-limit-2") == nullptr);
  CHECK(trackNamed(capture, "test-limit-3") == nullptr);
  gate.count_down();
  for (std::thread &thread : threads) {
    thread.join();
  }
  int warnings = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    warnings += entry.channel == "profiler" && entry.level == logging::Level::Warning ? 1 : 0;
  }
  CHECK(warnings == 1); // once, not for every thread or zone

  // All four have ended: a new thread takes the ring of the one that ended first, and the other stays.
  onThread("test-limit-new", [] { profiler::record("test.limit_new", 10, 20); });
  capture = profiler::capture();
  CHECK(trackNamed(capture, "test-limit-0") == nullptr);
  CHECK(trackNamed(capture, "test-limit-1") != nullptr);
  REQUIRE(trackNamed(capture, "test-limit-new") != nullptr);
  CHECK(trackNamed(capture, "test-limit-new")->zones.size() == 1);
  CHECK(capture.droppedZones == 4); // nothing more was lost

  // The new thread sits where the old one did in the list of rings, and still comes last: threads are listed by number,
  // and every thread has a number of its own.
  for (std::size_t i = 1; i < capture.threads.size(); ++i) {
    CHECK(capture.threads[i].id > capture.threads[i - 1].id);
  }
  CHECK(capture.threads.back().name == "test-limit-new");

  // `clear` forgets the zones that had no ring, and lets the warning be given again.
  profiler::clear();
  CHECK(profiler::capture().droppedZones == 0);
  CHECK(profiler::stats().zonesDropped == 0);
  profiler::configure({.maxThreads = profiler::stats().liveThreads});
  onThread("test-limit-refused", [] { profiler::record("test.limit_refused", 10, 20); });
  CHECK(profiler::capture().droppedZones == 1);
  warnings = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    warnings += entry.channel == "profiler" && entry.level == logging::Level::Warning ? 1 : 0;
  }
  CHECK(warnings == 2);
}

TEST_CASE("a_capture_taken_while_threads_record_never_returns_a_zone_that_is_torn") {
  ProfilerSession const session;
  profiler::configure({.eventsPerThread = 256}); // small, so that the writers lap the reader again and again
  constexpr int writers = 4;
  static constexpr std::array<char const *, writers> names = {"test.w0", "test.w1", "test.w2", "test.w3"};
  std::atomic<bool> stop{false};
  std::atomic<int> started{0};
  std::array<std::atomic<std::uint64_t>, writers> written{};
  std::vector<std::thread> threads;
  for (int w = 0; w < writers; ++w) {
    threads.emplace_back([&, w] {
      platform::setCurrentThreadName(std::format("test-writer-{}", w));
      started.fetch_add(1);
      std::uint64_t i = 0;
      while (!stop.load(std::memory_order_relaxed)) {
        profiler::record(names[static_cast<std::size_t>(w)], i, i + 1); // zone i: begins at i, ends at i + 1
        ++i;
      }
      written[static_cast<std::size_t>(w)].store(i);
    });
  }
  REQUIRE(waitUntil([&] { return started.load() == writers; }));

  // Whatever a capture returns of a thread must be one run of consecutive zones of that thread, each whole.
  std::size_t zonesSeen = 0;
  std::string problem;
  for (int round = 0; round < 3000 && problem.empty(); ++round) {
    Capture const capture = profiler::capture();
    for (ThreadTrack const &track : capture.threads) {
      if (!track.name.starts_with("test-writer-")) {
        continue;
      }
      auto const w = static_cast<std::size_t>(track.name.back() - '0');
      for (std::size_t k = 0; k < track.zones.size() && problem.empty(); ++k) {
        ZoneRecord const &zone = track.zones[k];
        if (capture.names[zone.name] != names[w]) {
          problem = std::format("{}: zone {} is called {}", track.name, k, capture.names[zone.name]);
        } else if (zone.endNs != zone.beginNs + 1) {
          problem = std::format("{}: zone {} begins at {} and ends at {}", track.name, k, zone.beginNs, zone.endNs);
        } else if (k > 0 && zone.beginNs != track.zones[k - 1].beginNs + 1) {
          problem = std::format("{}: zone {} begins at {} after one that began at {}", track.name, k, zone.beginNs,
                                track.zones[k - 1].beginNs);
        }
      }
      zonesSeen += track.zones.size();
    }
  }
  stop.store(true);
  for (std::thread &thread : threads) {
    thread.join();
  }
  CHECK_MESSAGE(problem.empty(), problem);
  CHECK(zonesSeen > 0);
  for (std::size_t w = 0; w < writers; ++w) {
    CHECK_MESSAGE(written[w].load() > 256 * 20, "writer ", w, " wrapped its ring only ", written[w].load() / 256, " times");
  }
}

TEST_CASE("every_job_the_job_system_runs_is_a_zone_of_its_label") {
  ProfilerSession const session;
  jobs::JobSystem pool(0);
  jobs::JobGroup group;
  for (int i = 0; i < 5; ++i) {
    pool.submit(group, []() noexcept {}, jobs::Priority::Normal, "test.job");
  }
  pool.wait(group);
  CHECK(countNamed(profiler::capture(), "test.job") == 5);

  // The zone is the time the job ran, not a point.
  pool.submit(group, []() noexcept { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }, jobs::Priority::Normal,
              "test.slow_job");
  pool.wait(group);
  Capture const slow = profiler::capture();
  ThreadTrack const *const track = trackWith(slow, "test.slow_job");
  REQUIRE(track != nullptr);
  for (profiler::ZoneRecord const &zone : track->zones) {
    if (slow.names[zone.name] == "test.slow_job") {
      CHECK(zone.endNs - zone.beginNs >= 3'000'000);
    }
  }

  // The calling thread's share of a parallelFor is one zone, and with no workers there is no other.
  pool.parallelFor(100, 10, [](std::size_t, std::size_t) noexcept {}, jobs::Priority::Normal, "test.for");
  CHECK(countNamed(profiler::capture(), "test.for") == 1);

  // A job that nobody waits for is a zone too, when it runs.
  pool.submit([]() noexcept {}, jobs::Priority::Background, "test.loose");
  CHECK(pool.runQueued() == 1);
  CHECK(countNamed(profiler::capture(), "test.loose") == 1);
}

TEST_CASE("the_jobs_of_a_pool_with_workers_are_zones_of_the_threads_that_ran_them") {
  ProfilerSession const session;
  jobs::JobSystem pool(3);
  std::latch together(3); // the three jobs can only finish all at once, so they run on three different threads
  jobs::JobGroup group;
  for (int i = 0; i < 3; ++i) {
    pool.submit(group, [&together]() noexcept { together.arrive_and_wait(); }, jobs::Priority::Normal, "test.together");
  }
  pool.wait(group);
  Capture capture = profiler::capture();
  CHECK(countNamed(capture, "test.together") == 3);
  std::size_t tracks = 0;
  std::size_t workerTracks = 0;
  for (ThreadTrack const &thread : capture.threads) {
    if (countOn(capture, thread, "test.together") > 0) {
      ++tracks;
      workerTracks += thread.name.starts_with("Worker ") ? 1 : 0;
    }
  }
  CHECK(tracks == 3);
  CHECK(workerTracks >= 2); // the thread that waits may have taken one of the jobs itself

  // One zone for the caller's share, and one for each helper job it queued: one for each of the three workers.
  pool.parallelFor(100, 10, [](std::size_t, std::size_t) noexcept {}, jobs::Priority::Normal, "test.for");
  CHECK(countNamed(profiler::capture(), "test.for") == 4);
}

TEST_CASE("a_frame_is_the_time_between_two_marks_and_a_mark_is_ignored_while_the_profiler_is_off") {
  ProfilerSession const session;
  waitForTheClock();
  std::uint64_t const before = profiler::now();
  profiler::markFrame();
  CHECK(profiler::capture().frames.empty()); // one mark is the start of a frame, not a frame
  for (int i = 0; i < 3; ++i) {
    waitForTheClock();
    profiler::markFrame();
  }
  Capture capture = profiler::capture();
  REQUIRE(capture.frames.size() == 3);
  CHECK(capture.frames[0].beginNs >= before); // the first frame begins at the first mark, not before it
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(capture.frames[i].endNs > capture.frames[i].beginNs);
    if (i > 0) {
      CHECK(capture.frames[i].beginNs == capture.frames[i - 1].endNs);
      CHECK(capture.frames[i].index == capture.frames[i - 1].index + 1);
    }
  }
  CHECK(profiler::stats().frames == 3);

  profiler::setEnabled(false);
  waitForTheClock();
  profiler::markFrame();
  CHECK(profiler::capture().frames.size() == 3);
  profiler::setEnabled(true);
  waitForTheClock();
  profiler::markFrame();
  capture = profiler::capture();
  REQUIRE(capture.frames.size() == 4); // the ignored mark left no trace: the new frame runs from the last mark that counted
  CHECK(capture.frames[3].beginNs == capture.frames[2].endNs);

  std::uint64_t const lastIndex = capture.frames.back().index;
  profiler::clear();
  CHECK(profiler::capture().frames.empty());
  CHECK(profiler::stats().frames == 0);
  profiler::markFrame();
  waitForTheClock();
  profiler::markFrame();
  capture = profiler::capture();
  REQUIRE(capture.frames.size() == 1);
  CHECK(capture.frames[0].index > lastIndex);
}

TEST_CASE("only_the_newest_frame_marks_are_kept") {
  ProfilerSession const session;
  std::size_t const marks = profiler::maxFrameMarks + 10;
  for (std::size_t i = 0; i < marks; ++i) {
    profiler::markFrame();
  }
  Capture const capture = profiler::capture();
  REQUIRE(capture.frames.size() == profiler::maxFrameMarks - 1);
  CHECK(capture.frames.back().index == capture.frames.front().index + capture.frames.size() - 1);
  CHECK(profiler::stats().frames == profiler::maxFrameMarks - 1);
  for (std::size_t i = 1; i < capture.frames.size(); ++i) {
    CHECK(capture.frames[i].beginNs == capture.frames[i - 1].endNs);
    CHECK(capture.frames[i].index == capture.frames[i - 1].index + 1);
  }
}

TEST_CASE("the_events_the_files_and_the_job_system_are_zoned_by_the_engine_itself") {
  ProfilerSession const session;
  events::EventBus bus;
  bus.dispatch();
  bus.dispatch();
  vfs::Vfs files;
  REQUIRE(files.mount("test", std::make_shared<vfs::MemorySource>()).has_value());
  files.rescan();
  Capture const capture = profiler::capture();
  CHECK(countNamed(capture, "events.dispatch") == 2);
  CHECK(countNamed(capture, "vfs.mount") == 1);
  CHECK(countNamed(capture, "vfs.rescan") == 1);
}
