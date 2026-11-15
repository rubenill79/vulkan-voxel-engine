#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "App/CommandLine.hpp"
#include "Assets/AssetDatabase.hpp"
#include "Crash/Crash.hpp"
#include "Cvar/Console.hpp"
#include "Cvar/CoreCvars.hpp"
#include "Cvar/Cvar.hpp"
#include "Events/EventBus.hpp"
#include "Input/Actions.hpp"
#include "Input/InputState.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Memory/Tracker.hpp"
#include "Profiler/Profiler.hpp"
#include "VFS/Vfs.hpp"

namespace app {

/**
 * @brief How an `Application` starts.
 */
struct Options {
  /** The program's name: it names the state folder, the log files and the crash reports. */
  std::string application = "engine";
  /** Free text for crash reports: a commit hash, a version. */
  std::string buildId;
  /**
   * Where `logs/`, `crashes/` and `settings.json` go. Empty: `platform::userStateDirectory(application)`. The command
   * line's `--state` comes before this.
   */
  std::filesystem::path stateDirectory;
  /** The base game's files, mounted as the layer `base` with no limits. Empty: there is no base layer. */
  std::filesystem::path baseDirectory;
  /**
   * The engine's own resources (`Render/Resources/`: the shaders of the UI and the scene), mounted as the layer `engine`, trusted and with no
   * limits, **below** `base`: the base game and a mod may replace a file of it, as they may replace any other. Empty: there is no such layer
   * (a program with no window needs none).
   */
  std::filesystem::path engineDirectory;
  /** The console shows lines from this level up (`logging::Level::Off`: none). */
  logging::Level consoleLevel = logging::Level::Info;
  /** Whether to install the crash handler (a test of other things leaves it out). */
  bool installCrashHandler = true;
  /** The environment variable that holds `name=value;...` for the cvars, or empty to read none. */
  std::string environmentVariable = "ENGINE_CVARS";
  /** What the program was asked at launch. */
  CommandLine commandLine;
  /**
   * The program's own cvars (the graphics layer's `render.*`, a game's), defined right after the core's and before any layer is
   * read, so that the files, the environment and the command line reach them and their restart cvars are read once at
   * `finishStartup`. A cvar defined after `create` would not take a restart cvar's value from the command line. Called on the
   * thread that makes the application; the registry is the one `cvars()` gives.
   */
  std::function<void(cvar::Registry &)> defineCvars;
};

/**
 * @brief The engine's low-level pieces, started in the right order and put together: what a program that wants a log, a
 * crash report, settings, a job system, files and a console makes first and keeps for its life. Headless: it knows no
 * window and no graphics.
 *
 * **Start-up** (`create`), in this order, and undone in the reverse order by the destructor:
 *
 * 1. The state folder is settled (the command line's `--state`, then `Options::stateDirectory`, then the platform's) and
 *    the log starts: a file for this run in `<state>/logs`. `ENGINE_LOG` is read here, so it is the default of `log.level`.
 * 2. The crash handler is installed, reports in `<state>/crashes` (when `Options::installCrashHandler` is set).
 * 3. The base game's folder is mounted on the file system as the layer `base`, trusted. If that cannot be done `create`
 *    fails: a game without its files cannot go on.
 * 4. The core cvars are defined and the layers read, the lowest first: `config/cvars.json` from the base layer, the
 *    user's `<state>/settings.json`, the environment variable, then the command line's `--cvar`. A file that is missing
 *    is not a problem; a file or a value that is wrong is one line in `startupProblems()` and on the log, and the rest is
 *    used. Nothing in this step is fatal.
 * 5. `finishStartup`: the restart cvars are read once. `log.keep_files` prunes the logs, `crash.keep_reports` is given to
 *    the crash handler, `profiler.capacity` sizes the profiler's rings, `jobs.workers` sizes the job system. The live
 *    cvars are applied (`profiler.enabled` switches the profiler on or off).
 * 6. The asset database is made over the files and the job system, with its cooked cache in `<state>/cache/assets` and
 *    the memory limit of a mod's layer from `assets.mod_memory_limit`. It has no importers and has not scanned: the
 *    program registers its importers and calls `scan()` once they are in (the application knows no asset types).
 * 7. The mods of `--mod` are mounted, each under the name of its folder, with the limits of the `vfs.mod_*` cvars (a mod
 *    that cannot be mounted is a problem line too).
 * 8. The input state listens on the bus, and the player's bindings are read from `<state>/bindings.json` (ADR 012, section B).
 *    That happens before anything has registered an action, so every entry of the file waits as a *kept* one and meets its
 *    action when the engine, the game or a mod registers it; a file that is wrong is a problem line and changes nothing.
 *
 * The log, the crash handler and the assertion handler belong to the process, so there is one `Application` at a time
 * (`create` says so if there is another). The thread that made it owns the cvars and the bus: it also calls `tick`,
 * `runConsole` and `saveSettings`.
 */
class Application {
public:
  /**
   * @brief Start everything.
   * @return The application, or why it could not start (the base game's folder cannot be mounted, or another
   * application exists). Nothing is left installed after a failure.
   */
  static std::expected<std::unique_ptr<Application>, std::string> create(Options options);

  ~Application();
  Application(Application const &) = delete;
  Application &operator=(Application const &) = delete;

  /** @name The parts. @{ */
  events::EventBus &bus() noexcept { return bus_; }
  cvar::Registry &cvars() noexcept { return registry_; }
  cvar::CoreCvars const &coreCvars() const noexcept { return *core_; }
  cvar::Console &console() noexcept { return console_; }
  vfs::Vfs &files() noexcept { return vfs_; }
  jobs::JobSystem &jobs() noexcept { return *jobs_; }
  /** The assets: importers are added and `scan()` is called by the program; `tick()` installs finished imports. */
  assets::AssetDatabase &assets() noexcept { return *assets_; }
  /** The categories of tracked memory: what allocates big blocks asks for its category here. */
  memory::Tracker &memory() noexcept { return memory_; }
  /**
   * The keyboard and the mouse as the window's events left them: a frame opens in `tick()`, which clears the edges and then delivers
   * the events, so what a program reads after `tick()` is this frame's. A scripted run publishes the same events on `bus()`.
   */
  input::InputState &input() noexcept { return input_; }
  /** The actions of this run and the player's bindings for them; the engine, the game and mods register theirs here. */
  input::ActionMap &actions() noexcept { return actions_; }
  /** @} */

  Options const &options() const noexcept { return options_; }
  std::filesystem::path const &stateDirectory() const noexcept { return stateDirectory_; }
  /** @brief The user's cvar file, `<state>/settings.json`. It may not exist (yet). */
  std::filesystem::path const &settingsFile() const noexcept { return settingsFile_; }
  /** @brief The player's key bindings, `<state>/bindings.json`. It may not exist (yet). */
  std::filesystem::path const &bindingsFile() const noexcept { return bindingsFile_; }
  /** @brief The log file of this run, or empty if it could not be made. */
  std::filesystem::path const &logFile() const noexcept { return logFile_; }
  /** @brief What the crash handler was given: empty when it is not installed. */
  std::optional<crash::Options> const &crashOptions() const noexcept { return crashOptions_; }

  /**
   * @brief What was wrong in the files, the environment and the command line that were read at start-up, one line each
   * (`settings.json:3:5: error: ...`). Empty when all went well.
   */
  std::vector<std::string> const &startupProblems() const noexcept { return problems_; }

  /**
   * @brief Mount a mod's folder on top of the files, with the limits of the `vfs.mod_*` cvars as they are now.
   * @param name What to call the layer: the mod's id.
   * @return What the mount changed, or why it could not be done. A file the limits leave out is in `skipped` (and on the
   * log), not an error.
   */
  std::expected<vfs::Report, vfs::Error> mountMod(std::string name, std::filesystem::path const &folder);

  /** @brief The name of the layer that `mountEditorLayer` mounts. */
  static constexpr std::string_view editorLayerName = "editor";

  /**
   * @brief Mount the **editor layer** on top of everything mounted so far (Docs/adr/013-inspector-and-undo.md, section F): `<state>/editor`, made
   * if it is not there, trusted (it is this person's own files, written by the editor) and with no memory limit for its assets. The editor saves a
   * document there under the document's own virtual path, so the saved file wins over the base game's and a mod's and the original is never
   * touched. A program that has an editor asks for it once, after the mods of the command line; a mod mounted later would be above it.
   * @return What the mount changed, or why it could not be done (a second call is refused).
   */
  std::expected<vfs::Report, vfs::Error> mountEditorLayer();
  /** @brief The folder of the editor layer, `<state>/editor`: where a save is written (`edit::saveToLayer`). */
  std::filesystem::path editorLayerDirectory() const;

  /**
   * @brief Look at the files again, as the `assets rescan` command does: scan every layer, tell the asset database what changed (so that the
   * assets whose source changed are imported again when something asks for them) and return the report. Call it from the owner thread.
   */
  vfs::Report rescanFiles();

  /**
   * @brief Write what the user has set (the user layer of the cvars) to `settingsFile()`: through a temporary file that
   * is renamed over the old one, so a failure never leaves half a file.
   * @return The file, or what went wrong.
   */
  std::expected<std::filesystem::path, std::string> saveSettings();

  /**
   * @brief Write the player's bindings (what differs from the registered defaults, and the kept bindings of actions that nobody has
   * registered) to `bindingsFile()`, through a temporary file renamed over the old one.
   * @return The file, or what went wrong.
   */
  std::expected<std::filesystem::path, std::string> saveBindings();

  /**
   * @brief One step of the program's loop, one frame: tell the profiler that a frame begins, check the memory budgets,
   * install the asset imports that finished, open the input frame (the edges of the last one are cleared) and deliver the
   * events that were published (input, cvar changes and asset updates among them). The program's main loop calls it once per frame.
   */
  void tick();

  /** @brief Ask the program to stop: the console loop ends. Nothing else is stopped by it. */
  void requestQuit() noexcept { quit_ = true; }
  bool quitRequested() const noexcept { return quit_; }

  /**
   * @brief Read commands line by line from `in`, run each on the console, write what it says to `out`, and `tick` after
   * each one so that a changed cvar is in effect before the next line. Ends at the end of `in` or after `quit`.
   *
   * An error is written as `error: <reason>`. A line longer than the console reads is refused, not buffered whole. This
   * is the program's own output, not the log: nothing here goes to the log.
   *
   * The commands are the console's (`help`, `list`, `get`, `set`, `reset`, `toggle`, a cvar's name) and the
   * application's: `status`, `save`, `quit`, `profile`, `memory` and `assets`.
   */
  void runConsole(std::istream &in, std::ostream &out);

  /** @brief A few lines about this run: names, folders, workers, layers. What the `status` command says. */
  std::string status() const;

private:
  explicit Application(Options options);

  std::expected<void, std::string> start();
  void addCommands();
  void addProblem(std::string line);
  void addReport(cvar::Report const &report, std::string_view prefix);
  void readSettingsFile();
  void readBindingsFile();
  void readBaseConfig();

  Options options_;
  std::filesystem::path stateDirectory_;
  std::filesystem::path settingsFile_;
  std::filesystem::path bindingsFile_;
  std::filesystem::path logFile_;
  std::optional<crash::Options> crashOptions_;
  std::vector<std::string> problems_;
  logging::Level levelBefore_ = logging::Level::Info;
  bool profilerBefore_ = false;
  bool logStarted_ = false;
  bool quit_ = false;

  // Members are destroyed in reverse order: the jobs stop first, and the registry outlives the cvars that point into it
  // and the bus they listen on. The memory tracker is the first, so it is the last to go: everything that allocates from
  // one of its categories is gone by then (it says on the log what is not).
  memory::Tracker memory_;
  events::EventBus bus_;
  input::InputState input_;
  input::ActionMap actions_;
  cvar::Registry registry_;
  std::optional<cvar::CoreCvars> core_; // made after the log has started: its default for `log.level` is the log's
  cvar::Console console_;
  vfs::Vfs vfs_;
  std::unique_ptr<jobs::JobSystem> jobs_;
  // After the jobs: its imports run on them, so it goes first (the destructor also resets it before the jobs, by name).
  std::unique_ptr<assets::AssetDatabase> assets_;
};

} // namespace app
