#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Crash/Crash.hpp"
#include "Support/Process.hpp"
#include "Support/TempDir.hpp"

// Two kinds of test here. The first checks the parts of the crash handler that can be checked without crashing: the
// text of a report, the deletion of old reports, the naming of a frame, the install and uninstall. The second starts
// Tests/CrashHelper (ENGINE_CRASH_HELPER) as a child process, lets it crash in each of the ways a program can, and
// reads the report it left: a test cannot crash itself and look at the result afterwards.

namespace {

namespace fs = std::filesystem;

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

std::string readText(fs::path const &path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// What the tests need to know about a minidump: which streams it has, and which thread its exception stream names. The
// format is Microsoft's (a header, then a directory of streams: type, size, offset), and little endian.
struct MiniDump {
  std::set<std::uint32_t> streams;
  std::optional<std::uint32_t> exceptionThread;
};

constexpr std::uint32_t threadListStream = 3;
constexpr std::uint32_t moduleListStream = 4;
constexpr std::uint32_t exceptionStream = 6;
constexpr std::uint32_t threadInfoListStream = 17;

std::optional<MiniDump> readMiniDump(fs::path const &path) {
  std::string const bytes = readText(path);
  auto word = [&bytes](std::size_t at) -> std::optional<std::uint32_t> {
    if (at + 4 > bytes.size()) {
      return std::nullopt;
    }
    std::uint32_t value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
  };
  if (bytes.size() < 32 || bytes.compare(0, 4, "MDMP") != 0) {
    return std::nullopt;
  }
  std::optional<std::uint32_t> const count = word(8);
  std::optional<std::uint32_t> const directory = word(12);
  if (!count || !directory) {
    return std::nullopt;
  }
  MiniDump dump;
  for (std::uint32_t i = 0; i < *count; ++i) {
    std::size_t const entry = *directory + std::size_t{12} * i;
    std::optional<std::uint32_t> const type = word(entry);
    std::optional<std::uint32_t> const offset = word(entry + 8);
    if (!type || !offset) {
      return std::nullopt;
    }
    dump.streams.insert(*type);
    if (*type == exceptionStream) {
      dump.exceptionThread = word(*offset); // the first field of the exception stream is the thread's id
    }
  }
  return dump;
}

// The number in "thread:    name (id 1234)".
std::optional<std::uint32_t> threadIdIn(std::string_view text) {
  std::size_t const at = text.find("(id ");
  if (at == std::string_view::npos) {
    return std::nullopt;
  }
  std::uint64_t value = 0;
  std::size_t i = at + 4;
  for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
    value = value * 10 + static_cast<std::uint64_t>(text[i] - '0');
  }
  return i > at + 4 ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(value)) : std::nullopt;
}

// Under AddressSanitizer or ThreadSanitizer the runtime takes the signals and the abort for itself, and the child
// process would not end the way these tests expect: the other Linux jobs run them.
bool childProcessesCanBeJudged() {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  MESSAGE("skipped: the sanitizers' runtimes handle the crashes of the child process");
  return false;
#else
  return true;
#endif
}

// The folders of `directory` whose name starts with `prefix`, sorted by name.
std::vector<fs::path> foldersNamed(fs::path const &directory, std::string_view prefix) {
  std::vector<fs::path> found;
  std::error_code error;
  for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    if (it->is_directory() && it->path().filename().string().starts_with(prefix)) {
      found.push_back(it->path());
    }
  }
  std::ranges::sort(found);
  return found;
}

[[gnu::noinline]] void aFunctionToBeNamed() {}

// The first line of the stack in a report: the frame the crash is in.
std::string firstFrame(std::string_view text) {
  std::size_t const start = text.find("\n   0: ");
  if (start == std::string_view::npos) {
    return {};
  }
  std::size_t const end = text.find('\n', start + 1);
  return std::string(text.substr(start + 1, end - start - 1));
}

// ---- A child process that crashes -----------------------------------------------------------------------------------

struct Run {
  support::ProcessResult process;
  std::string output;               // what the child wrote to stderr
  std::vector<fs::path> reports;    // the report folders it left, oldest first
  std::string logText;              // its log file
};

Run runHelper(support::TempDir const &dir, std::string const &scenario, std::size_t keep = 10) {
  Run run;
  fs::path const output = dir.at("child-output.txt");
  run.process = support::runProcess(ENGINE_CRASH_HELPER, {scenario, dir.path().string(), std::to_string(keep)}, output,
                                    std::chrono::seconds(60));
  run.output = readText(output);
  run.reports = foldersNamed(dir.at("crashes"), "crashhelper-");
  std::error_code error;
  for (fs::directory_iterator it(dir.at("logs"), error), end; !error && it != end; it.increment(error)) {
    run.logText += readText(it->path());
  }
  return run;
}

struct Scenario {
  char const *name;
  char const *function;       // the function that crashes, which the report has to name
  char const *windowsCause;
  char const *linuxCause;
  std::uint64_t windowsExit;  // how the process ends on Windows: the exception's code, or 3 for abort
  std::uint64_t linuxSignal;
};

#ifdef _WIN32
constexpr bool onWindows = true;
#else
constexpr bool onWindows = false;
#endif

void expectCrashReport(Scenario const &scenario, char const *threadName = nullptr) {
  CAPTURE(scenario.name);
  support::TempDir dir;
  Run const run = runHelper(dir, scenario.name);

  REQUIRE(run.process.started);
  CHECK_FALSE(run.process.timedOut);
  if (onWindows) {
    CHECK(run.process.exitCode == scenario.windowsExit);
  } else {
    CHECK(run.process.signaled);
    CHECK(run.process.exitCode == scenario.linuxSignal);
  }

  REQUIRE(run.reports.size() == 1);
  fs::path const report = run.reports.front();
  std::string const text = readText(report / "crash.txt");
  CAPTURE(text);
  CHECK(contains(text, onWindows ? scenario.windowsCause : scenario.linuxCause));
  CHECK(contains(firstFrame(text), scenario.function)); // the report starts at the code that crashed, not the handler's
  CHECK(contains(text, "build id:  helper-test"));
  CHECK(contains(text, "about to run")); // the log's last lines
  CHECK(contains(text, "UTC"));
  CHECK(contains(text, "system:    "));
  CHECK(contains(text, "log file:  "));
  CHECK(contains(text, ".log\n")); // the file of this run's log, so that the log can be found from the report
  if (threadName != nullptr) {
    CHECK(contains(text, threadName));
  }
  CHECK_FALSE(fs::exists(report / "crash.txt.tmp"));

  if (onWindows) {
    std::error_code error;
    auto const size = fs::file_size(report / "crash.dmp", error);
    CHECK_FALSE(error);
    CHECK(size > 10'000);
    CHECK(size < 8'000'000); // a small dump: no heap

    // The dump has what a debugger needs to open it at the crash: the threads, the modules, and the exception, which
    // names the thread that crashed.
    std::optional<MiniDump> const dump = readMiniDump(report / "crash.dmp");
    REQUIRE(dump.has_value());
    CHECK(dump->streams.contains(threadListStream));
    CHECK(dump->streams.contains(moduleListStream));
    CHECK(dump->streams.contains(exceptionStream));
    CHECK(dump->streams.contains(threadInfoListStream));
    std::optional<std::uint32_t> const threadInReport = threadIdIn(text);
    REQUIRE(threadInReport.has_value());
    CHECK(*threadInReport != 0);
    CHECK(dump->exceptionThread == threadInReport);
  }

  // The crash is in the log file too, and was flushed before the process went.
  CHECK(contains(run.logText, "about to run"));
  CHECK(contains(run.logText, "crash: "));
  CHECK(contains(run.output, "report: "));
}

} // namespace

// ---- The pieces, without a crash ------------------------------------------------------------------------------------

TEST_CASE("a_report_lists_its_fields_the_stack_and_the_log_and_leaves_out_what_is_empty") {
  crash::Report report;
  report.application = "demo";
  report.cause = "access violation writing address 0x0";
  report.time = "2026-10-16 12:00:00 UTC";
  report.thread = "main (id 1)";
  report.stack = {"inner() (a.cpp:1)", "outer() (b.cpp:2)"};
  report.logLines = {"[    1.000] INFO  [x] (main) hello"};
  std::string const text = crash::formatReport(report);

  CHECK(text.starts_with("Crash report: demo\n==================\n"));
  CHECK(contains(text, "cause:     access violation writing address 0x0\n"));
  CHECK(contains(text, "thread:    main (id 1)\n"));
  CHECK(contains(text, "   0: inner() (a.cpp:1)\n"));
  CHECK(contains(text, "   1: outer() (b.cpp:2)\n"));
  CHECK(contains(text, "the last 1 lines of the log (oldest first):\n[    1.000] INFO  [x] (main) hello\n"));
  CHECK_FALSE(contains(text, "build id:")); // empty fields are left out
  CHECK_FALSE(contains(text, "note:"));
  CHECK_FALSE(contains(text, "more frames"));
  CHECK(text.find("cause:") < text.find("stack of the thread that crashed"));
  CHECK(text.find("stack of the thread that crashed") < text.find("the last 1 lines"));
  CHECK(text.ends_with("\n"));
}

TEST_CASE("a_report_says_when_frames_were_left_out_or_the_walk_was_cut_off_or_the_stack_is_missing") {
  crash::Report report;
  report.application = "demo";
  report.note = "The log was busy. ";

  std::string text = crash::formatReport(report);
  CHECK(contains(text, "(not available)"));
  CHECK(contains(text, "note: The log was busy. "));

  report.stack = {"f() (a.cpp:1)"};
  report.omittedFrames = 7;
  text = crash::formatReport(report);
  CHECK(contains(text, "... and 7 more frames\n"));
  CHECK_FALSE(contains(text, "at least"));

  report.stackCutOff = true;
  text = crash::formatReport(report);
  CHECK(contains(text, "... and at least 7 more frames\n"));
}

TEST_CASE("old_reports_are_deleted_oldest_first_and_only_this_applications_folders") {
  support::TempDir dir;
  for (char const *name : {"game-20260101-000001", "game-20260101-000002", "game-20260101-000002-02",
                           "game-20260101-000003", "game-20260102-000000", "other-20260101-000001", "gamekeeper"}) {
    REQUIRE(dir.makeDirectory(name));
    REQUIRE(dir.write(std::string(name) + "/crash.txt", "x"));
  }
  REQUIRE(dir.write("game-notes.txt", "a file, not a report"));

  CHECK(crash::pruneReports(dir.path(), "game", 3) == 2);
  // The three newest are left; "-02" is a second report of the same second, newer than the one without it.
  CHECK_FALSE(fs::exists(dir.at("game-20260101-000001")));
  CHECK_FALSE(fs::exists(dir.at("game-20260101-000002")));
  CHECK(fs::exists(dir.at("game-20260101-000002-02")));
  CHECK(fs::exists(dir.at("game-20260101-000003")));
  CHECK(fs::exists(dir.at("game-20260102-000000")));
  // What is not a report of "game" stays: another application's, a name that only starts alike, a file.
  CHECK(fs::exists(dir.at("other-20260101-000001")));
  CHECK(fs::exists(dir.at("gamekeeper")));
  CHECK(fs::exists(dir.at("game-notes.txt")));

  CHECK(crash::pruneReports(dir.path(), "game", 3) == 0); // nothing more to delete
  CHECK(crash::pruneReports(dir.path(), "game", 1) == 2);
  CHECK(fs::exists(dir.at("game-20260102-000000")));
}

TEST_CASE("pruning_a_directory_that_does_not_exist_deletes_nothing") {
  support::TempDir dir;
  CHECK(crash::pruneReports(dir.at("missing"), "game", 1) == 0);
}

TEST_CASE("a_frame_of_this_program_is_named_with_its_file_and_one_of_the_c_library_is_a_module_and_an_offset") {
  if (!assertion::stackTraceAvailable()) {
    MESSAGE("skipped: this build has no std::stacktrace");
    return;
  }
  std::string const own = crash::symbolize(reinterpret_cast<std::uintptr_t>(&aFunctionToBeNamed), false);
  CHECK(contains(own, "aFunctionToBeNamed"));
  CHECK(contains(own, "CrashTests.cpp:"));

  // An address in a system library has no source file here: it is not named after whatever symbol is nearest, but given
  // as module+offset, which a tool can resolve later.
  std::string const system = crash::symbolize(reinterpret_cast<std::uintptr_t>(&std::malloc), false);
  CHECK(contains(system, "+0x"));
  CHECK_FALSE(contains(system, "("));

  // An address that belongs to no module is just a number.
  CHECK(crash::symbolize(0x10, false) == "0x10");
}

TEST_CASE("a_return_address_is_looked_up_one_byte_before_it") {
  if (!assertion::stackTraceAvailable()) {
    MESSAGE("skipped: this build has no std::stacktrace");
    return;
  }
  // The first byte of a function is that function; the byte before it belongs to the one in front. A return address
  // that points at the first byte of the next function (a call that was the last thing in its caller, as a call to a
  // function that never returns is) must be looked up as the caller.
  auto const address = reinterpret_cast<std::uintptr_t>(&aFunctionToBeNamed);
  CHECK(contains(crash::symbolize(address, false), "aFunctionToBeNamed"));
  CHECK_FALSE(contains(crash::symbolize(address, true), "aFunctionToBeNamed"));
}

TEST_CASE("the_stamp_of_a_report_folder_is_a_date_and_a_time") {
  std::string const stamp = crash::utcStamp();
  REQUIRE(stamp.size() == 15);
  CHECK(stamp[8] == '-');
  CHECK(stamp.substr(0, 2) == "20");
  CHECK(std::ranges::all_of(stamp.substr(0, 8), [](char c) { return c >= '0' && c <= '9'; }));
  CHECK(std::ranges::all_of(stamp.substr(9), [](char c) { return c >= '0' && c <= '9'; }));
}

TEST_CASE("install_makes_the_folder_and_uninstall_puts_the_terminate_handler_back") {
  support::TempDir dir;
  std::terminate_handler const before = std::get_terminate();
  crash::Options options;
  options.application = "crashtest";
  options.directory = dir.at("crashes");

  CHECK_FALSE(crash::installed());
  CHECK(crash::install(options));
  CHECK(crash::installed());
  CHECK(fs::is_directory(dir.at("crashes")));
  CHECK(std::get_terminate() != before);

  CHECK(crash::install(options)); // again: replaces the settings, and still puts back the original
  CHECK(crash::installed());

  crash::uninstall();
  CHECK_FALSE(crash::installed());
  CHECK(std::get_terminate() == before);
  crash::uninstall(); // harmless a second time
  CHECK_FALSE(crash::installed());
}

TEST_CASE("install_fails_and_stays_off_when_the_folder_cannot_be_made") {
  support::TempDir dir;
  REQUIRE(dir.write("a-file", "x"));
  crash::Options options;
  options.application = "crashtest";
  options.directory = dir.at("a-file/crashes"); // a folder inside a file
  std::terminate_handler const before = std::get_terminate();

  CHECK_FALSE(crash::install(options));
  CHECK_FALSE(crash::installed());
  CHECK(std::get_terminate() == before);
}

// ---- Crashes, in a child process ------------------------------------------------------------------------------------

TEST_CASE("a_write_through_a_null_pointer_leaves_a_report_and_a_dump") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"null-write", "writeThroughNullPointer", "access violation writing address 0x0000000000000000",
                     "segmentation fault (SIGSEGV) at address 0x0000000000000000", 0xC0000005, 11});
}

TEST_CASE("a_division_by_zero_leaves_a_report") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"divide", "divideByZero", "integer division by zero", "integer division by zero", 0xC0000094, 8});
}

TEST_CASE("abort_leaves_a_report_that_starts_at_the_caller") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"abort", "callAbort", "abort() was called", "abort() was called", 3, 6});
}

TEST_CASE("a_failed_check_leaves_a_report_that_names_the_function_that_failed") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"check", "failACheck", "abort() was called", "abort() was called", 3, 6});

  // The assertion's own report is in the log before the crash report: its Fatal line is among the last lines.
  support::TempDir dir;
  Run const run = runHelper(dir, "check");
  REQUIRE(run.reports.size() == 1);
  std::string const text = readText(run.reports.front() / "crash.txt");
  CHECK(contains(text, "ENGINE_CHECK failed: 2 + 2 == 5"));
  CHECK(contains(text, "arithmetic has broken"));
}

TEST_CASE("terminate_from_a_noexcept_function_says_what_was_thrown") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"terminate", "throwFromNoexcept", "std::terminate was called: thrown out of a noexcept function",
                     "std::terminate was called: thrown out of a noexcept function", 3, 6});
}

TEST_CASE("a_stack_overflow_leaves_a_report_with_the_top_of_the_stack") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"stack-overflow", "recurseWithoutEnd", "stack overflow", "segmentation fault", 0xC00000FD, 11});

  support::TempDir dir;
  Run const run = runHelper(dir, "stack-overflow");
  REQUIRE(run.reports.size() == 1);
  std::string const text = readText(run.reports.front() / "crash.txt");
  // Thousands of frames: 64 are shown, and the report says that there are more.
  CHECK(contains(text, "  63: "));
  CHECK_FALSE(contains(text, "  64: "));
  CHECK(contains(text, "... and at least "));
  if (onWindows) {
    CHECK(contains(text, "... and at least 192 more frames")); // the walk stops at 256
  }
}

TEST_CASE("a_crash_on_a_worker_thread_names_that_thread") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"worker-null-write", "writeThroughNullPointer", "access violation writing address",
                     "segmentation fault (SIGSEGV)", 0xC0000005, 11},
                    "crash-worker (id ");
}

TEST_CASE("abort_on_a_worker_thread_is_reported_too") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport({"worker-abort", "callAbort", "abort() was called", "abort() was called", 3, 6},
                    "crash-worker (id ");
}

TEST_CASE("a_stack_overflow_on_a_worker_thread_is_reported_too") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  expectCrashReport(
      {"worker-stack-overflow", "recurseWithoutEnd", "stack overflow", "segmentation fault", 0xC00000FD, 11},
      "crash-worker (id ");
}

TEST_CASE("a_program_that_does_not_crash_leaves_no_report") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  Run const run = runHelper(dir, "clean");
  REQUIRE(run.process.started);
  CHECK_FALSE(run.process.timedOut);
  CHECK_FALSE(run.process.signaled);
  CHECK(run.process.exitCode == 0);
  CHECK(run.reports.empty());
  CHECK(contains(run.logText, "crash reports go to"));
}

TEST_CASE("after_uninstall_a_crash_leaves_no_report") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  auto const start = std::chrono::steady_clock::now();
  Run const run = runHelper(dir, "uninstalled");
  auto const elapsed = std::chrono::steady_clock::now() - start;
  REQUIRE(run.process.started);
  CHECK_FALSE(run.process.timedOut);
  CHECK(run.process.exitCode != 0); // it still crashed, as it would without the handler
  CHECK(run.reports.empty());
  CHECK(elapsed < std::chrono::seconds(20)); // and at once: no handler waits for a thread that is gone
}

TEST_CASE("only_the_newest_reports_are_kept") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  Run first = runHelper(dir, "null-write", 2);
  REQUIRE(first.reports.size() == 1);
  fs::path const oldest = first.reports.front();

  Run second = runHelper(dir, "null-write", 2);
  CHECK(second.reports.size() == 2);
  Run third = runHelper(dir, "null-write", 2);
  REQUIRE(third.reports.size() == 2);

  CHECK_FALSE(fs::exists(oldest)); // the first is gone
  for (fs::path const &report : third.reports) {
    CHECK(fs::exists(report / "crash.txt")); // the two that are left are whole
  }
}

TEST_CASE("threads_that_crash_at_the_same_moment_leave_one_report") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  Run const run = runHelper(dir, "crash-together");
  REQUIRE(run.process.started);
  CHECK_FALSE(run.process.timedOut);
  if (onWindows) {
    CHECK(run.process.exitCode == 0xC0000005);
  } else {
    CHECK(run.process.signaled);
    CHECK(run.process.exitCode == 11);
  }
  REQUIRE(run.reports.size() == 1);
  std::string const text = readText(run.reports.front() / "crash.txt");
  CAPTURE(text);
  CHECK(contains(firstFrame(text), "writeThroughNullPointer"));
  CHECK(contains(text, "crasher-")); // one of the four threads
}

TEST_CASE("a_crash_while_reporting_ends_the_program_at_once_and_keeps_what_was_written_first") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  auto const start = std::chrono::steady_clock::now();
  Run const run = runHelper(dir, "crash-in-the-report");
  auto const elapsed = std::chrono::steady_clock::now() - start;

  REQUIRE(run.process.started);
  CHECK_FALSE(run.process.timedOut);
  CHECK(elapsed < std::chrono::seconds(20)); // not the handler's 30 s limit
  REQUIRE(run.reports.size() == 1);
  fs::path const report = run.reports.front();
  if (onWindows) {
    // The dump is written before the text, so it is there; the text never got finished.
    CHECK(run.process.exitCode == 0xC0000005);
    CHECK(fs::exists(report / "crash.dmp"));
    CHECK_FALSE(fs::exists(report / "crash.txt"));
  } else {
    // The short report of the signal handler is written first, and stays.
    CHECK(run.process.signaled);
    CHECK(run.process.exitCode == 11);
    std::string const text = readText(report / "crash.txt");
    CAPTURE(text);
    CHECK(contains(text, "short report"));
    CHECK(contains(text, "segmentation fault"));
  }
}

TEST_CASE("a_crash_inside_a_log_sink_is_reported_without_waiting_for_the_log") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  Run const run = runHelper(dir, "crash-holding-the-log");
  REQUIRE(run.process.started);
  CHECK_FALSE(run.process.timedOut);
  REQUIRE(run.reports.size() == 1);
  std::string const text = readText(run.reports.front() / "crash.txt");
  CAPTURE(text);
  CHECK(contains(firstFrame(text), "writeThroughNullPointer"));
  CHECK(contains(text, "crashInTheSink"));
  // The thread that crashed holds the log's lock, so the crash cannot be written to the log; the report says so, and
  // has the last lines from the in-memory copy, which has its own lock.
  CHECK(contains(text, "The log was busy: the crash is not in it."));
  CHECK(contains(text, "about to run"));
}

TEST_CASE("a_report_folder_whose_name_is_taken_gets_a_number") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  // Take the names of this second and the next few, so that whatever second the child starts in, its own name is taken.
  auto const now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  for (int i = 0; i < 6; ++i) {
    REQUIRE(dir.makeDirectory("crashes/crashhelper-" + std::format("{:%Y%m%d-%H%M%S}", now + std::chrono::seconds(i))));
  }
  Run const run = runHelper(dir, "null-write");
  REQUIRE(run.process.started);
  REQUIRE(run.reports.size() == 7);
  int whole = 0;
  for (fs::path const &report : run.reports) {
    whole += fs::exists(report / "crash.txt") ? 1 : 0;
  }
  CHECK(whole == 1);
}

TEST_CASE("at_least_one_report_is_kept_whatever_the_setting") {
  if (!childProcessesCanBeJudged()) {
    return;
  }
  support::TempDir dir;
  Run const run = runHelper(dir, "null-write", 0);
  REQUIRE(run.reports.size() == 1);
  CHECK(fs::exists(run.reports.front() / "crash.txt"));
}
