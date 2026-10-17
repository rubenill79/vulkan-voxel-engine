#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Assert/Assert.hpp"

/**
 * @brief The engine's log: one global stream of lines that every part of the program writes to and any number of sinks
 * read from.
 *
 * A line has a **level**, a **channel** (a named part of the program: `jobs`, `vfs`, `vulkan.validation`), the name of
 * the thread that wrote it, the time since the program started, and a text. Each channel has its own level threshold,
 * checked before the text is even formatted, so a `trace` that is switched off costs one atomic load.
 *
 * ```cpp
 * namespace {
 * logging::Channel const channel{"vfs"};            // made once, found by name; the same name is the same channel
 * }
 * logging::info(channel, "mounted {} with {} files", name, count);
 * ```
 *
 * The log is global on purpose: a line has to be writable from anywhere, including from a graphics driver's thread and
 * from inside a failing assertion. It works from the first use, before `initialize`, with a console sink (and a ring
 * of the recent lines); `initialize` adds the file of this run and makes a failed assertion end up in it.
 *
 * **The Vulkan validation layer.** Its callback has the text already made, and the text may hold braces, so it goes in
 * through `write`, which never reads its text as a format string, and the callback may be called from any thread:
 *
 * ```cpp
 * logging::Channel const validation{"vulkan.validation"};
 * logging::write(validation, level, callbackData->pMessage);   // level from the severity bits
 * ```
 *
 * Every message that gets through its channel's threshold is counted per channel and level (`Channel::count`), which is
 * how a scripted run can end by checking that there were no validation errors.
 *
 * Nothing here may influence deterministic code: what is logged is never an input, and a line never changes a result.
 */
namespace logging {

enum class Level : std::uint8_t {
  Trace,
  Debug,
  Info,
  Warning,
  Error,
  Fatal,
  Off, ///< Only as a threshold (a channel or a sink that lets nothing through); a message never has it.
};

/** @brief How many levels a message can have (every level but `Off`). */
inline constexpr std::size_t messageLevelCount = 6;

/** @brief The level's name in lower case: `trace`, `debug`, `info`, `warning`, `error`, `fatal`, `off`. */
std::string_view levelName(Level level) noexcept;

/** @brief A level from its name, ignoring case; `warn` is accepted for `warning`. Empty if the text is no level. */
std::optional<Level> parseLevel(std::string_view text) noexcept;

namespace detail {

struct ChannelState {
  ChannelState(std::string_view channelName, Level initial) : name(channelName), level(initial) {}

  std::string const name;
  std::atomic<Level> level;
  std::atomic<bool> explicitLevel{false}; ///< Set by `setLevel`: the channel no longer follows the default level.
  std::atomic<std::uint64_t> counts[messageLevelCount] = {};
};

/** @brief The record of the channel with this name, made on the first call. It lives until the program ends. */
ChannelState *intern(std::string_view name);

} // namespace detail

/**
 * @brief A named part of the program that writes lines, and the level from which they are let through.
 *
 * A value that is cheap to copy and to keep in a namespace-scope `const`: it only points at the record the log keeps
 * for the name, so two `Channel{"jobs"}` are the same channel, in whichever file they were made.
 */
class Channel {
public:
  /** @param name Non-empty. Lower case words separated by dots by convention: `render.frame`, `vulkan.validation`. */
  explicit Channel(std::string_view name) : state(detail::intern(name)) {}

  std::string_view name() const noexcept { return state->name; }

  /** @brief The lowest level that gets through. */
  Level level() const noexcept { return state->level.load(std::memory_order_relaxed); }

  /** @brief Whether a message of this level would be written: the test to make before building an expensive text. */
  bool enabled(Level level) const noexcept { return level >= this->level(); }

  /**
   * @brief Set the threshold of this channel. From then on it ignores `setDefaultLevel`, until `resetLevel`.
   *
   * `const` because a `Channel` is a handle: it is the channel's record, shared by every copy, that changes.
   */
  void setLevel(Level level) const noexcept;

  /** @brief Give the channel the default level again, and let it follow it. */
  void resetLevel() const noexcept;

  /** @brief How many messages of this level were written to this channel, those held back by its threshold excluded. */
  std::uint64_t count(Level level) const noexcept;

  friend bool operator==(Channel const &, Channel const &) noexcept = default;

private:
  detail::ChannelState *state;

  friend void write(Channel channel, Level level, std::string_view message);
};

/**
 * @brief Write one line. The text is taken as it is, never as a format string, so it can hold anything.
 *
 * Does nothing if the channel's threshold is above `level`. Safe to call from any thread at any time (also while
 * another thread adds a sink, and from a driver's callback). A call made from inside a sink is dropped, to rule out a
 * deadlock, and counted in `droppedCount`. `level` must not be `Off`.
 */
void write(Channel channel, Level level, std::string_view message);

/** @brief Write a line made with `std::format` (checked at compile time), if the channel lets the level through. */
template <typename... Args>
void log(Channel channel, Level level, std::format_string<Args...> format, Args &&...args) {
  if (channel.enabled(level)) {
    write(channel, level, std::format(format, std::forward<Args>(args)...));
  }
}

template <typename... Args>
void trace(Channel channel, std::format_string<Args...> format, Args &&...args) {
  log(channel, Level::Trace, format, std::forward<Args>(args)...);
}

template <typename... Args>
void debug(Channel channel, std::format_string<Args...> format, Args &&...args) {
  log(channel, Level::Debug, format, std::forward<Args>(args)...);
}

template <typename... Args>
void info(Channel channel, std::format_string<Args...> format, Args &&...args) {
  log(channel, Level::Info, format, std::forward<Args>(args)...);
}

template <typename... Args>
void warning(Channel channel, std::format_string<Args...> format, Args &&...args) {
  log(channel, Level::Warning, format, std::forward<Args>(args)...);
}

template <typename... Args>
void error(Channel channel, std::format_string<Args...> format, Args &&...args) {
  log(channel, Level::Error, format, std::forward<Args>(args)...);
}

template <typename... Args>
void fatal(Channel channel, std::format_string<Args...> format, Args &&...args) {
  log(channel, Level::Fatal, format, std::forward<Args>(args)...);
}

// ---- Levels ---------------------------------------------------------------------------------------------------------

/** @brief The threshold of the channels without one of their own (`Info` at first). Later channels follow it too. */
void setDefaultLevel(Level level) noexcept;

/** @brief The threshold the channels without one of their own have now. */
Level defaultLevel() noexcept;

/** @brief Set a channel's threshold by name, making the channel if nobody has yet. */
void setLevel(std::string_view channel, Level level);

/** @brief Every channel made so far, sorted by name. */
std::vector<std::string> channelNames();

/**
 * @brief Set thresholds from a text like `debug,render=trace,jobs=off`: a bare level is the default, `name=level` is a
 * channel's.
 * @return The parts it could not understand (none, if all went well), so that the caller can say so.
 */
std::vector<std::string> applyLevelSpec(std::string_view spec);

/** @brief How many messages of this level were written, over all channels. */
std::uint64_t totalCount(Level level) noexcept;

/** @brief How many messages were dropped because they were written from inside a sink. */
std::uint64_t droppedCount() noexcept;

// ---- Sinks ----------------------------------------------------------------------------------------------------------

/** @brief One line, as the sinks get it. The views are valid only during the call. */
struct Record {
  Level level;
  std::uint64_t sequence;  ///< 0, 1, 2... in the order the sinks saw the lines.
  double seconds;          ///< Since the log was first used.
  std::string_view channel;
  std::string_view thread; ///< The name given with `platform::setCurrentThreadName`, or `thread-N`.
  std::string_view message;
};

/** @brief A record as one text, without the line break at the end: `[   12.345] WARN  [jobs] (worker-2) text`. */
std::string formatLine(Record const &record);

/**
 * @brief Where lines go.
 *
 * `write` is called with the log's lock held: one line at a time, in order, from whichever thread wrote it. A sink
 * must not throw, must not write to the log and must not add or remove sinks (the line would be dropped, or an
 * assertion fires), and should be quick.
 */
class Sink {
public:
  explicit Sink(Level minimum = Level::Trace) noexcept : minimumLevel(minimum) {}
  virtual ~Sink() = default;
  Sink(Sink const &) = delete;
  Sink &operator=(Sink const &) = delete;

  virtual void write(Record const &record) = 0;
  virtual void flush() {}

  /** @brief The sink only gets lines of at least this level, whatever the channels let through. */
  Level minimum() const noexcept { return minimumLevel.load(std::memory_order_relaxed); }
  void setMinimum(Level level) noexcept { minimumLevel.store(level, std::memory_order_relaxed); }

private:
  std::atomic<Level> minimumLevel;
};

/** @brief Standard error, one line per record. */
class ConsoleSink final : public Sink {
public:
  explicit ConsoleSink(Level minimum = Level::Info) noexcept : Sink(minimum) {}
  void write(Record const &record) override;
};

/** @brief A file, one line per record. Flushed at once from `Warning` up, and otherwise at least once a second. */
class FileSink final : public Sink {
public:
  /** @brief Opens (and empties) the file; `isOpen` says whether that worked. */
  explicit FileSink(std::filesystem::path file, Level minimum = Level::Trace);

  bool isOpen() const noexcept { return open; }
  std::filesystem::path const &path() const noexcept { return location; }

  void write(Record const &record) override;
  void flush() override;

private:
  std::filesystem::path location;
  std::ofstream stream;
  bool open = false;
  std::chrono::steady_clock::time_point lastFlush;
};

/**
 * @brief The last lines kept in memory, for the editor's console, a crash report, or a test that wants to see what was
 * logged. Its own readers may be on any thread.
 */
class MemorySink final : public Sink {
public:
  struct Entry {
    Level level;
    std::uint64_t sequence;
    double seconds;
    std::string channel;
    std::string thread;
    std::string message;
  };

  /** @param capacity The most lines kept; the oldest go first. */
  explicit MemorySink(std::size_t capacity = 512, Level minimum = Level::Trace);

  void write(Record const &record) override;

  std::vector<Entry> entries() const;

  /** @brief `entries`, or nothing if another thread holds the sink right now: a crash handler must not wait. */
  std::optional<std::vector<Entry>> tryEntries() const;
  std::size_t size() const;
  void clear();

  /** @brief Every kept line formatted as `formatLine` does, one per line of text. */
  std::string text() const;

private:
  mutable std::mutex mutex;
  std::deque<Entry> stored;
  std::size_t const capacity;
};

/** @brief Add a sink. Lines written from now on reach it. The log shares ownership. */
void addSink(std::shared_ptr<Sink> sink);

/** @brief Remove a sink (flushing it first). False if it was not there. */
bool removeSink(Sink const *sink);

/** @brief Flush every sink. */
void flush();

/**
 * @brief `flush`, but giving up if the log's lock cannot be had within `wait`.
 *
 * For a crash handler: the thread that crashed may be holding the lock (it crashed inside a sink), and waiting for it
 * would hang the report. False if it gave up, in which case nothing was flushed and writing to the log would hang too.
 */
bool tryFlush(std::chrono::milliseconds wait);

/** @brief The file of this run's log (`initialize`), or empty if there is none or the setup is busy. Never waits. */
std::filesystem::path currentFile();

/** @brief Adds a sink for a scope: a test that wants to read what a piece of code logs. */
class ScopedSink {
public:
  explicit ScopedSink(std::shared_ptr<Sink> sink) : held(std::move(sink)) { addSink(held); }
  ~ScopedSink() { removeSink(held.get()); }
  ScopedSink(ScopedSink const &) = delete;
  ScopedSink &operator=(ScopedSink const &) = delete;

private:
  std::shared_ptr<Sink> held;
};

/** @brief The sink that exists from the start. Change its level, or silence it with `Level::Off`. */
ConsoleSink &console() noexcept;

/** @brief The sink that exists from the start and keeps the last 512 lines, whatever else is set up. */
MemorySink &recent() noexcept;

// ---- Setting up -----------------------------------------------------------------------------------------------------

struct Options {
  /** The program's name: the files are `<application>-<date>-<time>.log`, and the default folder is named for it. */
  std::string application = "engine";
  /** Where the log files go. Empty: `platform::userStateDirectory(application) / "logs"`. */
  std::filesystem::path directory;
  /** How many log files to keep, this run's included; older ones are deleted. At least one is kept. */
  std::size_t keepFiles = 8;
  /** The console shows lines from this level up (`Off`: none). */
  Level consoleLevel = Level::Info;
};

/**
 * @brief Delete the oldest log files of this application so that at most `keep` are left.
 *
 * `initialize` does this when it starts a file, with its `keepFiles`. A program that only learns the number later (it
 * comes from its settings, which are read after the log has started) calls this itself. Only files named
 * `<application>-*.log` in `directory` count, the newest by name are kept (the names carry the date), other files stay,
 * and a directory that does not exist has no logs. Unlike `initialize` it does not keep one back: `keep` may be 0.
 *
 * @return How many were deleted.
 */
std::size_t pruneFiles(std::filesystem::path const &directory, std::string const &application, std::size_t keep);

/**
 * @brief Start a run's file log, and make failed assertions end up in the log before the program stops.
 *
 * Also reads the environment variable `ENGINE_LOG` as a level spec (`applyLevelSpec`), so that a level can be changed
 * without rebuilding. Calling it again starts a new file.
 *
 * @return The log file, or empty if it could not be made (the console and the ring keep working).
 */
std::filesystem::path initialize(Options const &options = {});

/** @brief Flush and close the run's file and put the assertion handler back. Lines still reach the console. */
void shutdown();

/**
 * @brief Write a failed assertion to the log as a `Fatal` line on the channel `assert`, and flush.
 *
 * What the handler `initialize` installs does first (it then aborts). False if it could not, because the failure came
 * from inside a sink.
 */
bool reportAssertion(assertion::Failure const &failure);

} // namespace logging
