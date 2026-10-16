#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

/**
 * @brief What happens when the program dies without being asked to: a report of what it was doing, and a small dump.
 *
 * `install` makes the process write a **crash report** before it goes. A report is a folder,
 * `<application>-<date>-<time>`, in the crash directory, and holds
 *
 * - `crash.txt`: the cause, the build, the thread, the stack of the thread that crashed, the last lines of the log;
 * - `crash.dmp` (Windows): a small minidump (the stacks and registers of every thread, the module list; no heap), which
 *   opens in a debugger (`lldb -c crash.dmp program.exe`, or Visual Studio). On Linux the operating system's core dump
 * is left to do that job.
 *
 * What counts as a crash: an exception nobody handled (an invalid access, a division by zero, an illegal instruction, a
 * stack overflow), `std::terminate` (an uncaught exception, a `noexcept` function that threw), and `abort`, which is
 * also what a failed `ENGINE_CHECK` ends in. Nothing is sent anywhere: the reports stay on this machine, and the newest
 * `keepReports` are kept.
 *
 * It is best effort: the program is in an unknown state, so the report is written by a separate thread made at
 * `install` (Windows; the crashed thread may have no stack left) or in a signal handler that first does only what a
 * signal handler may do (Linux), the most useful part comes first, and a hang while reporting ends the program after a
 * time limit rather than keeping it alive. Memory the crash itself corrupted can spoil a report.
 *
 * Threads that the engine does not start itself should call `prepareCurrentThread` once, so that a stack overflow on
 * them can be reported too (the job system's workers do).
 */
namespace crash {

struct Options {
  /** The program's name: the folders are `<application>-<date>-<time>`. */
  std::string application = "engine";
  /** Where the reports go. Empty: `platform::userStateDirectory(application) / "crashes"`. */
  std::filesystem::path directory;
  /** Free text for the report: a commit hash, a version. */
  std::string buildId;
  /** How many reports to keep, the new one included; the older ones are deleted. At least one is kept. */
  std::size_t keepReports = 10;
};

/**
 * @brief Start reporting crashes. Calling it again replaces the settings.
 * @return False if the operating system would not let it (the program runs on without a handler).
 */
bool install(Options const &options = {});

/** @brief Stop reporting, and put back what `install` found. */
void uninstall();

bool installed() noexcept;

/**
 * @brief Let a stack overflow of the calling thread be reported (Linux: an alternate signal stack; Windows: a reserve).
 */
void prepareCurrentThread();

// ---- Building blocks ------------------------------------------------------------------------------------------------
// Public so that the tests can check them without crashing, and for a reporter that comes later.

/** @brief Everything a `crash.txt` says. An empty text is left out. */
struct Report {
  std::string application;
  std::string cause;     ///< `access violation writing address 0x0000000000000000`
  std::string time;      ///< UTC
  std::string buildId;
  std::string build;     ///< `debug, 64-bit, Clang 22.1.8`
  std::string system;    ///< `Windows 10.0.26300, 16 logical processors`
  std::string thread;    ///< `crash-worker (id 1234)`
  std::string logFile;
  std::vector<std::string> stack;    ///< Innermost first, one frame per entry, already named.
  std::size_t omittedFrames = 0;     ///< Frames that were found but not kept (a stack overflow has thousands).
  bool stackCutOff = false;          ///< The walk stopped at its limit: there are more frames than were found.
  std::vector<std::string> logLines; ///< Oldest first.
  std::string note;                  ///< What went wrong while reporting, if anything.
};

/** @brief The text of `crash.txt`: several lines, ending in a line break. */
std::string formatReport(Report const &report);

/**
 * @brief Delete the oldest reports of this application so that at most `keep` are left.
 *
 * Only folders named `<application>-...` count; other folders and files stay. A directory that does not exist has no
 * reports.
 *
 * @return How many were deleted.
 */
std::size_t pruneReports(std::filesystem::path const &directory, std::string const &application, std::size_t keep);

/**
 * @brief A frame as a line: `function (file:line)` when the build has debug info, otherwise `module+0xoffset`.
 *
 * Works for an address in any thread (the crashed one included). The names are only as good as the build's debug info:
 * Debug and Release both carry it (`-g`; line tables alone name a function of internal linkage wrongly).
 *
 * @param isReturnAddress True for every frame but the innermost one of a crash: the address after a call belongs to
 * the caller, and the instruction before it is the one to look up.
 */
std::string symbolize(std::uintptr_t address, bool isReturnAddress);

/** @brief `20261016-123456`, the UTC time as it goes into a folder name. */
std::string utcStamp();

} // namespace crash
