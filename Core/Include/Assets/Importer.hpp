#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/Types.hpp"
#include "Serialization/Value.hpp"
#include "VFS/Vfs.hpp"

namespace assets {

/**
 * @brief What an importer is given for one file, and how it reads anything else it needs.
 *
 * The database makes one for each import (on a job thread, so an importer may not assume the main thread); it is public
 * so that an importer can be tested alone. It owns the source's bytes, which were read into memory the layer's budget
 * counts, and keeps a list of every other file the importer read, with what was there, so that the database can tell
 * later whether the cooked result is still good.
 */
class ImportContext {
public:
  /**
   * @param files Where dependencies are read from.
   * @param memory Where the bytes the import holds come from: a memory category, or the default resource.
   * @param path The source file's virtual path.
   * @param source The source file's bytes.
   */
  ImportContext(vfs::Vfs const &files, std::pmr::memory_resource &memory, std::string path, Bytes source);

  /** @brief The source file's virtual path, `Textures/grass.png`. */
  std::string const &path() const noexcept { return path_; }

  /** @brief The source file's bytes. */
  std::span<std::byte const> source() const noexcept { return {source_.data(), source_.size()}; }

  /** @brief The source as text: the same bytes, for an importer of a text format. */
  std::string_view sourceText() const noexcept {
    return {reinterpret_cast<char const *>(source_.data()), source_.size()};
  }

  /**
   * @brief The import settings of the asset: the JSON object in its sidecar file (`path() + ".meta"`), or an empty
   * object when there is none. Keys that start with `$` belong to the format. Read them with `fromValue` for a described
   * settings struct, which also reports a key it does not know.
   */
  serialization::Value const &settings() const noexcept { return settings_; }

  /**
   * @brief Where to allocate the big buffers of the import, the cooked result above all: they are counted against the
   * budget of the layer the file came from, and an allocation over it throws `std::bad_alloc` (see `Importer::import`).
   */
  std::pmr::memory_resource &memory() const noexcept { return memory_; }

  /**
   * @brief Read another file of the virtual file system (the one that wins, so a mod's replacement is read), and remember
   * that the result depends on it: a change to that file, or its appearing if it was missing, imports this asset again.
   * Reading the same path twice is remembered once.
   * @return The bytes, or why not (the message names the file). A missing file is remembered all the same.
   */
  std::expected<Bytes, std::string> readDependency(std::string_view path);

  /**
   * @brief Read the sidecar into `settings()`; the database calls it before the importer runs. A missing sidecar is not
   * a problem (the settings stay an empty object) but is recorded, as the first dependency.
   * @return The reason when the sidecar is there and cannot be used: not readable, not JSON, not an object.
   */
  std::expected<void, std::string> loadSidecar();

  /** @brief Every file read so far besides the source, in the order they were first read. */
  std::vector<Dependency> const &dependencies() const noexcept { return dependencies_; }

private:
  std::expected<Bytes, vfs::Error> readRecorded(std::string_view path);
  void record(Dependency dependency);

  vfs::Vfs const &files_;
  std::pmr::memory_resource &memory_;
  std::string path_;
  Bytes source_;
  serialization::Value settings_ = serialization::Value::object();
  std::vector<Dependency> dependencies_;
};

/**
 * @brief Turns one kind of source file into the form the engine reads.
 *
 * An importer is chosen by the end of the file's name (`suffixes`; the longest that matches wins, so `.block.json` beats
 * `.json`), is registered once with the database, and is then called from any worker thread, for different files at the
 * same time: `import` must keep no state of its own that it changes. It must also give the same bytes for the same
 * path, source, settings and dependencies, on every machine: the cooked bytes are cached under a key made of those.
 *
 * The importer's `name` and `version` are part of that key: a change to what `import` makes for the same input needs a
 * new `version`, or the old cooked files are used.
 */
class Importer {
public:
  virtual ~Importer() = default;

  /** @brief A short stable name (`raw`, `json`, `texture`), written to the cache's manifest and the log. */
  virtual std::string_view name() const noexcept = 0;

  /** @brief Raise it when the same input would give other bytes. */
  virtual std::uint32_t version() const noexcept = 0;

  /**
   * @brief The ends of file names this importer takes, `.png`, `.block.json`: each starts with a dot, has no `/`, and is
   * matched exactly (the file names are case-sensitive). `.meta` is the sidecar's and cannot be taken. Asked once, when
   * the importer is registered.
   */
  virtual std::vector<std::string> suffixes() const = 0;

  /**
   * @brief Make the cooked bytes of a file.
   *
   * Runs on a worker thread. An error is returned as a sentence that names the file (and the line, for a text format:
   * `serialization::format` writes `file:line:column: error: ...`). Allocate the result and any big buffer from
   * `context.memory()`. An allocation the layer's budget refuses throws `std::bad_alloc`, which the database reports as
   * the layer being over its memory budget; any other exception thrown is a failed import too, not a crash.
   */
  virtual std::expected<Bytes, std::string> import(ImportContext &context) const = 0;
};

} // namespace assets
