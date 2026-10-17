// The headless entry point: it starts the engine's low-level pieces (the log, the crash handler, the cvars, the job
// system, the file system) through `app::Application` and, with `--console`, reads commands from standard input. The
// window, the input and the main loop arrive in phase 2 of Docs/ENGINE_PLAN.md.

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "App/Application.hpp"
#include "App/CommandLine.hpp"
#include "Logging/Log.hpp"

namespace {

logging::Channel const channel{"game"};

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> const arguments(argv + (argc > 0 ? 1 : 0), argv + argc);
  std::expected<app::CommandLine, std::string> commandLine = app::parseCommandLine(arguments);
  if (!commandLine) {
    logging::error(channel, "{}", commandLine.error());
    return 2;
  }
  if (commandLine->help) {
    std::cout << app::commandLineUsage(); // the answer the user asked for, not a log line
    return 0;
  }

  app::Options options;
  options.commandLine = std::move(*commandLine);
  // The base game's files, if they are where this build expects them (a Release build looks beside the executable).
  if (std::error_code error; std::filesystem::is_directory(RESOURCES_PATH, error)) {
    options.baseDirectory = RESOURCES_PATH;
  }

  std::expected<std::unique_ptr<app::Application>, std::string> created = app::Application::create(std::move(options));
  if (!created) {
    logging::fatal(channel, "cannot start: {}", created.error());
    return 1;
  }
  app::Application &application = **created;

  if (application.options().commandLine.console) {
    application.runConsole(std::cin, std::cout);
  } else {
    logging::info(channel, "{}", application.status());
    application.tick();
  }
  return 0;
}
