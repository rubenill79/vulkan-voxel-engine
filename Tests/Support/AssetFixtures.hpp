#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Assets/AssetDatabase.hpp"
#include "Assets/Importer.hpp"
#include "Assets/Manifest.hpp"
#include "Events/EventBus.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Memory/Tracker.hpp"
#include "Support/MemoryFiles.hpp"
#include "Support/TempDir.hpp"

namespace support {

inline bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

/** How many of the lines a `MemorySink` kept are warnings on `channel` with `part` in the text. */
inline std::size_t warningsAbout(std::shared_ptr<logging::MemorySink> const &sink, std::string_view channel, std::string_view part) {
  std::size_t count = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == channel && entry.level == logging::Level::Warning && contains(entry.message, part)) {
      ++count;
    }
  }
  return count;
}

inline std::string textOfBytes(assets::Bytes const &bytes) { return textOf({bytes.data(), bytes.size()}); }

/**
 * The importer of the asset database's tests, for files ending in `.txt`: the source in capital letters, plus whatever the
 * source asks for in its first line.
 *   `INCLUDE path`   the cooked text also holds the text of another file (a dependency; its absence fails the import)
 *   `OPTIONAL path`  the same, but a file that is missing or cannot be read is only left out
 *   `FAIL`           the import fails with a reason; `FAILTWO` with a reason of two lines
 *   `THROW`          the importer throws
 *   `ALLOC n`        the cooked result is n bytes, taken from the context's memory
 * A sidecar with a string `"suffix"` has it added at the end.
 */
class ShoutImporter final : public assets::Importer {
public:
  explicit ShoutImporter(std::atomic<int> &calls, std::uint32_t version = 1, std::vector<std::string> *order = nullptr,
                         std::mutex *orderMutex = nullptr)
      : calls_(calls), version_(version), order_(order), orderMutex_(orderMutex) {}

  std::string_view name() const noexcept override { return "shout"; }
  std::uint32_t version() const noexcept override { return version_; }
  std::vector<std::string> suffixes() const override { return {".txt"}; }

  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override {
    calls_.fetch_add(1);
    std::string_view const text = context.sourceText();
    std::string const &path = context.path();
    if (order_ != nullptr && orderMutex_ != nullptr) {
      std::lock_guard const lock(*orderMutex_);
      order_->push_back(path);
    }
    if (text.starts_with("THROW")) {
      throw std::runtime_error("the importer broke");
    }
    if (text.starts_with("FAILTWO")) {
      return std::unexpected(path + ":1:1: error: first\n" + path + ":2:1: error: second");
    }
    if (text.starts_with("FAIL")) {
      return std::unexpected(path + ":1:1: error: the file says FAIL");
    }
    if (text.starts_with("ALLOC ")) {
      std::size_t const size = static_cast<std::size_t>(std::stoull(std::string(text.substr(6))));
      assets::Bytes result{std::pmr::polymorphic_allocator<std::byte>(&context.memory())};
      result.resize(size);
      return result;
    }
    std::string out;
    for (char const c : text) {
      out.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
    }
    if (text.starts_with("INCLUDE ")) {
      std::string const other(text.substr(8));
      auto const bytes = context.readDependency(other);
      if (!bytes) {
        return std::unexpected(path + ": " + bytes.error());
      }
      out += "+" + textOfBytes(*bytes);
    } else if (text.starts_with("OPTIONAL ")) {
      std::string const other(text.substr(9));
      if (auto const bytes = context.readDependency(other)) {
        out += "+" + textOfBytes(*bytes);
      }
    }
    if (serialization::Value const *suffix = context.settings().find("suffix"); suffix != nullptr && suffix->isString()) {
      out += *suffix->asString();
    }
    return bytesOf(out, context.memory());
  }

private:
  std::atomic<int> &calls_;
  std::uint32_t version_;
  std::vector<std::string> *order_;
  std::mutex *orderMutex_;
};

/** Another importer of `.txt` files, under another name: the source in lower case. */
class WhisperImporter final : public assets::Importer {
public:
  std::string_view name() const noexcept override { return "whisper"; }
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".txt"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override {
    std::string out(context.sourceText());
    for (char &c : out) {
      c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return bytesOf(out, context.memory());
  }
};

/** Takes the suffixes it is given and makes its own name of any file, to see which importer took which file. */
class NamedImporter final : public assets::Importer {
public:
  NamedImporter(std::string name, std::vector<std::string> suffixes) : name_(std::move(name)), suffixes_(std::move(suffixes)) {}
  std::string_view name() const noexcept override { return name_; }
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return suffixes_; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override {
    return bytesOf(name_, context.memory());
  }

private:
  std::string name_;
  std::vector<std::string> suffixes_;
};

/** What a held import waits for: `open` is set when the test lets go (and by the destructor, so a failed check cannot hang). */
struct Gate {
  Gate() = default;
  Gate(Gate const &) = delete;
  Gate &operator=(Gate const &) = delete;
  ~Gate() { open = true; }

  std::atomic<bool> open{false};
  std::atomic<int> entered{0};
};

/** Takes `.gate` files and does not finish until the gate is open (it gives up after 20 s, so that nothing hangs for good). */
class GateImporter final : public assets::Importer {
public:
  explicit GateImporter(Gate &gate) : gate_(gate) {}
  std::string_view name() const noexcept override { return "gate"; }
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".gate"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override {
    gate_.entered.fetch_add(1);
    auto const giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!gate_.open.load()) {
      if (std::chrono::steady_clock::now() > giveUp) {
        return std::unexpected(context.path() + ": the gate was never opened");
      }
      std::this_thread::yield();
    }
    return bytesOf("through the gate", context.memory());
  }

private:
  Gate &gate_;
};

/** Everything a database needs, and the way to make another over the same files and cache (a second run). */
struct Setup {
  explicit Setup(unsigned workers = 2) : jobs(workers) {}

  assets::DatabaseConfig config() {
    assets::DatabaseConfig result;
    result.files = &files.files;
    result.jobs = &jobs;
    result.cacheDirectory = cache.at("assets");
    result.memory = &tracker;
    result.bus = &bus;
    result.memoryLimit = [this](std::string_view layer) -> std::uint64_t {
      auto const found = limits.find(std::string(layer));
      return found == limits.end() ? 0 : found->second;
    };
    return result;
  }

  std::unique_ptr<assets::AssetDatabase> make(std::uint32_t importerVersion = 1) {
    auto database = std::make_unique<assets::AssetDatabase>(config());
    REQUIRE(database->addImporter(std::make_unique<ShoutImporter>(calls, importerVersion, &order, &orderMutex)));
    return database;
  }

  /** A database that has seen the files, imported all of them and written the manifest, and is gone: the first run. */
  void firstRun(std::uint32_t importerVersion = 1) {
    auto const database = make(importerVersion);
    database->scan();
    database->requestAll();
    database->waitIdle();
  }

  std::filesystem::path manifest() { return assets::CookedCache(cache.at("assets")).manifestPath(); }

  support::MemoryFiles files;
  support::TempDir cache;
  jobs::JobSystem jobs;
  events::EventBus bus;
  memory::Tracker tracker;
  std::atomic<int> calls{0};
  /** The paths the importer saw, in the order it saw them (a test with no workers has them in the order they ran). */
  std::vector<std::string> order;
  std::mutex orderMutex;
  std::map<std::string, std::uint64_t> limits;
};

/** The events of a bus, collected. */
struct Heard {
  explicit Heard(events::EventBus &bus)
      : subscription(bus.subscribe<assets::Updated>([this](assets::Updated const &event) { all.push_back(event); })) {}

  std::size_t count(std::string_view path, assets::UpdateKind kind) const {
    return static_cast<std::size_t>(std::ranges::count_if(all, [&](assets::Updated const &e) { return e.path == path && e.kind == kind; }));
  }

  std::vector<assets::Updated> all;
  events::Subscription subscription;
};

/** Edit a file the way a person would, and let the file system see it. */
inline assets::ApplySummary edit(Setup &setup, assets::AssetDatabase &database, std::string const &path, std::string_view text) {
  setup.files.set(path, text);
  return database.apply(setup.files.files.rescan());
}

inline assets::ApplySummary erase(Setup &setup, assets::AssetDatabase &database, std::string_view path) {
  REQUIRE(setup.files.remove(path));
  return database.apply(setup.files.files.rescan());
}

inline std::string readText(assets::AssetDatabase &database, std::string_view path) {
  auto const bytes = database.read(path);
  REQUIRE(bytes.has_value());
  return textOfBytes(*bytes);
}

/** The manifest a run left, changed by `change` and written back: what a stale or odd cache looks like. */
inline void tweakManifest(Setup &setup, std::function<void(assets::Manifest &)> const &change) {
  std::ifstream in(setup.manifest(), std::ios::binary);
  std::string const text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::expected<assets::Manifest, std::string> parsed = assets::parseManifest(text);
  REQUIRE(parsed.has_value());
  change(*parsed);
  REQUIRE(setup.cache.write("assets/manifest.json", assets::dumpManifest(*parsed)));
}

} // namespace support
