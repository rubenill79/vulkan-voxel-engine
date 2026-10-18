#pragma once

#include <span>
#include <string>

#include "Cvar/Console.hpp"
#include "Memory/Tracker.hpp"

namespace app {

/** @brief How the command is written, for the console's `help`. */
inline constexpr char const *memoryUsage = "memory [status]";

/**
 * @brief The console command `memory`, the memory layer's face in the console: what the operating system says the process
 * holds (resident, peak, private), and a table of the tracked categories with their live bytes, peak, live blocks, limit
 * and budget, over-budget ones marked. The difference between the process's size and the sum of the categories is what
 * nothing tracks (small allocations, the program's image, the graphics driver's memory).
 * @param arguments What follows the command word: nothing, or `status`.
 */
cvar::CommandResult memoryCommand(std::span<std::string const> arguments, memory::Tracker const &tracker);

} // namespace app
