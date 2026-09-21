#include "Engine/ThreadInfo.hpp"

#include <algorithm>
#include <cstdlib>
#include <thread>
#include <unordered_set>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#elif defined(__linux__)
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#endif

namespace {

// A thread as the system reports it, before ThreadMonitor turns its processor time into a percentage.
struct RawThread {
  uint64_t id;
  std::string name;
  uint64_t cpuNanoseconds;
};

#if defined(_WIN32)

uint64_t nanoseconds(FILETIME const &time) {
  return ((static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 100; // it counts 100 ns steps
}

uint64_t threadCpuNanoseconds(HANDLE thread) {
  FILETIME creation, exit, kernel, user;
  if (!GetThreadTimes(thread, &creation, &exit, &kernel, &user)) {
    return 0;
  }
  return nanoseconds(kernel) + nanoseconds(user);
}

// SetThreadDescription and GetThreadDescription are newer than the oldest systems the headers cover, so they are
// looked up when needed.
template <typename Function> Function systemFunction(char const *name) {
  for (wchar_t const *module : {L"kernelbase.dll", L"kernel32.dll"}) {
    if (HMODULE handle = GetModuleHandleW(module)) {
      if (FARPROC function = GetProcAddress(handle, name)) {
        return reinterpret_cast<Function>(reinterpret_cast<void *>(function));
      }
    }
  }
  return nullptr;
}

std::string threadDescription(HANDLE thread) {
  using GetDescription = HRESULT(WINAPI *)(HANDLE, PWSTR *);
  static GetDescription const getDescription = systemFunction<GetDescription>("GetThreadDescription");
  if (!getDescription) {
    return {};
  }
  PWSTR wide = nullptr;
  if (FAILED(getDescription(thread, &wide)) || !wide) {
    return {};
  }
  std::string narrow;
  int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (size > 1) {
    narrow.resize(static_cast<std::size_t>(size - 1));
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, narrow.data(), size, nullptr, nullptr);
  }
  LocalFree(wide);
  return narrow;
}

std::vector<RawThread> readThreads() {
  std::vector<RawThread> result;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return result;
  }
  DWORD process = GetCurrentProcessId();
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  if (Thread32First(snapshot, &entry)) {
    do {
      if (entry.th32OwnerProcessID != process) {
        continue;
      }
      HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
      if (!thread) {
        continue;
      }
      result.push_back({entry.th32ThreadID, threadDescription(thread), threadCpuNanoseconds(thread)});
      CloseHandle(thread);
    } while (Thread32Next(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return result;
}

uint64_t readProcessCpuNanoseconds() {
  FILETIME creation, exit, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) {
    return 0;
  }
  return nanoseconds(kernel) + nanoseconds(user);
}

#elif defined(__linux__)

std::string readFirstLine(std::filesystem::path const &path) {
  std::ifstream file(path);
  std::string line;
  std::getline(file, line);
  return line;
}

std::vector<RawThread> readThreads() {
  std::vector<RawThread> result;
  long ticksPerSecond = sysconf(_SC_CLK_TCK);
  std::error_code error;
  for (auto const &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
    std::string stat = readFirstLine(entry.path() / "stat");
    // The fields after the command name (in parentheses, which can itself hold spaces): the state, then others;
    // the user and system time, in clock ticks, are the 12th and 13th of them.
    std::size_t close = stat.rfind(')');
    if (close == std::string::npos || ticksPerSecond <= 0) {
      continue;
    }
    std::istringstream fields(stat.substr(close + 1));
    std::string field;
    uint64_t user = 0;
    uint64_t system = 0;
    for (int i = 1; i <= 13 && (fields >> field); ++i) {
      if (i == 12) {
        user = std::strtoull(field.c_str(), nullptr, 10);
      } else if (i == 13) {
        system = std::strtoull(field.c_str(), nullptr, 10);
      }
    }
    uint64_t id = std::strtoull(entry.path().filename().string().c_str(), nullptr, 10);
    result.push_back({id, readFirstLine(entry.path() / "comm"),
                      (user + system) * 1000000000ull / static_cast<uint64_t>(ticksPerSecond)});
  }
  return result;
}

uint64_t readProcessCpuNanoseconds() {
  timespec time{};
  if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &time) != 0) {
    return 0;
  }
  return static_cast<uint64_t>(time.tv_sec) * 1000000000ull + static_cast<uint64_t>(time.tv_nsec);
}

#else

std::vector<RawThread> readThreads() {
  return {};
}

uint64_t readProcessCpuNanoseconds() {
  return 0;
}

#endif

} // namespace

void setCurrentThreadName(std::string const &name) {
#if defined(_WIN32)
  using SetDescription = HRESULT(WINAPI *)(HANDLE, PCWSTR);
  static SetDescription const setDescription = systemFunction<SetDescription>("SetThreadDescription");
  if (setDescription) {
    setDescription(GetCurrentThread(), std::wstring(name.begin(), name.end()).c_str());
  }
#elif defined(__linux__)
  pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());
#else
  (void)name;
#endif
}

uint64_t currentThreadCpuNanoseconds() {
#if defined(_WIN32)
  return threadCpuNanoseconds(GetCurrentThread());
#elif defined(__linux__)
  timespec time{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) {
    return 0;
  }
  return static_cast<uint64_t>(time.tv_sec) * 1000000000ull + static_cast<uint64_t>(time.tv_nsec);
#else
  return 0;
#endif
}

bool isDebuggerAttached() {
#if defined(_WIN32)
  return IsDebuggerPresent() != FALSE;
#elif defined(__linux__)
  // A traced process has the tracer's process id in its status file; 0 means none.
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line)) {
    if (line.starts_with("TracerPid:")) {
      return std::strtoull(line.c_str() + 10, nullptr, 10) != 0;
    }
  }
  return false;
#else
  return false;
#endif
}

unsigned ThreadMonitor::getLogicalCores() {
  return std::max(1u, std::thread::hardware_concurrency());
}

ThreadMonitor::ThreadMonitor() : thread([this] { run(); }) {}

ThreadMonitor::~ThreadMonitor() {
  {
    std::lock_guard lock(mutex);
    stopping = true;
  }
  wake.notify_all();
  thread.join();
}

void ThreadMonitor::update() {
  std::lock_guard lock(mutex);
  if (sampleCount != seenSampleCount) {
    threads = sampledThreads;
    processCpuPercent = sampledProcessCpuPercent;
    seenSampleCount = sampleCount;
  }
}

void ThreadMonitor::run() {
  setCurrentThreadName("Thread monitor");
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
  std::unique_lock lock(mutex);
  while (!stopping) {
    wake.wait_for(lock, std::chrono::milliseconds(1000), [this] { return stopping; });
    if (stopping) {
      break;
    }
    if (!enabled) {
      sampled = false; // so that rates aren't worked out across the time it was off
      continue;
    }
    lock.unlock();
    sample();
    lock.lock();
  }
}

void ThreadMonitor::sample() {
  using Clock = std::chrono::steady_clock;
  auto now = Clock::now();
  double seconds = std::chrono::duration<double>(now - lastSampling).count();

  std::vector<RawThread> raw = readThreads();
  uint64_t processCpu = readProcessCpuNanoseconds();
  if (sampled && seconds > 0.0) {
    double wallNanoseconds = seconds * 1e9;
    float processPercent =
        static_cast<float>(100.0 * static_cast<double>(processCpu - previousProcessCpu) / wallNanoseconds);
    std::vector<ThreadSample> found;
    for (RawThread const &thread : raw) {
      auto before = previousCpu.find(thread.id);
      float percent = 0.0f;
      if (before != previousCpu.end() && thread.cpuNanoseconds >= before->second) {
        percent =
            static_cast<float>(100.0 * static_cast<double>(thread.cpuNanoseconds - before->second) / wallNanoseconds);
      }
      found.push_back({thread.id, thread.name, percent});
    }
    std::ranges::sort(found, [](ThreadSample const &a, ThreadSample const &b) { return a.cpuPercent > b.cpuPercent; });
    std::lock_guard lock(mutex);
    sampledThreads = std::move(found);
    sampledProcessCpuPercent = processPercent;
    ++sampleCount;
  }

  // Remember this sampling for the next one (threads that ended are forgotten).
  previousCpu.clear();
  for (RawThread const &thread : raw) {
    previousCpu[thread.id] = thread.cpuNanoseconds;
  }
  previousProcessCpu = processCpu;
  lastSampling = now;
  sampled = true;
}
