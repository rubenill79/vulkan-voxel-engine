#include <cstdint>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Crash/Crash.hpp"
#include "Cvar/Console.hpp"
#include "Cvar/CoreCvars.hpp"
#include "Cvar/Cvar.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"
#include "Support/ProfilerSession.hpp"

using namespace cvar;

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

/** Puts the log's default level back when a test that changes it ends. */
struct LevelGuard {
  logging::Level const before = logging::defaultLevel();
  ~LevelGuard() { logging::setDefaultLevel(before); }
};

} // namespace

TEST_CASE("the_core_cvars_start_at_the_values_the_code_they_will_control_has_today") {
  LevelGuard guard;
  logging::setDefaultLevel(logging::Level::Info);
  Registry registry;
  CoreCvars core(registry);

  CHECK(core.logLevel.get() == logging::Level::Info);
  CHECK(core.logKeepFiles.get() == logging::Options{}.keepFiles);
  CHECK(core.crashKeepReports.get() == crash::Options{}.keepReports);
  CHECK(core.jobsWorkers.get() == 0);
  CHECK(core.workerCount() == jobs::JobSystem::recommendedWorkerCount());
  CHECK(core.modLimits() == vfs::Limits::untrusted());
  CHECK_FALSE(core.profilerEnabled.get());
  CHECK(core.profilerCapacity.get() == profiler::defaultEventsPerThread);
  CHECK(core.profilerConfig().eventsPerThread == profiler::defaultEventsPerThread);

  CHECK(registry.names("log.") == std::vector<std::string>{"log.keep_files", "log.level"});
  CHECK(registry.names("crash.") == std::vector<std::string>{"crash.keep_reports"});
  CHECK(registry.names("jobs.") == std::vector<std::string>{"jobs.workers"});
  CHECK(registry.names("vfs.") ==
        std::vector<std::string>{"vfs.mod_max_depth", "vfs.mod_max_entries", "vfs.mod_max_file_size"});
  CHECK(registry.names("profiler.") == std::vector<std::string>{"profiler.capacity", "profiler.enabled"});
  for (std::string const &name : registry.names()) {
    CHECK_MESSAGE(!registry.info(name)->meta.help.empty(), name);
  }
  for (std::string const &name : {"log.keep_files", "crash.keep_reports", "jobs.workers", "profiler.capacity"}) {
    CHECK_MESSAGE(registry.info(name)->meta.restart, name);
  }
  for (std::string const &name :
       {"log.level", "vfs.mod_max_depth", "vfs.mod_max_entries", "vfs.mod_max_file_size", "profiler.enabled"}) {
    CHECK_MESSAGE(!registry.info(name)->meta.restart, name);
  }
}

TEST_CASE("the_default_of_log_level_is_the_level_the_log_has_when_the_cvars_are_made") {
  LevelGuard guard;
  // `logging::initialize` has read ENGINE_LOG by then, so what the environment said is the default.
  logging::setDefaultLevel(logging::Level::Debug);
  Registry registry;
  CoreCvars core(registry);
  CHECK(core.logLevel.get() == logging::Level::Debug);
  CHECK(registry.info("log.level")->defaultValue == "debug");

  CHECK(registry.set("log.level", "error").has_value());
  core.apply();
  CHECK(logging::defaultLevel() == logging::Level::Error);
  CHECK(registry.reset("log.level").has_value());
  core.apply();
  CHECK(logging::defaultLevel() == logging::Level::Debug);
}

TEST_CASE("a_change_of_log_level_is_applied_when_the_bus_dispatches_and_not_before") {
  LevelGuard guard;
  logging::setDefaultLevel(logging::Level::Info);
  events::EventBus bus;
  Registry registry(&bus);
  CoreCvars core(registry);

  CHECK(registry.set("log.level", "trace").has_value());
  CHECK(logging::defaultLevel() == logging::Level::Info);
  bus.dispatch();
  CHECK(logging::defaultLevel() == logging::Level::Trace);

  // Only its own cvar moves it, and a refused value moves nothing.
  CHECK(registry.set("log.keep_files", "3").has_value());
  CHECK(!registry.set("log.level", "loud").has_value());
  bus.dispatch();
  CHECK(logging::defaultLevel() == logging::Level::Trace);
  CHECK(registry.set("log.level", "off").has_value());
  bus.dispatch();
  CHECK(logging::defaultLevel() == logging::Level::Off);
}

TEST_CASE("the_listener_goes_with_the_core_cvars_and_a_change_after_that_is_not_applied") {
  LevelGuard guard;
  logging::setDefaultLevel(logging::Level::Info);
  events::EventBus bus;
  Registry registry(&bus);
  {
    CoreCvars core(registry);
    CHECK(registry.set("log.level", "warning").has_value());
    bus.dispatch();
    CHECK(logging::defaultLevel() == logging::Level::Warning);
  }
  CHECK(registry.set("log.level", "fatal").has_value());
  bus.dispatch();
  CHECK(logging::defaultLevel() == logging::Level::Warning);
}

TEST_CASE("every_log_level_is_set_by_the_name_the_log_gives_it") {
  Registry registry;
  CoreCvars core(registry);
  std::vector<logging::Level> const levels = {logging::Level::Trace,   logging::Level::Debug, logging::Level::Info,
                                              logging::Level::Warning, logging::Level::Error, logging::Level::Fatal,
                                              logging::Level::Off};
  std::vector<std::string> names;
  for (logging::Level level : levels) {
    names.emplace_back(logging::levelName(level));
    std::expected<bool, std::string> const result = registry.set("log.level", names.back());
    CHECK_MESSAGE(result.has_value(), names.back());
    CHECK(core.logLevel.get() == level);
    CHECK(*registry.get("log.level") == names.back());
  }
  CHECK(registry.info("log.level")->choices == names);
  CHECK(registry.info("log.level")->type == "enum logging.Level");
  CHECK(!registry.set("log.level", "Info").has_value());
  CHECK(!registry.set("log.level", "warn").has_value());
}

TEST_CASE("values_from_the_files_and_the_command_line_are_applied_by_apply_and_win_in_order") {
  LevelGuard guard;
  logging::setDefaultLevel(logging::Level::Info);
  Registry registry;
  CHECK(registry.loadDocument(Layer::Base, R"({"log.level": "warning", "jobs.workers": 6})").ok());
  CHECK(registry.loadDocument(Layer::User, R"({"log.level": "debug"})").ok());
  CHECK(registry.applyAssignments("jobs.workers=2").ok());
  CoreCvars core(registry);
  registry.finishStartup();

  CHECK(logging::defaultLevel() == logging::Level::Info);
  core.apply();
  CHECK(logging::defaultLevel() == logging::Level::Debug);
  CHECK(core.workerCount() == 2);
  CHECK(registry.info("jobs.workers")->source == Layer::Override);
  CHECK(registry.info("log.level")->source == Layer::User);
  CHECK(registry.undefinedNames(Layer::Base).empty());
  CHECK(registry.undefinedNames(Layer::Override).empty());
}

TEST_CASE("the_worker_count_is_the_cvar_or_the_recommended_one_for_zero_and_stays_in_range") {
  Registry registry;
  CoreCvars core(registry);
  CHECK(core.workerCount() == jobs::JobSystem::recommendedWorkerCount());
  CHECK(registry.set("jobs.workers", "3").has_value());
  CHECK(core.workerCount() == 3);
  CHECK(registry.set("jobs.workers", "256").has_value());
  CHECK(core.workerCount() == 256);
  CHECK(contains(registry.set("jobs.workers", "257").error(), "outside the range 0 to 256"));
  CHECK(contains(registry.set("jobs.workers", "-1").error(), "does not fit"));
  CHECK(core.workerCount() == 256);
  CHECK(registry.set("jobs.workers", "0").has_value());
  CHECK(core.workerCount() == jobs::JobSystem::recommendedWorkerCount());
}

TEST_CASE("the_mod_limits_follow_the_cvars_when_a_mod_is_mounted_and_each_has_a_floor_and_a_ceiling") {
  Registry registry;
  CoreCvars core(registry);
  registry.finishStartup();

  CHECK(registry.set("vfs.mod_max_file_size", "1048576").has_value());
  CHECK(registry.set("vfs.mod_max_entries", "500").has_value());
  CHECK(registry.set("vfs.mod_max_depth", "8").has_value());
  vfs::Limits const limits = core.modLimits();
  CHECK(limits.maxFileSize == 1048576);
  CHECK(limits.maxEntries == 500);
  CHECK(limits.maxDepth == 8);

  CHECK(!registry.set("vfs.mod_max_file_size", "0").has_value());
  CHECK(!registry.set("vfs.mod_max_file_size", "1125899906842625").has_value());
  CHECK(!registry.set("vfs.mod_max_entries", "0").has_value());
  CHECK(!registry.set("vfs.mod_max_entries", "1000000001").has_value());
  CHECK(!registry.set("vfs.mod_max_depth", "0").has_value());
  CHECK(!registry.set("vfs.mod_max_depth", "256").has_value());
  CHECK(core.modLimits() == limits);
  CHECK(registry.set("vfs.mod_max_depth", "255").has_value());
  CHECK(core.modLimits().maxDepth == 255);
  CHECK(registry.set("vfs.mod_max_file_size", "1125899906842624").has_value());
  CHECK(core.modLimits().maxFileSize == 1125899906842624ull);
}

TEST_CASE("the_assets_mod_memory_limit_is_a_gigabyte_by_default_and_has_a_floor_and_a_ceiling") {
  Registry registry;
  CoreCvars core(registry);
  registry.finishStartup();

  CHECK(registry.names("assets.") == std::vector<std::string>{"assets.install_budget_us", "assets.mod_memory_limit"});
  CHECK(core.assetsModMemoryLimit.get() == (std::uint64_t{1} << 30));
  CHECK_FALSE(registry.info("assets.mod_memory_limit")->meta.restart); // read when a layer's first asset is imported
  CHECK(!registry.info("assets.mod_memory_limit")->meta.help.empty());

  CHECK(!registry.set("assets.mod_memory_limit", "1048575").has_value());
  CHECK(!registry.set("assets.mod_memory_limit", "1125899906842625").has_value());
  CHECK(core.assetsModMemoryLimit.get() == (std::uint64_t{1} << 30));
  CHECK(registry.set("assets.mod_memory_limit", "1048576").has_value());
  CHECK(core.assetsModMemoryLimit.get() == 1048576);
  CHECK(registry.set("assets.mod_memory_limit", "1125899906842624").has_value());
  CHECK(core.assetsModMemoryLimit.get() == 1125899906842624ull);
}

TEST_CASE("the_install_budget_is_unlimited_by_default_and_a_number_of_microseconds_up_to_ten_seconds") {
  Registry registry;
  CoreCvars core(registry);
  registry.finishStartup();

  CHECK(core.assetsInstallBudgetUs.get() == 0);
  CHECK(core.assetInstallBudget().isUnlimited());
  CHECK_FALSE(registry.info("assets.install_budget_us")->meta.restart); // read by every frame's update
  CHECK(!registry.info("assets.install_budget_us")->meta.help.empty());

  CHECK(registry.set("assets.install_budget_us", "2500").has_value());
  CHECK(core.assetsInstallBudgetUs.get() == 2500);
  CHECK_FALSE(core.assetInstallBudget().isUnlimited());
  CHECK(core.assetInstallBudget().remainingNanoseconds() <= 2'500'000);

  CHECK(registry.set("assets.install_budget_us", "10000000").has_value());
  jobs::Budget const ten = core.assetInstallBudget();
  CHECK_FALSE(ten.exhausted()); // ten seconds from now
  CHECK(ten.remainingNanoseconds() > 1'000'000'000);

  CHECK(!registry.set("assets.install_budget_us", "10000001").has_value());
  CHECK(!registry.set("assets.install_budget_us", "-1").has_value());
  CHECK(core.assetsInstallBudgetUs.get() == 10000000);
  CHECK(registry.set("assets.install_budget_us", "0").has_value());
  CHECK(core.assetInstallBudget().isUnlimited());
}

TEST_CASE("the_cvars_that_are_read_at_start_up_wait_for_the_next_run_once_it_is_over") {
  Registry registry;
  CoreCvars core(registry);
  CHECK(registry.set("log.keep_files", "20").has_value());
  CHECK(core.logKeepFiles.get() == 20);
  registry.finishStartup();
  CHECK(registry.set("log.keep_files", "30").has_value());
  CHECK(registry.set("crash.keep_reports", "99").has_value());
  CHECK(registry.set("jobs.workers", "5").has_value());
  CHECK(core.logKeepFiles.get() == 20);
  CHECK(core.crashKeepReports.get() == crash::Options{}.keepReports);
  CHECK(core.jobsWorkers.get() == 0);
  CHECK(registry.info("log.keep_files")->pendingRestart);
  CHECK(contains(registry.dumpLayer(Layer::User), "\"log.keep_files\": 30"));
  CHECK(contains(registry.dumpLayer(Layer::User), "\"jobs.workers\": 5"));
}

TEST_CASE("the_counts_of_files_and_reports_to_keep_have_a_floor_and_a_ceiling") {
  Registry registry;
  CoreCvars core(registry);
  for (std::string name : {"log.keep_files", "crash.keep_reports"}) {
    CHECK_MESSAGE(registry.set(name, "1").has_value(), name);
    CHECK_MESSAGE(registry.set(name, "1000").has_value(), name);
    CHECK_MESSAGE(contains(registry.set(name, "0").error(), "outside the range 1 to 1000"), name);
    CHECK_MESSAGE(contains(registry.set(name, "1001").error(), "outside the range 1 to 1000"), name);
  }
  CHECK(core.logKeepFiles.get() == 1000);
  CHECK(core.crashKeepReports.get() == 1000);
  CHECK(registry.set("vfs.mod_max_entries", "1000000000").has_value());
  CHECK(core.modLimits().maxEntries == 1'000'000'000u);
}

TEST_CASE("only_a_change_of_log_level_moves_the_default_level_and_a_change_of_anything_else_leaves_it") {
  LevelGuard guard;
  logging::setDefaultLevel(logging::Level::Info);
  events::EventBus bus;
  Registry registry(&bus);
  CoreCvars core(registry);
  CHECK(registry.set("log.level", "debug").has_value());
  bus.dispatch();
  CHECK(logging::defaultLevel() == logging::Level::Debug);

  // Someone else moves the level; a change of another cvar must not undo it.
  logging::setDefaultLevel(logging::Level::Error);
  CHECK(registry.set("log.keep_files", "3").has_value());
  CHECK(registry.set("jobs.workers", "2").has_value());
  CHECK(registry.set("vfs.mod_max_depth", "9").has_value());
  bus.dispatch();
  CHECK(logging::defaultLevel() == logging::Level::Error);
}

TEST_CASE("help_for_a_core_cvar_gives_its_range_in_full") {
  Registry registry;
  CoreCvars core(registry);
  Console console(registry);
  CommandResult const entries = console.execute("help vfs.mod_max_entries");
  CHECK(entries.ok);
  CHECK(contains(entries.text, "from 1 to 1000000000"));
  registry.define<std::int32_t>("test.floor", 100000, Meta("").withRange(100000, 200000));
  CHECK(contains(console.execute("help test.floor").text, "from 100000 to 200000"));
  CommandResult const size = console.execute("help vfs.mod_max_file_size");
  CHECK(contains(size.text, "in bytes, from 1 to 1125899906842624"));
  CHECK(contains(console.execute("set vfs.mod_max_entries 2000000000").text,
                 "2000000000 is outside the range 1 to 1000000000"));
}

TEST_CASE("the_profiler_follows_its_cvar_when_the_bus_dispatches_and_a_change_of_another_cvar_leaves_it_alone") {
  LevelGuard guard;
  support::ProfilerSession::reset();
  events::EventBus bus;
  Registry registry(&bus);
  CoreCvars core(registry);

  CHECK(registry.set("profiler.enabled", "true").has_value());
  CHECK_FALSE(profiler::enabled());
  bus.dispatch();
  CHECK(profiler::enabled());

  // Someone else switches it off; a change of another cvar must not switch it on again, nor the profiler's change move
  // the log level that someone else set.
  profiler::setEnabled(false);
  logging::setDefaultLevel(logging::Level::Error);
  CHECK(registry.set("log.keep_files", "3").has_value());
  CHECK(registry.set("jobs.workers", "2").has_value());
  bus.dispatch();
  CHECK_FALSE(profiler::enabled());

  CHECK(registry.set("profiler.enabled", "false").has_value());
  bus.dispatch();
  CHECK_FALSE(profiler::enabled());
  CHECK(logging::defaultLevel() == logging::Level::Error);
  CHECK(registry.set("profiler.enabled", "1").has_value());
  bus.dispatch();
  CHECK(profiler::enabled());
  CHECK(logging::defaultLevel() == logging::Level::Error);
  support::ProfilerSession::reset();
}

TEST_CASE("apply_sets_the_profiler_from_its_cvar_without_a_bus") {
  support::ProfilerSession::reset();
  Registry registry;
  CoreCvars core(registry);
  CHECK(registry.set("profiler.enabled", "true").has_value());
  CHECK_FALSE(profiler::enabled());
  core.apply();
  CHECK(profiler::enabled());
  CHECK(registry.reset("profiler.enabled").has_value());
  core.apply();
  CHECK_FALSE(profiler::enabled());
  support::ProfilerSession::reset();
}

TEST_CASE("the_profiler_capacity_has_a_floor_and_a_ceiling_and_waits_for_the_next_run") {
  Registry registry;
  CoreCvars core(registry);
  CHECK(contains(registry.set("profiler.capacity", "255").error(), "outside the range 256 to 16777216"));
  CHECK(contains(registry.set("profiler.capacity", "16777217").error(), "outside the range 256 to 16777216"));
  CHECK(registry.set("profiler.capacity", "256").has_value());
  CHECK(registry.set("profiler.capacity", "16777216").has_value());
  CHECK(registry.set("profiler.capacity", "1000").has_value());
  CHECK(core.profilerConfig().eventsPerThread == 1000); // the profiler rounds it up to 1024 itself

  registry.finishStartup();
  CHECK(registry.set("profiler.capacity", "2048").has_value());
  CHECK(core.profilerCapacity.get() == 1000);
  CHECK(registry.info("profiler.capacity")->pendingRestart);
}
