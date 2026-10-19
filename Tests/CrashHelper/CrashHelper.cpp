// A program that crashes on purpose, so that Tests/Crash/ can start it as a child process and look at the report it
// leaves. Not a test itself, and not part of CoreTests (Tests/CMakeLists.txt builds it as its own executable).
//
//   CrashHelper <scenario> <folder> [reports to keep]
//
// The log goes to <folder>/logs and the crash reports to <folder>/crashes. Every scenario that crashes does it in a
// function of its own that the compiler may not inline, because the test looks for that function's name in the report.

#include <atomic>
#include <climits>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "Assert/Assert.hpp"
#include "Crash/Crash.hpp"
#include "Logging/Log.hpp"
#include "Platform/Thread.hpp"

namespace {

logging::Channel const channel{"helper"};

volatile int zero = 0;
volatile int afterTheCall = 0;
volatile int recursionLimit = INT_MAX;

[[gnu::noinline]] void writeThroughNullPointer() {
  volatile int *pointer = nullptr;
  *pointer = 42;
}

[[gnu::noinline]] int divideByZero() { return 100 / zero; }

[[gnu::noinline]] void callAbort() { std::abort(); }

// Work after the check, or an optimized build on Linux makes the failure call a tail call (`fail` can return, so the
// macro is no `noreturn`, but nothing would follow it) and this function is not in the stack.
[[gnu::noinline]] void failACheck() {
  ENGINE_CHECK(2 + 2 == 5, "arithmetic has broken");
  afterTheCall = afterTheCall + 1;
}

[[gnu::noinline]] void throwAnException() { throw std::runtime_error("thrown out of a noexcept function"); }

[[gnu::noinline]] void throwFromNoexcept() noexcept { throwAnException(); }

[[gnu::noinline]] int recurseWithoutEnd(int depth) {
  volatile char padding[256];
  padding[0] = static_cast<char>(depth);
  if (depth >= recursionLimit) {
    return depth;
  }
  return recurseWithoutEnd(depth + 1) + padding[0];
}

// A sink that crashes when it is given a line that starts with `trigger`. Sinks run with the log's lock held, so a
// crash in one is a crash that leaves the log locked: the crash handler must not wait for it.
class CrashingSink final : public logging::Sink {
public:
  explicit CrashingSink(std::string_view trigger) : trigger(trigger) {}

  void write(logging::Record const &record) override {
    if (record.message.starts_with(trigger)) {
      crashInTheSink();
    }
  }

private:
  // Work after the call, or an optimized build makes it a tail call and the function is not in the stack.
  [[gnu::noinline]] static void crashInTheSink() {
    writeThroughNullPointer();
    afterTheCall = afterTheCall + 1;
  }

  std::string trigger;
};

// Several threads that crash at the same moment: only one report may come out of it.
void crashTogether(unsigned threadCount) {
  std::atomic<unsigned> arrived{0};
  std::vector<std::thread> threads;
  for (unsigned i = 0; i < threadCount; ++i) {
    threads.emplace_back([&arrived, threadCount, i] {
      platform::setCurrentThreadName(std::format("crasher-{}", i));
      crash::prepareCurrentThread();
      ++arrived;
      while (arrived.load() < threadCount) {
        std::this_thread::yield();
      }
      writeThroughNullPointer();
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
}

template <typename Body> void onAWorkerThread(Body body) {
  std::thread worker([body] {
    platform::setCurrentThreadName("crash-worker");
    crash::prepareCurrentThread();
    body();
  });
  worker.join();
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    return 64;
  }
  std::string_view const scenario = argv[1];
  std::filesystem::path const folder = argv[2];
  std::size_t const keep = argc > 3 ? static_cast<std::size_t>(std::stoul(argv[3])) : 10;

#ifdef _WIN32
  // If the crash handler fails, the system must not put up a dialog box that nobody will answer.
  SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
#endif

  logging::Options logOptions;
  logOptions.application = "crashhelper";
  logOptions.directory = folder / "logs";
  logging::initialize(logOptions);

  crash::Options crashOptions;
  crashOptions.application = "crashhelper";
  crashOptions.directory = folder / "crashes";
  crashOptions.buildId = "helper-test";
  crashOptions.keepReports = keep;
  if (!crash::install(crashOptions)) {
    return 65;
  }

  logging::info(channel, "about to run {}", scenario);
  if (scenario == "clean") {
    logging::shutdown();
    return 0;
  }
  if (scenario == "null-write") {
    writeThroughNullPointer();
  } else if (scenario == "divide") {
    return divideByZero();
  } else if (scenario == "abort") {
    callAbort();
  } else if (scenario == "check") {
    failACheck();
  } else if (scenario == "terminate") {
    throwFromNoexcept();
  } else if (scenario == "stack-overflow") {
    return recurseWithoutEnd(0);
  } else if (scenario == "worker-null-write") {
    onAWorkerThread(writeThroughNullPointer);
  } else if (scenario == "worker-abort") {
    onAWorkerThread(callAbort);
  } else if (scenario == "worker-stack-overflow") {
    onAWorkerThread([] { recurseWithoutEnd(0); });
  } else if (scenario == "crash-together") {
    crashTogether(4);
  } else if (scenario == "crash-in-the-report") {
    // The report's own writing to the log crashes: in the middle of reporting, with the dump already written.
    logging::addSink(std::make_shared<CrashingSink>("crash: "));
    writeThroughNullPointer();
  } else if (scenario == "crash-holding-the-log") {
    logging::addSink(std::make_shared<CrashingSink>("trigger"));
    logging::info(channel, "trigger the sink");
  } else if (scenario == "uninstalled") {
    crash::uninstall();
    writeThroughNullPointer();
  } else {
    return 66;
  }
  return 67; // the scenario was supposed to crash
}
