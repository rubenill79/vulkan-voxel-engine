#include "Assert/Assert.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <format>

#if defined(ENGINE_HAS_STACKTRACE) && ENGINE_HAS_STACKTRACE
#include <stacktrace>
#endif

namespace assertion {

namespace {

std::atomic<Handler> installed{nullptr};

// A failure inside the handler (an assertion in code the handler calls) must not go round again.
thread_local int depth = 0;

char const *kindName(Kind kind) noexcept { return kind == Kind::Check ? "ENGINE_CHECK" : "ENGINE_ASSERT"; }

#if defined(ENGINE_HAS_STACKTRACE) && ENGINE_HAS_STACKTRACE

// The frames of the machinery itself are noise at the top of a report: the first frame that is the caller's is where
// the report should start. They are told by name (full debug info gives `assertion::stackTrace`) and by file (line tables
// alone, the `-g1` of a Release build, give `stackTrace` without its namespace, but still the file).
bool isMachinery(std::stacktrace_entry const &entry, std::string_view description) {
  if (description.starts_with("assertion::") || description.starts_with("logging::")) {
    return true;
  }
  std::string const file = entry.source_file();
  return file.ends_with("Assert/Assert.cpp") || file.ends_with("Logging/Log.cpp");
}

#endif

} // namespace

Handler setHandler(Handler handler) noexcept {
  Handler const previous = installed.exchange(handler);
  return previous != nullptr ? previous : &terminate;
}

Handler handler() noexcept {
  Handler const current = installed.load();
  return current != nullptr ? current : &terminate;
}

bool stackTraceAvailable() noexcept {
#if defined(ENGINE_HAS_STACKTRACE) && ENGINE_HAS_STACKTRACE
  return true;
#else
  return false;
#endif
}

std::string stackTrace() {
#if defined(ENGINE_HAS_STACKTRACE) && ENGINE_HAS_STACKTRACE
  std::string text;
  bool atTop = true;
  int number = 0;
  for (std::stacktrace_entry const &entry : std::stacktrace::current(0, 64)) {
    std::string const description = entry.description();
    if (atTop && isMachinery(entry, description)) {
      continue;
    }
    atTop = false;
    std::string const file = entry.source_file();
    if (file.empty()) {
      text += std::format("  {:>2}: {}\n", number, description);
    } else {
      text += std::format("  {:>2}: {} ({}:{})\n", number, description, file, entry.source_line());
    }
    ++number;
  }
  return text;
#else
  return "  (stack traces are not available in this build)\n";
#endif
}

std::string describe(Failure const &failure) {
  std::string text = std::format("{} failed: {}\n", kindName(failure.kind), failure.expression);
  if (!failure.message.empty()) {
    text += std::format("  {}\n", failure.message);
  }
  text += std::format("  at {}:{} in {}\nstack trace:\n", failure.location.file_name(), failure.location.line(),
                      failure.location.function_name());
  text += stackTrace();
  return text;
}

void terminate(Failure const &failure) {
  std::string const text = describe(failure);
  std::fputs(text.c_str(), stderr);
  std::fflush(stderr);
  std::abort();
}

void fail(Kind kind, std::string_view expression, std::string_view message, std::source_location location) {
  Failure const failure{kind, expression, message, location};
  if (depth > 0) {
    terminate(failure);
  }
  ++depth;
  handler()(failure);
  --depth;
}

} // namespace assertion
