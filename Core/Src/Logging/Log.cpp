#include "Logging/Log.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <system_error>
#include <thread>

#include "Platform/Directories.hpp"
#include "Platform/Thread.hpp"

namespace logging {

namespace {

using Clock = std::chrono::steady_clock;

struct State {
  State() : console(std::make_shared<ConsoleSink>()), recent(std::make_shared<MemorySink>(512)) {
    sinks.push_back(console);
    sinks.push_back(recent);
  }

  // Taken for every line: keeps the sinks' view of the log in one order, and keeps a sink from being called by two
  // threads at once. Never held while formatting, and never while an assertion could fire (an assertion writes to
  // the log).
  std::mutex dispatchMutex;
  std::vector<std::shared_ptr<Sink>> sinks;
  std::uint64_t nextSequence = 0;
  Clock::time_point const start = Clock::now();

  std::shared_ptr<ConsoleSink> const console;
  std::shared_ptr<MemorySink> const recent;
  std::shared_ptr<FileSink> file;

  std::mutex registryMutex;
  std::map<std::string, std::unique_ptr<detail::ChannelState>, std::less<>> channels;
  std::atomic<Level> defaultLevel{Level::Info};

  std::atomic<std::uint64_t> totals[messageLevelCount] = {};
  std::atomic<std::uint64_t> dropped{0};

  std::mutex setupMutex; // initialize and shutdown
  assertion::Handler previousHandler = nullptr;
};

// The state is made on first use and never destroyed, so that a line written while the program ends (from a static
// destructor, or from a thread that outlives main) still finds a log.
State &state() {
  static State *const instance = new State;
  return *instance;
}

// Set while this thread is inside a sink's write.
thread_local bool dispatching = false;

struct DispatchScope {
  DispatchScope() { dispatching = true; }
  ~DispatchScope() { dispatching = false; }
};

std::string_view threadLabel() {
  std::string_view const name = platform::currentThreadName();
  if (!name.empty()) {
    return name;
  }
  thread_local char buffer[24];
  thread_local std::size_t length = 0;
  if (length == 0) {
    static std::atomic<unsigned> next{0};
    auto const result = std::format_to_n(buffer, sizeof(buffer) - 1, "thread-{}", next.fetch_add(1));
    length = static_cast<std::size_t>(result.out - buffer);
  }
  return {buffer, length};
}

char const *levelLabel(Level level) noexcept {
  switch (level) {
  case Level::Trace:
    return "TRACE";
  case Level::Debug:
    return "DEBUG";
  case Level::Info:
    return "INFO";
  case Level::Warning:
    return "WARN";
  case Level::Error:
    return "ERROR";
  case Level::Fatal:
    return "FATAL";
  case Level::Off:
    break;
  }
  return "?";
}

bool equalsIgnoringCase(std::string_view a, std::string_view b) noexcept {
  return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

std::string_view trimmed(std::string_view text) noexcept {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  return text;
}

// Deletes the oldest of this application's log files until `keep` are left (their names sort by date). Returns how many
// it deleted.
std::size_t removeOldLogs(std::filesystem::path const &directory, std::string const &application, std::size_t keep) {
  std::string const prefix = application + "-";
  std::vector<std::filesystem::path> logs;
  std::error_code error;
  for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    std::string const name = it->path().filename().string();
    if (name.starts_with(prefix) && name.ends_with(".log") && it->is_regular_file(error)) {
      logs.push_back(it->path());
    }
  }
  std::ranges::sort(logs);
  std::size_t removed = 0;
  for (std::size_t i = 0; i + keep < logs.size(); ++i) {
    std::error_code removeError;
    if (std::filesystem::remove(logs[i], removeError)) {
      ++removed;
    }
  }
  return removed;
}

std::filesystem::path uniqueLogPath(std::filesystem::path const &directory, std::string const &application) {
  auto const now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  std::string const stem = std::format("{}-{:%Y%m%d-%H%M%S}", application, now);
  std::error_code error;
  std::filesystem::path path = directory / (stem + ".log");
  for (int attempt = 2; std::filesystem::exists(path, error) && attempt < 1000; ++attempt) {
    path = directory / std::format("{}-{}.log", stem, attempt);
  }
  return path;
}

Channel const logChannel{"log"};
Channel const assertChannel{"assert"};

void handleAssertion(assertion::Failure const &failure) {
  if (!reportAssertion(failure)) {
    assertion::terminate(failure); // came from inside a sink: the log is not available, so say it on standard error
  }
  std::abort();
}

} // namespace

// ---- Levels ---------------------------------------------------------------------------------------------------------

std::string_view levelName(Level level) noexcept {
  switch (level) {
  case Level::Trace:
    return "trace";
  case Level::Debug:
    return "debug";
  case Level::Info:
    return "info";
  case Level::Warning:
    return "warning";
  case Level::Error:
    return "error";
  case Level::Fatal:
    return "fatal";
  case Level::Off:
    return "off";
  }
  return "?";
}

std::optional<Level> parseLevel(std::string_view text) noexcept {
  for (Level const level :
       {Level::Trace, Level::Debug, Level::Info, Level::Warning, Level::Error, Level::Fatal, Level::Off}) {
    if (equalsIgnoringCase(text, levelName(level))) {
      return level;
    }
  }
  if (equalsIgnoringCase(text, "warn")) {
    return Level::Warning;
  }
  return std::nullopt;
}

// ---- Channels -------------------------------------------------------------------------------------------------------

namespace detail {

ChannelState *intern(std::string_view name) {
  // Checked before the lock is taken: a failed assertion writes to the log, and that finds channels.
  ENGINE_CHECK(!name.empty(), "a log channel needs a name");
  State &s = state();
  std::lock_guard lock(s.registryMutex);
  auto it = s.channels.find(name);
  if (it == s.channels.end()) {
    it = s.channels.emplace(std::string(name), std::make_unique<ChannelState>(name, s.defaultLevel.load())).first;
  }
  return it->second.get();
}

} // namespace detail

void Channel::setLevel(Level level) const noexcept {
  state->level.store(level, std::memory_order_relaxed);
  state->explicitLevel.store(true, std::memory_order_relaxed);
}

void Channel::resetLevel() const noexcept {
  state->explicitLevel.store(false, std::memory_order_relaxed);
  state->level.store(logging::state().defaultLevel.load(), std::memory_order_relaxed);
}

std::uint64_t Channel::count(Level level) const noexcept {
  return level < Level::Off ? state->counts[static_cast<std::size_t>(level)].load(std::memory_order_relaxed) : 0;
}

void setDefaultLevel(Level level) noexcept {
  State &s = state();
  std::lock_guard lock(s.registryMutex);
  s.defaultLevel.store(level);
  for (auto &[name, channel] : s.channels) {
    if (!channel->explicitLevel.load(std::memory_order_relaxed)) {
      channel->level.store(level, std::memory_order_relaxed);
    }
  }
}

Level defaultLevel() noexcept { return state().defaultLevel.load(); }

void setLevel(std::string_view channel, Level level) { Channel(channel).setLevel(level); }

std::vector<std::string> channelNames() {
  State &s = state();
  std::lock_guard lock(s.registryMutex);
  std::vector<std::string> names;
  names.reserve(s.channels.size());
  for (auto const &entry : s.channels) {
    names.push_back(entry.first);
  }
  return names;
}

std::vector<std::string> applyLevelSpec(std::string_view spec) {
  std::vector<std::string> rejected;
  while (!spec.empty()) {
    std::size_t const comma = spec.find(',');
    std::string_view const part = trimmed(spec.substr(0, comma));
    spec = comma == std::string_view::npos ? std::string_view() : spec.substr(comma + 1);
    if (part.empty()) {
      continue;
    }
    std::size_t const equals = part.find('=');
    if (equals == std::string_view::npos) {
      if (std::optional<Level> const level = parseLevel(part)) {
        setDefaultLevel(*level);
      } else {
        rejected.emplace_back(part);
      }
      continue;
    }
    std::string_view const name = trimmed(part.substr(0, equals));
    std::optional<Level> const level = parseLevel(trimmed(part.substr(equals + 1)));
    if (!name.empty() && level) {
      setLevel(name, *level);
    } else {
      rejected.emplace_back(part);
    }
  }
  return rejected;
}

std::uint64_t totalCount(Level level) noexcept {
  return level < Level::Off ? state().totals[static_cast<std::size_t>(level)].load(std::memory_order_relaxed) : 0;
}

std::uint64_t droppedCount() noexcept { return state().dropped.load(std::memory_order_relaxed); }

// ---- Writing --------------------------------------------------------------------------------------------------------

std::string formatLine(Record const &record) {
  return std::format("[{:>9.3f}] {:<5} [{}] ({}) {}", record.seconds, levelLabel(record.level), record.channel,
                     record.thread, record.message);
}

void write(Channel channel, Level level, std::string_view message) {
  if (level >= Level::Off) {
    // Always checked: Off is no index into the counts below. A handler may return, so the line is left unwritten.
    ENGINE_CHECK(false, "a message cannot have the level Off");
    return;
  }
  if (!channel.enabled(level)) {
    return;
  }
  State &s = state();
  if (dispatching) {
    s.dropped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  std::size_t const index = static_cast<std::size_t>(level);
  channel.state->counts[index].fetch_add(1, std::memory_order_relaxed);
  s.totals[index].fetch_add(1, std::memory_order_relaxed);

  std::string_view const thread = threadLabel();
  std::lock_guard lock(s.dispatchMutex);
  DispatchScope scope;
  Record const record{level,
                      s.nextSequence++,
                      std::chrono::duration<double>(Clock::now() - s.start).count(),
                      channel.name(),
                      thread,
                      message};
  for (std::shared_ptr<Sink> const &sink : s.sinks) {
    if (level >= sink->minimum()) {
      sink->write(record);
    }
  }
}

void addSink(std::shared_ptr<Sink> sink) {
  if (sink == nullptr || dispatching) {
    // The second would hang on the lock below, which this very thread holds.
    ENGINE_CHECK(false, sink == nullptr ? "a null sink cannot be added" : "a sink cannot change the sinks");
    return;
  }
  State &s = state();
  std::lock_guard lock(s.dispatchMutex);
  s.sinks.push_back(std::move(sink));
}

bool removeSink(Sink const *sink) {
  if (dispatching) {
    ENGINE_CHECK(false, "a sink cannot change the sinks");
    return false;
  }
  State &s = state();
  std::lock_guard lock(s.dispatchMutex);
  auto const found =
      std::ranges::find_if(s.sinks, [sink](std::shared_ptr<Sink> const &held) { return held.get() == sink; });
  if (found == s.sinks.end()) {
    return false;
  }
  (*found)->flush();
  s.sinks.erase(found);
  return true;
}

void flush() {
  if (dispatching) {
    return;
  }
  State &s = state();
  std::lock_guard lock(s.dispatchMutex);
  for (std::shared_ptr<Sink> const &sink : s.sinks) {
    sink->flush();
  }
}

bool tryFlush(std::chrono::milliseconds wait) {
  if (dispatching) {
    return false;
  }
  State &s = state();
  std::unique_lock lock(s.dispatchMutex, std::defer_lock);
  Clock::time_point const deadline = Clock::now() + wait;
  while (!lock.try_lock()) {
    if (Clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  for (std::shared_ptr<Sink> const &sink : s.sinks) {
    sink->flush();
  }
  return true;
}

std::filesystem::path currentFile() {
  State &s = state();
  std::unique_lock lock(s.setupMutex, std::try_to_lock);
  return lock.owns_lock() && s.file ? s.file->path() : std::filesystem::path();
}

ConsoleSink &console() noexcept { return *state().console; }

MemorySink &recent() noexcept { return *state().recent; }

// ---- The sinks ------------------------------------------------------------------------------------------------------

void ConsoleSink::write(Record const &record) {
  std::string line = formatLine(record);
  line += '\n';
  std::fwrite(line.data(), 1, line.size(), stderr);
}

FileSink::FileSink(std::filesystem::path file, Level minimum)
    : Sink(minimum), location(std::move(file)), stream(location, std::ios::binary | std::ios::trunc),
      lastFlush(Clock::now()) {
  open = stream.is_open();
}

void FileSink::write(Record const &record) {
  if (!open) {
    return;
  }
  std::string line = formatLine(record);
  line += '\n';
  stream.write(line.data(), static_cast<std::streamsize>(line.size()));
  Clock::time_point const now = Clock::now();
  if (record.level >= Level::Warning || now - lastFlush >= std::chrono::seconds(1)) {
    stream.flush();
    lastFlush = now;
  }
}

void FileSink::flush() {
  if (open) {
    stream.flush();
    lastFlush = Clock::now();
  }
}

MemorySink::MemorySink(std::size_t capacityInLines, Level minimum)
    : Sink(minimum), capacity(std::max<std::size_t>(capacityInLines, 1)) {}

void MemorySink::write(Record const &record) {
  Entry entry{record.level,
              record.sequence,
              record.seconds,
              std::string(record.channel),
              std::string(record.thread),
              std::string(record.message)};
  std::lock_guard lock(mutex);
  if (stored.size() >= capacity) {
    stored.pop_front();
  }
  stored.push_back(std::move(entry));
}

std::vector<MemorySink::Entry> MemorySink::entries() const {
  std::lock_guard lock(mutex);
  return {stored.begin(), stored.end()};
}

std::optional<std::vector<MemorySink::Entry>> MemorySink::tryEntries() const {
  std::unique_lock lock(mutex, std::try_to_lock);
  if (!lock.owns_lock()) {
    return std::nullopt;
  }
  return std::vector<Entry>(stored.begin(), stored.end());
}

std::size_t MemorySink::size() const {
  std::lock_guard lock(mutex);
  return stored.size();
}

void MemorySink::clear() {
  std::lock_guard lock(mutex);
  stored.clear();
}

std::string MemorySink::text() const {
  std::string text;
  std::lock_guard lock(mutex);
  for (Entry const &entry : stored) {
    text += formatLine({entry.level, entry.sequence, entry.seconds, entry.channel, entry.thread, entry.message});
    text += '\n';
  }
  return text;
}

// ---- Setting up -----------------------------------------------------------------------------------------------------

std::size_t pruneFiles(std::filesystem::path const &directory, std::string const &application, std::size_t keep) {
  return removeOldLogs(directory, application, keep);
}

std::filesystem::path initialize(Options const &options) {
  shutdown();
  State &s = state();

  if (char const *spec = std::getenv("ENGINE_LOG"); spec != nullptr) {
    for (std::string const &part : applyLevelSpec(spec)) {
      warning(logChannel, "ENGINE_LOG: cannot read \"{}\"", part);
    }
  }
  s.console->setMinimum(options.consoleLevel);

  std::filesystem::path directory = options.directory;
  if (directory.empty()) {
    directory = platform::userStateDirectory(options.application) / "logs";
  }
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  removeOldLogs(directory, options.application, std::max<std::size_t>(options.keepFiles, 1) - 1);

  std::filesystem::path path = uniqueLogPath(directory, options.application);
  auto file = std::make_shared<FileSink>(path);
  if (file->isOpen()) {
    std::lock_guard lock(s.setupMutex);
    s.file = file;
    addSink(file);
  } else {
    warning(logChannel, "cannot open the log file {}", path.string());
    path.clear();
  }

  {
    std::lock_guard lock(s.setupMutex);
    s.previousHandler = assertion::setHandler(&handleAssertion);
  }

  auto const now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  info(logChannel, "{} started {:%Y-%m-%d %H:%M:%S} UTC, {}, {}-bit, {}", options.application, now,
#ifdef NDEBUG
       "release",
#else
       "debug",
#endif
       sizeof(void *) * 8, __VERSION__);
  if (!path.empty()) {
    info(logChannel, "log file: {}", path.string());
  }
  return path;
}

void shutdown() {
  State &s = state();
  std::shared_ptr<FileSink> file;
  assertion::Handler previous = nullptr;
  {
    std::lock_guard lock(s.setupMutex);
    file = std::move(s.file);
    previous = std::exchange(s.previousHandler, nullptr);
  }
  if (previous != nullptr && assertion::handler() == &handleAssertion) {
    assertion::setHandler(previous);
  }
  if (file) {
    info(logChannel, "log closed");
    removeSink(file.get());
  }
}

bool reportAssertion(assertion::Failure const &failure) {
  if (dispatching) {
    return false;
  }
  write(assertChannel, Level::Fatal, assertion::describe(failure));
  flush();
  return true;
}

} // namespace logging
