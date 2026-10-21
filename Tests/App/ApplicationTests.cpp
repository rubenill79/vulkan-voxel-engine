#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "App/Application.hpp"
#include "Crash/Crash.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Support/TempDir.hpp"

namespace fs = std::filesystem;

namespace {

char const *const testVariable = "ENGINE_APP_TEST_CVARS";

void setEnvironment(char const *name, char const *value) {
#ifdef _WIN32
  _putenv_s(name, value);
#else
  setenv(name, value, 1);
#endif
}

void clearEnvironment(char const *name) {
#ifdef _WIN32
  _putenv_s(name, "");
#else
  unsetenv(name);
#endif
}

/** Makes the variable the application reads empty at the start of a test and at its end. */
struct CleanEnvironment {
  CleanEnvironment() { clearEnvironment(testVariable); }
  ~CleanEnvironment() { clearEnvironment(testVariable); }
};

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

std::string readFile(fs::path const &path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

/** The options of a test: everything in a folder of its own, quiet, and no crash handler unless asked for. */
app::Options optionsIn(support::TempDir const &dir) {
  app::Options options;
  options.application = "apptest";
  options.stateDirectory = dir.at("state");
  options.consoleLevel = logging::Level::Off;
  options.installCrashHandler = false;
  options.environmentVariable = testVariable;
  return options;
}

std::unique_ptr<app::Application> start(app::Options options) {
  auto created = app::Application::create(std::move(options));
  std::string const why = created ? std::string() : created.error(); // the message macro streams its argument: no ?:
  REQUIRE_MESSAGE(created.has_value(), why);
  return std::move(*created);
}

std::vector<std::string> fileNames(fs::path const &directory) {
  std::vector<std::string> names;
  std::error_code error;
  for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    names.push_back(it->path().filename().string());
  }
  std::ranges::sort(names);
  return names;
}

/** Puts the log's default level back when a test that changes it ends. */
struct LevelGuard {
  logging::Level const before = logging::defaultLevel();
  ~LevelGuard() { logging::setDefaultLevel(before); }
};

} // namespace

TEST_CASE("the_application_starts_with_a_log_file_a_job_system_and_the_core_cvars") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  auto application = start(optionsIn(dir));

  CHECK(application->startupProblems().empty());
  CHECK(application->stateDirectory() == dir.at("state"));
  CHECK(application->settingsFile() == dir.at("state") / "settings.json");
  REQUIRE_FALSE(application->logFile().empty());
  CHECK(application->logFile().parent_path() == dir.at("state") / "logs");
  CHECK(fs::exists(application->logFile()));
  CHECK(logging::currentFile() == application->logFile());
  CHECK_FALSE(application->crashOptions());
  CHECK(logging::console().minimum() == logging::Level::Off); // the option's, not the log's own default

  CHECK(application->jobs().workerCount() == jobs::JobSystem::recommendedWorkerCount());
  CHECK(application->coreCvars().workerCount() == application->jobs().workerCount());
  CHECK(application->cvars().names("jobs.") == std::vector<std::string>{"jobs.workers"});
  CHECK_FALSE(application->quitRequested());

  // The job system works: the pieces of a parallelFor all ran.
  std::atomic<int> sum{0};
  application->jobs().parallelFor(100, 10, [&sum](std::size_t begin, std::size_t end) noexcept {
    sum += static_cast<int>(end - begin);
  });
  CHECK(sum == 100);

  std::string const status = application->status();
  CHECK(contains(status, "application: apptest"));
  CHECK(contains(status, "job workers:"));
  CHECK(contains(status, application->logFile().string()));
  CHECK(contains(status, "crash reports: not installed"));
}

TEST_CASE("a_level_from_the_files_holds_back_the_lines_that_the_start_writes_after_it") {
  CleanEnvironment const environment;
  LevelGuard const level;
  logging::setDefaultLevel(logging::Level::Info);
  for (bool const quiet : {false, true}) {
    support::TempDir const dir;
    if (quiet) {
      REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "log.level": "warning"})"));
    }
    fs::path file;
    {
      auto application = start(optionsIn(dir));
      file = application->logFile();
    }
    std::string const text = readFile(file);
    CHECK(contains(text, "apptest started")); // the log's own first line, written before any setting is read
    CHECK(contains(text, "ready: ") == !quiet);
  }
}

TEST_CASE("only_one_application_exists_at_a_time_and_stopping_one_puts_the_log_back") {
  CleanEnvironment const environment;
  LevelGuard const level;
  support::TempDir const dir;
  logging::setDefaultLevel(logging::Level::Debug);
  logging::Level const before = logging::defaultLevel();
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "log.level": "warning"})"));

  auto first = start(optionsIn(dir));
  CHECK(logging::defaultLevel() == logging::Level::Warning); // the file's value is in effect once the start is over
  app::Options second = optionsIn(dir);
  second.stateDirectory = dir.at("other");
  auto const refused = app::Application::create(second);
  REQUIRE_FALSE(refused);
  CHECK(contains(refused.error(), "exists already"));
  CHECK_FALSE(fs::exists(dir.at("other"))); // the refused start touched nothing
  CHECK(logging::currentFile() == first->logFile());

  first.reset();
  CHECK(logging::currentFile().empty());
  CHECK(logging::defaultLevel() == before);

  auto third = start(second);
  CHECK(logging::currentFile() == third->logFile());
  CHECK(third->logFile().parent_path() == dir.at("other") / "logs");
}

TEST_CASE("a_base_folder_that_cannot_be_mounted_stops_the_start_and_leaves_nothing_installed") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  app::Options options = optionsIn(dir);
  options.baseDirectory = dir.at("no/such/game/folder");
  options.installCrashHandler = true;

  auto const failed = app::Application::create(options);
  REQUIRE_FALSE(failed);
  CHECK(contains(failed.error(), "base game's files"));
  CHECK(logging::currentFile().empty());
  CHECK_FALSE(crash::installed());

  // The failed start gave the one-at-a-time flag back.
  options.baseDirectory.clear();
  options.installCrashHandler = false;
  auto application = start(options);
  CHECK(application->startupProblems().empty());
}

TEST_CASE("the_settings_are_read_lowest_layer_first_so_the_command_line_wins") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/config/cvars.json", R"({"$version": 1, "jobs.workers": 1})"));
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "jobs.workers": 2})"));

  app::Options options = optionsIn(dir);
  options.baseDirectory = dir.at("game");

  {
    auto application = start(options); // the base and the user's file: the user's wins
    CHECK(application->startupProblems().empty());
    CHECK(application->jobs().workerCount() == 2);
  }
  {
    setEnvironment(testVariable, "jobs.workers=3");
    auto application = start(options); // the environment is above the files
    CHECK(application->startupProblems().empty());
    CHECK(application->jobs().workerCount() == 3);
  }
  {
    options.commandLine.cvars = "jobs.workers=4";
    auto application = start(options); // the command line is above the environment
    CHECK(application->startupProblems().empty());
    CHECK(application->jobs().workerCount() == 4);
  }
  {
    clearEnvironment(testVariable);
    REQUIRE(fs::remove(dir.at("state") / "settings.json"));
    options.commandLine.cvars.clear();
    auto application = start(options); // only the base game's value is left
    CHECK(application->jobs().workerCount() == 1);
  }
}

TEST_CASE("the_programs_own_cvars_are_defined_before_the_layers_are_read_so_a_restart_one_takes_the_command_lines_value") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "game.slots": 5, "game.name": "from the file"})"));
  setEnvironment(testVariable, "game.name=from the environment");

  cvar::Cvar<std::uint32_t> slots;
  cvar::Cvar<std::string> name;
  app::Options options = optionsIn(dir);
  options.commandLine.cvars = "game.slots=7";
  options.defineCvars = [&](cvar::Registry &registry) {
    slots = registry.define<std::uint32_t>("game.slots", 1u, cvar::Meta("Slots.").restartOnly());
    name = registry.define<std::string>("game.name", std::string("default"), cvar::Meta("Name."));
  };
  auto application = start(options);

  CHECK(application->startupProblems().empty());
  CHECK(slots.get() == 7);                     // the command line is above the file, and the restart cvar is read once, here
  CHECK(name.get() == "from the environment"); // the environment is above the file
  auto const info = application->cvars().info("game.slots");
  REQUIRE(info.has_value());
  CHECK_FALSE(info->pendingRestart);
}

TEST_CASE("a_wrong_file_or_value_is_a_problem_line_and_what_is_right_is_still_used") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "jobs.workers": "many", "log.keep_files": 5})"));
  setEnvironment(testVariable, "crash.keep_reports=zero");

  app::Options options = optionsIn(dir);
  options.commandLine.cvars = "jobs.workers=2;log.keep_files=lots";
  auto application = start(options);

  std::vector<std::string> const &problems = application->startupProblems();
  REQUIRE(problems.size() == 3);
  CHECK(contains(problems[0], "settings.json"));
  CHECK(contains(problems[0], "jobs.workers"));
  CHECK(contains(problems[1], testVariable));
  CHECK(contains(problems[1], "crash.keep_reports"));
  CHECK(contains(problems[2], "command line"));
  CHECK(contains(problems[2], "log.keep_files"));

  CHECK(application->jobs().workerCount() == 2); // the command line's value was fine
  CHECK(application->coreCvars().logKeepFiles.get() == 5); // so was the one beside the bad value in the file
}

TEST_CASE("a_settings_file_that_is_not_a_file_or_does_not_parse_is_reported_and_the_start_goes_on") {
  CleanEnvironment const environment;
  {
    support::TempDir const dir;
    REQUIRE(dir.makeDirectory("state/settings.json")); // a folder where the file should be
    auto application = start(optionsIn(dir));
    REQUIRE(application->startupProblems().size() == 1);
    CHECK(contains(application->startupProblems()[0], "not a regular file"));
  }
  {
    support::TempDir const dir;
    REQUIRE(dir.write("state/settings.json", "{ this is not json"));
    auto application = start(optionsIn(dir));
    REQUIRE_FALSE(application->startupProblems().empty());
    CHECK(contains(application->startupProblems()[0], "settings.json"));
    CHECK(application->jobs().workerCount() == jobs::JobSystem::recommendedWorkerCount());
  }
  {
    support::TempDir const dir;
    REQUIRE(dir.write("state/settings.json", std::string(std::size_t{17} << 20, ' '))); // over the 16 MiB it reads
    auto application = start(optionsIn(dir));
    REQUIRE(application->startupProblems().size() == 1);
    CHECK(contains(application->startupProblems()[0], "too big"));
  }
}

TEST_CASE("many_problems_are_cut_after_the_registry_s_first_lines_and_the_rest_counted") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  app::Options options = optionsIn(dir);
  for (int i = 0; i < 30; ++i) {
    options.commandLine.cvars += i == 0 ? "jobs.workers=x" : ";jobs.workers=x";
  }
  auto application = start(options);

  std::vector<std::string> const &problems = application->startupProblems();
  REQUIRE(problems.size() == cvar::Report::maxLines + 1);
  CHECK(contains(problems.back(), "10 more problems"));
  CHECK(contains(problems.back(), "command line"));
}

TEST_CASE("the_state_folder_of_the_command_line_comes_before_the_one_in_the_options") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  app::Options options = optionsIn(dir); // state/
  options.commandLine.stateDirectory = dir.at("chosen");
  auto application = start(options);

  CHECK(application->stateDirectory() == dir.at("chosen"));
  CHECK(application->settingsFile() == dir.at("chosen") / "settings.json");
  CHECK(application->logFile().parent_path() == dir.at("chosen") / "logs");
  CHECK_FALSE(fs::exists(dir.at("state")));
}

TEST_CASE("the_base_game_is_mounted_without_limits_so_a_deep_tree_is_all_there") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  std::string deep;
  for (int i = 0; i < 40; ++i) { // a mod may go 32 names deep; the base game's own files have no limit
    deep += "d/";
  }
  deep += "f.txt";
  REQUIRE(dir.write("game/" + deep, "deep"));
  app::Options options = optionsIn(dir);
  options.baseDirectory = dir.at("game");
  auto application = start(options);

  CHECK(application->startupProblems().empty());
  CHECK(application->files().stat(deep).has_value());
}

TEST_CASE("the_log_files_are_pruned_by_the_cvar_once_it_is_known") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  for (int day = 1; day <= 5; ++day) {
    REQUIRE(dir.write(std::format("state/logs/apptest-2020010{}-000000.log", day), "old\n"));
  }
  REQUIRE(dir.write("state/logs/other-20200101-000000.log", "another program's\n"));
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "log.keep_files": 2})"));

  auto application = start(optionsIn(dir));
  // This run's file and the newest old one; the other program's file stays.
  std::vector<std::string> const names = fileNames(dir.at("state/logs"));
  REQUIRE(names.size() == 3);
  CHECK(names[0] == "apptest-20200105-000000.log");
  CHECK(names[1] == application->logFile().filename().string());
  CHECK(names[2] == "other-20200101-000000.log");
}

TEST_CASE("the_crash_handler_is_installed_in_the_state_folder_and_the_cvar_sets_how_many_reports_are_kept") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "crash.keep_reports": 3})"));
  app::Options options = optionsIn(dir);
  options.installCrashHandler = true;
  options.buildId = "test-build";

  {
    auto application = start(options);
    CHECK(crash::installed());
    REQUIRE(application->crashOptions());
    CHECK(application->crashOptions()->application == "apptest");
    CHECK(application->crashOptions()->directory == dir.at("state") / "crashes");
    CHECK(application->crashOptions()->buildId == "test-build");
    CHECK(application->crashOptions()->keepReports == 3);
    CHECK(contains(application->status(), "keeping 3"));
  }
  CHECK_FALSE(crash::installed());
}

TEST_CASE("mods_are_mounted_over_the_base_game_with_the_limits_of_the_cvars") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/a.txt", "base a"));
  REQUIRE(dir.write("game/b.txt", "base b"));
  REQUIRE(dir.write("mods/example/a.txt", "mod a"));
  REQUIRE(dir.write("mods/example/big.txt", "this file is over the limit of ten bytes"));
  REQUIRE(dir.write("mods/second/c.txt", "mod c"));

  app::Options options = optionsIn(dir);
  options.baseDirectory = dir.at("game");
  options.commandLine.cvars = "vfs.mod_max_file_size=10";
  options.commandLine.mods = {dir.at("mods/example") / "", dir.at("mods/second"), dir.at("mods/missing")};
  auto application = start(options);

  auto const text = [&application](std::string_view path) {
    auto const bytes = application->files().read(path);
    return bytes ? std::string(reinterpret_cast<char const *>(bytes->data()), bytes->size()) : std::string("<missing>");
  };
  CHECK(text("a.txt") == "mod a");   // the mod replaces
  CHECK(text("b.txt") == "base b");  // the base stays where the mod has nothing
  CHECK(text("c.txt") == "mod c");   // a second mod adds
  CHECK(text("big.txt") == "<missing>"); // left out by the limit, not an error
  CHECK(application->files().layers() == std::vector<std::string>{"base", "example", "second"});
  CHECK(contains(application->status(), "in 3 layers: base, example, second"));

  // The folder that is not there is one problem line; the others mounted.
  REQUIRE(application->startupProblems().size() == 1);
  CHECK(contains(application->startupProblems()[0], "--mod"));
  CHECK(contains(application->startupProblems()[0], "missing"));

  // A mod mounted later takes the limits as they are now, and a name in use is refused.
  auto const again = application->mountMod("second", dir.at("mods/second"));
  REQUIRE_FALSE(again);
  CHECK(again.error().code == vfs::ErrorCode::LayerExists);
  auto const added = application->mountMod("late", dir.at("mods/second"));
  CHECK(added);
}

TEST_CASE("the_settings_the_user_changed_are_saved_whole_and_read_back_by_the_next_run") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  app::Options const options = optionsIn(dir);
  fs::path const file = dir.at("state") / "settings.json";
  {
    auto application = start(options);
    std::istringstream in("jobs.workers 2\nsave\n");
    std::ostringstream out;
    application->runConsole(in, out);
    CHECK(contains(out.str(), "saved"));
    CHECK(contains(out.str(), file.string()));
    // A restart cvar: the value is wanted, the running system keeps the one it started with.
    CHECK(application->jobs().workerCount() == jobs::JobSystem::recommendedWorkerCount());
  }
  std::string const text = readFile(file);
  CHECK(contains(text, "jobs.workers"));
  CHECK(text.ends_with('\n'));
  CHECK_FALSE(fs::exists(fs::path(file).concat(".tmp")));

  auto application = start(options);
  CHECK(application->startupProblems().empty());
  CHECK(application->jobs().workerCount() == 2);
}

TEST_CASE("saving_writes_what_the_user_set_and_not_the_values_of_the_base_game_or_the_command_line") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/config/cvars.json", R"({"$version": 1, "jobs.workers": 1})"));
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "log.keep_files": 5})"));
  app::Options options = optionsIn(dir);
  options.baseDirectory = dir.at("game");
  options.commandLine.cvars = "crash.keep_reports=4";
  auto application = start(options);

  // Each layer is in the layer it came from: the base game's value runs the job system, the user's file is the user's.
  CHECK(application->jobs().workerCount() == 1);
  CHECK(application->cvars().info("log.keep_files")->source == cvar::Layer::User);
  CHECK(application->cvars().info("jobs.workers")->source == cvar::Layer::Base);
  CHECK(application->cvars().info("crash.keep_reports")->source == cvar::Layer::Override);

  application->console().execute("log.level warning");
  REQUIRE(application->saveSettings());
  std::string const text = readFile(application->settingsFile());
  CHECK(contains(text, R"("log.keep_files": 5)")); // what the file had before is still there
  CHECK(contains(text, R"("log.level": "warning")"));
  CHECK_FALSE(contains(text, "jobs.workers"));       // the base game's, not the user's
  CHECK_FALSE(contains(text, "crash.keep_reports")); // this run's command line, not the user's

  // A restart cvar changed after the start waits for the next run.
  application->console().execute("jobs.workers 3");
  CHECK(application->cvars().info("jobs.workers")->pendingRestart);
  CHECK(application->jobs().workerCount() == 1);
}

TEST_CASE("a_save_that_cannot_replace_the_file_says_so_and_leaves_no_temporary_file") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.makeDirectory("state/settings.json")); // nothing can be renamed over a folder
  auto application = start(optionsIn(dir));

  auto const saved = application->saveSettings();
  REQUIRE_FALSE(saved);
  CHECK(contains(saved.error(), "settings.json"));
  CHECK(fs::is_directory(dir.at("state") / "settings.json"));
  CHECK_FALSE(fs::exists(dir.at("state") / "settings.json.tmp"));

  cvar::CommandResult const viaConsole = application->console().execute("save");
  CHECK_FALSE(viaConsole.ok);
  CHECK(contains(viaConsole.text, "settings.json"));
}

TEST_CASE("the_console_runs_each_line_and_delivers_the_events_before_the_next_one") {
  CleanEnvironment const environment;
  LevelGuard const level;
  support::TempDir const dir;
  auto application = start(optionsIn(dir));

  logging::Level seen = logging::Level::Off;
  int probes = 0;
  REQUIRE(application->console().addCommand("probe", "probe", "Remember the log's default level.",
                                            [&seen, &probes](std::span<std::string const>) {
                                              seen = logging::defaultLevel();
                                              ++probes;
                                              return cvar::CommandResult{};
                                            }));
  std::istringstream in("log.level warning\r\nprobe\r\nbogus command\r\nstatus\r\nquit\r\nprobe\r\n");
  std::ostringstream out;
  application->runConsole(in, out);

  // `set` only queues the change of the level; the dispatch after the line applied it before `probe` ran.
  CHECK(seen == logging::Level::Warning);
  CHECK(application->quitRequested());
  std::string const text = out.str();
  CHECK(contains(text, "error: "));
  CHECK(contains(text, "application: apptest"));
  CHECK_FALSE(contains(text, "\r"));

  // `quit` ended it: the `probe` after it did not run, and a console that is asked again does not start over.
  CHECK(probes == 1);
  std::istringstream rest("probe\n");
  std::ostringstream restOut;
  application->runConsole(rest, restOut);
  CHECK(probes == 1);
}

TEST_CASE("the_console_reads_the_last_line_without_an_end_and_refuses_a_line_that_is_too_long") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  auto application = start(optionsIn(dir));

  std::string input = std::string(cvar::Console::maxLineBytes + 1000, 'x') + "\n";
  input += "jobs.workers"; // no line end
  std::istringstream in(input);
  std::ostringstream out;
  application->runConsole(in, out);

  std::string const text = out.str();
  // The long line is an error (and was not kept whole); the last line still ran.
  REQUIRE(contains(text, "error: "));
  CHECK(text.size() < cvar::Console::maxLineBytes);
  CHECK(contains(text, "jobs.workers"));
}

TEST_CASE("the_status_names_the_layers_and_the_names_no_cvar_has") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/a.txt", "x"));
  REQUIRE(dir.write("game/config/cvars.json", R"({"$version": 1, "nothing.in_base": 1})"));
  REQUIRE(dir.write("state/settings.json", R"({"$version": 1, "nothing.in_settings": 2})"));
  app::Options options = optionsIn(dir);
  options.baseDirectory = dir.at("game");
  options.commandLine.cvars = "nothing.here=1;jobs.workers=2";
  auto application = start(options);

  std::string const status = application->status();
  CHECK(contains(status, "job workers: 2"));
  CHECK(contains(status, "files: 2 in 1 layers: base"));
  CHECK_FALSE(status.ends_with('\n'));
  CHECK(contains(status, "names no cvar has (yet): nothing.here, nothing.in_base, nothing.in_settings"));
  CHECK(contains(status, "cvars: "));

  // The memory line is the operating system's own figure for the process and moves between two calls (found as a failure
  // of one run in three); everything else is the same text.
  auto const withoutMemoryLine = [](std::string text) {
    std::size_t const begin = text.find("\nmemory: ");
    REQUIRE(begin != std::string::npos);
    text.erase(begin, text.find('\n', begin + 1) - begin);
    return text;
  };
  CHECK(withoutMemoryLine(application->console().execute("status").text) == withoutMemoryLine(status));
}

TEST_CASE("the_application_commands_take_no_arguments") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  auto application = start(optionsIn(dir));
  for (std::string_view const command : {"quit now", "save now", "status now"}) {
    cvar::CommandResult const result = application->console().execute(command);
    CHECK_MESSAGE(!result.ok, command);
    CHECK_MESSAGE(contains(result.text, "takes no arguments"), command);
  }
  CHECK_FALSE(application->quitRequested());
}

TEST_CASE("the_application_has_a_memory_tracker_that_the_memory_command_the_status_and_the_tick_use") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto application = start(optionsIn(dir));
  CHECK(contains(application->status(), "tracked in 0 categories"));
  CHECK(contains(application->console().execute("memory").text, "no tracked categories"));

  memory::Category &category = application->memory().category("test.app_memory", {.budget = 100});
  void *const block = category.allocate(1000);
  cvar::CommandResult const shown = application->console().execute("memory");
  CHECK(shown.ok);
  CHECK(contains(shown.text, "test.app_memory"));
  CHECK(contains(shown.text, "1 tracked category holds 1000 B"));
  CHECK(contains(shown.text, "over budget"));
  CHECK(contains(application->status(), "1000 B tracked in 1 category"));

  application->tick(); // the budgets are looked at once a frame
  bool warned = false;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == "memory" && entry.level == logging::Level::Warning && contains(entry.message, "test.app_memory") &&
        contains(entry.message, "over its budget")) {
      warned = true;
    }
  }
  CHECK(warned);
  category.deallocate(block, 1000);
}
