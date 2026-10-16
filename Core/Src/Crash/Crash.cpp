#include "Crash/Crash.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <span>
#include <system_error>
#include <type_traits>

#if defined(ENGINE_HAS_STACKTRACE) && ENGINE_HAS_STACKTRACE
#include <stacktrace>
#endif

#include "Logging/Log.hpp"
#include "Platform/Directories.hpp"

#include "CrashInternal.hpp"

namespace crash {

namespace {

std::mutex installMutex;
bool isInstalled = false;
detail::Config configuration;

logging::Channel const channel{"crash"};

void addLines(std::string &text, std::string_view heading, std::vector<std::string> const &lines) {
  text += heading;
  for (std::string const &line : lines) {
    text += line;
    text += '\n';
  }
}

// The frames at the start of a crash stack that are the handler's own, the assertion code's, or the C library's (a
// frame the standard library could not give a source file for is shown as module+offset, which does not end in a
// parenthesis).
bool isMachinery(std::string const &frame) {
  return frame.find("/Src/Crash/") != std::string::npos || frame.find("/Src/Assert/") != std::string::npos ||
         frame.find("/Src/Logging/") != std::string::npos || !frame.ends_with(')');
}

} // namespace

// ---- Shared ---------------------------------------------------------------------------------------------------------

namespace detail {

Config const &config() noexcept { return configuration; }

std::string utcTimeText() {
  return std::format("{:%Y-%m-%d %H:%M:%S} UTC",
                     std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

std::string describeBuild() {
#ifdef NDEBUG
  char const *kind = "release";
#else
  char const *kind = "debug";
#endif
  return std::format("{}, {}-bit, {}", kind, sizeof(void *) * 8, __VERSION__);
}

Report baseReport() {
  Report report;
  report.application = configuration.application;
  report.buildId = configuration.buildId;
  report.time = utcTimeText();
  report.build = describeBuild();
  report.system = describeSystem();
  report.logFile = logging::currentFile().string();
  return report;
}

std::vector<std::string> recentLogLines(std::string &note) {
  std::optional<std::vector<logging::MemorySink::Entry>> const entries = logging::recent().tryEntries();
  if (!entries) {
    note += "The log was busy, so its last lines are not included. ";
    return {};
  }
  std::vector<std::string> lines;
  lines.reserve(entries->size());
  for (logging::MemorySink::Entry const &entry : *entries) {
    lines.push_back(logging::formatLine(
        {entry.level, entry.sequence, entry.seconds, entry.channel, entry.thread, entry.message}));
  }
  return lines;
}

void fillStack(Report &report, std::span<std::uintptr_t const> frames, bool cutMachinery, bool mayHaveMore) {
  std::size_t first = 0;
  std::string firstName;
  if (cutMachinery) {
    for (; first < frames.size(); ++first) {
      firstName = symbolize(frames[first], first > 0);
      if (!isMachinery(firstName)) {
        break;
      }
    }
    if (first == frames.size()) { // nothing but machinery (no debug info, say): show all of it
      first = 0;
      firstName.clear();
    }
  }
  std::size_t const end = std::min(frames.size(), first + shownFrames);
  report.stack.clear();
  for (std::size_t i = first; i < end; ++i) {
    report.stack.push_back(i == first && !firstName.empty() ? std::move(firstName) : symbolize(frames[i], i > 0));
  }
  report.omittedFrames = frames.size() - end;
  report.stackCutOff = mayHaveMore;
}

std::filesystem::path makeReportFolder() {
  std::string const stem = std::format("{}-{}", configuration.application, utcStamp());
  std::error_code error;
  std::filesystem::create_directories(configuration.directory, error);
  for (int attempt = 1; attempt < 100; ++attempt) {
    // Two digits, so that the folders still sort by name in the order they were made.
    std::filesystem::path const folder =
        configuration.directory / (attempt == 1 ? stem : std::format("{}-{:02}", stem, attempt));
    if (std::filesystem::create_directory(folder, error)) {
      return folder;
    }
  }
  return {};
}

void finishAndWrite(Report &report, std::filesystem::path const &folder) {
  // The crash goes into the log too, if the log can be had without waiting for a thread that may be holding it.
  if (logging::tryFlush(std::chrono::milliseconds(200))) {
    logging::write(channel, logging::Level::Fatal, std::format("crash: {}; report: {}", report.cause, folder.string()));
    logging::flush();
  } else {
    report.note += "The log was busy: the crash is not in it. ";
  }
  report.logLines = recentLogLines(report.note);

  std::string const text = formatReport(report);
  if (!folder.empty()) {
    std::filesystem::path const temporary = folder / "crash.txt.tmp";
    {
      std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
      file.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
    std::error_code error;
    std::filesystem::rename(temporary, folder / "crash.txt", error);
  }
  std::fprintf(stderr, "\ncrash: %s\nreport: %s\n", report.cause.c_str(), folder.string().c_str());
  std::fflush(stderr);
  pruneReports(configuration.directory, configuration.application, configuration.keepReports);
}

} // namespace detail

// ---- The report -----------------------------------------------------------------------------------------------------

std::string utcStamp() {
  return std::format("{:%Y%m%d-%H%M%S}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

std::string formatReport(Report const &report) {
  std::string text = std::format("Crash report: {}\n", report.application.empty() ? "(unnamed)" : report.application);
  text += std::string(text.size() - 1, '=') + "\n";
  auto field = [&text](char const *name, std::string const &value) {
    if (!value.empty()) {
      text += std::format("{:<10} {}\n", name, value);
    }
  };
  field("cause:", report.cause);
  field("time:", report.time);
  field("build id:", report.buildId);
  field("build:", report.build);
  field("system:", report.system);
  field("thread:", report.thread);
  field("log file:", report.logFile);
  if (!report.note.empty()) {
    text += "\nnote: " + report.note + "\n";
  }

  text += "\nstack of the thread that crashed (innermost first):\n";
  if (report.stack.empty()) {
    text += "  (not available)\n";
  }
  for (std::size_t i = 0; i < report.stack.size(); ++i) {
    text += std::format("  {:>2}: {}\n", i, report.stack[i]);
  }
  if (report.omittedFrames > 0 || report.stackCutOff) {
    text += std::format("  ... and {}{} more frames\n", report.stackCutOff ? "at least " : "", report.omittedFrames);
  }

  if (!report.logLines.empty()) {
    addLines(text, std::format("\nthe last {} lines of the log (oldest first):\n", report.logLines.size()),
             report.logLines);
  }
  return text;
}

std::size_t pruneReports(std::filesystem::path const &directory, std::string const &application, std::size_t keep) {
  std::string const prefix = application + "-";
  std::vector<std::filesystem::path> reports;
  std::error_code error;
  for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    std::error_code kindError;
    if (it->is_directory(kindError) && it->path().filename().string().starts_with(prefix)) {
      reports.push_back(it->path());
    }
  }
  std::ranges::sort(reports);
  std::size_t deleted = 0;
  for (std::size_t i = 0; i + keep < reports.size(); ++i) {
    std::error_code removeError;
    std::filesystem::remove_all(reports[i], removeError);
    if (!removeError) {
      ++deleted;
    }
  }
  return deleted;
}

std::string symbolize(std::uintptr_t address, bool isReturnAddress) {
#if defined(ENGINE_HAS_STACKTRACE) && ENGINE_HAS_STACKTRACE
  // std::stacktrace_entry is one address, and the standard library names it with the debug info of the running program
  // whichever thread asks. There is no constructor from an address, but the type is that address and nothing else
  // (checked here, so that a standard library that changes it stops the build rather than the report).
  static_assert(sizeof(std::stacktrace_entry) == sizeof(std::uintptr_t));
  static_assert(std::is_trivially_copyable_v<std::stacktrace_entry>);
  std::uintptr_t const lookup = isReturnAddress && address > 0 ? address - 1 : address;
  std::stacktrace_entry const entry = std::bit_cast<std::stacktrace_entry>(lookup);
  std::string const file = entry.source_file();
  if (!file.empty()) {
    return std::format("{} ({}:{})", entry.description(), file, entry.source_line());
  }
#else
  static_cast<void>(isReturnAddress);
#endif
  // Without a source file the name the library finds is not to be trusted (it names an address in a system library
  // after some symbol of the program), so a frame without a file is its module and offset, which a tool can resolve
  // later.
  std::string const module = detail::moduleOffset(address);
  return module.empty() ? std::format("{:#x}", address) : module;
}

// ---- Installing -----------------------------------------------------------------------------------------------------

bool install(Options const &options) {
  std::lock_guard lock(installMutex);
  if (isInstalled) {
    detail::uninstallPlatform();
    isInstalled = false;
  }
  configuration.application = options.application.empty() ? "engine" : options.application;
  configuration.buildId = options.buildId;
  configuration.keepReports = std::max<std::size_t>(options.keepReports, 1);
  configuration.directory = options.directory;
  if (configuration.directory.empty()) {
    configuration.directory = platform::userStateDirectory(configuration.application) / "crashes";
  }
  std::error_code error;
  std::filesystem::create_directories(configuration.directory, error);
  if (error) {
    logging::warning(channel, "cannot make the crash directory {}: {}", configuration.directory.string(),
                     error.message());
    return false;
  }
  if (!detail::installPlatform()) {
    logging::warning(channel, "the system would not let the crash handler be installed");
    return false;
  }
  isInstalled = true;
  logging::info(channel, "crash reports go to {}", configuration.directory.string());
  return true;
}

void uninstall() {
  std::lock_guard lock(installMutex);
  if (isInstalled) {
    detail::uninstallPlatform();
    isInstalled = false;
  }
}

bool installed() noexcept {
  std::lock_guard lock(installMutex);
  return isInstalled;
}

void prepareCurrentThread() { detail::prepareThreadPlatform(); }

} // namespace crash
