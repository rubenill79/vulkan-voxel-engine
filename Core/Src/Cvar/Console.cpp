#include "Cvar/Console.hpp"

#include <algorithm>
#include <format>

#include "Logging/Log.hpp"

namespace cvar {

namespace {

logging::Channel const channel{"cvar"};

CommandResult fail(std::string text) { return {false, std::move(text)}; }

bool isCommandName(std::string_view name) noexcept {
  if (name.empty() || name.front() < 'a' || name.front() > 'z') {
    return false;
  }
  return std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
  });
}

/** Words of a line: separated by spaces, grouped by double quotes; `//` outside quotes starts a comment. */
std::expected<std::vector<std::string>, std::string> tokenize(std::string_view line) {
  std::vector<std::string> words;
  std::size_t i = 0;
  while (i < line.size()) {
    char const c = line[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      ++i;
      continue;
    }
    if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
      break;
    }
    std::string word;
    if (c == '"') {
      ++i;
      bool closed = false;
      while (i < line.size()) {
        char const d = line[i++];
        if (d == '"') {
          closed = true;
          break;
        }
        if (d == '\\') {
          if (i >= line.size() || (line[i] != '"' && line[i] != '\\')) {
            return std::unexpected("a backslash in quotes is followed by \" or \\");
          }
          word.push_back(line[i++]);
        } else {
          word.push_back(d);
        }
      }
      if (!closed) {
        return std::unexpected("a quote is not closed");
      }
    } else {
      while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r' && line[i] != '\n') {
        word.push_back(line[i++]);
      }
    }
    words.push_back(std::move(word));
  }
  return words;
}

/** `name = value`, and what a person needs at a glance: a restart that is waiting, a value that is not the default. */
std::string summary(Info const &info) {
  std::string text = std::format("{} = {}", info.name, info.value);
  if (info.pendingRestart) {
    text += std::format(" (after a restart: {})", info.wanted);
  }
  if (info.value != info.defaultValue) {
    text += std::format(" [default {}]", info.defaultValue);
  }
  return text;
}

} // namespace

Console::Console(Registry &registry) : registry_(registry) {
  addCommand("help", "help [command or cvar]", "Say what a command or a cvar is; without a name, list the commands.",
             [this](std::span<std::string const> arguments) { return help(arguments); });
  addCommand("list", "list [-a] [prefix]", "List the cvars that start with the prefix (-a: the hidden ones too).",
             [this](std::span<std::string const> arguments) { return list(arguments); });
  addCommand("get", "get <name>", "Show the value of a cvar.", [this](std::span<std::string const> arguments) {
    return arguments.size() == 1 ? get(arguments[0]) : fail("usage: get <name>");
  });
  addCommand("set", "set <name> <value>", "Set a cvar for this user (quote a value that has spaces).",
             [this](std::span<std::string const> arguments) {
               return arguments.size() == 2 ? set(arguments[0], arguments[1]) : fail("usage: set <name> <value>");
             });
  addCommand("reset", "reset <name>", "Put a cvar back to what the files and the default say.",
             [this](std::span<std::string const> arguments) {
               if (arguments.size() != 1) {
                 return fail("usage: reset <name>");
               }
               if (std::expected<bool, std::string> result = registry_.reset(arguments[0]); !result) {
                 return fail(std::move(result.error()));
               }
               return get(arguments[0]);
             });
  addCommand("toggle", "toggle <name>", "Flip a bool cvar.", [this](std::span<std::string const> arguments) {
    if (arguments.size() != 1) {
      return fail("usage: toggle <name>");
    }
    std::optional<Info> const info = registry_.info(arguments[0]);
    if (!info) {
      return fail(std::format("there is no cvar named {}", arguments[0]));
    }
    if (info->type != "bool") {
      return fail(std::format("{} is a {}, not a bool", info->name, info->type));
    }
    return set(arguments[0], info->value == "true" ? "false" : "true");
  });
}

bool Console::addCommand(std::string name, std::string usage, std::string help, Handler handler) {
  if (!isCommandName(name)) {
    logging::error(channel, "\"{}\" is not a command name: lower case letters, digits and _, with no dot", name);
    return false;
  }
  if (commands_.contains(name)) {
    logging::error(channel, "the command {} is already there", name);
    return false;
  }
  commands_.emplace(std::move(name), Command{std::move(usage), std::move(help), std::move(handler)});
  return true;
}

std::vector<std::string> Console::commandNames() const {
  std::vector<std::string> names;
  for (auto const &[name, command] : commands_) {
    names.push_back(name);
  }
  return names;
}

CommandResult Console::execute(std::string_view line) {
  if (line.size() > maxLineBytes) {
    return fail(std::format("a line has at most {} bytes", maxLineBytes));
  }
  if (depth_ >= maxDepth) {
    return fail("commands run inside one another too deeply");
  }
  std::expected<std::vector<std::string>, std::string> words = tokenize(line);
  if (!words) {
    return fail(std::move(words.error()));
  }
  if (words->empty()) {
    return {};
  }
  std::string const &first = words->front();
  std::span<std::string const> const arguments = std::span<std::string const>(*words).subspan(1);

  if (auto const command = commands_.find(first); command != commands_.end()) {
    ++depth_;
    CommandResult result = command->second.handler(arguments);
    --depth_;
    return result;
  }
  if (registry_.info(first)) {
    if (arguments.empty()) {
      return get(first);
    }
    if (arguments.size() == 1) {
      return set(first, arguments[0]);
    }
    return fail(std::format("{} takes one value; put it in quotes if it has spaces", first));
  }
  return fail(std::format("there is no command or cvar named {} (help lists the commands)", first));
}

CommandResult Console::get(std::string const &name) const {
  std::optional<Info> const info = registry_.info(name);
  if (!info) {
    return fail(std::format("there is no cvar named {}", name));
  }
  return {true, summary(*info)};
}

CommandResult Console::set(std::string const &name, std::string const &text) {
  if (std::expected<bool, std::string> result = registry_.set(name, text); !result) {
    return fail(std::move(result.error()));
  }
  std::optional<Info> const info = registry_.info(name);
  std::string line = summary(*info);
  if (info->source != Layer::User) {
    line += std::format(" (the {} layer has the last word)", layerName(info->source));
  }
  return {true, std::move(line)};
}

CommandResult Console::list(std::span<std::string const> arguments) const {
  bool all = false;
  std::string_view prefix;
  for (std::string const &argument : arguments) {
    if (argument == "-a" && !all) {
      all = true;
    } else if (prefix.empty()) {
      prefix = argument;
    } else {
      return fail("usage: list [-a] [prefix]");
    }
  }
  std::string text;
  for (std::string const &name : registry_.names(prefix, all)) {
    std::optional<Info> const info = registry_.info(name);
    if (!text.empty()) {
      text += '\n';
    }
    text += summary(*info);
    if (info->meta.restart) {
      text += " (restart)";
    }
    if (!info->meta.help.empty()) {
      text += "  " + info->meta.help;
    }
  }
  return {true, std::move(text)};
}

CommandResult Console::help(std::span<std::string const> arguments) const {
  if (arguments.size() > 1) {
    return fail("usage: help [command or cvar]");
  }
  if (arguments.empty()) {
    std::string text = "Commands:";
    for (auto const &[name, command] : commands_) {
      text += std::format("\n  {}  {}", command.usage, command.help);
    }
    text += "\nA cvar's name shows it, and the name with a value sets it. help <cvar> says more; list shows them all.";
    return {true, std::move(text)};
  }
  std::string const &name = arguments[0];
  if (auto const command = commands_.find(name); command != commands_.end()) {
    return {true, std::format("{}\n  {}", command->second.usage, command->second.help)};
  }
  std::optional<Info> const info = registry_.info(name);
  if (!info) {
    return fail(std::format("there is no command or cvar named {}", name));
  }
  std::string text = summary(*info);
  if (!info->meta.help.empty()) {
    text += "\n  " + info->meta.help;
  }
  text += "\n  type: " + info->type;
  if (!info->choices.empty()) {
    text += " (";
    for (std::size_t i = 0; i < info->choices.size(); ++i) {
      text += (i == 0 ? "" : ", ") + info->choices[i];
    }
    text += ")";
  }
  if (!info->meta.unit.empty()) {
    text += ", in " + info->meta.unit;
  }
  if (info->meta.range) {
    text += std::format(", from {} to {}", formatNumber(info->meta.range->minimum),
                        formatNumber(info->meta.range->maximum));
  }
  text += std::format("\n  from the {} layer", layerName(info->source));
  if (info->meta.restart) {
    text += "; read at start-up";
  }
  if (info->meta.readOnly) {
    text += "; read only";
  }
  return {true, std::move(text)};
}

} // namespace cvar
