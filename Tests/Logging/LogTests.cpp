#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Platform/Thread.hpp"
#include "Support/TempDir.hpp"

using logging::Channel;
using logging::Level;
using logging::MemorySink;

// A type that counts how often it is formatted, to show that a line held back by its channel is never formatted at all.
struct Counted {};
inline std::atomic<int> countedFormatted{0};

template <>
struct std::formatter<Counted> {
  constexpr auto parse(std::format_parse_context &context) { return context.begin(); }
  auto format(Counted, std::format_context &context) const {
    ++countedFormatted;
    return std::format_to(context.out(), "counted");
  }
};

namespace {

namespace fs = std::filesystem;

// The console prints to standard error, and these tests write warnings and errors on purpose: they read the log through
// sinks, and the console stays quiet for the whole run of the test program.
[[maybe_unused]] bool const consoleSilenced = (logging::console().setMinimum(Level::Off), true);

// Reads what a piece of code logs: a sink that keeps everything, for as long as the object lives.
struct Capture {
  std::shared_ptr<MemorySink> sink = std::make_shared<MemorySink>(1'000'000);
  logging::ScopedSink scope{sink};

  std::vector<MemorySink::Entry> of(std::string_view channel) const {
    std::vector<MemorySink::Entry> found;
    for (MemorySink::Entry const &entry : sink->entries()) {
      if (entry.channel == channel) {
        found.push_back(entry);
      }
    }
    return found;
  }
};

std::string readFile(fs::path const &path) {
  std::ifstream stream(path, std::ios::binary);
  std::ostringstream text;
  text << stream.rdbuf();
  return text.str();
}

// The tests that start the run's file log must end it, whatever fails in between.
struct ShutdownAtTheEnd {
  ~ShutdownAtTheEnd() { logging::shutdown(); }
};

// What a failing check reports, for the tests that provoke one.
std::atomic<int> checkFailures{0};
void countFailure(assertion::Failure const &) { ++checkFailures; }

class Echo final : public logging::Sink {
public:
  explicit Echo(Channel where) : channel(where) {}
  void write(logging::Record const &) override {
    ++delivered;
    logging::info(channel, "an echo of a line, written from inside a sink");
  }
  std::atomic<int> delivered{0};

private:
  Channel channel;
};

// Counts how often it is flushed.
class CountingSink final : public logging::Sink {
public:
  void write(logging::Record const &) override {}
  void flush() override { ++flushes; }
  std::atomic<int> flushes{0};
};

// Stops inside `write`, with the log's lock held, until it is let go (or two seconds have passed, so that a test that
// fails does not hang).
class BlockingSink final : public logging::Sink {
public:
  void write(logging::Record const &record) override {
    if (record.message != "block the sink") {
      return;
    }
    std::unique_lock lock(mutex);
    inside = true;
    changed.notify_all();
    changed.wait_for(lock, std::chrono::seconds(2), [this] { return released; });
  }

  void waitUntilInside() {
    std::unique_lock lock(mutex);
    changed.wait_for(lock, std::chrono::seconds(2), [this] { return inside; });
  }

  void release() {
    std::lock_guard lock(mutex);
    released = true;
    changed.notify_all();
  }

private:
  std::mutex mutex;
  std::condition_variable changed;
  bool inside = false;
  bool released = false;
};

// Asks, from inside `write`, whether the log can be flushed.
class AskingSink final : public logging::Sink {
public:
  void write(logging::Record const &record) override {
    if (record.message == "ask the log") {
      answer = logging::tryFlush(std::chrono::milliseconds(0)) ? 1 : 0;
    }
  }
  std::atomic<int> answer{-1};
};

} // namespace

TEST_CASE("levels_have_names_that_read_back") {
  for (Level const level :
       {Level::Trace, Level::Debug, Level::Info, Level::Warning, Level::Error, Level::Fatal, Level::Off}) {
    CHECK(logging::parseLevel(logging::levelName(level)) == level);
  }
  CHECK(logging::parseLevel("WARN") == Level::Warning);
  CHECK(logging::parseLevel("Warning") == Level::Warning);
  CHECK(logging::parseLevel("InFo") == Level::Info);
  CHECK_FALSE(logging::parseLevel("loud").has_value());
  CHECK_FALSE(logging::parseLevel("").has_value());
  CHECK_FALSE(logging::parseLevel("inf").has_value());
  CHECK(Level::Trace < Level::Debug);
  CHECK(Level::Fatal < Level::Off);
}

TEST_CASE("channels_with_the_same_name_are_one_channel") {
  Channel const a{"test.same"};
  Channel const b{"test.same"};
  Channel const other{"test.same.other"};
  CHECK(a == b);
  CHECK_FALSE(a == other);
  CHECK(a.name() == "test.same");
  a.setLevel(Level::Error);
  CHECK(b.level() == Level::Error);
  CHECK(other.level() != Level::Error);
  a.resetLevel();
}

TEST_CASE("the_threshold_of_a_channel_holds_lines_back_and_they_are_not_counted") {
  Capture capture;
  Channel const channel{"test.threshold"};
  channel.setLevel(Level::Warning);
  std::uint64_t const infoBefore = logging::totalCount(Level::Info);
  std::uint64_t const errorBefore = logging::totalCount(Level::Error);

  logging::trace(channel, "t");
  logging::debug(channel, "d");
  logging::info(channel, "i");
  logging::warning(channel, "w {}", 1);
  logging::error(channel, "e {}", 2);

  std::vector<MemorySink::Entry> const lines = capture.of("test.threshold");
  REQUIRE(lines.size() == 2);
  CHECK(lines[0].level == Level::Warning);
  CHECK(lines[0].message == "w 1");
  CHECK(lines[1].level == Level::Error);
  CHECK(lines[1].message == "e 2");
  CHECK(channel.count(Level::Info) == 0);
  CHECK(channel.count(Level::Warning) == 1);
  CHECK(channel.count(Level::Error) == 1);
  CHECK(channel.count(Level::Off) == 0);
  CHECK(logging::totalCount(Level::Info) == infoBefore);
  CHECK(logging::totalCount(Level::Error) == errorBefore + 1);

  channel.setLevel(Level::Off);
  logging::fatal(channel, "nothing gets through Off");
  CHECK(capture.of("test.threshold").size() == 2);
  CHECK(channel.count(Level::Fatal) == 0);
  channel.resetLevel();
}

TEST_CASE("a_line_held_back_is_never_formatted") {
  Capture capture;
  Channel const channel{"test.lazy"};
  channel.setLevel(Level::Warning);
  countedFormatted = 0;
  logging::info(channel, "{}", Counted{});
  CHECK(countedFormatted == 0);
  logging::warning(channel, "{}", Counted{});
  CHECK(countedFormatted == 1);
  REQUIRE(capture.of("test.lazy").size() == 1);
  CHECK(capture.of("test.lazy")[0].message == "counted");
  channel.resetLevel();
}

TEST_CASE("raw_text_is_never_read_as_a_format_string") {
  Capture capture;
  Channel const channel{"test.raw"};
  // What a driver's callback hands over: braces, percent signs, line breaks and a stray format directive.
  std::string const text =
      "VUID-vkCmdDraw-None-02699 {0} {} {:>5} %s %d {{ }}\n\tObject 0: handle = 0x1234, type = {VK_IMAGE}";
  logging::write(channel, Level::Error, text);
  logging::info(channel, "value {} and {{braces}}", "{x}");
  std::vector<MemorySink::Entry> const lines = capture.of("test.raw");
  REQUIRE(lines.size() == 2);
  CHECK(lines[0].message == text);
  CHECK(lines[1].message == "value {x} and {braces}");
}

TEST_CASE("a_line_carries_its_level_channel_thread_and_a_rising_sequence_number") {
  Capture capture;
  Channel const channel{"test.fields"};
  logging::info(channel, "first");
  logging::warning(channel, "second");
  logging::error(channel, "third");
  std::vector<MemorySink::Entry> const lines = capture.of("test.fields");
  REQUIRE(lines.size() == 3);
  for (std::size_t i = 1; i < lines.size(); ++i) {
    CHECK(lines[i].sequence > lines[i - 1].sequence);
    CHECK(lines[i].seconds >= lines[i - 1].seconds);
  }
  CHECK(lines[0].seconds >= 0.0);
  CHECK_FALSE(lines[0].thread.empty());

  logging::Record const record{Level::Warning, 12, 3.5, "jobs", "worker-2", "queue is empty"};
  CHECK(logging::formatLine(record) == "[    3.500] WARN  [jobs] (worker-2) queue is empty");
  CHECK(logging::formatLine({Level::Trace, 0, 0.0, "a", "b", "c"}) == "[    0.000] TRACE [a] (b) c");
  CHECK(logging::formatLine({Level::Fatal, 0, 1234567.0, "a", "b", ""}) == "[1234567.000] FATAL [a] (b) ");
}

TEST_CASE("a_thread_shows_the_name_it_was_given_or_a_number_that_stays_the_same") {
  Capture capture;
  Channel const channel{"test.threads"};
  std::thread named([&] {
    platform::setCurrentThreadName("log-worker");
    logging::info(channel, "from a named thread");
  });
  named.join();
  std::thread unnamed([&] {
    logging::info(channel, "one");
    logging::info(channel, "two");
  });
  unnamed.join();
  std::vector<MemorySink::Entry> const lines = capture.of("test.threads");
  REQUIRE(lines.size() == 3);
  CHECK(lines[0].thread == "log-worker");
  CHECK(lines[1].thread.starts_with("thread-"));
  CHECK(lines[1].thread == lines[2].thread);
}

TEST_CASE("a_sink_gets_only_the_lines_from_its_own_minimum_up") {
  Channel const channel{"test.minimum"};
  channel.setLevel(Level::Trace);
  auto everything = std::make_shared<MemorySink>(100);
  auto errorsOnly = std::make_shared<MemorySink>(100, Level::Error);
  {
    logging::ScopedSink a(everything);
    logging::ScopedSink b(errorsOnly);
    logging::debug(channel, "quiet");
    logging::error(channel, "loud");
    logging::fatal(channel, "louder");
    errorsOnly->setMinimum(Level::Fatal);
    logging::error(channel, "now unheard");
    logging::fatal(channel, "still heard");
  }
  CHECK(everything->size() == 5);
  std::vector<MemorySink::Entry> const heard = errorsOnly->entries();
  REQUIRE(heard.size() == 3);
  CHECK(heard[0].message == "loud");
  CHECK(heard[1].message == "louder");
  CHECK(heard[2].message == "still heard");

  // Removed with the scope: later lines do not reach it.
  logging::fatal(channel, "after");
  CHECK(everything->size() == 5);
  channel.resetLevel();
}

TEST_CASE("threads_writing_together_make_whole_lines_in_one_order") {
  Capture capture;
  Channel const channel{"test.concurrent"};
  constexpr int threads = 8;
  constexpr int perThread = 500;
  std::vector<std::thread> pool;
  for (int t = 0; t < threads; ++t) {
    pool.emplace_back([&, t] {
      for (int i = 0; i < perThread; ++i) {
        logging::info(channel, "t{} line {}", t, i);
      }
    });
  }
  for (std::thread &thread : pool) {
    thread.join();
  }
  std::vector<MemorySink::Entry> const lines = capture.of("test.concurrent");
  REQUIRE(lines.size() == static_cast<std::size_t>(threads * perThread));
  CHECK(channel.count(Level::Info) >= static_cast<std::uint64_t>(threads * perThread));

  std::vector<int> next(threads, 0);
  std::uint64_t previous = lines.front().sequence;
  bool inOrder = true;
  for (MemorySink::Entry const &entry : lines) {
    inOrder = inOrder && entry.sequence >= previous;
    previous = entry.sequence;
    int t = -1;
    int i = -1;
    REQUIRE(std::sscanf(entry.message.c_str(), "t%d line %d", &t, &i) == 2);
    REQUIRE(t >= 0);
    REQUIRE(t < threads);
    CHECK(i == next[static_cast<std::size_t>(t)]); // each thread's own lines are in the order it wrote them
    ++next[static_cast<std::size_t>(t)];
  }
  CHECK(inOrder);
  for (int const count : next) {
    CHECK(count == perThread);
  }
}

TEST_CASE("a_line_written_from_inside_a_sink_is_dropped_and_counted_not_waited_for") {
  Capture capture;
  Channel const channel{"test.reentrant"};
  auto echo = std::make_shared<Echo>(channel);
  std::uint64_t const droppedBefore = logging::droppedCount();
  {
    logging::ScopedSink scope(echo);
    logging::info(channel, "one");
    logging::info(channel, "two");
  }
  CHECK(echo->delivered == 2);
  CHECK(logging::droppedCount() == droppedBefore + 2);
  CHECK(capture.of("test.reentrant").size() == 2);
}

TEST_CASE("a_sink_cannot_be_changed_from_inside_a_sink_and_a_bad_call_leaves_the_log_alone") {
  assertion::ScopedHandler const handler(&countFailure);
  checkFailures = 0;
  logging::addSink(nullptr);
  CHECK(checkFailures == 1);
  logging::write(Channel{"test.off"}, Level::Off, "a message cannot be Off");
  CHECK(checkFailures == 2);
  CHECK(Channel{"test.off"}.count(Level::Off) == 0);
  CHECK_FALSE(logging::removeSink(nullptr));
}

TEST_CASE("the_memory_sink_keeps_the_last_lines_and_can_be_cleared") {
  Channel const channel{"test.memory"};
  auto shared = std::make_shared<MemorySink>(3);
  logging::ScopedSink scope(shared);
  for (int i = 0; i < 5; ++i) {
    logging::info(channel, "line {}", i);
  }
  std::vector<MemorySink::Entry> const kept = shared->entries();
  REQUIRE(kept.size() == 3);
  CHECK(kept[0].message == "line 2");
  CHECK(kept[2].message == "line 4");
  std::string const text = shared->text();
  CHECK(std::ranges::count(text, '\n') == 3);
  CHECK(text.find("[test.memory]") != std::string::npos);
  CHECK(text.find("line 1") == std::string::npos);
  shared->clear();
  CHECK(shared->size() == 0);
  CHECK(shared->text().empty());
}

TEST_CASE("the_ring_that_exists_from_the_start_keeps_recent_lines_without_any_setup") {
  Channel const channel{"test.recent"};
  logging::info(channel, "kept without anyone asking");
  std::vector<MemorySink::Entry> const entries = logging::recent().entries();
  REQUIRE_FALSE(entries.empty());
  CHECK(std::ranges::any_of(entries, [](MemorySink::Entry const &entry) {
    return entry.channel == "test.recent" && entry.message == "kept without anyone asking";
  }));
}

TEST_CASE("a_file_sink_writes_lines_and_has_them_on_disk_after_a_warning") {
  support::TempDir const dir;
  fs::path const path = dir.at("run.log");
  Channel const channel{"test.file"};
  {
    auto file = std::make_shared<logging::FileSink>(path);
    REQUIRE(file->isOpen());
    CHECK(file->path() == path);
    logging::ScopedSink scope(file);
    logging::info(channel, "an ordinary line");
    logging::warning(channel, "a warning: flushed at once");
    // The warning went to disk, and the line before it with it.
    std::string const onDisk = readFile(path);
    CHECK(onDisk.find("INFO  [test.file]") != std::string::npos);
    CHECK(onDisk.find("an ordinary line\n") != std::string::npos);
    CHECK(onDisk.find("WARN  [test.file]") != std::string::npos);
    logging::info(channel, "the last line");
  } // removed from the log: flushed
  std::string const text = readFile(path);
  CHECK(text.find("the last line\n") != std::string::npos);
  CHECK(std::ranges::count(text, '\n') >= 3);
  CHECK(text.find('\r') == std::string::npos);
}

TEST_CASE("a_file_sink_that_cannot_open_its_file_says_so_and_swallows_the_lines") {
  support::TempDir const dir;
  logging::FileSink sink(dir.at("no/such/folder/run.log"));
  CHECK_FALSE(sink.isOpen());
  sink.write({Level::Error, 0, 0.0, "c", "t", "lost"});
  sink.flush();
}

TEST_CASE("the_run_log_is_started_in_a_folder_and_only_the_newest_files_are_kept") {
  ShutdownAtTheEnd const shutdown;
  support::TempDir const dir;
  for (int day = 1; day <= 5; ++day) {
    REQUIRE(dir.write(std::format("logs/app-2020010{}-000000.log", day), "old\n"));
  }
  REQUIRE(dir.write("logs/other-20200101-000000.log", "another program's\n"));
  REQUIRE(dir.write("logs/app-notes.txt", "not a log\n"));

  logging::Options options;
  options.application = "app";
  options.directory = dir.at("logs");
  options.keepFiles = 3;
  options.consoleLevel = Level::Off;
  // initialize reads ENGINE_LOG, which a developer may have set to something that would hold back the header line.
  Channel const logChannel{"log"};
  logChannel.setLevel(Level::Info);
  assertion::Handler const before = assertion::handler();
  fs::path const path = logging::initialize(options);
  REQUIRE_FALSE(path.empty());
  CHECK(fs::exists(path));
  CHECK(path.parent_path() == dir.at("logs"));
  CHECK(path.filename().string().starts_with("app-"));
  CHECK(path.extension() == ".log");

  // This run's file and the two newest old ones; the unrelated files stay.
  std::vector<std::string> names;
  for (fs::directory_entry const &entry : fs::directory_iterator(dir.at("logs"))) {
    names.push_back(entry.path().filename().string());
  }
  std::ranges::sort(names);
  REQUIRE(names.size() == 5);
  CHECK(names[0] == "app-20200104-000000.log");
  CHECK(names[1] == "app-20200105-000000.log");
  CHECK(names[2] == path.filename().string());
  CHECK(names[3] == "app-notes.txt");
  CHECK(names[4] == "other-20200101-000000.log");

  Channel const channel{"test.run"};
  logging::info(channel, "a line of this run");
  CHECK(assertion::handler() != before);
  CHECK(logging::currentFile() == path); // what a crash report names
  logging::shutdown();
  CHECK(assertion::handler() == before);
  CHECK(logging::currentFile().empty());

  std::string const text = readFile(path);
  CHECK(text.find("app started ") != std::string::npos);
  CHECK(text.find("a line of this run\n") != std::string::npos);
  CHECK(text.find("log closed") != std::string::npos);
  // Closed: later lines no longer reach the file.
  logging::info(channel, "after the end");
  CHECK(readFile(path).find("after the end") == std::string::npos);
  logChannel.resetLevel();
}

TEST_CASE("two_runs_in_the_same_second_get_two_files") {
  ShutdownAtTheEnd const shutdown;
  support::TempDir const dir;
  logging::Options options;
  options.application = "twice";
  options.directory = dir.at("logs");
  options.keepFiles = 10;
  options.consoleLevel = Level::Off;
  fs::path const first = logging::initialize(options);
  fs::path const second = logging::initialize(options);
  REQUIRE_FALSE(first.empty());
  REQUIRE_FALSE(second.empty());
  CHECK(first != second);
  CHECK(fs::exists(first));
  CHECK(fs::exists(second));
}

TEST_CASE("a_failed_assertion_is_written_to_the_log_as_a_fatal_line_with_its_place_and_stack") {
  ShutdownAtTheEnd const shutdown;
  support::TempDir const dir;
  logging::Options options;
  options.application = "assertions";
  options.directory = dir.at("logs");
  options.consoleLevel = Level::Off;
  fs::path const path = logging::initialize(options);
  REQUIRE_FALSE(path.empty());

  assertion::Failure const failure{assertion::Kind::Check, "index < size", "index 7 of 5",
                                   std::source_location::current()};
  CHECK(logging::reportAssertion(failure));
  std::string const text = readFile(path);
  CHECK(text.find("FATAL [assert]") != std::string::npos);
  CHECK(text.find("ENGINE_CHECK failed: index < size") != std::string::npos);
  CHECK(text.find("index 7 of 5") != std::string::npos);
  CHECK(text.find("LogTests.cpp:") != std::string::npos);
  CHECK(text.find("stack trace:") != std::string::npos);
}

TEST_CASE("a_failure_reported_from_inside_a_sink_cannot_use_the_log") {
  Channel const channel{"test.sinkfailure"};
  struct Reporter final : logging::Sink {
    bool reported = true;
    void write(logging::Record const &) override {
      reported = logging::reportAssertion({assertion::Kind::Check, "x", {}, std::source_location::current()});
    }
  };
  auto reporter = std::make_shared<Reporter>();
  logging::ScopedSink scope(reporter);
  logging::info(channel, "trigger");
  CHECK_FALSE(reporter->reported);
}

TEST_CASE("level_specs_set_the_default_and_single_channels_and_name_what_they_could_not_read") {
  Level const defaultBefore = logging::defaultLevel();
  Channel const following{"test.spec.following"};
  Channel const pinned{"test.spec.pinned"};
  pinned.setLevel(Level::Fatal);

  std::vector<std::string> const rejected = logging::applyLevelSpec(
      "warning, test.spec.a=trace ,test.spec.b = OFF,bogus,=info,test.spec.c=loud,,test.spec.pinned=debug");
  CHECK(rejected == std::vector<std::string>{"bogus", "=info", "test.spec.c=loud"});

  CHECK(logging::defaultLevel() == Level::Warning);
  CHECK(following.level() == Level::Warning); // follows the default
  CHECK(pinned.level() == Level::Debug);      // has a level of its own
  CHECK(Channel{"test.spec.a"}.level() == Level::Trace);
  CHECK(Channel{"test.spec.b"}.level() == Level::Off);
  CHECK(Channel{"test.spec.created.later"}.level() == Level::Warning);

  // A pinned channel ignores the default until it is reset.
  logging::setDefaultLevel(Level::Error);
  CHECK(following.level() == Level::Error);
  CHECK(pinned.level() == Level::Debug);
  pinned.resetLevel();
  CHECK(pinned.level() == Level::Error);
  logging::setDefaultLevel(Level::Warning);
  CHECK(pinned.level() == Level::Warning); // follows the default again

  CHECK(logging::applyLevelSpec("").empty());
  CHECK(logging::applyLevelSpec(" , ,").empty());
  logging::setDefaultLevel(defaultBefore);
  CHECK(following.level() == defaultBefore);
  Channel{"test.spec.a"}.resetLevel();
  Channel{"test.spec.b"}.resetLevel();
}

TEST_CASE("channel_names_are_listed_sorted") {
  Channel const second{"test.names.b"};
  Channel const first{"test.names.a"};
  std::vector<std::string> const names = logging::channelNames();
  CHECK(std::ranges::is_sorted(names));
  auto const a = std::ranges::find(names, "test.names.a");
  auto const b = std::ranges::find(names, "test.names.b");
  REQUIRE(a != names.end());
  REQUIRE(b != names.end());
  CHECK(a < b);
  CHECK(std::ranges::count(names, "test.names.a") == 1);
}

TEST_CASE("validation_messages_from_a_driver_thread_are_kept_whole_and_counted") {
  // The Vulkan validation layer's callback may run on any thread and hands over finished text. This is its path.
  Capture capture;
  Channel const validation{"test.vulkan.validation"};
  validation.setLevel(Level::Warning);
  std::string const message =
      "Validation Error: [ VUID-vkCmdDraw-None-08114 ] Object 0: handle = 0xfa5, type = VK_OBJECT_TYPE_IMAGE; | "
      "MessageID = 0x1d4 | vkCmdDraw(): the {descriptor} is %s\n  Spec: https://docs.vulkan.org/spec#VUID";
  std::thread driver([&] {
    for (int i = 0; i < 3; ++i) {
      logging::write(validation, Level::Error, message);
    }
    logging::write(validation, Level::Warning, "Performance Warning: {a pipeline barrier}");
    logging::write(validation, Level::Info, "Information: held back by the threshold");
  });
  driver.join();

  std::vector<MemorySink::Entry> const lines = capture.of("test.vulkan.validation");
  REQUIRE(lines.size() == 4);
  CHECK(lines[0].message == message);
  CHECK(lines[3].message == "Performance Warning: {a pipeline barrier}");
  // A run ends by asking whether there were errors.
  CHECK(validation.count(Level::Error) == 3);
  CHECK(validation.count(Level::Warning) == 1);
  CHECK(validation.count(Level::Info) == 0);
  validation.resetLevel();
}

TEST_CASE("tryflush_flushes_every_sink_and_says_so") {
  auto sink = std::make_shared<CountingSink>();
  logging::ScopedSink const scope{sink};
  CHECK(logging::tryFlush(std::chrono::milliseconds(100)));
  CHECK(sink->flushes == 1);
  CHECK(logging::tryFlush(std::chrono::milliseconds(0))); // the lock is free: no waiting is needed
  CHECK(sink->flushes == 2);
}

TEST_CASE("tryflush_gives_up_after_its_time_while_another_thread_is_inside_a_sink") {
  auto blocking = std::make_shared<BlockingSink>();
  auto counting = std::make_shared<CountingSink>();
  logging::ScopedSink const blockingScope{blocking};
  logging::ScopedSink const countingScope{counting};
  Channel const channel{"test.tryflush.blocked"};

  std::thread writer([&] { logging::info(channel, "block the sink"); });
  blocking->waitUntilInside();

  auto const start = std::chrono::steady_clock::now();
  bool const flushed = logging::tryFlush(std::chrono::milliseconds(100));
  auto const waited = std::chrono::steady_clock::now() - start;
  CHECK_FALSE(flushed);
  CHECK(counting->flushes == 0); // nothing was flushed behind the lock's back
  CHECK(waited >= std::chrono::milliseconds(90)); // it did wait for the time it was given
  CHECK(waited < std::chrono::milliseconds(1500)); // and not for the sink

  blocking->release();
  writer.join();
  CHECK(logging::tryFlush(std::chrono::milliseconds(1000)));
  CHECK(counting->flushes == 1);
}

TEST_CASE("tryflush_from_inside_a_sink_gives_up_at_once") {
  auto asking = std::make_shared<AskingSink>();
  logging::ScopedSink const scope{asking};
  Channel const channel{"test.tryflush.inside"};
  logging::info(channel, "ask the log");
  CHECK(asking->answer == 0);
}

TEST_CASE("tryentries_gives_the_lines_that_entries_gives") {
  MemorySink sink(3);
  CHECK(sink.tryEntries().has_value());
  CHECK(sink.tryEntries()->empty());
  for (int i = 0; i < 5; ++i) {
    std::string const text = std::format("line {}", i);
    sink.write({Level::Info, static_cast<std::uint64_t>(i), 1.0 + i, "chan", "thread", text});
  }
  std::optional<std::vector<MemorySink::Entry>> const tried = sink.tryEntries();
  REQUIRE(tried.has_value());
  std::vector<MemorySink::Entry> const all = sink.entries();
  REQUIRE(tried->size() == 3);
  REQUIRE(all.size() == 3);
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK((*tried)[i].message == all[i].message);
    CHECK((*tried)[i].sequence == all[i].sequence);
  }
  CHECK(tried->front().message == "line 2"); // the ring kept the last three
  CHECK(tried->back().message == "line 4");
}

TEST_CASE("pruning_log_files_by_hand_keeps_the_newest_of_this_application_and_touches_nothing_else") {
  support::TempDir const dir;
  for (int day = 1; day <= 4; ++day) {
    REQUIRE(dir.write(std::format("logs/prune-2020010{}-000000.log", day), "old\n"));
  }
  REQUIRE(dir.write("logs/other-20200101-000000.log", "another program's\n"));
  REQUIRE(dir.write("logs/pruned-20200101-000000.log", "an application whose name starts like this one's\n"));
  REQUIRE(dir.write("logs/prune-notes.txt", "not a log\n"));
  REQUIRE(dir.makeDirectory("logs/prune-20200101-000001.log")); // a folder with a log's name is not a log

  auto const names = [&dir] {
    std::vector<std::string> result;
    for (fs::directory_entry const &entry : fs::directory_iterator(dir.at("logs"))) {
      result.push_back(entry.path().filename().string());
    }
    std::ranges::sort(result);
    return result;
  };

  CHECK(logging::pruneFiles(dir.at("logs"), "prune", 2) == 2);
  CHECK(names() == std::vector<std::string>{"other-20200101-000000.log", "prune-20200101-000001.log",
                                            "prune-20200103-000000.log", "prune-20200104-000000.log",
                                            "prune-notes.txt", "pruned-20200101-000000.log"});
  CHECK(logging::pruneFiles(dir.at("logs"), "prune", 2) == 0); // already there
  // Unlike `initialize`, it may keep none.
  CHECK(logging::pruneFiles(dir.at("logs"), "prune", 0) == 2);
  CHECK(names() == std::vector<std::string>{"other-20200101-000000.log", "prune-20200101-000001.log", "prune-notes.txt",
                                            "pruned-20200101-000000.log"});
  CHECK(logging::pruneFiles(dir.at("no/such/folder"), "prune", 0) == 0);
}
