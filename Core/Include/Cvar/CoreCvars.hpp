#pragma once

#include <cstdint>

#include "Cvar/Cvar.hpp"
#include "Events/Subscription.hpp"
#include "Jobs/Budget.hpp"
#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"
#include "VFS/Types.hpp"

namespace serialization {

/** @brief The log levels by the lower case names `logging::levelName` and `ENGINE_LOG` use: `set log.level debug`. */
inline constexpr EnumDesc const &engineDescribeEnum(Tag<logging::Level>) noexcept {
  static constexpr EnumValue values[] = {
      {"trace", static_cast<std::int64_t>(logging::Level::Trace)},
      {"debug", static_cast<std::int64_t>(logging::Level::Debug)},
      {"info", static_cast<std::int64_t>(logging::Level::Info)},
      {"warning", static_cast<std::int64_t>(logging::Level::Warning)},
      {"error", static_cast<std::int64_t>(logging::Level::Error)},
      {"fatal", static_cast<std::int64_t>(logging::Level::Fatal)},
      {"off", static_cast<std::int64_t>(logging::Level::Off)},
  };
  static constexpr EnumDesc desc{"logging.Level", values};
  return desc;
}

} // namespace serialization

namespace cvar {

/**
 * @brief The cvars of the engine's own low-level pieces: the first ones, and the pattern for the rest.
 *
 * Made once, after the registry and before the files are loaded or just after (a value that came earlier is applied
 * when the cvar is defined, so the order does not matter), and kept for the life of the program.
 *
 * - `log.level`: the level of the log channels that have none of their own. Live: `apply` sets
 *   `logging::setDefaultLevel`. Its default is the level the log has when this is made, so `ENGINE_LOG` (read by
 *   `logging::initialize`) is the default, and the files and the command line come over it.
 * - `log.keep_files`: how many log files to keep (`logging::Options::keepFiles`). Restart.
 * - `crash.keep_reports`: how many crash reports to keep (`crash::Options::keepReports`). Restart.
 * - `jobs.workers`: worker threads of the job system; 0 is `JobSystem::recommendedWorkerCount()`. Restart:
 *   `workerCount()`.
 * - `vfs.mod_max_file_size`, `vfs.mod_max_entries`, `vfs.mod_max_depth`: what a mod's folder may hold
 *   (`vfs::Limits::untrusted()`, Docs/adr/001-modding-security.md). Read when a mod is mounted: `modLimits()`.
 * - `assets.mod_memory_limit`: how many bytes the assets of one mod's layer may hold at once, asked when the layer's
 *   first asset is imported (`assets::DatabaseConfig::memoryLimit`; the base game's layer has no limit). The default is a
 *   proposal, not a measurement.
 * - `assets.install_budget_us`: how long a frame's `AssetDatabase::update` may spend installing the imports that finished
 *   (`assetInstallBudget()`, Docs/adr/007-task-graph-and-budgets.md). Live. 0, the default, is no limit: the value a game
 *   wants depends on its frame, and is for the main loop of phase 2 to set.
 * - `profiler.enabled`: whether the profiler records zones (`profiler::setEnabled`). Live: `apply` sets it. Off by default.
 * - `profiler.capacity`: how many zones each thread's ring holds (`profiler::Config::eventsPerThread`). Restart:
 *   `profilerConfig()`.
 */
class CoreCvars {
public:
  /**
   * @brief Define them. When the registry has a bus, a change of `log.level` is applied at the next `dispatch()`;
   * without one, call `apply` yourself. The values are not applied yet: call `apply` once the files are loaded.
   */
  explicit CoreCvars(Registry &registry);
  /** @brief Not movable: the listener it keeps on the bus points at it. */
  CoreCvars(CoreCvars const &) = delete;
  CoreCvars &operator=(CoreCvars const &) = delete;

  /** @brief Push the live values to what they control: the default log level and whether the profiler records. */
  void apply() const;

  /** @brief The worker count to give the job system: `jobs.workers`, or the recommended one for 0. */
  unsigned workerCount() const;

  /** @brief A budget for this frame's `AssetDatabase::update`: `assets.install_budget_us` from now, or none for 0. */
  jobs::Budget assetInstallBudget() const;

  /** @brief The limits to mount a mod with. */
  vfs::Limits modLimits() const;

  /** @brief What to give `profiler::configure`: the ring size of `profiler.capacity`. */
  profiler::Config profilerConfig() const;

  Cvar<logging::Level> logLevel;
  Cvar<std::uint32_t> logKeepFiles;
  Cvar<std::uint32_t> crashKeepReports;
  Cvar<std::uint32_t> jobsWorkers;
  Cvar<std::uint64_t> vfsModMaxFileSize;
  Cvar<std::uint64_t> vfsModMaxEntries;
  Cvar<std::uint32_t> vfsModMaxDepth;
  Cvar<std::uint64_t> assetsModMemoryLimit;
  Cvar<std::uint32_t> assetsInstallBudgetUs;
  Cvar<bool> profilerEnabled;
  Cvar<std::uint32_t> profilerCapacity;

private:
  events::Subscription subscription_;
};

} // namespace cvar
