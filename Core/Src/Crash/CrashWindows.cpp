#include "CrashInternal.hpp"

#if defined(_WIN32)

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <span>
#include <string>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dbghelp.h>

#include "Logging/Log.hpp"
#include "Platform/Thread.hpp"

// How a crash is caught here. The thread that crashed does almost nothing: it claims the crash, hands the details to a
// thread made at `install`, and waits. That thread has a whole stack, so it can report a stack overflow, and it writes
// the dump first (the part that matters if the rest goes wrong), then the text. If it has not finished in `watchdog`,
// the crashed thread ends the process anyway.
namespace crash::detail {

namespace {

enum class Kind { Exception, Abort, Terminate };

constexpr DWORD watchdog = 30'000; // milliseconds
constexpr DWORD abortExitCode = 3;  // what `abort` gives, as it does without us
constexpr DWORD syntheticAbort = 0xE0000A01;
constexpr DWORD syntheticTerminate = 0xE0000A02;

using MiniDumpWriter = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                      PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

// What the crashed thread hands over. Static, so that it allocates nothing.
struct Request {
  Kind kind = Kind::Exception;
  EXCEPTION_POINTERS *pointers = nullptr;
  DWORD threadId = 0;
  char threadName[32] = {};
  char text[512] = {}; // what() of the exception that `std::terminate` was called for
};

Request request;
alignas(16) CONTEXT syntheticContext;
EXCEPTION_RECORD syntheticRecord;
EXCEPTION_POINTERS syntheticPointers;

std::atomic<bool> crashing{false};
HANDLE requestEvent = nullptr;
HANDLE doneEvent = nullptr;
HANDLE stopEvent = nullptr;
HANDLE crashThread = nullptr;
DWORD crashThreadId = 0;
MiniDumpWriter miniDumpWriter = nullptr;

LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
void (*previousAbortHandler)(int) = nullptr;
std::terminate_handler previousTerminate = nullptr;
unsigned previousAbortBehavior = 0;

// ---- The crashed thread ---------------------------------------------------------------------------------------------

// Only one crash is reported. A thread that crashes while another is being reported waits for the process to end; one
// that crashes inside the reporting thread has nothing left to try and ends the process.
void claimOrDie(DWORD exitCode) {
  if (!crashing.exchange(true)) {
    return;
  }
  if (GetCurrentThreadId() == crashThreadId) {
    TerminateProcess(GetCurrentProcess(), exitCode);
  }
  for (;;) {
    Sleep(INFINITE);
  }
}

[[noreturn]] void handOffAndExit(Kind kind, EXCEPTION_POINTERS *pointers, DWORD exitCode) {
  request.kind = kind;
  request.pointers = pointers;
  request.threadId = GetCurrentThreadId();
  std::string_view const name = platform::currentThreadName();
  std::memcpy(request.threadName, name.data(), std::min(name.size(), sizeof(request.threadName) - 1));
  SetEvent(requestEvent);
  WaitForSingleObject(doneEvent, watchdog);
  TerminateProcess(GetCurrentProcess(), exitCode);
  for (;;) {
    Sleep(INFINITE);
  }
}

LONG WINAPI onUnhandledException(EXCEPTION_POINTERS *info) {
  DWORD const code = info->ExceptionRecord->ExceptionCode;
  claimOrDie(code);
  handOffAndExit(Kind::Exception, info, code);
}

// For the crashes that are not an exception: the state of this thread is made into one, so that the dump and the stack
// have a place to start from. (The context is captured here and not in a helper, whose frame would be gone by the time
// the stack is walked.)
[[noreturn]] void handOffSynthetic(Kind kind, bool claim) {
  if (claim) {
    claimOrDie(abortExitCode);
  }
  RtlCaptureContext(&syntheticContext);
  std::memset(&syntheticRecord, 0, sizeof(syntheticRecord));
  syntheticRecord.ExceptionCode = kind == Kind::Abort ? syntheticAbort : syntheticTerminate;
  syntheticRecord.ExceptionAddress = reinterpret_cast<PVOID>(syntheticContext.Rip);
  syntheticPointers.ExceptionRecord = &syntheticRecord;
  syntheticPointers.ContextRecord = &syntheticContext;
  handOffAndExit(kind, &syntheticPointers, abortExitCode);
}

void onAbort(int) { handOffSynthetic(Kind::Abort, true); }

void onTerminate() {
  claimOrDie(abortExitCode);
  try {
    if (std::exception_ptr const current = std::current_exception()) {
      std::rethrow_exception(current);
    }
    std::strncpy(request.text, "no exception is being handled", sizeof(request.text) - 1);
  } catch (std::exception const &error) {
    std::strncpy(request.text, error.what(), sizeof(request.text) - 1);
  } catch (...) {
    std::strncpy(request.text, "an exception of a type that is not std::exception", sizeof(request.text) - 1);
  }
  handOffSynthetic(Kind::Terminate, false);
}

// ---- The reporting thread -------------------------------------------------------------------------------------------

std::string describeException(EXCEPTION_RECORD const &record) {
  auto const address = [&record](DWORD index) -> ULONG_PTR {
    return index < record.NumberParameters ? record.ExceptionInformation[index] : 0;
  };
  switch (record.ExceptionCode) {
  case EXCEPTION_ACCESS_VIOLATION: {
    char const *what = address(0) == 0 ? "reading" : address(0) == 1 ? "writing" : "executing";
    return std::format("access violation {} address {:#018x}", what, static_cast<std::uint64_t>(address(1)));
  }
  case EXCEPTION_IN_PAGE_ERROR:
    return std::format("page error at address {:#018x}", static_cast<std::uint64_t>(address(1)));
  case EXCEPTION_STACK_OVERFLOW:
    return "stack overflow";
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
    return "integer division by zero";
  case EXCEPTION_INT_OVERFLOW:
    return "integer overflow";
  case EXCEPTION_FLT_DIVIDE_BY_ZERO:
    return "floating point division by zero";
  case EXCEPTION_FLT_INVALID_OPERATION:
    return "invalid floating point operation";
  case EXCEPTION_ILLEGAL_INSTRUCTION:
    return "illegal instruction";
  case EXCEPTION_PRIV_INSTRUCTION:
    return "privileged instruction";
  case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    return "array bounds exceeded";
  case EXCEPTION_DATATYPE_MISALIGNMENT:
    return "misaligned access";
  case EXCEPTION_BREAKPOINT:
    return "breakpoint";
  default:
    return std::format("exception {:#010x}", static_cast<std::uint32_t>(record.ExceptionCode));
  }
}

std::string describeCause() {
  switch (request.kind) {
  case Kind::Abort:
    return "abort() was called (a failed ENGINE_CHECK ends here: see the last Fatal line of the log)";
  case Kind::Terminate:
    return std::format("std::terminate was called: {}", request.text);
  case Kind::Exception:
    break;
  }
  return describeException(*request.pointers->ExceptionRecord);
}

// The stack of the crashed thread from its context, by hand: the standard library can only walk the stack of the thread
// that asks, and this is not that thread. The unwind tables of 64-bit Windows say how to get from each frame to the
// next.
std::size_t unwind(CONTEXT context, std::uintptr_t *frames, std::size_t capacity) {
#if defined(_M_X64) || defined(__x86_64__)
  std::size_t count = 0;
  while (count < capacity && context.Rip != 0) {
    DWORD64 const pc = context.Rip;
    DWORD64 const stackBefore = context.Rsp;
    frames[count++] = static_cast<std::uintptr_t>(pc);
    DWORD64 imageBase = 0;
    if (RUNTIME_FUNCTION *function = RtlLookupFunctionEntry(pc, &imageBase, nullptr)) {
      void *handlerData = nullptr;
      DWORD64 establisher = 0;
      RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, pc, function, &context, &handlerData, &establisher, nullptr);
    } else {
      // A function without unwind data is a leaf: its return address is on top of the stack.
      DWORD64 returnAddress = 0;
      SIZE_T read = 0;
      if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void const *>(context.Rsp), &returnAddress,
                             sizeof(returnAddress), &read) ||
          read != sizeof(returnAddress)) {
        break;
      }
      context.Rip = returnAddress;
      context.Rsp += sizeof(returnAddress);
    }
    if (context.Rsp <= stackBefore) {
      break; // no progress: a corrupt stack must not loop forever
    }
  }
  return count;
#else
  static_cast<void>(context);
  static_cast<void>(frames);
  static_cast<void>(capacity);
  return 0;
#endif
}

void writeDump(std::filesystem::path const &folder, std::string &note) {
  if (miniDumpWriter == nullptr) {
    note += "No dump: dbghelp.dll could not be loaded. ";
    return;
  }
  std::filesystem::path const path = folder / "crash.dmp";
  HANDLE const file =
      CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    note += "No dump: the file could not be made. ";
    return;
  }
  MINIDUMP_EXCEPTION_INFORMATION exception{};
  exception.ThreadId = request.threadId;
  exception.ExceptionPointers = request.pointers;
  exception.ClientPointers = FALSE;
  // Small on purpose: the stacks, registers and module list of every thread; no heap, no data of the program.
  if (!miniDumpWriter(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpWithThreadInfo, &exception, nullptr,
                      nullptr)) {
    note += std::format("The dump could not be written (error {}). ", GetLastError());
  }
  CloseHandle(file);
}

void writeCrash() {
  std::filesystem::path const folder = makeReportFolder();
  Report report = baseReport();
  if (folder.empty()) {
    report.note += "No folder could be made, so there is no dump and no report file. ";
  } else {
    writeDump(folder, report.note);
  }

  report.cause = describeCause();
  std::string_view const name = request.threadName;
  report.thread = std::format("{} (id {})", name.empty() ? "unnamed" : name, request.threadId);
  std::uintptr_t frames[maxFrames];
  std::size_t const count = unwind(*request.pointers->ContextRecord, frames, maxFrames);
  if (count == 0) {
    report.note += "The stack could not be walked on this processor. ";
  }
  fillStack(report, std::span<std::uintptr_t const>(frames, count), request.kind != Kind::Exception,
            count == maxFrames);
  finishAndWrite(report, folder);
}

DWORD WINAPI crashThreadMain(void *) {
  platform::setCurrentThreadName("crash-handler");
  HANDLE const events[2] = {requestEvent, stopEvent};
  if (WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0) {
    try {
      writeCrash();
    } catch (...) {
      // Nothing is left to report with.
    }
    SetEvent(doneEvent);
  }
  return 0;
}

} // namespace

// ---- Installing -----------------------------------------------------------------------------------------------------

bool installPlatform() {
  crashing = false;
  request = Request{};
  requestEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (requestEvent == nullptr || doneEvent == nullptr || stopEvent == nullptr) {
    return false;
  }
  if (HMODULE const dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    miniDumpWriter =
        reinterpret_cast<MiniDumpWriter>(reinterpret_cast<void *>(GetProcAddress(dbghelp, "MiniDumpWriteDump")));
  }
  // 2 MiB: the reporting thread parses debug info, which is not for a small stack.
  crashThread = CreateThread(nullptr, 2 * 1024 * 1024, crashThreadMain, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION,
                             &crashThreadId);
  if (crashThread == nullptr) {
    return false;
  }
  previousFilter = SetUnhandledExceptionFilter(onUnhandledException);
  previousAbortHandler = std::signal(SIGABRT, onAbort);
  previousTerminate = std::set_terminate(onTerminate);
  // No dialog box and no Windows Error Reporting for an abort: this report is the one.
  previousAbortBehavior = _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  prepareThreadPlatform();
  return true;
}

void uninstallPlatform() {
  SetUnhandledExceptionFilter(previousFilter);
  std::signal(SIGABRT,
              previousAbortHandler != SIG_ERR && previousAbortHandler != nullptr ? previousAbortHandler : SIG_DFL);
  std::set_terminate(previousTerminate);
  _set_abort_behavior(previousAbortBehavior, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  if (crashThread != nullptr) {
    SetEvent(stopEvent);
    WaitForSingleObject(crashThread, 10'000);
    CloseHandle(crashThread);
    crashThread = nullptr;
  }
  for (HANDLE *handle : {&requestEvent, &doneEvent, &stopEvent}) {
    if (*handle != nullptr) {
      CloseHandle(*handle);
      *handle = nullptr;
    }
  }
  crashThreadId = 0;
}

void prepareThreadPlatform() {
  // After a stack overflow the thread has to run the filter on what is left of its stack: ask the system to keep
  // enough.
  ULONG guarantee = 32 * 1024;
  SetThreadStackGuarantee(&guarantee);
}

std::string moduleOffset(std::uintptr_t address) {
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(address), &module) ||
      module == nullptr) {
    return {};
  }
  wchar_t path[MAX_PATH];
  DWORD const length = GetModuleFileNameW(module, path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return {};
  }
  std::filesystem::path const file(std::wstring(path, length));
  return std::format("{}+{:#x}", file.filename().string(), address - reinterpret_cast<std::uintptr_t>(module));
}

std::string describeSystem() {
  using RtlGetVersion = LONG(WINAPI *)(OSVERSIONINFOW *);
  OSVERSIONINFOW version{};
  version.dwOSVersionInfoSize = sizeof(version);
  if (HMODULE const ntdll = GetModuleHandleW(L"ntdll.dll")) {
    if (auto const get =
            reinterpret_cast<RtlGetVersion>(reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlGetVersion")))) {
      get(&version);
    }
  }
  return std::format("Windows {}.{}.{}, {} logical processors", version.dwMajorVersion, version.dwMinorVersion,
                     version.dwBuildNumber, std::thread::hardware_concurrency());
}

} // namespace crash::detail

#endif // _WIN32
