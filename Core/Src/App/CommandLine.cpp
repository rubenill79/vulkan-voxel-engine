#include "App/CommandLine.hpp"

#include <cstddef>
#include <format>
#include <utility>

namespace app {

std::expected<CommandLine, std::string> parseCommandLine(std::span<std::string const> arguments) {
  CommandLine result;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    std::string_view const argument = arguments[i];
    if (argument == "-h") {
      result.help = true;
      continue;
    }
    if (!argument.starts_with("--")) {
      return std::unexpected(std::format("unexpected argument \"{}\": options start with -- (try --help)", argument));
    }

    std::string_view name = argument.substr(2);
    std::optional<std::string_view> value;
    if (std::size_t const equals = name.find('='); equals != std::string_view::npos) {
      value = name.substr(equals + 1);
      name = name.substr(0, equals);
    }

    if (name == "console" || name == "help") {
      if (value) {
        return std::unexpected(std::format("--{} takes no value", name));
      }
      (name == "console" ? result.console : result.help) = true;
      continue;
    }
    if (name != "cvar" && name != "mod" && name != "state") {
      return std::unexpected(std::format("unknown option \"--{}\" (try --help)", name));
    }

    if (!value) {
      if (i + 1 >= arguments.size() || std::string_view(arguments[i + 1]).starts_with("--")) {
        return std::unexpected(std::format("--{} needs a value", name));
      }
      value = std::string_view(arguments[++i]);
    }
    if (value->empty()) {
      return std::unexpected(std::format("--{} needs a value", name));
    }

    if (name == "cvar") {
      if (!result.cvars.empty()) {
        result.cvars += ';';
      }
      result.cvars += *value;
    } else if (name == "mod") {
      result.mods.emplace_back(std::string(*value));
    } else {
      if (result.stateDirectory) {
        return std::unexpected("--state is given twice");
      }
      result.stateDirectory = std::filesystem::path(std::string(*value));
    }
  }
  return result;
}

std::string_view commandLineUsage() noexcept {
  return "usage: <program> [options]\n"
         "\n"
         "  --cvar <name=value>   set a cvar for this run; may be repeated\n"
         "  --mod <folder>        mount a mod's folder on top of the base game's files; may be repeated\n"
         "  --state <folder>      keep the logs, the crash reports and settings.json in this folder\n"
         "  --console             read commands from standard input (type help)\n"
         "  -h, --help            show this text\n";
}

} // namespace app
