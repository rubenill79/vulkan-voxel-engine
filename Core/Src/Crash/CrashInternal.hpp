#pragma once

// What the crash handler's parts share: Crash.cpp (the report, the folder names, the settings) and one file per
// platform (how a crash is caught). Not part of the engine's interface.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "Crash/Crash.hpp"

namespace crash::detail {

/** The settings with their defaults filled in. Valid from `install` until `uninstall`. */
struct Config {
  std::string application;
  std::string buildId;
  std::filesystem::path directory;
  std::size_t keepReports = 10;
};

Config const &config() noexcept;

// ---- Per platform (CrashWindows.cpp, CrashPosix.cpp) ----------------------------------------------------------------

/** @brief Catch crashes. False if the system would not allow it. */
bool installPlatform();
void uninstallPlatform();
void prepareThreadPlatform();

/** @brief `ntdll.dll+0x1a2b3` for an address inside a loaded module; empty if there is none. */
std::string moduleOffset(std::uintptr_t address);

/** @brief The operating system and the processor count, as one line. */
std::string describeSystem();

// ---- Shared (Crash.cpp) ---------------------------------------------------------------------------------------------

/** How many frames a report names, and how many a walk of the stack looks at. */
constexpr std::size_t shownFrames = 64;
constexpr std::size_t maxFrames = 256;

std::string utcTimeText();
std::string describeBuild();

/** @brief A report with the fields every crash has: application, build id, time, build, system, the log's file. */
Report baseReport();

/**
 * @brief Name the frames of the stack (innermost first, as many as `shownFrames`) into `report.stack`.
 *
 * Only the first frame is an exact instruction address; the others are return addresses. With `cutMachinery`, the
 * frames at the start that belong to the crash handler, the assertion code or the C library (which have no source file)
 * are left out, so that the report starts at the code that called `abort` or `std::terminate`. `mayHaveMore` says that
 * the walk stopped at its limit.
 */
void fillStack(Report &report, std::span<std::uintptr_t const> frames, bool cutMachinery, bool mayHaveMore);

/**
 * @brief Finish a report and write it: the crash goes into the log, the last lines of the log into the report, and the
 * report into `folder/crash.txt` (through a temporary file, so that a report is whole or absent). Then older reports
 * are deleted and the cause goes to stderr.
 *
 * Works for a report that is already there too: the first, short report of a signal handler is replaced.
 */
void finishAndWrite(Report &report, std::filesystem::path const &folder);

/** @brief A new folder in the crash directory, named `<application>-<date>-<time>`; empty if none could be made. */
std::filesystem::path makeReportFolder();

} // namespace crash::detail
