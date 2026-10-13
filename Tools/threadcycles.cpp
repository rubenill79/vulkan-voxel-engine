// threadcycles <pid> <seconds>: for each thread of a process, the share of one core it used over the time, by GetThreadTimes (the clock-tick accounting the game's
// Threads window uses) and by QueryThreadCycleTime (exact cycles, turned into seconds by a calibration against this thread's own busy loop). Windows only. It is how
// "the main thread is at 100%" was told from a thread that is only counted so: the two agree (98.5% and 99.3% for the main thread, a few percent apart for threads that run in
// short bursts).
#ifndef _WIN32
#include <cstdio>
int main() {
  std::fprintf(stderr, "threadcycles: Windows only\n");
  return 1;
}
#else
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <profileapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

static double qpcSeconds() {
  static LARGE_INTEGER frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

static std::string description(HANDLE thread) {
  using Get = HRESULT(WINAPI *)(HANDLE, PWSTR *);
  static Get get = reinterpret_cast<Get>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription")));
  PWSTR wide = nullptr;
  if (!get || FAILED(get(thread, &wide)) || !wide) {
    return {};
  }
  char buffer[128] = {};
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, buffer, sizeof(buffer) - 1, nullptr, nullptr);
  LocalFree(wide);
  return buffer;
}

struct Reading {
  uint64_t timesNs = 0;
  uint64_t cycles = 0;
  std::string name;
  bool ok = false;
};

static std::map<DWORD, Reading> read(DWORD pid) {
  std::map<DWORD, Reading> result;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  if (Thread32First(snapshot, &entry)) {
    do {
      if (entry.th32OwnerProcessID != pid) {
        continue;
      }
      HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
      if (!thread) {
        continue;
      }
      FILETIME c, e, k, u;
      Reading r;
      if (GetThreadTimes(thread, &c, &e, &k, &u)) {
        auto ns = [](FILETIME f) { return ((static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 100; };
        r.timesNs = ns(k) + ns(u);
        ULONG64 cycles = 0;
        if (QueryThreadCycleTime(thread, &cycles)) {
          r.cycles = cycles;
          r.ok = true;
        }
        r.name = description(thread);
        result[entry.th32ThreadID] = r;
      }
      CloseHandle(thread);
    } while (Thread32Next(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return result;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    std::fprintf(stderr, "threadcycles <pid> <seconds>\n");
    return 1;
  }
  DWORD pid = static_cast<DWORD>(std::atoi(argv[1]));
  double seconds = std::atof(argv[2]);

  // Calibration: cycles per second of this thread while it spins.
  ULONG64 c0 = 0, c1 = 0;
  QueryThreadCycleTime(GetCurrentThread(), &c0);
  double t0 = qpcSeconds();
  while (qpcSeconds() - t0 < 0.3) {
  }
  QueryThreadCycleTime(GetCurrentThread(), &c1);
  double hz = static_cast<double>(c1 - c0) / (qpcSeconds() - t0);
  std::printf("calibration: %.0f MHz (cycle counter)\n", hz / 1e6);

  auto before = read(pid);
  double start = qpcSeconds();
  Sleep(static_cast<DWORD>(seconds * 1000));
  auto after = read(pid);
  double wall = qpcSeconds() - start;

  struct Row {
    DWORD id;
    std::string name;
    double times;
    double cycles;
  };
  std::vector<Row> rows;
  double totalTimes = 0, totalCycles = 0;
  for (auto const &[id, now] : after) {
    auto it = before.find(id);
    if (it == before.end()) {
      continue;
    }
    double times = 100.0 * static_cast<double>(now.timesNs - it->second.timesNs) / (wall * 1e9);
    double cycles = 100.0 * static_cast<double>(now.cycles - it->second.cycles) / hz / wall;
    totalTimes += times;
    totalCycles += cycles;
    rows.push_back({id, now.name, times, cycles});
  }
  std::sort(rows.begin(), rows.end(), [](Row const &a, Row const &b) { return a.cycles > b.cycles; });
  std::printf("wall %.2f s; %% of one core, by GetThreadTimes and by cycles\n", wall);
  std::printf("%-8s %-24s %10s %10s\n", "tid", "name", "times", "cycles");
  for (std::size_t i = 0; i < rows.size() && i < 16; ++i) {
    std::printf("%-8lu %-24s %9.1f%% %9.1f%%\n", rows[i].id, rows[i].name.c_str(), rows[i].times, rows[i].cycles);
  }
  std::printf("total                                 %9.1f%% %9.1f%%\n", totalTimes, totalCycles);
  return 0;
}
#endif
