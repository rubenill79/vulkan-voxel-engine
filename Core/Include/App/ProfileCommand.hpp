#pragma once

#include <filesystem>
#include <span>
#include <string>

#include "Cvar/Console.hpp"

namespace app {

/** @brief How the command is written, for the console's `help`. */
inline constexpr char const *profileUsage = "profile [status | summary [rows] | dump [file] | clear]";

/**
 * @brief The console command `profile`, the profiler's face in the console:
 * - `profile` or `profile status`: whether it records, how many threads, zones and frames it holds;
 * - `profile summary [rows]`: the frame times, each thread's share and the zones with the most time of their own
 *   (`rows` zones, 20 by default);
 * - `profile dump [file]`: write a Chrome trace of what is held, which https://ui.perfetto.dev opens. Without a name the
 *   file is `profile-<date>-<time>.json` in `directory`; with one, it is where the user said (relative to the program's
 *   folder), and the folders on the way are made;
 * - `profile clear`: forget what is held.
 *
 * Recording is switched on and off with the cvar `profiler.enabled`, not here. `summary` and `dump` refuse when nothing
 * has been recorded, and say how to start.
 * @param arguments What follows the command word.
 * @param directory Where a dump with no name of its own goes.
 * @param application The program's name, which the trace shows as the process.
 */
cvar::CommandResult profileCommand(std::span<std::string const> arguments, std::filesystem::path const &directory,
                                   std::string const &application);

} // namespace app
