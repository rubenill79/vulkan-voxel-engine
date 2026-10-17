#include "Cvar/CoreCvars.hpp"

#include <algorithm>
#include <limits>

#include "Crash/Crash.hpp"
#include "Jobs/JobSystem.hpp"

namespace cvar {

namespace {

constexpr double fiftyBits = 1125899906842624.0; // 2^50: far above any file, and an exact bound

} // namespace

CoreCvars::CoreCvars(Registry &registry) {
  logLevel = registry.define<logging::Level>("log.level", logging::defaultLevel(),
                                             Meta("The level of the log channels that have none of their own."));
  logKeepFiles = registry.define<std::uint32_t>(
      "log.keep_files", static_cast<std::uint32_t>(logging::Options{}.keepFiles),
      Meta("How many log files to keep, this run's included.").withRange(1, 1000).restartOnly());
  crashKeepReports = registry.define<std::uint32_t>(
      "crash.keep_reports", static_cast<std::uint32_t>(crash::Options{}.keepReports),
      Meta("How many crash reports to keep.").withRange(1, 1000).restartOnly());
  jobsWorkers = registry.define<std::uint32_t>(
      "jobs.workers", 0u,
      Meta("Worker threads of the job system; 0 is a number that fits this machine.").withRange(0, 256).restartOnly());

  vfs::Limits const untrusted = vfs::Limits::untrusted();
  vfsModMaxFileSize = registry.define<std::uint64_t>(
      "vfs.mod_max_file_size", untrusted.maxFileSize,
      Meta("The largest file a mod may have, read when a mod is mounted.").withUnit("bytes").withRange(1, fiftyBits));
  vfsModMaxEntries = registry.define<std::uint64_t>(
      "vfs.mod_max_entries", static_cast<std::uint64_t>(untrusted.maxEntries),
      Meta("The most files and folders a mod may have, read when a mod is mounted.").withRange(1, 1e9));
  vfsModMaxDepth = registry.define<std::uint32_t>(
      "vfs.mod_max_depth", static_cast<std::uint32_t>(untrusted.maxDepth),
      Meta("The deepest path a mod's file may have, read when a mod is mounted.").withRange(1, 255));

  if (registry.bus() != nullptr) {
    subscription_ = registry.bus()->subscribe<Changed>([this](Changed const &changed) {
      if (changed.name == "log.level") {
        apply();
      }
    });
  }
}

void CoreCvars::apply() const { logging::setDefaultLevel(logLevel.get()); }

unsigned CoreCvars::workerCount() const {
  std::uint32_t const workers = jobsWorkers.get();
  return workers == 0 ? jobs::JobSystem::recommendedWorkerCount() : workers;
}

vfs::Limits CoreCvars::modLimits() const {
  vfs::Limits limits;
  limits.maxFileSize = vfsModMaxFileSize.get();
  std::uint64_t const entries =
      std::min<std::uint64_t>(vfsModMaxEntries.get(), std::numeric_limits<std::size_t>::max());
  limits.maxEntries = static_cast<std::size_t>(entries);
  limits.maxDepth = vfsModMaxDepth.get();
  return limits;
}

} // namespace cvar
