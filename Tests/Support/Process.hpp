#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace support {

struct ProcessResult {
  bool started = false;
  bool timedOut = false;   ///< It was still running at the time limit and was killed.
  bool signaled = false;   ///< POSIX: ended by a signal (`exitCode` is then the signal's number).
  std::uint64_t exitCode = 0;
};

/**
 * Run a program, wait for it to end (at most `timeout`) and say how it ended. What it writes to its standard output and
 * standard error goes to the file `output`, which is made; it reads nothing. Not a shell: the arguments reach the
 * program as they are.
 */
ProcessResult runProcess(std::filesystem::path const &program, std::vector<std::string> const &arguments,
                         std::filesystem::path const &output, std::chrono::milliseconds timeout);

} // namespace support
