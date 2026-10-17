#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "Events/EventBus.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

/**
 * @brief Settings the program can read from anywhere and a person can change while it runs.
 *
 * A **cvar** has a name (`area.name`, lower case, digits and `_`), a type from the serialization layer's descriptors
 * (a bool, a number, a string, an enum, or a vector of numbers), a default made in code, and a help text. The
 * `Registry` is made by the application and passed to whoever defines cvars (no global): a subsystem calls `define`
 * once and keeps the `Cvar<T>` it gets back, which reads the value from any thread without a lock.
 *
 * The value comes from the first of four **layers** that has one: the command line and the environment (`Override`),
 * the user's file (`User`), the base game's file (`Base`), and the default in code. `set` writes the user layer, so
 * `reset` returns to what the lower layers say, and `dumpLayer(Layer::User)` writes only what the user changed.
 * A value given before its cvar is defined (the files are read at start-up, before the subsystems define theirs) is
 * kept and applied when the definition comes.
 *
 * **Threads.** Reads through a handle are for any thread (a number is an atomic; a string or a vector is copied under
 * a short lock). Everything else on the registry (defining, setting, loading, asking for text) belongs to the thread
 * that made it, as the event bus does, and asserts in debug builds. A change is announced as one `Changed` event on the
 * registry's bus at the next `dispatch()`.
 *
 * **Restart cvars** (`Meta::restart`) are read once, at start-up (a worker count, how many log files to keep). After
 * `finishStartup()` a change is stored and shown but not used: the handle keeps the value in use, `Info::wanted` says
 * what the next run will use, and the event says `pendingRestart`.
 *
 * A cvar is never an input to deterministic code (Docs/adr/002-determinism.md) unless its value is saved with the data
 * that depends on it.
 */
namespace cvar {

enum class Layer : std::uint8_t {
  Default,  ///< The value given in code to `define`. Not a file: nothing loads into it.
  Base,     ///< The base game's file.
  User,     ///< The user's file, and what `set` changes.
  Override, ///< The command line and the environment: the last word.
};

inline constexpr std::size_t layerCount = 4;

/** @brief `default`, `base`, `user`, `command line`. */
std::string_view layerName(Layer layer) noexcept;

/** @brief The longest text a string cvar may hold, in bytes. */
inline constexpr std::size_t maxStringBytes = std::size_t{64} << 10;

/** @brief The range of a number, for the console and the inspector; a value outside it is refused, not clamped. */
struct Range {
  double minimum = 0;
  double maximum = 0;
};

/**
 * @brief A number as a person writes it: a whole number without an exponent (`100000`, where `std::format` gives
 * `1e+05`) while it is exact in a `double`, otherwise the shortest text that reads back to the same value.
 */
std::string formatNumber(double value);

/** @brief What a cvar says about itself. */
struct Meta {
  /** @brief One line for `help` and `list`. */
  std::string help{};
  /** @brief `m`, `ms`, ...: shown after the value by the inspector. */
  std::string unit{};
  /**
   * @brief For a number, or a vector of numbers (each component): the values it may have. The bounds of an integer
   * must be below 2^53 in magnitude, so that the comparison is exact.
   */
  std::optional<Range> range;
  /** @brief Read once at start-up: after `finishStartup()` a change waits for the next run. */
  bool restart = false;
  /** @brief Nothing sets it: a fact of this run (the build, the core count) that is shown like a setting. */
  bool readOnly = false;
  /** @brief Left out of `list` unless asked for. */
  bool hidden = false;
  /** @brief Written by `dumpLayer`: false for a value that only lives for the session. */
  bool saved = true;

  /**
   * @name Writing a `Meta` as one expression: `Meta("How many.").withRange(1, 1000).restartOnly()`.
   * (Designated initializers would do, but clang warns when one skips a member between two it names.)
   * @{
   */
  Meta() = default;
  explicit Meta(std::string text) : help(std::move(text)) {}
  Meta withUnit(std::string text) && {
    unit = std::move(text);
    return std::move(*this);
  }
  Meta withRange(double minimum, double maximum) && {
    range = Range{minimum, maximum};
    return std::move(*this);
  }
  Meta restartOnly() && {
    restart = true;
    return std::move(*this);
  }
  Meta asReadOnly() && {
    readOnly = true;
    return std::move(*this);
  }
  Meta asHidden() && {
    hidden = true;
    return std::move(*this);
  }
  Meta unsaved() && {
    saved = false;
    return std::move(*this);
  }
  /** @} */
};

/** @brief Published on the registry's bus each time the value of a cvar changes. */
struct Changed {
  std::string name;
  /** @brief The new value is stored but not in use: a restart cvar, after `finishStartup()`. */
  bool pendingRestart = false;
};

namespace detail {

class StorageBase {
public:
  virtual ~StorageBase() = default;
  /** @brief A scratch object of the cvar's type, for the owner thread: values are read into it and then published. */
  virtual void *staging() noexcept = 0;
  virtual void stageDefault() = 0;
  virtual void publish() = 0;
};

template <class T, bool = (std::is_arithmetic_v<T> || std::is_enum_v<T>)> struct IsAtomicStorage : std::false_type {};
template <class T> struct IsAtomicStorage<T, true> : std::bool_constant<std::atomic<T>::is_always_lock_free> {};

/** @brief The value in use: an atomic when the hardware has one for the type, else a copy taken under a lock. */
template <class T, bool = IsAtomicStorage<T>::value> class Cell;

template <class T> class Cell<T, true> {
public:
  explicit Cell(T const &value) : value_(value) {}
  T load() const { return value_.load(std::memory_order_acquire); }
  void store(T const &value) { value_.store(value, std::memory_order_release); }

private:
  std::atomic<T> value_;
};

template <class T> class Cell<T, false> {
public:
  explicit Cell(T const &value) : value_(value) {}
  T load() const {
    std::lock_guard lock(mutex_);
    return value_;
  }
  void store(T const &value) {
    std::lock_guard lock(mutex_);
    value_ = value;
  }

private:
  mutable std::mutex mutex_;
  T value_;
};

template <class T> class Storage final : public StorageBase {
public:
  explicit Storage(T value) : default_(value), staging_(value), current_(value) {}

  T get() const { return current_.load(); }

  void *staging() noexcept override { return &staging_; }
  void stageDefault() override { staging_ = default_; }
  void publish() override { current_.store(staging_); }

private:
  T default_;
  T staging_;
  Cell<T> current_;
};

/** @brief What a cvar can be: the scalar kinds, an enum, a string, or a fixed array of numbers (glm's vectors). */
constexpr bool supportedType(serialization::TypeDesc const &type) noexcept {
  using serialization::Kind;
  switch (type.kind) {
  case Kind::Bool:
  case Kind::Int:
  case Kind::UInt:
  case Kind::Float:
  case Kind::String:
  case Kind::Enum:
    return true;
  case Kind::FixedArray: {
    Kind const element = type.element().kind;
    return element == Kind::Int || element == Kind::UInt || element == Kind::Float;
  }
  default:
    return false;
  }
}

} // namespace detail

/**
 * @brief A cvar as the code that uses it sees it: a small copyable handle that reads the value in use, from any thread.
 *
 * It points into its registry, which must outlive every handle (declare the registry first, so it is destroyed last).
 * A default-made handle is invalid and reads `T{}`.
 */
template <class T> class Cvar {
public:
  Cvar() noexcept = default;

  bool valid() const noexcept { return storage_ != nullptr; }
  /** @brief The value in use. */
  T get() const { return storage_ != nullptr ? storage_->get() : T{}; }
  std::string_view name() const noexcept { return name_; }

private:
  friend class Registry;
  Cvar(detail::Storage<T> const *storage, std::string_view name) noexcept : storage_(storage), name_(name) {}

  detail::Storage<T> const *storage_ = nullptr;
  std::string_view name_;
};

/** @brief What `loadDocument` and `applyAssignments` found wrong, as lines to read (`file:3:5: error: ...`). */
struct Report {
  /** @brief The first lines; the rest are only counted. */
  static constexpr std::size_t maxLines = 20;

  std::vector<std::string> lines;
  std::size_t errors = 0;
  std::size_t suppressed = 0;

  bool ok() const noexcept { return errors == 0; }
  void add(std::string line);
};

struct LoadOptions {
  /** @brief The file's name, for the messages. */
  std::string_view file{};
  /** @brief When not empty, only names that start with it are taken (the rest are errors): what a mod may set. */
  std::string_view onlyPrefix{};
  serialization::ParseLimits limits = serialization::ParseLimits::untrusted();
  /** @brief A document with more names than this is refused whole. */
  std::size_t maxEntries = 10'000;
};

/** @brief Everything the registry knows about one cvar, with the values as text. */
struct Info {
  std::string name;
  /** @brief `bool`, `int32`, `uint64`, `float`, `double`, `string`, `enum logging.Level`, `float[3]`. */
  std::string type;
  /** @brief In use; for an enum its name; for a string in quotes: the same text `set` reads back. */
  std::string value;
  /** @brief What the layers say: differs from `value` only while a restart is pending. */
  std::string wanted;
  std::string defaultValue;
  /** @brief The names of an enum's values, in order; empty for the other types. */
  std::vector<std::string> choices;
  Meta meta;
  /** @brief The layer `wanted` comes from. */
  Layer source = Layer::Default;
  bool pendingRestart = false;
};

class Registry {
public:
  /** @param bus Where `Changed` events go; without one nothing is announced. It must outlive the registry. */
  explicit Registry(events::EventBus *bus = nullptr);
  ~Registry();
  Registry(Registry const &) = delete;
  Registry &operator=(Registry const &) = delete;

  events::EventBus *bus() const noexcept { return bus_; }

  /** @brief Make the calling thread the one that owns the registry (the one that made it, until this is called). */
  void adoptCurrentThread() noexcept { owner_ = std::this_thread::get_id(); }

  /**
   * @brief Define a cvar and get its handle.
   *
   * A value for the name that came earlier (a file read before this, a command line) is applied now; one that does not
   * fit the type or the range is dropped with a warning on the log channel `cvar`. Defining a name again with the same
   * type gives the same cvar (the first definition stays; a different default is a warning); with another type it is a
   * failed check and an invalid handle, as is a name that does not follow the rules. The default must be inside the
   * range.
   */
  template <class T> Cvar<T> define(std::string_view name, T value, Meta meta = {});

  /** @brief The cvar of this name and type, if there is one. */
  template <class T> std::optional<Cvar<T>> find(std::string_view name) const;

  /**
   * @brief Say that start-up is over: from now on a change to a restart cvar is stored but not used.
   *
   * Cvars defined after this still start with their stored value.
   */
  void finishStartup() noexcept { started_ = true; }
  bool started() const noexcept { return started_; }

  /** @name By text: the console, files, the command line. Each cvar is found by name. @{ */

  /**
   * @brief Read a value from text and set it in a layer (the user's by default). Returns whether the value changed.
   *
   * What the text may be: a bool as `true`, `false`, `1` or `0`; a number as JSON (`4`, `0.5`); an enum as the name of
   * a value; a string as it is, or as a JSON string in quotes (a string that starts with a quote must be written that
   * way); a vector as a JSON array. A value that does not fit, is outside the range, or is for a read-only cvar, is an
   * error with the reason, and nothing changes. A higher layer may still have the last word: see `info(name).source`.
   */
  std::expected<bool, std::string> set(std::string_view name, std::string_view text, Layer layer = Layer::User);

  /** @brief Take the layer's value away, so the layers below speak again. Returns whether the value changed. */
  std::expected<bool, std::string> reset(std::string_view name, Layer layer = Layer::User);

  /** @brief The value in use as text (see `Info::value`). */
  std::expected<std::string, std::string> get(std::string_view name) const;

  std::optional<Info> info(std::string_view name) const;

  /** @brief The names that start with `prefix`, sorted by byte; hidden cvars only when asked for. */
  std::vector<std::string> names(std::string_view prefix = {}, bool includeHidden = false) const;
  /** @} */

  /**
   * @brief Replace what a layer holds with a document: an object of `"name": value`, in JSON with comments.
   *
   * The file is the layer: names it does not have are cleared from the layer, so loading an edited file again is a
   * reload. A value that does not fit its cvar is an error line and is left out (the rest is taken); a name no cvar has
   * yet is kept for when it is defined, and written back by `dumpLayer`. A document that does not parse, is not an
   * object, has a `"$version"` this build does not know, or has more than `maxEntries` names changes nothing.
   * `Layer::Default` cannot be loaded.
   */
  Report loadDocument(Layer layer, std::string_view text, LoadOptions const &options = {});

  /**
   * @brief A layer as a document that `loadDocument` reads back: a `"$version"` and the names in order.
   *
   * A value is left out when it equals what the layers below it say (a setting put back to the default is no change),
   * and so is a cvar that is not `saved`. Names that no cvar has yet are kept in. Meant for `Base` and `User`.
   */
  std::string dumpLayer(Layer layer) const;

  /**
   * @brief Set the command line layer from `name=value` pairs separated by `;` (a `;` inside a JSON string in quotes
   * does not separate): what `--cvar` arguments and the environment variable give. A name no cvar has yet is kept.
   */
  Report applyAssignments(std::string_view assignments);

  /** @brief `applyAssignments` on the environment variable (`ENGINE_CVARS` by default); nothing if it is not set. */
  Report applyEnvironment(char const *variable = "ENGINE_CVARS");

  /** @brief Names a layer holds that no cvar has: a typo on the command line, or a cvar that was never defined. */
  std::vector<std::string> undefinedNames(Layer layer) const;

private:
  struct Entry;
  struct Defined {
    detail::StorageBase const *storage = nullptr;
    std::string_view name;
  };
  struct Change {
    bool changed = false;
    bool pendingRestart = false;
  };

  Defined defineErased(std::string_view name, serialization::TypeDesc const &type,
                       std::unique_ptr<detail::StorageBase> storage, Meta meta);
  Defined findErased(std::string_view name, serialization::TypeDesc const &type) const;

  void assertOwner() const;
  Entry *lookup(std::string_view name) const;
  std::expected<serialization::Value, std::string> validate(Entry &entry, serialization::Value const &input) const;
  void loadStaging(Entry &entry, serialization::Value const &value) const;
  Change recompute(Entry &entry);
  void announce(Entry const &entry, Change change);
  std::expected<bool, std::string> setEntry(Entry &entry, std::string_view text, Layer layer);

  events::EventBus *bus_;
  std::thread::id owner_;
  bool started_ = false;
  std::map<std::string, std::unique_ptr<Entry>, std::less<>> entries_;
  /** Values read from documents for names no cvar has yet, per layer (index by `Layer`). */
  std::map<std::string, serialization::Value, std::less<>> pending_[layerCount];
  /** The same for the command line, which comes as text: how it is read depends on the type the cvar gets. */
  std::map<std::string, std::string, std::less<>> pendingText_;
};

template <class T> Cvar<T> Registry::define(std::string_view name, T value, Meta meta) {
  static_assert(detail::supportedType(serialization::typeOf<T>()),
                "a cvar is a bool, a number, a string, an enum, or a vector of numbers");
  auto storage = std::make_unique<detail::Storage<T>>(std::move(value));
  Defined const defined = defineErased(name, serialization::typeOf<T>(), std::move(storage), std::move(meta));
  if (defined.storage == nullptr) {
    return {};
  }
  return Cvar<T>(static_cast<detail::Storage<T> const *>(defined.storage), defined.name);
}

template <class T> std::optional<Cvar<T>> Registry::find(std::string_view name) const {
  Defined const defined = findErased(name, serialization::typeOf<T>());
  if (defined.storage == nullptr) {
    return std::nullopt;
  }
  return Cvar<T>(static_cast<detail::Storage<T> const *>(defined.storage), defined.name);
}

} // namespace cvar
