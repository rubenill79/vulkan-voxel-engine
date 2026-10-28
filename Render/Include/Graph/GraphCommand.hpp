#pragma once

#include <span>
#include <string>

#include "Cvar/Console.hpp"
#include "Graph/Graph.hpp"

namespace rhi::graph {

/** @brief How the command is written, for the console's `help`. */
inline constexpr char const *renderUsage = "render graph [text | dot]";

/**
 * @brief The console command `render`, the render graph's face in the console (ADR 011, section G): `render graph` (or `render graph text`)
 * lists the passes of the last compiled plan with the barriers before each and the transients with their lifetimes and aliasable bytes,
 * and `render graph dot` writes the same plan as Graphviz. The text is `formatText`'s and the dot is `formatDot`'s: what the tests and the
 * editor's panel read is what this prints.
 * @param arguments What follows the command word.
 * @param plan The plan to show, or null when no graph has been compiled yet (said, and not an error).
 */
cvar::CommandResult renderCommand(std::span<std::string const> arguments, Plan const *plan);

} // namespace rhi::graph
