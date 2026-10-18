#include "Platform/ProcessMemory.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h, and the `K32` form of its function that kernel32 itself exports, so that nothing more is put on the link line.
#include <psapi.h>
#else
#include <unistd.h>

#include <charconv>
#include <fstream>
#include <sstream>
#include <string>
#endif

namespace platform {

#if defined(_WIN32)

std::optional<ProcessMemory> processMemory() {
  PROCESS_MEMORY_COUNTERS_EX counters{};
  counters.cb = sizeof(counters);
  if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof(counters))) {
    return std::nullopt;
  }
  ProcessMemory memory;
  memory.residentBytes = counters.WorkingSetSize;
  memory.peakResidentBytes = counters.PeakWorkingSetSize;
  memory.privateBytes = counters.PrivateUsage;
  return memory;
}

#else

namespace {

/** The value, in bytes, of a line like `VmHWM:     51200 kB` of /proc/self/status, or 0 if there is none. */
std::uint64_t kilobytesOf(std::string const &status, std::string const &key) {
  std::size_t const at = status.find(key);
  if (at == std::string::npos) {
    return 0;
  }
  std::uint64_t kilobytes = 0;
  char const *begin = status.data() + at + key.size();
  char const *const end = status.data() + status.size();
  while (begin != end && (*begin == ' ' || *begin == '\t')) {
    ++begin;
  }
  std::from_chars(begin, end, kilobytes);
  return kilobytes * 1024;
}

} // namespace

std::optional<ProcessMemory> processMemory() {
  // /proc/self/statm: size resident shared text lib data dt, all in pages.
  std::ifstream statm("/proc/self/statm");
  std::uint64_t size = 0;
  std::uint64_t resident = 0;
  std::uint64_t shared = 0;
  if (!(statm >> size >> resident >> shared)) {
    return std::nullopt;
  }
  std::uint64_t const page = static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
  ProcessMemory memory;
  memory.residentBytes = resident * page;
  memory.privateBytes = (resident > shared ? resident - shared : 0) * page;
  std::ifstream statusFile("/proc/self/status");
  std::ostringstream status;
  status << statusFile.rdbuf();
  memory.peakResidentBytes = kilobytesOf(status.str(), "VmHWM:");
  if (memory.peakResidentBytes < memory.residentBytes) {
    memory.peakResidentBytes = memory.residentBytes;
  }
  return memory;
}

#endif

} // namespace platform
