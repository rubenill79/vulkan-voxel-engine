#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace app {

/**
 * @brief What the program was asked to do when it was started.
 *
 * Options come as `--name value` or `--name=value`. A value cannot start with `--` (so `--mod --console` is a missing
 * value, not a mod called `--console`). `-h` is the short form of `--help`.
 */
struct CommandLine {
  /**
   * @brief The `--cvar name=value` arguments, joined with `;` in the order given: the text that
   * `cvar::Registry::applyAssignments` reads. They are not checked here; the registry says what it cannot use.
   */
  std::string cvars;
  /** @brief The `--mod <folder>` arguments, in the order given: folders to mount on top of the base game's files. */
  std::vector<std::filesystem::path> mods;
  /** @brief `--state <folder>`: where logs, crash reports and the user's settings are kept. */
  std::optional<std::filesystem::path> stateDirectory;
  /** @brief `--console`: read commands from standard input. */
  bool console = false;
  /** @brief `--help` or `-h`: say how to use the program and do nothing else. */
  bool help = false;
};

/**
 * @brief Read the arguments a program was started with, not counting the program's own name.
 * @return The options, or a sentence that says what is wrong with the first bad argument: an unknown option, an
 * argument that is not an option, a value that is missing or given to a flag, `--state` twice.
 */
std::expected<CommandLine, std::string> parseCommandLine(std::span<std::string const> arguments);

/** @brief The text for `--help`: every option, one per line. */
std::string_view commandLineUsage() noexcept;

} // namespace app
