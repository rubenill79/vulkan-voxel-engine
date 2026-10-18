#include "App/MemoryCommand.hpp"

#include <algorithm>
#include <format>
#include <string_view>

#include "Platform/ProcessMemory.hpp"

namespace app {

namespace {

cvar::CommandResult failure(std::string text) { return cvar::CommandResult{false, std::move(text)}; }

/** `std::format` cannot take a width at run time with this standard library, so the columns are padded by hand. */
std::string padLeft(std::string text, std::size_t width) {
  if (text.size() < width) {
    text.insert(0, width - text.size(), ' ');
  }
  return text;
}

std::string padRight(std::string text, std::size_t width) {
  if (text.size() < width) {
    text.append(width - text.size(), ' ');
  }
  return text;
}

std::string bytesOrDash(std::uint64_t bytes) { return bytes == 0 ? std::string("-") : memory::formatBytes(bytes); }

} // namespace

cvar::CommandResult memoryCommand(std::span<std::string const> arguments, memory::Tracker const &tracker) {
  if (arguments.size() > 1 || (arguments.size() == 1 && arguments[0] != "status")) {
    return failure(std::format("unknown memory command '{}': {}", arguments.empty() ? std::string() : arguments[0], memoryUsage));
  }

  std::string text;
  if (std::optional<platform::ProcessMemory> const process = platform::processMemory()) {
    text += std::format("process: {} resident (peak {}), {} private\n", memory::formatBytes(process->residentBytes),
                        memory::formatBytes(process->peakResidentBytes), memory::formatBytes(process->privateBytes));
  } else {
    text += "process: the system does not say\n";
  }

  std::vector<memory::CategoryStats> const categories = tracker.snapshot();
  if (categories.empty()) {
    text += "no tracked categories: nothing allocates through a memory category yet";
    return cvar::CommandResult{true, std::move(text)};
  }
  std::uint64_t live = 0;
  std::size_t nameWidth = 4;
  for (memory::CategoryStats const &stats : categories) {
    live += stats.liveBytes;
    nameWidth = std::max(nameWidth, stats.name.size());
  }
  text += categories.size() == 1 ? std::format("1 tracked category holds {}:\n", memory::formatBytes(live))
                                 : std::format("{} tracked categories hold {}:\n", categories.size(), memory::formatBytes(live));
  text += "  " + padRight("name", nameWidth) + padLeft("live", 12) + padLeft("peak", 12) + padLeft("blocks", 9) +
          padLeft("limit", 12) + padLeft("budget", 12) + "\n";
  for (std::size_t i = 0; i < categories.size(); ++i) {
    memory::CategoryStats const &stats = categories[i];
    text += "  " + padRight(stats.name, nameWidth) + padLeft(memory::formatBytes(stats.liveBytes), 12) +
            padLeft(memory::formatBytes(stats.peakBytes), 12) + padLeft(std::to_string(stats.liveBlocks), 9) +
            padLeft(bytesOrDash(stats.limit), 12) + padLeft(bytesOrDash(stats.budget), 12);
    if (stats.overBudget()) {
      text += "  over budget";
    }
    if (stats.refused != 0) {
      text += std::format("  {} refused", stats.refused);
    }
    if (i + 1 < categories.size()) {
      text += "\n";
    }
  }
  return cvar::CommandResult{true, std::move(text)};
}

} // namespace app
