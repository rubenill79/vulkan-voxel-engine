// A tiny sampling profiler for a Windows process: every few milliseconds it suspends each thread for a moment, reads its instruction pointer and scans the top of its stack for
// return addresses into the process's modules, and writes one line per sample: tid|thread name|module+offset|module+offset...  (the first is where the thread was).
// usage: sampler <pid> <seconds> <interval ms> <out file>
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <thread>
#include <vector>

struct Module {
  uintptr_t base;
  size_t size;
  std::string name;
};

static std::vector<Module> modules(HANDLE process) {
  std::vector<Module> result;
  HMODULE handles[1024];
  DWORD needed = 0;
  if (!EnumProcessModulesEx(process, handles, sizeof(handles), &needed, LIST_MODULES_ALL)) {
    return result;
  }
  for (DWORD i = 0; i < needed / sizeof(HMODULE); ++i) {
    MODULEINFO info{};
    char name[MAX_PATH] = {};
    if (GetModuleInformation(process, handles[i], &info, sizeof(info)) && GetModuleBaseNameA(process, handles[i], name, sizeof(name))) {
      result.push_back({reinterpret_cast<uintptr_t>(info.lpBaseOfDll), info.SizeOfImage, name});
    }
  }
  return result;
}

static std::string where(std::vector<Module> const &list, uintptr_t address) {
  for (Module const &m : list) {
    if (address >= m.base && address < m.base + m.size) {
      char text[64];
      std::snprintf(text, sizeof(text), "+0x%llx", static_cast<unsigned long long>(address - m.base));
      return m.name + text;
    }
  }
  return "";
}

int main(int argc, char **argv) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: sampler <pid> <seconds> <interval ms> <out>\n");
    return 1;
  }
  DWORD const pid = static_cast<DWORD>(std::atoi(argv[1]));
  double const seconds = std::atof(argv[2]);
  int const interval = std::atoi(argv[3]);
  HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
  if (!process) {
    std::fprintf(stderr, "cannot open process\n");
    return 1;
  }
  FILE *out = std::fopen(argv[4], "w");
  using GetThreadDescriptionFn = HRESULT(WINAPI *)(HANDLE, PWSTR *);
  auto getDescription = reinterpret_cast<GetThreadDescriptionFn>(GetProcAddress(GetModuleHandleA("kernelbase.dll"), "GetThreadDescription"));

  struct ThreadInfo {
    HANDLE handle;
    std::string name;
  };
  std::map<DWORD, ThreadInfo> threads;
  std::vector<Module> list = modules(process);
  auto const start = std::chrono::steady_clock::now();
  auto lastRefresh = start - std::chrono::seconds(10);
  long samples = 0;
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < seconds) {
    auto const now = std::chrono::steady_clock::now();
    if (now - lastRefresh > std::chrono::milliseconds(500)) {
      lastRefresh = now;
      list = modules(process);
      HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      THREADENTRY32 entry{};
      entry.dwSize = sizeof(entry);
      if (snapshot != INVALID_HANDLE_VALUE && Thread32First(snapshot, &entry)) {
        do {
          if (entry.th32OwnerProcessID == pid && !threads.contains(entry.th32ThreadID)) {
            HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
            if (handle) {
              std::string name = "unnamed";
              PWSTR description = nullptr;
              if (getDescription && SUCCEEDED(getDescription(handle, &description)) && description && *description) {
                char narrow[128];
                WideCharToMultiByte(CP_UTF8, 0, description, -1, narrow, sizeof(narrow), nullptr, nullptr);
                name = narrow;
              }
              if (description) {
                LocalFree(description);
              }
              threads[entry.th32ThreadID] = {handle, name};
            }
          }
        } while (Thread32Next(snapshot, &entry));
      }
      if (snapshot != INVALID_HANDLE_VALUE) {
        CloseHandle(snapshot);
      }
    }
    for (auto &[tid, info] : threads) {
      if (SuspendThread(info.handle) == static_cast<DWORD>(-1)) {
        continue;
      }
      CONTEXT context{};
      context.ContextFlags = CONTEXT_CONTROL;
      bool ok = GetThreadContext(info.handle, &context);
      uintptr_t stack[512];
      SIZE_T got = 0;
      if (ok) {
        ReadProcessMemory(process, reinterpret_cast<void const *>(context.Rsp), stack, sizeof(stack), &got);
      }
      ResumeThread(info.handle);
      if (!ok) {
        continue;
      }
      std::string line = std::to_string(tid) + "|" + info.name + "|" + where(list, context.Rip);
      int kept = 0;
      for (SIZE_T i = 0; i < got / sizeof(uintptr_t) && kept < 40; ++i) {
        std::string const w = where(list, stack[i]);
        if (!w.empty()) {
          line += "|" + w;
          ++kept;
        }
      }
      std::fprintf(out, "%s\n", line.c_str());
      ++samples;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(interval));
  }
  std::fclose(out);
  std::printf("%ld samples\n", samples);
  return 0;
}
