#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Cvar/Cvar.hpp"

namespace cvar {

/** @brief What a line did: `ok`, and the text to show (an error's reason when it is not ok). */
struct CommandResult {
  bool ok = true;
  std::string text;
};

/**
 * @brief The text side of the cvars: a line of text in, a text out. No screen: the editor's console window and the
 * in-game one come later and call `execute`.
 *
 * A line is a command and its arguments, separated by spaces; an argument with spaces is in double quotes (`\"` and
 * `\\` are the only escapes), and a word that starts with `//` begins a comment that runs to the end of the line. The
 * first word is a command, or else the name of a cvar: `log.level` shows it and `log.level debug` sets it. Built in:
 * `help`, `list`, `get`, `set`, `reset` and `toggle`; the program adds its own with `addCommand`.
 *
 * Like the registry it belongs to one thread, and a command's handler must not throw.
 */
class Console {
public:
  using Handler = std::function<CommandResult(std::span<std::string const> arguments)>;

  /** @brief The longest line `execute` reads, in bytes. */
  static constexpr std::size_t maxLineBytes = 8192;

  /** @brief How many commands may run inside one another (a command that runs a line). */
  static constexpr std::size_t maxDepth = 16;

  explicit Console(Registry &registry);

  /**
   * @brief Add a command. `name` is lower case letters, digits and `_`, with no dot (a dot is what makes a cvar's
   * name). Returns false, with the reason on the log channel `cvar`, if the name is not valid or is taken.
   * @param usage How it is written, `set <name> <value>`, for `help`.
   */
  bool addCommand(std::string name, std::string usage, std::string help, Handler handler);

  /** @brief Run one line. An empty line, and one with only a comment, is ok and says nothing. */
  CommandResult execute(std::string_view line);

  /** @brief The commands, sorted. */
  std::vector<std::string> commandNames() const;

private:
  struct Command {
    std::string usage;
    std::string help;
    Handler handler;
  };

  CommandResult help(std::span<std::string const> arguments) const;
  CommandResult list(std::span<std::string const> arguments) const;
  CommandResult get(std::string const &name) const;
  CommandResult set(std::string const &name, std::string const &text);

  Registry &registry_;
  std::map<std::string, Command, std::less<>> commands_;
  std::size_t depth_ = 0;
};

} // namespace cvar
