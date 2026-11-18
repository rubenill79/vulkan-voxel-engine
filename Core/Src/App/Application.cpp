#include "App/Application.hpp"

#include <atomic>
#include <format>
#include <fstream>
#include <istream>
#include <ostream>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

#include "App/AssetsCommand.hpp"
#include "App/MemoryCommand.hpp"
#include "App/ProfileCommand.hpp"
#include "Assert/Assert.hpp"
#include "Edit/LayerFile.hpp"
#include "Platform/Directories.hpp"
#include "Platform/ProcessMemory.hpp"
#include "Profiler/Profiler.hpp"
#include "VFS/Source.hpp"

namespace app {

namespace {

logging::Channel const channel{"app"};

/** The log, the crash handler and the assertion handler belong to the process: one Application at a time. */
std::atomic<bool> instanceExists{false};

/** A settings file is the user's own, but a file of gigabytes is not read into memory to find out it is not one. */
constexpr std::uintmax_t maxSettingsBytes = std::uintmax_t{16} << 20;

/** The base game's cvar file, read from the base layer (before any mod is mounted). */
constexpr std::string_view baseConfigPath = "config/cvars.json";

/** How many skipped files of one layer are written to the log one by one. */
constexpr std::size_t maxSkippedLogged = 20;

/** Log files kept while the log starts: the number that counts, `log.keep_files`, is not known yet. */
constexpr std::size_t manyLogFiles = 1'000'000;

struct FileText {
  bool found = false;
  std::string text;
  /** Not empty when the file is there and cannot be used. */
  std::string error;
};

/** Write `text` to `file` (in `directory`, made if it is not there) through a temporary file renamed over the old one: a failure never leaves half a file. */
std::expected<void, std::string> writeFileAtomically(std::filesystem::path const &directory, std::filesystem::path const &file,
                                                     std::string const &text) {
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  if (error) {
    return std::unexpected(std::format("cannot make {}: {}", directory.string(), error.message()));
  }
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    if (!out) {
      out.close();
      std::filesystem::remove(temporary, error);
      return std::unexpected(std::format("cannot write {}", temporary.string()));
    }
  }
  std::filesystem::rename(temporary, file, error);
  if (error) {
    std::string message = std::format("cannot replace {}: {}", file.string(), error.message());
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return std::unexpected(std::move(message));
  }
  return {};
}

FileText readTextFile(std::filesystem::path const &file) {
  FileText result;
  std::error_code error;
  std::filesystem::file_status const status = std::filesystem::status(file, error);
  if (status.type() == std::filesystem::file_type::not_found) {
    return result;
  }
  result.found = true;
  if (error) {
    result.error = error.message();
    return result;
  }
  if (status.type() != std::filesystem::file_type::regular) {
    result.error = "it is not a regular file";
    return result;
  }
  std::uintmax_t const size = std::filesystem::file_size(file, error);
  if (error) {
    result.error = error.message();
    return result;
  }
  if (size > maxSettingsBytes) {
    result.error = std::format("{} bytes is too big for a settings file (the limit is {})", size, maxSettingsBytes);
    return result;
  }
  std::ifstream stream(file, std::ios::binary);
  result.text.resize(static_cast<std::size_t>(size));
  stream.read(result.text.data(), static_cast<std::streamsize>(size));
  if (!stream || static_cast<std::uintmax_t>(stream.gcount()) != size) {
    result.text.clear();
    result.error = "it could not be read";
  }
  return result;
}

std::string_view skipReason(vfs::SkipReason reason) noexcept {
  switch (reason) {
  case vfs::SkipReason::InvalidPath:
    return "its name breaks the path rules";
  case vfs::SkipReason::Link:
    return "it is a link";
  case vfs::SkipReason::Unreadable:
    return "it cannot be read";
  case vfs::SkipReason::TooLarge:
    return "it is over the size limit";
  case vfs::SkipReason::TooDeep:
    return "it is nested too deep";
  }
  return "unknown reason";
}

void logSkipped(std::string_view layer, std::vector<vfs::Skipped> const &skipped) {
  std::size_t logged = 0;
  for (vfs::Skipped const &item : skipped) {
    if (logged == maxSkippedLogged) {
      logging::warning(channel, "{}: and {} more files left out", layer, skipped.size() - logged);
      break;
    }
    logging::warning(channel, "{}: {} is left out: {}", layer, item.path, skipReason(item.reason));
    ++logged;
  }
}

/** How many of the files that the editor layer replaces are named in the log; the others are counted. */
constexpr std::size_t maxEditorFilesNamed = 8;

/**
 * Name the files that the editor layer's saved copies replace in the layers below it (a `Modified` change when it is mounted; an `Added` file hides
 * nothing). A saved file wins over the original, so a change made to the original afterwards is not seen until the saved copy is moved out of the
 * folder: the count alone said that something was replaced and not what, and a stale saved scene hid a new entry of the repository's for a whole run.
 */
void logEditorFilesReplaced(std::filesystem::path const &folder, std::vector<vfs::Change> const &changes) {
  std::vector<std::string_view> replaced;
  for (vfs::Change const &change : changes) {
    if (change.kind == vfs::ChangeKind::Modified) {
      replaced.push_back(change.path);
    }
  }
  if (replaced.empty()) {
    return;
  }
  std::string names;
  for (std::size_t i = 0; i < replaced.size() && i < maxEditorFilesNamed; ++i) {
    names += i == 0 ? "" : ", ";
    names += replaced[i];
  }
  if (replaced.size() > maxEditorFilesNamed) {
    names += std::format(", and {} more", replaced.size() - maxEditorFilesNamed);
  }
  logging::warning(channel, "the editor layer replaces {} of the layers below with {} saved in {}: {} (move a saved file out of that folder to see the original again)",
                   replaced.size() == 1 ? std::string("1 file") : std::format("{} files", replaced.size()), replaced.size() == 1 ? "a copy" : "copies", folder.string(),
                   names);
}

/**
 * Read a line without its line end. A line longer than `limit` is kept only up to one byte
 * past it, so that the console refuses it, and read to its end. False at the end of the input.
 */
bool readLine(std::istream &in, std::string &line, std::size_t limit) {
  line.clear();
  bool any = false;
  while (true) {
    int const c = in.get();
    if (c == std::char_traits<char>::eof()) {
      return any;
    }
    any = true;
    if (c == '\n') {
      break;
    }
    if (line.size() <= limit) {
      line.push_back(static_cast<char>(c));
    }
  }
  return true; // a CR before the LF stays: the console reads it as white space
}

} // namespace

Application::Application(Options options) : options_(std::move(options)), registry_(&bus_), console_(registry_) {}

std::expected<std::unique_ptr<Application>, std::string> Application::create(Options options) {
  if (instanceExists.exchange(true)) {
    return std::unexpected(
        "an Application exists already: the log, the crash handler and the assertion handler are the process's, so there "
        "is one at a time");
  }
  // From here the object owns the flag: its destructor puts everything back, also when `start` fails.
  std::unique_ptr<Application> application(new Application(std::move(options)));
  if (std::expected<void, std::string> started = application->start(); !started) {
    return std::unexpected(std::move(started.error()));
  }
  return application;
}

Application::~Application() {
  if (logStarted_) {
    logging::info(channel, "shutting down");
  }
  assets_.reset(); // cancels its queued imports and waits for the running ones: they need the jobs
  jobs_.reset();
  profiler::setEnabled(profilerBefore_);
  if (crashOptions_) {
    crash::uninstall();
  }
  if (logStarted_) {
    logging::shutdown();
    logging::setDefaultLevel(levelBefore_);
  }
  instanceExists.store(false);
}

std::expected<void, std::string> Application::start() {
  CommandLine const &commandLine = options_.commandLine;
  profilerBefore_ = profiler::enabled(); // put back by the destructor, whatever the cvars make of it meanwhile

  // 1. The state folder, and the log.
  if (commandLine.stateDirectory) {
    stateDirectory_ = *commandLine.stateDirectory;
  } else if (!options_.stateDirectory.empty()) {
    stateDirectory_ = options_.stateDirectory;
  } else {
    stateDirectory_ = platform::userStateDirectory(options_.application);
  }
  settingsFile_ = stateDirectory_ / "settings.json";
  bindingsFile_ = stateDirectory_ / "bindings.json";

  levelBefore_ = logging::defaultLevel();
  logging::Options logOptions;
  logOptions.application = options_.application;
  logOptions.directory = stateDirectory_ / "logs";
  logOptions.keepFiles = manyLogFiles; // `log.keep_files` prunes below, when it is known
  logOptions.consoleLevel = options_.consoleLevel;
  logFile_ = logging::initialize(logOptions);
  logStarted_ = true;

  // 2. The crash handler, with the default number of reports: a crash while the files are read is reported too, and the
  // number is given again below when the cvar says another.
  if (options_.installCrashHandler) {
    crash::Options crashOptions;
    crashOptions.application = options_.application;
    crashOptions.directory = stateDirectory_ / "crashes";
    crashOptions.buildId = options_.buildId;
    if (crash::install(crashOptions)) {
      crashOptions_ = crashOptions;
      crash::prepareCurrentThread();
    }
  }

  // 3. The engine's own resources, then the base game's files on top of them.
  if (!options_.engineDirectory.empty()) {
    std::expected<vfs::Report, vfs::Error> mounted =
        vfs_.mount("engine", vfs::directorySource(options_.engineDirectory), vfs::Limits::trusted());
    if (!mounted) {
      std::string message = std::format("cannot mount the engine's resources at {}: {}", options_.engineDirectory.string(),
                                        mounted.error().message);
      logging::error(channel, "{}", message);
      return std::unexpected(std::move(message));
    }
    logging::info(channel, "engine resources: {}, {} files", options_.engineDirectory.string(), vfs_.fileCount());
    logSkipped("engine", mounted->skipped);
  }
  if (!options_.baseDirectory.empty()) {
    std::expected<vfs::Report, vfs::Error> mounted =
        vfs_.mount("base", vfs::directorySource(options_.baseDirectory), vfs::Limits::trusted());
    if (!mounted) {
      std::string message = std::format("cannot mount the base game's files at {}: {}", options_.baseDirectory.string(),
                                        mounted.error().message);
      logging::error(channel, "{}", message);
      return std::unexpected(std::move(message));
    }
    logging::info(channel, "base game's files: {}, {} files", options_.baseDirectory.string(), vfs_.fileCount());
    logSkipped("base", mounted->skipped);
  }

  // 4. The cvars, and the layers they are read from, the lowest first.
  core_.emplace(registry_);
  if (options_.defineCvars) {
    options_.defineCvars(registry_);
  }
  readBaseConfig();
  readSettingsFile();
  if (!options_.environmentVariable.empty()) {
    addReport(registry_.applyEnvironment(options_.environmentVariable.c_str()), options_.environmentVariable);
  }
  addReport(registry_.applyAssignments(commandLine.cvars), "command line");

  // 5. What the restart cvars decide, now that they are known.
  registry_.finishStartup();
  core_->apply();
  profiler::configure(core_->profilerConfig());
  logging::pruneFiles(stateDirectory_ / "logs", options_.application, core_->logKeepFiles.get());
  if (crashOptions_ && crashOptions_->keepReports != core_->crashKeepReports.get()) {
    crashOptions_->keepReports = core_->crashKeepReports.get();
    if (!crash::install(*crashOptions_)) {
      crashOptions_.reset();
    }
  }
  jobs_ = std::make_unique<jobs::JobSystem>(core_->workerCount());

  // 6. The asset database: importers and the first scan are the program's (it knows what its assets are).
  assets::DatabaseConfig assetConfig;
  assetConfig.files = &vfs_;
  assetConfig.jobs = jobs_.get();
  assetConfig.cacheDirectory = stateDirectory_ / "cache" / "assets";
  assetConfig.memory = &memory_;
  assetConfig.bus = &bus_;
  // Asked from the job threads, once for each layer: the engine's, the base game's and the editor's layers are not limited (the editor's files
  // are this person's own), a mod's is.
  assetConfig.memoryLimit = [this](std::string_view layer) -> std::uint64_t {
    return layer == "base" || layer == "engine" || layer == editorLayerName ? 0 : core_->assetsModMemoryLimit.get();
  };
  assets_ = std::make_unique<assets::AssetDatabase>(std::move(assetConfig));

  // 7. The mods of the command line.
  for (std::filesystem::path const &folder : commandLine.mods) {
    std::filesystem::path const normal = folder.lexically_normal();
    std::filesystem::path name = normal.filename();
    if (name.empty()) {
      name = normal.parent_path().filename(); // `mods/example/` ends in a separator
    }
    if (name.empty()) {
      addProblem(std::format("--mod {}: the folder has no name to call the mod by", folder.string()));
      continue;
    }
    if (std::expected<vfs::Report, vfs::Error> mounted = mountMod(name.string(), folder); !mounted) {
      problems_.push_back(std::format("--mod {}: {}", folder.string(), mounted.error().message)); // (mountMod logged it)
    }
  }

  // 8. Input: the state listens on the bus, and the bindings file is read before any action is registered, so that each of its
  // entries waits for its action (the engine's, the game's or a mod's) instead of being thrown away.
  input_.connect(bus_);
  readBindingsFile();

  addCommands();
  logging::info(channel, "ready: {} job workers, {} files in {} layers, {} cvars", jobs_->workerCount(),
                vfs_.fileCount(), vfs_.layers().size(), registry_.names({}, true).size());
  tick();
  return {};
}

void Application::addProblem(std::string line) {
  logging::warning(channel, "{}", line);
  problems_.push_back(std::move(line));
}

void Application::addReport(cvar::Report const &report, std::string_view prefix) {
  std::string const lead = prefix.empty() ? std::string() : std::string(prefix) + ": ";
  for (std::string const &line : report.lines) {
    addProblem(lead + line);
  }
  if (report.suppressed > 0) {
    addProblem(std::format("{}... and {} more problems", lead, report.suppressed));
  }
}

void Application::readBaseConfig() {
  std::string const file = std::format("base:{}", baseConfigPath);
  std::expected<std::vector<std::byte>, vfs::Error> bytes = vfs_.read(baseConfigPath);
  if (!bytes) {
    if (bytes.error().code != vfs::ErrorCode::NotFound) {
      addProblem(std::format("{}: {}", file, bytes.error().message));
    }
    return;
  }
  std::string const text(reinterpret_cast<char const *>(bytes->data()), bytes->size());
  cvar::LoadOptions load;
  load.file = file;
  addReport(registry_.loadDocument(cvar::Layer::Base, text, load), {});
}

void Application::readSettingsFile() {
  FileText const file = readTextFile(settingsFile_);
  std::string const name = settingsFile_.string();
  if (!file.found) {
    logging::debug(channel, "no settings file yet: {}", name);
    return;
  }
  if (!file.error.empty()) {
    addProblem(std::format("{}: {}", name, file.error));
    return;
  }
  cvar::LoadOptions load;
  load.file = name;
  addReport(registry_.loadDocument(cvar::Layer::User, file.text, load), {});
}

void Application::readBindingsFile() {
  FileText const file = readTextFile(bindingsFile_);
  std::string const name = bindingsFile_.string();
  if (!file.found) {
    logging::debug(channel, "no bindings file yet: {}", name);
    return;
  }
  if (!file.error.empty()) {
    addProblem(std::format("{}: {}", name, file.error));
    return;
  }
  input::BindingsReport const report = actions_.loadBindings(file.text, name);
  for (std::string const &line : report.problems) {
    addProblem(line);
  }
}

std::expected<vfs::Report, vfs::Error> Application::mountMod(std::string name, std::filesystem::path const &folder) {
  std::expected<vfs::Report, vfs::Error> mounted = vfs_.mount(name, vfs::directorySource(folder), core_->modLimits());
  if (!mounted) {
    logging::warning(channel, "cannot mount the mod {} from {}: {}", name, folder.string(), mounted.error().message);
    return mounted;
  }
  logging::info(channel, "mounted the mod {} from {}: {} files added or replaced", name, folder.string(),
                mounted->changes.size());
  logSkipped(name, mounted->skipped);
  if (assets_) {
    assets_->apply(*mounted); // a no-op until the program has scanned; after that, the mod's files become assets
  }
  return mounted;
}

std::filesystem::path Application::editorLayerDirectory() const { return edit::editorLayerDirectory(stateDirectory_); }

std::expected<vfs::Report, vfs::Error> Application::mountEditorLayer() {
  std::filesystem::path const folder = editorLayerDirectory();
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  if (error) {
    vfs::Error failure;
    failure.message = std::format("cannot make {}: {}", folder.string(), error.message());
    logging::warning(channel, "cannot mount the editor layer: {}", failure.message);
    return std::unexpected(std::move(failure));
  }
  std::expected<vfs::Report, vfs::Error> mounted = vfs_.mount(std::string(editorLayerName), vfs::directorySource(folder), vfs::Limits::trusted());
  if (!mounted) {
    logging::warning(channel, "cannot mount the editor layer from {}: {}", folder.string(), mounted.error().message);
    return mounted;
  }
  logging::info(channel, "mounted the editor layer from {}: {} files added or replaced", folder.string(), mounted->changes.size());
  logEditorFilesReplaced(folder, mounted->changes);
  logSkipped(std::string(editorLayerName), mounted->skipped);
  if (assets_) {
    assets_->apply(*mounted);
  }
  return mounted;
}

vfs::Report Application::rescanFiles() {
  vfs::Report report = vfs_.rescan();
  if (assets_) {
    assets_->apply(report);
  }
  return report;
}

std::expected<std::filesystem::path, std::string> Application::saveSettings() {
  std::expected<void, std::string> const written = writeFileAtomically(stateDirectory_, settingsFile_, registry_.dumpLayer(cvar::Layer::User));
  if (!written) {
    return std::unexpected(written.error());
  }
  logging::info(channel, "settings saved to {}", settingsFile_.string());
  return settingsFile_;
}

std::expected<std::filesystem::path, std::string> Application::saveBindings() {
  std::expected<std::string, std::string> text = actions_.dumpBindings();
  if (!text) {
    return std::unexpected(std::move(text.error()));
  }
  std::expected<void, std::string> const written = writeFileAtomically(stateDirectory_, bindingsFile_, *text);
  if (!written) {
    return std::unexpected(written.error());
  }
  logging::info(channel, "bindings saved to {}", bindingsFile_.string());
  return bindingsFile_;
}

void Application::tick() {
  profiler::markFrame();
  memory_.checkBudgets();
  if (assets_) {
    // Installs the imports that finished, as many as `assets.install_budget_us` allows; their events are delivered just below.
    assets_->update(core_->assetInstallBudget());
  }
  // A new input frame opens before the events of the window are delivered into it: the edges of the last one are gone, the levels stay.
  input_.beginFrame();
  bus_.dispatch();
}

void Application::addCommands() {
  bool const added =
      console_.addCommand("quit", "quit", "Stop reading commands.",
                          [this](std::span<std::string const> arguments) {
                            if (!arguments.empty()) {
                              return cvar::CommandResult{false, "quit takes no arguments"};
                            }
                            requestQuit();
                            return cvar::CommandResult{};
                          }) &&
      console_.addCommand("save", "save", "Write the settings you changed to the user's settings file.",
                          [this](std::span<std::string const> arguments) {
                            if (!arguments.empty()) {
                              return cvar::CommandResult{false, "save takes no arguments"};
                            }
                            std::expected<std::filesystem::path, std::string> saved = saveSettings();
                            if (!saved) {
                              return cvar::CommandResult{false, std::move(saved.error())};
                            }
                            return cvar::CommandResult{true, std::format("saved {}", saved->string())};
                          }) &&
      console_.addCommand("status", "status", "Show the folders, the workers and the file layers of this run.",
                          [this](std::span<std::string const> arguments) {
                            if (!arguments.empty()) {
                              return cvar::CommandResult{false, "status takes no arguments"};
                            }
                            return cvar::CommandResult{true, status()};
                          }) &&
      console_.addCommand("profile", app::profileUsage,
                          "Show what the profiler recorded, or write it as a trace. Turn it on with profiler.enabled.",
                          [this](std::span<std::string const> arguments) {
                            return profileCommand(arguments, stateDirectory_ / "profiles", options_.application);
                          }) &&
      console_.addCommand("memory", app::memoryUsage,
                          "Show what the process holds and the tracked memory categories with their limits and budgets.",
                          [this](std::span<std::string const> arguments) { return memoryCommand(arguments, memory_); }) &&
      console_.addCommand("assets", app::assetsUsage,
                          "Show the assets and what the imports have done, queue imports, rescan the files, clean the cache.",
                          [this](std::span<std::string const> arguments) {
                            return assetsCommand(arguments, *assets_, vfs_);
                          });
  ENGINE_CHECK(added, "the application's console commands could not be added");
}

void Application::runConsole(std::istream &in, std::ostream &out) {
  std::string line;
  while (!quit_ && readLine(in, line, cvar::Console::maxLineBytes)) {
    cvar::CommandResult const result = console_.execute(line);
    std::string_view text = result.text;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
      text.remove_suffix(1);
    }
    if (!result.ok) {
      out << "error: " << text << '\n';
    } else if (!text.empty()) {
      out << text << '\n';
    }
    out.flush();
    tick();
  }
}

std::string Application::status() const {
  std::string text;
  text += std::format("application: {}\n", options_.application);
  text += std::format("build: {}\n", options_.buildId.empty() ? "unknown" : options_.buildId);
  text += std::format("state directory: {}\n", stateDirectory_.string());
  text += std::format("log file: {}\n", logFile_.empty() ? "none" : logFile_.string());
  text += std::format("settings file: {}\n", settingsFile_.string());
  if (crashOptions_) {
    text += std::format("crash reports: {}, keeping {}\n", crashOptions_->directory.string(), crashOptions_->keepReports);
  } else {
    text += "crash reports: not installed\n";
  }
  text += std::format("job workers: {}\n", jobs_ ? jobs_->workerCount() : 0u);
  text += std::format("profiler: {}\n", profiler::enabled() ? "on" : "off");
  if (std::optional<platform::ProcessMemory> const process = platform::processMemory()) {
    std::size_t const categories = memory_.snapshot().size();
    text += std::format("memory: {} resident, {} tracked in {} {}\n", memory::formatBytes(process->residentBytes),
                        memory::formatBytes(memory_.liveBytes()), categories, categories == 1 ? "category" : "categories");
  }

  std::string layers;
  for (std::string const &layer : vfs_.layers()) {
    layers += layers.empty() ? "" : ", ";
    layers += layer;
  }
  text += std::format("files: {} in {} layers{}{}\n", vfs_.fileCount(), vfs_.layers().size(), layers.empty() ? "" : ": ",
                      layers);
  if (assets_) {
    assets::DatabaseStats const stats = assets_->stats();
    text += std::format("assets: {} ({} ready, {} pending, {} importing, {} failed)\n", stats.assets, stats.ready,
                        stats.pending, stats.importing, stats.failed);
  }
  text += std::format("cvars: {} defined\n", registry_.names({}, true).size());

  // Names that the files or the command line gave and no cvar has (yet): a typo, or a cvar that is defined later.
  std::set<std::string> unknown;
  for (cvar::Layer const layer : {cvar::Layer::Base, cvar::Layer::User, cvar::Layer::Override}) {
    for (std::string const &name : registry_.undefinedNames(layer)) {
      unknown.insert(name);
    }
  }
  if (!unknown.empty()) {
    std::string names;
    for (std::string const &name : unknown) {
      names += names.empty() ? "" : ", ";
      names += name;
    }
    text += std::format("names no cvar has (yet): {}\n", names);
  }
  text.pop_back(); // the lines are joined by line ends, none after the last: the log and the console add their own
  return text;
}

} // namespace app
