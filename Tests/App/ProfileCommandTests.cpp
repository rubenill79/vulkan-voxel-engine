#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "App/Application.hpp"
#include "App/ProfileCommand.hpp"
#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"
#include "Serialization/Json.hpp"
#include "Support/ProfilerSession.hpp"
#include "Support/TempDir.hpp"

namespace fs = std::filesystem;
using support::ProfilerSession;

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

cvar::CommandResult run(std::vector<std::string> const &arguments, fs::path const &directory) {
  return app::profileCommand(arguments, directory, "apptest");
}

std::string readFile(fs::path const &path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

/** The files of a folder that are called `profile-<something>.json`. */
std::vector<fs::path> dumpsIn(fs::path const &directory) {
  std::vector<fs::path> found;
  std::error_code error;
  for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    std::string const name = it->path().filename().string();
    if (name.starts_with("profile-") && name.ends_with(".json")) {
      found.push_back(it->path());
    }
  }
  std::ranges::sort(found);
  return found;
}

app::Options optionsIn(support::TempDir const &dir) {
  app::Options options;
  options.application = "apptest";
  options.stateDirectory = dir.at("state");
  options.consoleLevel = logging::Level::Off;
  options.installCrashHandler = false;
  options.environmentVariable.clear(); // no variable is read: the test does not depend on the environment
  return options;
}

std::unique_ptr<app::Application> start(app::Options options) {
  auto created = app::Application::create(std::move(options));
  std::string const why = created ? std::string() : created.error();
  REQUIRE_MESSAGE(created.has_value(), why);
  return std::move(*created);
}

} // namespace

TEST_CASE("profile_status_says_whether_it_records_and_what_it_holds") {
  ProfilerSession::reset();
  support::TempDir const dir;
  cvar::CommandResult const off = run({}, dir.path());
  CHECK(off.ok);
  CHECK(contains(off.text, "profiler: off"));
  CHECK(contains(off.text, "0 zones held"));
  CHECK(contains(off.text, "profiler.enabled true")); // how to turn it on
  CHECK(contains(off.text, "a new thread keeps 65536 zones"));
  CHECK(run({"status"}, dir.path()).text == off.text);

  ProfilerSession const session;
  profiler::record("test.status", 1, 2);
  profiler::record("test.status", 3, 4);
  cvar::CommandResult const on = run({"status"}, dir.path());
  CHECK(contains(on.text, "profiler: on"));
  CHECK(contains(on.text, "2 zones held"));
  CHECK_FALSE(contains(on.text, "turn it on"));
  CHECK(contains(on.text, "0 frames"));
  CHECK_FALSE(contains(on.text, "older ones lost"));

  // A ring that has wrapped says how many zones it lost: 300 written, 255 kept.
  profiler::configure({.eventsPerThread = 256});
  std::thread([] {
    for (std::uint64_t i = 0; i < 300; ++i) {
      profiler::record("test.wrapped", i * 10, i * 10 + 5);
    }
  }).join();
  CHECK(contains(run({"status"}, dir.path()).text, "(45 older ones lost)"));
}

TEST_CASE("summary_and_dump_refuse_when_nothing_was_recorded_and_say_how_to_start") {
  support::TempDir const dir;
  ProfilerSession::reset();
  for (char const *verb : {"summary", "dump"}) {
    cvar::CommandResult const off = run({verb}, dir.path());
    CHECK_MESSAGE(!off.ok, verb);
    CHECK_MESSAGE(contains(off.text, "profiler.enabled true"), verb);
  }
  CHECK(dumpsIn(dir.path()).empty());

  ProfilerSession const session;
  for (char const *verb : {"summary", "dump"}) {
    cvar::CommandResult const on = run({verb}, dir.path());
    CHECK_MESSAGE(!on.ok, verb);
    CHECK_MESSAGE(contains(on.text, "nothing has been recorded yet"), verb);
  }
}

TEST_CASE("summary_shows_the_zones_and_takes_the_number_of_rows") {
  ProfilerSession const session;
  support::TempDir const dir;
  profiler::record("test.big", 0, 9'000'000);
  profiler::record("test.small", 10'000'000, 11'000'000);
  profiler::record("test.tiny", 12'000'000, 12'100'000);

  cvar::CommandResult const all = run({"summary"}, dir.path());
  CHECK(all.ok);
  CHECK(contains(all.text, "test.big"));
  CHECK(contains(all.text, "test.small"));
  CHECK(contains(all.text, "test.tiny"));

  cvar::CommandResult const one = run({"summary", "1"}, dir.path());
  CHECK(one.ok);
  CHECK(contains(one.text, "test.big"));
  CHECK_FALSE(contains(one.text, "test.small"));
  CHECK(contains(one.text, "... and 2 more"));

  for (char const *bad : {"0", "x", "-3", "1001", "2x", "", "99999999999999999999"}) {
    cvar::CommandResult const refused = run({"summary", bad}, dir.path());
    CHECK_MESSAGE(!refused.ok, bad);
    CHECK_MESSAGE(contains(refused.text, "number of rows from 1 to 1000"), bad);
  }
  CHECK(run({"summary", "1000"}, dir.path()).ok);
  CHECK(contains(run({"summary", "1", "2"}, dir.path()).text, "at most one argument"));
}

TEST_CASE("summary_shows_twenty_rows_unless_told_otherwise") {
  ProfilerSession const session;
  support::TempDir const dir;
  static std::vector<std::string> const names = [] {
    std::vector<std::string> made;
    for (int i = 0; i < 25; ++i) {
      made.push_back(std::format("test.row_{:02}", i));
    }
    return made;
  }();
  for (std::size_t i = 0; i < names.size(); ++i) {
    profiler::record(names[i].c_str(), i * 1'000'000, i * 1'000'000 + (100 - i) * 1000);
  }
  cvar::CommandResult const text = run({"summary"}, dir.path());
  REQUIRE(text.ok);
  CHECK(contains(text.text, "test.row_19"));
  CHECK_FALSE(contains(text.text, "test.row_20"));
  CHECK(contains(text.text, "... and 5 more"));
}

TEST_CASE("dump_writes_a_trace_with_a_name_of_its_own_in_the_folder_or_where_the_user_says") {
  ProfilerSession const session;
  support::TempDir const dir;
  profiler::record("test.dumped", 0, 1000);
  profiler::markFrame();
  profiler::markFrame();

  cvar::CommandResult const first = run({"dump"}, dir.at("profiles"));
  REQUIRE(first.ok);
  CHECK(contains(first.text, "https://ui.perfetto.dev"));
  CHECK(contains(first.text, "1 zones, 1 frames, 1 KiB"));
  std::vector<fs::path> files = dumpsIn(dir.at("profiles"));
  REQUIRE(files.size() == 1);
  CHECK(contains(first.text, files[0].string()));
  std::string const text = readFile(files[0]);
  CHECK(contains(text, "test.dumped"));
  CHECK(contains(text, "\"process_name\""));
  CHECK(contains(text, "apptest"));
  CHECK(serialization::parseJson(text).has_value());

  // A second dump, in the same second or not, does not overwrite the first.
  REQUIRE(run({"dump"}, dir.at("profiles")).ok);
  files = dumpsIn(dir.at("profiles"));
  CHECK(files.size() == 2);

  cvar::CommandResult const chosen = run({"dump", dir.at("here/there/mine.json").string()}, dir.at("profiles"));
  REQUIRE(chosen.ok);
  CHECK(fs::exists(dir.at("here/there/mine.json")));
  CHECK(dumpsIn(dir.at("profiles")).size() == 2);
  CHECK(readFile(dir.at("here/there/mine.json")).starts_with("{\"traceEvents\""));

  CHECK(contains(run({"dump", "a", "b"}, dir.path()).text, "at most one argument"));
}

TEST_CASE("a_dump_that_cannot_be_written_says_why") {
  ProfilerSession const session;
  support::TempDir const dir;
  REQUIRE(dir.write("blocker", "x"));
  profiler::record("test.dumped", 0, 1000);
  cvar::CommandResult const refused = run({"dump", dir.at("blocker/trace.json").string()}, dir.path());
  CHECK_FALSE(refused.ok);
  CHECK(contains(refused.text, "cannot"));
  CHECK(readFile(dir.at("blocker")) == "x");
}

TEST_CASE("clear_forgets_what_was_recorded") {
  ProfilerSession const session;
  support::TempDir const dir;
  profiler::record("test.cleared", 0, 1000);
  CHECK(contains(run({"status"}, dir.path()).text, "1 zones held"));
  cvar::CommandResult const cleared = run({"clear"}, dir.path());
  CHECK(cleared.ok);
  CHECK(contains(run({"status"}, dir.path()).text, "0 zones held"));
  CHECK_FALSE(run({"summary"}, dir.path()).ok);
}

TEST_CASE("a_profile_command_that_is_unknown_or_has_too_many_arguments_is_refused_with_the_usage") {
  ProfilerSession::reset();
  support::TempDir const dir;
  cvar::CommandResult const unknown = run({"flush"}, dir.path());
  CHECK_FALSE(unknown.ok);
  CHECK(contains(unknown.text, "unknown profile command 'flush'"));
  CHECK(contains(unknown.text, app::profileUsage));
  CHECK(contains(run({"status", "now"}, dir.path()).text, "takes no arguments"));
  CHECK(contains(run({"clear", "now"}, dir.path()).text, "takes no arguments"));
  CHECK_FALSE(run({"status", "now"}, dir.path()).ok);
}

TEST_CASE("the_command_line_can_switch_the_profiler_on_from_the_start_and_size_its_rings") {
  ProfilerSession::reset();
  support::TempDir const dir;
  app::Options options = optionsIn(dir);
  options.commandLine.cvars = "profiler.enabled=true;profiler.capacity=512";
  {
    auto application = start(options);
    CHECK(profiler::enabled());
    CHECK(profiler::config().eventsPerThread == 512);
    CHECK(contains(application->status(), "profiler: on"));
  }
  CHECK_FALSE(profiler::enabled());
  ProfilerSession::reset();
}

TEST_CASE("the_application_has_the_profile_command_and_the_cvar_switches_the_profiler_while_it_runs") {
  ProfilerSession::reset();
  support::TempDir const dir;
  {
    auto application = start(optionsIn(dir));
    CHECK_FALSE(profiler::enabled());
    CHECK(contains(application->console().execute("profile status").text, "profiler: off"));
    CHECK(application->console().execute("profiler.enabled true").ok);
    application->tick(); // the dispatch applies the change
    CHECK(profiler::enabled());
    CHECK(contains(application->status(), "profiler: on"));

    // A tick is a frame, and the event bus's dispatch inside it is a zone.
    profiler::clear();
    for (int i = 0; i < 3; ++i) {
      application->tick();
    }
    profiler::Capture const capture = profiler::capture();
    CHECK(capture.frames.size() == 2);
    CHECK(std::ranges::find(capture.names, "events.dispatch") != capture.names.end());

    cvar::CommandResult const status = application->console().execute("profile status");
    CHECK(status.ok);
    CHECK(contains(status.text, "profiler: on"));
    CHECK(contains(application->console().execute("help profile").text, app::profileUsage));
    cvar::CommandResult const summary = application->console().execute("profile summary 3");
    CHECK(summary.ok);
    CHECK(contains(summary.text, "events.dispatch"));
    cvar::CommandResult const dump = application->console().execute("profile dump");
    CHECK(dump.ok);
    std::vector<fs::path> const dumps = dumpsIn(dir.at("state/profiles")); // `<state>/profiles`, where the state folder is
    REQUIRE(dumps.size() == 1);
    CHECK(contains(readFile(dumps[0]), "\"apptest\"")); // the process is named for the application

    CHECK(application->console().execute("profiler.enabled false").ok);
    application->tick();
    CHECK_FALSE(profiler::enabled());
  }
  ProfilerSession::reset();
}

TEST_CASE("an_application_puts_the_profiler_back_as_it_found_it") {
  ProfilerSession::reset();
  support::TempDir const dir;
  profiler::setEnabled(true); // someone turned it on before the application existed
  {
    auto application = start(optionsIn(dir));
    CHECK_FALSE(profiler::enabled()); // the cvar's value (off) is the application's
    CHECK(contains(application->status(), "profiler: off"));
  }
  CHECK(profiler::enabled());
  ProfilerSession::reset();

  // The same when the start fails: the profiler is untouched.
  profiler::setEnabled(true);
  app::Options broken = optionsIn(dir);
  broken.baseDirectory = dir.at("no such folder");
  CHECK_FALSE(app::Application::create(broken).has_value());
  CHECK(profiler::enabled());
  ProfilerSession::reset();
}
