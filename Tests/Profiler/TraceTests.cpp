#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Profiler/Profiler.hpp"
#include "Profiler/Trace.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Value.hpp"
#include "Support/TempDir.hpp"

using profiler::Capture;
using profiler::FrameRecord;
using profiler::ThreadTrack;
using profiler::ZoneRecord;
using serialization::Value;

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

std::string traceOf(Capture const &capture, profiler::TraceOptions const &options = {}) {
  std::ostringstream out;
  profiler::writeChromeTrace(capture, out, options);
  return out.str();
}

/** The trace as a JSON document: the test fails, with the parser's message, if it is not one. */
Value parsed(std::string const &text) {
  std::expected<Value, serialization::Issue> const value = serialization::parseJson(text, serialization::ParseLimits::trusted());
  std::string const why = value ? std::string() : value.error().message;
  REQUIRE_MESSAGE(value.has_value(), why);
  return *value;
}

Value::Array const &eventsOf(Value const &document) {
  Value const *events = document.find("traceEvents");
  REQUIRE(events != nullptr);
  REQUIRE(events->isArray());
  return *events->asArray();
}

std::string text(Value const &object, std::string_view key) {
  Value const *value = object.find(key);
  REQUIRE(value != nullptr);
  REQUIRE(value->isString());
  return *value->asString();
}

double number(Value const &object, std::string_view key) {
  Value const *value = object.find(key);
  REQUIRE(value != nullptr);
  REQUIRE(value->isReal());
  return *value->asReal();
}

ThreadTrack thread(std::string name, std::uint32_t id, std::vector<ZoneRecord> zones) {
  ThreadTrack track;
  track.name = std::move(name);
  track.id = id;
  track.zones = std::move(zones);
  return track;
}

/** The events with this phase ("X" a zone or frame, "M" a name). */
std::vector<Value const *> withPhase(Value::Array const &events, std::string_view phase) {
  std::vector<Value const *> found;
  for (Value const &event : events) {
    if (text(event, "ph") == phase) {
      found.push_back(&event);
    }
  }
  return found;
}

std::string readFile(std::filesystem::path const &path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("a_trace_is_valid_json_with_a_track_for_each_thread_and_one_for_the_frames") {
  Capture capture;
  capture.names = {"world.mesh", "world.generate"};
  capture.threads.push_back(thread("main", 1, {{1000, 9000, 0}}));
  capture.threads.push_back(thread("Worker 1", 2, {{2000, 5000, 1}, {6000, 8000, 0}}));
  capture.frames = {{.index = 40, .beginNs = 1000, .endNs = 6000}, {.index = 41, .beginNs = 6000, .endNs = 9000}};
  Value const document = parsed(traceOf(capture, {.processName = "my game"}));

  Value::Array const &events = eventsOf(document);
  std::vector<Value const *> const spans = withPhase(events, "X");
  CHECK(spans.size() == 3 + 2); // zones and frames
  std::vector<Value const *> const names = withPhase(events, "M");
  // The process, the frames' track and its sort order, and a track and a sort order for each of the two threads.
  CHECK(names.size() == 1 + 2 + 2 * 2);

  std::vector<std::string> threadNames;
  std::string processName;
  for (Value const *meta : names) {
    Value const *args = meta->find("args");
    REQUIRE(args != nullptr);
    if (text(*meta, "name") == "process_name") {
      processName = text(*args, "name");
    } else if (text(*meta, "name") == "thread_name") {
      threadNames.push_back(text(*args, "name") + "#" + std::to_string(*meta->find("tid")->asInt64()));
    }
  }
  CHECK(processName == "my game");
  CHECK(threadNames == std::vector<std::string>{"Frames#0", "main#1", "Worker 1#2"});
  // The tracks are shown in this order: the frames first, then the threads by their number.
  std::vector<std::string> sortIndexes;
  for (Value const *meta : names) {
    if (text(*meta, "name") == "thread_sort_index") {
      sortIndexes.push_back(std::to_string(*meta->find("tid")->asInt64()) + "=" + std::to_string(*meta->find("args")->find("sort_index")->asInt64()));
    }
  }
  CHECK(sortIndexes == std::vector<std::string>{"0=0", "1=1", "2=2"});

  std::vector<std::string> zones;
  std::vector<std::string> frames;
  for (Value const *span : spans) {
    (text(*span, "cat") == "frame" ? frames : zones).push_back(text(*span, "name"));
    CHECK(*span->find("pid")->asInt64() == 1);
  }
  CHECK(frames == std::vector<std::string>{"frame 40", "frame 41"});
  CHECK(zones == std::vector<std::string>{"world.mesh", "world.generate", "world.mesh"});
  for (Value const *span : spans) {
    CHECK((text(*span, "cat") == "frame") == (*span->find("tid")->asInt64() == 0));
  }
  CHECK(text(document, "displayTimeUnit") == "ms");
  CHECK(*document.find("otherData")->find("zonesDropped")->asInt64() == 0);
}

TEST_CASE("times_are_microseconds_from_the_first_moment_with_the_nanoseconds_as_decimals") {
  Capture capture;
  capture.names = {"a", "b"};
  // 1.000123456 s after the clock's start: only the distances from the first begin go into the file.
  capture.threads.push_back(thread("main", 1, {{1'000'123'456, 1'000'125'956, 0}, {1'000'124'956, 1'000'125'000, 1}}));
  std::string const trace = traceOf(capture);
  CHECK(contains(trace, "\"ts\":0.000,\"dur\":2.500"));
  CHECK(contains(trace, "\"ts\":1.500,\"dur\":0.044"));

  Value const document = parsed(trace);
  std::vector<Value const *> const spans = withPhase(eventsOf(document), "X");
  REQUIRE(spans.size() == 2);
  CHECK(number(*spans[0], "ts") == doctest::Approx(0.0));
  CHECK(number(*spans[0], "dur") == doctest::Approx(2.5));
  CHECK(number(*spans[1], "ts") == doctest::Approx(1.5));
}

TEST_CASE("the_origin_is_the_earliest_begin_of_any_zone_or_frame") {
  Capture capture;
  capture.names = {"a"};
  capture.threads.push_back(thread("main", 1, {{5000, 6000, 0}}));
  capture.frames = {{.index = 0, .beginNs = 3000, .endNs = 7000}};
  std::string const trace = traceOf(capture);
  CHECK(contains(trace, "\"name\":\"frame 0\",\"ts\":0.000,\"dur\":4.000"));
  CHECK(contains(trace, "\"ts\":2.000,\"dur\":1.000"));
}

TEST_CASE("names_with_quotes_backslashes_and_control_characters_survive_a_round_trip") {
  std::string const awkward = std::string("say \"hi\" \\ back\nnew\ttab\rcr") + '\x01' + "end \xC3\xA9 \xE2\x82\xAC";
  Capture capture;
  capture.names = {awkward};
  capture.threads.push_back(thread(awkward, 1, {{0, 10, 0}}));
  std::string const trace = traceOf(capture, {.processName = awkward});
  // As written: each special character in its short form, a control character as \u0001, and valid UTF-8 left as it is.
  CHECK(contains(trace, "say \\\"hi\\\" \\\\ back\\nnew\\ttab\\rcr\\u0001end \xC3\xA9 \xE2\x82\xAC"));
  Value const document = parsed(trace);
  std::vector<Value const *> const spans = withPhase(eventsOf(document), "X");
  REQUIRE(spans.size() == 1);
  CHECK(text(*spans[0], "name") == awkward);
  bool threadNameSeen = false;
  for (Value const *meta : withPhase(eventsOf(document), "M")) {
    if (text(*meta, "name") == "thread_name" && *meta->find("tid")->asInt64() == 1) {
      CHECK(text(*meta->find("args"), "name") == awkward);
      threadNameSeen = true;
    }
  }
  CHECK(threadNameSeen);
}

TEST_CASE("a_name_that_is_not_utf_8_is_still_written_as_valid_json") {
  // A thread's name cut in the middle of a character, as the platform layer's 31-byte limit can do.
  std::string const cut = "caf\xC3";
  Capture capture;
  capture.names = {"a"};
  capture.threads.push_back(thread(cut, 1, {{0, 10, 0}}));
  std::string const trace = traceOf(capture);
  CHECK(contains(trace, "caf\\u00c3"));
  Value const document = parsed(trace);
  bool seen = false;
  for (Value const *meta : withPhase(eventsOf(document), "M")) {
    if (text(*meta, "name") == "thread_name" && *meta->find("tid")->asInt64() == 1) {
      CHECK(text(*meta->find("args"), "name") == "caf\xC3\x83"); // each byte as the code point of that value
      seen = true;
    }
  }
  CHECK(seen);
}

TEST_CASE("an_empty_capture_is_a_trace_with_only_the_names_of_the_tracks") {
  Value const document = parsed(traceOf(Capture{}));
  Value::Array const &events = eventsOf(document);
  CHECK(withPhase(events, "X").empty());
  CHECK(withPhase(events, "M").size() == 3); // the process, and the frames' track with its sort order

  Capture capture;
  capture.droppedZones = 12;
  capture.threads.push_back(thread("idle", 1, {}));
  Value const withDrops = parsed(traceOf(capture));
  CHECK(*withDrops.find("otherData")->find("zonesDropped")->asInt64() == 12);
  CHECK(withPhase(eventsOf(withDrops), "M").size() == 3 + 2);
}

TEST_CASE("a_zone_whose_name_the_capture_does_not_have_is_left_out_of_the_trace") {
  Capture capture;
  capture.names = {"good"};
  capture.threads.push_back(thread("main", 1, {{0, 10, 0}, {20, 30, 9}, {40, 50, 0}}));
  Value const document = parsed(traceOf(capture));
  CHECK(withPhase(eventsOf(document), "X").size() == 2);
}

TEST_CASE("a_trace_of_many_zones_is_valid_across_the_pieces_it_is_written_in") {
  Capture capture;
  capture.names = {"a fairly long zone name, so that the pieces fill up quickly", "b"};
  std::vector<ZoneRecord> zones;
  for (std::uint64_t i = 0; i < 20000; ++i) {
    zones.push_back({i * 100, i * 100 + 50, static_cast<std::uint32_t>(i % 2)});
  }
  capture.threads.push_back(thread("main", 1, std::move(zones)));
  for (std::uint64_t i = 0; i < 5000; ++i) {
    capture.frames.push_back({.index = i, .beginNs = i * 400, .endNs = i * 400 + 400});
  }
  std::string const trace = traceOf(capture);
  CHECK(trace.size() > 4 * (std::size_t{1} << 16)); // more than a few pieces
  Value const document = parsed(trace);
  CHECK(withPhase(eventsOf(document), "X").size() == 25000);
}

TEST_CASE("saving_a_trace_writes_the_file_whole_makes_the_folders_and_leaves_no_temporary_file") {
  support::TempDir const dir;
  Capture capture;
  capture.names = {"a"};
  capture.threads.push_back(thread("main", 1, {{0, 10, 0}}));
  std::filesystem::path const file = dir.at("deep/er/trace.json");

  std::expected<std::uintmax_t, std::string> saved = profiler::saveChromeTrace(capture, file);
  REQUIRE(saved.has_value());
  CHECK(*saved == std::filesystem::file_size(file));
  CHECK(readFile(file) == traceOf(capture));
  CHECK(std::filesystem::exists(file));
  CHECK_FALSE(std::filesystem::exists(file.string() + ".tmp"));

  // Saved again, it replaces the old file.
  capture.names = {"b"};
  saved = profiler::saveChromeTrace(capture, file);
  REQUIRE(saved.has_value());
  CHECK(readFile(file) == traceOf(capture));
  CHECK(contains(readFile(file), "\"name\":\"b\""));
}

TEST_CASE("a_trace_that_cannot_be_saved_says_why_and_changes_nothing") {
  support::TempDir const dir;
  REQUIRE(dir.write("blocker", "a file where a folder is needed"));
  Capture capture;
  capture.names = {"a"};
  capture.threads.push_back(thread("main", 1, {{0, 10, 0}}));

  std::expected<std::uintmax_t, std::string> const refused = profiler::saveChromeTrace(capture, dir.at("blocker/trace.json"));
  CHECK_FALSE(refused.has_value());
  CHECK(contains(refused.error(), "cannot make"));
  CHECK(readFile(dir.at("blocker")) == "a file where a folder is needed");

  // The target is a folder: the rename fails, and the temporary file does not stay.
  REQUIRE(std::filesystem::create_directories(dir.at("taken.json")));
  std::expected<std::uintmax_t, std::string> const blocked = profiler::saveChromeTrace(capture, dir.at("taken.json"));
  CHECK_FALSE(blocked.has_value());
  CHECK(contains(blocked.error(), "cannot replace"));
  CHECK_FALSE(std::filesystem::exists(dir.at("taken.json").string() + ".tmp"));
  CHECK(std::filesystem::is_directory(dir.at("taken.json")));
}
