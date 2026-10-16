#include "Platform/Thread.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace platform {

#if defined(_WIN32)

namespace {

// SetThreadDescription is newer than the oldest systems the headers cover, so it is looked up when needed.
using SetDescription = HRESULT(WINAPI *)(HANDLE, PCWSTR);

SetDescription findSetThreadDescription() {
  for (wchar_t const *module : {L"kernelbase.dll", L"kernel32.dll"}) {
    if (HMODULE handle = GetModuleHandleW(module)) {
      if (FARPROC function = GetProcAddress(handle, "SetThreadDescription")) {
        return reinterpret_cast<SetDescription>(reinterpret_cast<void *>(function));
      }
    }
  }
  return nullptr;
}

} // namespace

static void applyThreadName(std::string_view name) {
  static SetDescription const setDescription = findSetThreadDescription();
  if (setDescription) {
    // Names are ASCII in practice; a wider character is passed through as it is rather than converted.
    std::wstring const wide(name.begin(), name.end());
    setDescription(GetCurrentThread(), wide.c_str());
  }
}

void lowerCurrentThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

#elif defined(__linux__)

static void applyThreadName(std::string_view name) {
  pthread_setname_np(pthread_self(), std::string(name.substr(0, 15)).c_str());
}

void lowerCurrentThreadPriority() {
  // On Linux a thread's nice value is its own (setpriority takes a thread id here).
  setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5);
}

#else

static void applyThreadName(std::string_view) {}

void lowerCurrentThreadPriority() {}

#endif

namespace {

// The thread's name as the engine knows it: a fixed buffer per thread, so that reading it takes no lock and no system
// call (the log asks for it on every line).
constexpr std::size_t nameCapacity = 31;
thread_local char rememberedName[nameCapacity + 1] = {};
thread_local std::size_t rememberedLength = 0;

} // namespace

std::string_view currentThreadName() noexcept { return {rememberedName, rememberedLength}; }

void setCurrentThreadName(std::string_view name) {
  rememberedLength = std::min(name.size(), nameCapacity);
  std::copy_n(name.data(), rememberedLength, rememberedName);
  rememberedName[rememberedLength] = '\0';
  applyThreadName(name);
}

} // namespace platform
