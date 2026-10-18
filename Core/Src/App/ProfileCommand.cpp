#include "App/ProfileCommand.hpp"

#include <charconv>
#include <format>
#include <string_view>
#include <system_error>

#include "Crash/Crash.hpp"
#include "Profiler/Profiler.hpp"
#include "Profiler/Summary.hpp"
#include "Profiler/Trace.hpp"

namespace app {

namespace {

constexpr std::size_t defaultRows = 20;
constexpr std::size_t maxRows = 1000;

cvar::CommandResult failure(std::string text) { return cvar::CommandResult{false, std::move(text)}; }

std::string nothingRecorded() {
  return profiler::enabled() ? "nothing has been recorded yet"
                             : "nothing has been recorded: turn the profiler on with `profiler.enabled true`";
}

/** `<directory>/profile-<date>-<time>.json`, or the same with `-2`, `-3`... when this second's file is there. */
std::filesystem::path defaultFile(std::filesystem::path const &directory) {
  std::string const stem = std::format("profile-{}", crash::utcStamp());
  std::error_code error;
  std::filesystem::path file = directory / (stem + ".json");
  for (int attempt = 2; attempt < 1000 && std::filesystem::exists(file, error); ++attempt) {
    file = directory / std::format("{}-{}.json", stem, attempt);
  }
  return file;
}

} // namespace

cvar::CommandResult profileCommand(std::span<std::string const> arguments, std::filesystem::path const &directory,
                                   std::string const &application) {
  std::string_view const verb = arguments.empty() ? std::string_view("status") : std::string_view(arguments[0]);
  std::size_t const extra = arguments.empty() ? 0 : arguments.size() - 1;

  if (verb == "status") {
    if (extra != 0) {
      return failure("profile status takes no arguments");
    }
    profiler::Stats const stats = profiler::stats();
    std::string text = std::format("profiler: {}, {} threads running and {} ended, {} zones held", stats.enabled ? "on" : "off",
                                   stats.liveThreads, stats.endedThreads, stats.zonesHeld);
    if (stats.zonesDropped > 0) {
      text += std::format(" ({} older ones lost)", stats.zonesDropped);
    }
    text += std::format(", {} frames; a new thread keeps {} zones", stats.frames, stats.eventsPerThread);
    if (!stats.enabled) {
      text += "; turn it on with `profiler.enabled true`";
    }
    return cvar::CommandResult{true, std::move(text)};
  }

  if (verb == "clear") {
    if (extra != 0) {
      return failure("profile clear takes no arguments");
    }
    profiler::clear();
    return cvar::CommandResult{true, "cleared"};
  }

  if (verb == "summary") {
    if (extra > 1) {
      return failure("profile summary takes at most one argument: the number of rows");
    }
    std::size_t rows = defaultRows;
    if (extra == 1) {
      std::string const &text = arguments[1];
      auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), rows);
      if (error != std::errc{} || end != text.data() + text.size() || rows == 0 || rows > maxRows) {
        return failure(std::format("'{}' is not a number of rows from 1 to {}", text, maxRows));
      }
    }
    profiler::Capture const capture = profiler::capture();
    if (capture.empty()) {
      return failure(nothingRecorded());
    }
    return cvar::CommandResult{true, profiler::formatSummary(profiler::summarize(capture), rows)};
  }

  if (verb == "dump") {
    if (extra > 1) {
      return failure("profile dump takes at most one argument: the file");
    }
    profiler::Capture const capture = profiler::capture();
    if (capture.empty()) {
      return failure(nothingRecorded());
    }
    std::filesystem::path const file = extra == 1 ? std::filesystem::path(arguments[1]) : defaultFile(directory);
    profiler::TraceOptions options;
    options.processName = application;
    std::expected<std::uintmax_t, std::string> const saved = profiler::saveChromeTrace(capture, file, options);
    if (!saved) {
      return failure(saved.error());
    }
    return cvar::CommandResult{true, std::format("wrote {} ({} zones, {} frames, {} KiB): open it at https://ui.perfetto.dev",
                                                 file.string(), capture.zoneCount(), capture.frames.size(),
                                                 (*saved + 1023) / 1024)};
  }

  return failure(std::format("unknown profile command '{}': {}", verb, profileUsage));
}

} // namespace app
