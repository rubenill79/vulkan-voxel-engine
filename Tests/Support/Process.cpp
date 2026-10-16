#include "Support/Process.hpp"

#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
#endif

namespace support {

#ifdef _WIN32

namespace {

// The command line is one string on Windows: each argument in quotes, with the backslashes before a quote doubled.
void appendQuoted(std::wstring &line, std::wstring const &argument) {
  line += L'"';
  std::size_t backslashes = 0;
  for (wchar_t const c : argument) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') {
      line.append(backslashes * 2 + 1, L'\\');
    } else {
      line.append(backslashes, L'\\');
    }
    backslashes = 0;
    line += c;
  }
  line.append(backslashes * 2, L'\\');
  line += L'"';
}

} // namespace

ProcessResult runProcess(std::filesystem::path const &program, std::vector<std::string> const &arguments,
                         std::filesystem::path const &output, std::chrono::milliseconds timeout) {
  ProcessResult result;

  SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE const file = CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inheritable, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return result;
  }

  std::wstring line;
  appendQuoted(line, program.wstring());
  for (std::string const &argument : arguments) {
    line += L' ';
    appendQuoted(line, std::filesystem::path(argument).wstring());
  }

  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  startup.hStdOutput = file;
  startup.hStdError = file;
  PROCESS_INFORMATION process{};
  BOOL const created =
      CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process);
  CloseHandle(file);
  if (!created) {
    return result;
  }
  result.started = true;

  DWORD const waited = WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeout.count()));
  if (waited == WAIT_TIMEOUT) {
    result.timedOut = true;
    TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, INFINITE);
  }
  DWORD code = 0;
  GetExitCodeProcess(process.hProcess, &code);
  result.exitCode = code;
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return result;
}

#else

ProcessResult runProcess(std::filesystem::path const &program, std::vector<std::string> const &arguments,
                         std::filesystem::path const &output, std::chrono::milliseconds timeout) {
  ProcessResult result;

  std::string const programText = program.string();
  std::vector<char *> argv;
  argv.push_back(const_cast<char *>(programText.c_str()));
  for (std::string const &argument : arguments) {
    argv.push_back(const_cast<char *>(argument.c_str()));
  }
  argv.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  std::string const outputText = output.string();
  posix_spawn_file_actions_addopen(&actions, 1, outputText.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  posix_spawn_file_actions_adddup2(&actions, 1, 2);

  pid_t pid = 0;
  int const error = posix_spawn(&pid, programText.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (error != 0) {
    return result;
  }
  result.started = true;

  auto const deadline = std::chrono::steady_clock::now() + timeout;
  int status = 0;
  for (;;) {
    pid_t const done = ::waitpid(pid, &status, WNOHANG);
    if (done == pid) {
      break;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      result.timedOut = true;
      ::kill(pid, SIGKILL);
      ::waitpid(pid, &status, 0);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (WIFSIGNALED(status)) {
    result.signaled = true;
    result.exitCode = static_cast<std::uint64_t>(WTERMSIG(status));
  } else if (WIFEXITED(status)) {
    result.exitCode = static_cast<std::uint64_t>(WEXITSTATUS(status));
  }
  return result;
}

#endif

} // namespace support
