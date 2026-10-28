#include "Graph/GraphCommand.hpp"

#include <format>

namespace rhi::graph {

namespace {

cvar::CommandResult failure(std::string text) { return cvar::CommandResult{false, std::move(text)}; }

} // namespace

cvar::CommandResult renderCommand(std::span<std::string const> arguments, Plan const *plan) {
  if (arguments.empty() || arguments[0] != "graph" || arguments.size() > 2) {
    return failure(std::format("unknown render command{}{}: {}", arguments.empty() ? "" : " '", arguments.empty() ? std::string() : arguments[0] + "'",
                               renderUsage));
  }
  bool dot = false;
  if (arguments.size() == 2) {
    if (arguments[1] == "dot") {
      dot = true;
    } else if (arguments[1] != "text") {
      return failure(std::format("unknown form '{}' of the render graph: {}", arguments[1], renderUsage));
    }
  }
  if (plan == nullptr) {
    return cvar::CommandResult{true, "no render graph has been compiled yet"};
  }
  std::string text = dot ? formatDot(*plan) : formatText(*plan);
  // The console adds its own line end.
  while (!text.empty() && text.back() == '\n') {
    text.pop_back();
  }
  return cvar::CommandResult{true, std::move(text)};
}

} // namespace rhi::graph
