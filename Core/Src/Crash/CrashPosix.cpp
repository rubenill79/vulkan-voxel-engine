#include "CrashInternal.hpp"

#if !defined(_WIN32)

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <thread>

#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <ucontext.h>
#include <unistd.h>

#include "Platform/Thread.hpp"

// How a crash is caught here, in two stages.
//
// The signal handler runs in a program in an unknown state, perhaps one that crashed inside `malloc`, so it first does
// only what a signal handler may do (POSIX's list of async-signal-safe calls): it makes the report folder and writes a
// short `crash.txt` with the cause and the stack as module+offset. Then it wakes a thread made at `install`, which
// names the frames, adds the log and writes the full report over the short one (through a temporary file renamed on
// top, so that the short one stays if the full one never gets finished). The handler waits for it, but not for ever.
// Then the signal is raised again with its default action, so the operating system still makes its core dump: the dump
// of a Linux program is the core file, and this code writes none of its own.
//
// Built only by the Linux CI so far.
namespace crash::detail {

namespace {

constexpr int handledSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
constexpr std::size_t signalCount = sizeof(handledSignals) / sizeof(handledSignals[0]);
constexpr int watchdogSeconds = 30;
constexpr std::size_t alternateStackSize = 64 * 1024;
constexpr std::size_t pathCapacity = 4096;

// ---- Text without allocation ----------------------------------------------------------------------------------------

// A fixed buffer that numbers and strings are added to; nothing here calls anything that is not async-signal-safe.
class Text {
public:
  void add(char const *text) {
    while (*text != '\0' && size < capacity - 1) {
      data[size++] = *text++;
    }
    data[size] = '\0';
  }

  void addNumber(unsigned long long value, unsigned base = 10, unsigned minDigits = 1) {
    char digits[24];
    unsigned count = 0;
    do {
      digits[count++] = "0123456789abcdef"[value % base];
      value /= base;
    } while (value != 0 && count < sizeof(digits));
    while (count < minDigits && count < sizeof(digits)) {
      digits[count++] = '0';
    }
    while (count > 0 && size < capacity - 1) {
      data[size++] = digits[--count];
    }
    data[size] = '\0';
  }

  void addAddress(std::uintptr_t address) {
    add("0x");
    addNumber(address, 16, 16);
  }

  char const *text() const { return data; }
  std::size_t length() const { return size; }

private:
  static constexpr std::size_t capacity = 2048;
  char data[capacity] = {};
  std::size_t size = 0;
};

void writeAll(int fd, char const *data, std::size_t size) {
  while (size > 0) {
    ssize_t const written = ::write(fd, data, size);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return;
    }
    data += written;
    size -= static_cast<std::size_t>(written);
  }
}

struct Civil {
  long long year;
  unsigned month, day, hour, minute, second;
};

// Days since 1970-01-01 to a date (Howard Hinnant's civil_from_days): the library's own calls for this are not on the
// list of what a signal handler may call.
Civil civilFrom(time_t seconds) {
  long long days = static_cast<long long>(seconds) / 86400;
  long long const inDay = static_cast<long long>(seconds) % 86400;
  days += 719468;
  long long const era = (days >= 0 ? days : days - 146096) / 146097;
  unsigned const dayOfEra = static_cast<unsigned>(days - era * 146097);
  unsigned const yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
  unsigned const dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
  unsigned const mp = (5 * dayOfYear + 2) / 153;
  Civil civil{};
  civil.day = dayOfYear - (153 * mp + 2) / 5 + 1;
  civil.month = mp < 10 ? mp + 3 : mp - 9;
  civil.year = static_cast<long long>(yearOfEra) + era * 400 + (civil.month <= 2 ? 1 : 0);
  civil.hour = static_cast<unsigned>(inDay / 3600);
  civil.minute = static_cast<unsigned>(inDay % 3600 / 60);
  civil.second = static_cast<unsigned>(inDay % 60);
  return civil;
}

// ---- State ----------------------------------------------------------------------------------------------------------

// What the signal handler hands to the reporting thread, and what it needs itself. Static, so that nothing is
// allocated.
struct Request {
  int signalNumber = 0;
  int code = 0;
  std::uintptr_t address = 0;
  long threadId = 0;
  char threadName[32] = {};
  char terminateText[512] = {}; // what() of the exception that `std::terminate` was called for
  char folder[pathCapacity] = {};
  std::uintptr_t frames[maxFrames] = {};
  int frameCount = 0;
  bool walkStoppedAtLimit = false; // `backtrace` filled its buffer, so the stack may be deeper than it shows
};

Request request;
void *rawFrames[maxFrames];
char directoryText[pathCapacity];
char applicationText[256];

std::atomic<bool> crashing{false};
std::atomic<long> crashingThreadId{0};
std::atomic<long> reporterThreadId{0};
std::atomic<bool> reportDone{false};
std::atomic<bool> reporterFailed{false};
std::atomic<bool> stopping{false};
sem_t requestSemaphore;

// The reporting thread lives from `install` to `uninstall`. A program that installs the handler and returns from `main`
// without uninstalling it (the crash tests' "clean" run) would destroy a joinable `std::thread` at exit, which is
// `std::terminate` and so an abort and a crash report from a program that did nothing wrong: found by the first run of
// the CI on Linux. The process is ending; the thread waits on the semaphore and does nothing else, so it is let go.
struct ReporterThread {
  std::thread thread;
  ReporterThread() = default;
  ReporterThread(ReporterThread const &) = delete;
  ReporterThread &operator=(ReporterThread const &) = delete;
  ~ReporterThread() {
    if (thread.joinable()) {
      thread.detach();
    }
  }
};
ReporterThread reporter;
struct sigaction previousActions[signalCount];
std::terminate_handler previousTerminate = nullptr;

long currentThreadId() { return ::syscall(SYS_gettid); }

std::uintptr_t faultingPc(void *context) {
  auto const *uc = static_cast<ucontext_t const *>(context);
#if defined(__x86_64__)
  return static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
  return static_cast<std::uintptr_t>(uc->uc_mcontext.pc);
#else
  static_cast<void>(uc);
  return 0;
#endif
}

// A signal that comes from a call (`abort`, `raise`, `kill`) has a code of zero or less; one that the processor raised,
// a positive code. The first kind is the program's own doing and its stack starts in the C library, to be cut.
bool sentByProgram(int code) { return code <= 0; }

void describeSignal(Text &text, Request const &r) {
  auto addAddress = [&text, &r] {
    text.add(" at address ");
    text.addAddress(r.address);
  };
  switch (r.signalNumber) {
  case SIGSEGV:
    text.add("segmentation fault (SIGSEGV)");
    addAddress();
    if (r.code == SEGV_MAPERR) {
      text.add(", not mapped");
    } else if (r.code == SEGV_ACCERR) {
      text.add(", no permission");
    }
    break;
  case SIGBUS:
    text.add("bus error (SIGBUS)");
    addAddress();
    break;
  case SIGILL:
    text.add("illegal instruction (SIGILL)");
    addAddress();
    break;
  case SIGFPE:
    text.add(r.code == FPE_INTDIV ? "integer division by zero (SIGFPE)" : "arithmetic exception (SIGFPE)");
    addAddress();
    break;
  case SIGABRT:
    if (r.terminateText[0] != '\0') {
      text.add("std::terminate was called: ");
      text.add(r.terminateText);
    } else {
      text.add("abort() was called (a failed ENGINE_CHECK ends here: see the last Fatal line of the log)");
    }
    break;
  default:
    text.add("signal ");
    text.addNumber(static_cast<unsigned long long>(r.signalNumber));
    break;
  }
}

// ---- The signal handler ---------------------------------------------------------------------------------------------

// Makes `<directory>/<application>-<date>-<time>` (with a number added if there is one already) and leaves its path in
// `request.folder`. Empty on failure.
void makeFolderSafely() {
  Civil const now = civilFrom(::time(nullptr));
  Text stem;
  stem.add(directoryText);
  stem.add("/");
  stem.add(applicationText);
  stem.add("-");
  stem.addNumber(static_cast<unsigned long long>(now.year), 10, 4);
  stem.addNumber(now.month, 10, 2);
  stem.addNumber(now.day, 10, 2);
  stem.add("-");
  stem.addNumber(now.hour, 10, 2);
  stem.addNumber(now.minute, 10, 2);
  stem.addNumber(now.second, 10, 2);
  for (unsigned attempt = 1; attempt < 100; ++attempt) {
    Text path = stem;
    if (attempt > 1) {
      path.add("-");
      path.addNumber(attempt, 10, 2);
    }
    if (path.length() >= pathCapacity) {
      return;
    }
    if (::mkdir(path.text(), 0755) == 0) {
      std::memcpy(request.folder, path.text(), path.length() + 1);
      return;
    }
    if (errno != EEXIST) {
      return;
    }
  }
}

void writeShortReport() {
  if (request.folder[0] == '\0') {
    return;
  }
  Text path;
  path.add(request.folder);
  path.add("/crash.txt");
  int const fd = ::open(path.text(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) {
    return;
  }
  Civil const now = civilFrom(::time(nullptr));
  Text head;
  head.add("Crash report: ");
  head.add(applicationText);
  head.add("\n\ncause:     ");
  describeSignal(head, request);
  head.add("\ntime:      ");
  head.addNumber(static_cast<unsigned long long>(now.year), 10, 4);
  head.add("-");
  head.addNumber(now.month, 10, 2);
  head.add("-");
  head.addNumber(now.day, 10, 2);
  head.add(" ");
  head.addNumber(now.hour, 10, 2);
  head.add(":");
  head.addNumber(now.minute, 10, 2);
  head.add(":");
  head.addNumber(now.second, 10, 2);
  head.add(" UTC\nthread:    ");
  head.add(request.threadName[0] != '\0' ? request.threadName : "unnamed");
  head.add(" (id ");
  head.addNumber(static_cast<unsigned long long>(request.threadId));
  head.add(
      ")\n\nnote: this is the short report, written inside the signal handler; the full one replaces it when it can "
      "be written.\n\nstack of the thread that crashed (innermost first, as module and offset):\n");
  writeAll(fd, head.text(), head.length());
  ::backtrace_symbols_fd(rawFrames, request.frameCount, fd);
  ::close(fd);
}

// Where the crashed code's own frames start in the stack as `backtrace` saw it from inside the handler: the handler,
// the signal trampoline and the like come first, and the instruction that was interrupted is the first frame after
// them.
int firstOwnFrame(std::uintptr_t pc) {
  if (pc != 0) {
    for (int i = 0; i < request.frameCount; ++i) {
      if (request.frames[i] == pc) {
        return i;
      }
    }
  }
  return 0;
}

void onSignal(int signalNumber, siginfo_t *info, void *context) {
  int const savedErrno = errno;
  long const self = currentThreadId();
  if (crashing.exchange(true)) {
    if (self == crashingThreadId.load()) {
      ::_exit(128 + signalNumber); // it crashed inside this handler: nothing left to try
    }
    if (self == reporterThreadId.load()) {
      reporterFailed = true; // the full report failed; the short one is on disk
    }
    for (;;) {
      ::pause(); // another thread is being reported; the process ends when it is done
    }
  }
  crashingThreadId = self;

  request.signalNumber = signalNumber;
  request.code = info != nullptr ? info->si_code : 0;
  request.address = info != nullptr ? reinterpret_cast<std::uintptr_t>(info->si_addr) : 0;
  request.threadId = self;
  std::string_view const name = platform::currentThreadName();
  std::memcpy(request.threadName, name.data(), std::min(name.size(), sizeof(request.threadName) - 1));

  int const count = ::backtrace(rawFrames, static_cast<int>(maxFrames));
  request.walkStoppedAtLimit = count == static_cast<int>(maxFrames); // before the handler's own frames are cut off
  request.frameCount = count;
  for (int i = 0; i < count; ++i) {
    request.frames[i] = reinterpret_cast<std::uintptr_t>(rawFrames[i]);
  }
  int const first = firstOwnFrame(faultingPc(context));
  request.frameCount = count - first;
  std::memmove(request.frames, request.frames + first, static_cast<std::size_t>(request.frameCount) * sizeof(void *));
  std::memmove(rawFrames, rawFrames + first, static_cast<std::size_t>(request.frameCount) * sizeof(void *));

  makeFolderSafely();
  writeShortReport();

  // The full report: another thread, with a time limit. This thread keeps the signal.
  ::sem_post(&requestSemaphore);
  timespec const tick{0, 20'000'000};
  for (int waited = 0; waited < watchdogSeconds * 50 && !reportDone.load() && !reporterFailed.load(); ++waited) {
    ::nanosleep(&tick, nullptr);
  }

  // The default action goes back only now, with the report done (`sigaction` is async-signal-safe). Not at the start, with
  // `SA_RESETHAND`: that gave the default action to every other thread that crashed at the same moment, which then ended
  // the process before this one had made its folder (four threads crashing together left no report; the first run of
  // the CI on Linux found it). A fault in the program raises the signal again when the instruction is run again, as soon
  // as this handler returns; a signal that was sent (abort) has to be sent again.
  struct sigaction defaultAction {};
  defaultAction.sa_handler = SIG_DFL;
  ::sigemptyset(&defaultAction.sa_mask);
  ::sigaction(signalNumber, &defaultAction, nullptr);
  errno = savedErrno;
  if (info == nullptr || sentByProgram(info->si_code)) {
    ::raise(signalNumber);
  }
}

// ---- The reporting thread -------------------------------------------------------------------------------------------

void writeFullReport() {
  Report report = baseReport();
  Text cause;
  describeSignal(cause, request);
  report.cause = cause.text();
  report.thread = std::format("{} (id {})", request.threadName[0] != '\0' ? request.threadName : "unnamed",
                              request.threadId);
  std::filesystem::path folder = request.folder;
  if (folder.empty()) {
    folder = makeReportFolder();
    report.note += "The folder could not be made inside the signal handler. ";
  }
  fillStack(report, std::span<std::uintptr_t const>(request.frames, static_cast<std::size_t>(request.frameCount)),
            sentByProgram(request.code), request.walkStoppedAtLimit);
  finishAndWrite(report, folder);
}

void reporterMain() {
  platform::setCurrentThreadName("crash-handler");
  reporterThreadId = currentThreadId();
  while (::sem_wait(&requestSemaphore) != 0 && errno == EINTR) {
  }
  if (stopping.load()) {
    return;
  }
  try {
    writeFullReport();
  } catch (...) {
    reporterFailed = true;
    return;
  }
  reportDone = true;
}

// ---- std::terminate -------------------------------------------------------------------------------------------------

// Not a signal handler: it runs on the thread that called `std::terminate`, in the ordinary way. It records what is
// being thrown and then does what the default does, `abort`, which reaches the handler above.
void onTerminate() {
  try {
    if (std::exception_ptr const current = std::current_exception()) {
      std::rethrow_exception(current);
    }
    std::strncpy(request.terminateText, "no exception is being handled", sizeof(request.terminateText) - 1);
  } catch (std::exception const &error) {
    std::strncpy(request.terminateText, error.what(), sizeof(request.terminateText) - 1);
  } catch (...) {
    std::strncpy(request.terminateText, "an exception of a type that is not std::exception",
                 sizeof(request.terminateText) - 1);
  }
  std::abort();
}

// ---- The alternate stack of a thread --------------------------------------------------------------------------------

// Without one, a stack overflow cannot run the handler: there is no stack to run it on.
struct AlternateStack {
  void *memory = nullptr;

  AlternateStack() {
    void *const block = ::mmap(nullptr, alternateStackSize, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (block == MAP_FAILED) {
      return;
    }
    stack_t stack{};
    stack.ss_sp = block;
    stack.ss_size = alternateStackSize;
    if (::sigaltstack(&stack, nullptr) != 0) {
      ::munmap(block, alternateStackSize);
      return;
    }
    memory = block;
  }

  ~AlternateStack() {
    if (memory == nullptr) {
      return;
    }
    stack_t stack{};
    stack.ss_flags = SS_DISABLE;
    ::sigaltstack(&stack, nullptr);
    ::munmap(memory, alternateStackSize);
  }

  AlternateStack(AlternateStack const &) = delete;
  AlternateStack &operator=(AlternateStack const &) = delete;
};

} // namespace

// ---- Installing -----------------------------------------------------------------------------------------------------

bool installPlatform() {
  Config const &settings = config();
  std::string const directory = settings.directory.string();
  if (directory.size() >= sizeof(directoryText) - 200 || settings.application.size() >= sizeof(applicationText)) {
    return false;
  }
  std::memcpy(directoryText, directory.c_str(), directory.size() + 1);
  std::memcpy(applicationText, settings.application.c_str(), settings.application.size() + 1);

  crashing = false;
  crashingThreadId = 0;
  reporterThreadId = 0;
  reportDone = false;
  reporterFailed = false;
  stopping = false;
  request = Request{};
  if (::sem_init(&requestSemaphore, 0, 0) != 0) {
    return false;
  }
  // `backtrace` loads the unwinder's library the first time it is called, which a signal handler must not do.
  void *warmUp[4];
  ::backtrace(warmUp, 4);

  reporter.thread = std::thread(reporterMain);
  prepareThreadPlatform();

  struct sigaction action {};
  action.sa_sigaction = onSignal;
  ::sigemptyset(&action.sa_mask);
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  for (std::size_t i = 0; i < signalCount; ++i) {
    ::sigaction(handledSignals[i], &action, &previousActions[i]);
  }
  previousTerminate = std::set_terminate(onTerminate);
  return true;
}

void uninstallPlatform() {
  for (std::size_t i = 0; i < signalCount; ++i) {
    ::sigaction(handledSignals[i], &previousActions[i], nullptr);
  }
  std::set_terminate(previousTerminate);
  if (reporter.thread.joinable()) {
    stopping = true;
    ::sem_post(&requestSemaphore);
    reporter.thread.join();
    ::sem_destroy(&requestSemaphore);
  }
}

void prepareThreadPlatform() {
  thread_local AlternateStack stack;
  static_cast<void>(stack);
}

std::string moduleOffset(std::uintptr_t address) {
  Dl_info info{};
  if (::dladdr(reinterpret_cast<void const *>(address), &info) == 0 || info.dli_fname == nullptr ||
      info.dli_fbase == nullptr) {
    return {};
  }
  std::string const path = info.dli_fname;
  std::size_t const slash = path.find_last_of('/');
  std::string const file = slash == std::string::npos ? path : path.substr(slash + 1);
  return std::format("{}+{:#x}", file, address - reinterpret_cast<std::uintptr_t>(info.dli_fbase));
}

std::string describeSystem() {
  utsname name{};
  if (::uname(&name) != 0) {
    return std::format("Linux, {} logical processors", std::thread::hardware_concurrency());
  }
  return std::format("{} {} {}, {} logical processors", name.sysname, name.release, name.machine,
                     std::thread::hardware_concurrency());
}

} // namespace crash::detail

#endif // !_WIN32
