#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "VFS/Types.hpp"

namespace vfs {

/**
 * @brief One file a source has.
 */
struct SourceFile {
  /** @brief Relative to the source's root, names joined by '/'. */
  std::string path;
  FileInfo info;
};

/**
 * @brief Something a source has and cannot show, and why.
 */
struct SourceSkip {
  std::string path;
  SkipReason reason = SkipReason::InvalidPath;
};

/**
 * @brief Everything a source has, as of one moment.
 */
struct Scan {
  /** @brief In no particular order. The virtual file system sorts and checks them. */
  std::vector<SourceFile> files;
  std::vector<SourceSkip> skipped;
};

/**
 * @brief Where the files of one layer come from: a folder, or a table in memory.
 *
 * A source is a plain list of files with no overlay logic of its own. The virtual file system asks it for a scan when
 * a layer is mounted or rescanned, keeps the result as an index, and asks for the bytes of a file only when it is
 * read. Both calls may come from any thread at the same time, so an implementation must allow that.
 */
class Source {
public:
  virtual ~Source() = default;

  /**
   * @brief List every file the source has.
   * @param limits What the layer may hold. A source stops and fails with `LimitExceeded` as soon as it finds more than
   * `maxEntries` entries (directories and skipped things count too), so a layer with millions of entries is not
   * listed to the end first; it may skip what is deeper than `maxDepth`. The virtual file system checks all of it
   * again on what it gets, so a source that ignores the limits only loses the early stop.
   * @return The files, or why the source cannot be listed at all (its folder is missing, or it is too big).
   */
  virtual std::expected<Scan, Error> scan(Limits const &limits) const = 0;

  /**
   * @brief Read a whole file.
   * @param path A path as `scan` gave it.
   * @param maxSize The most bytes to read. A file bigger than that fails with `LimitExceeded` before any memory is set
   * aside for it: the file may have grown since the scan.
   */
  virtual std::expected<std::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize) const = 0;

  /**
   * @brief Read a whole file into memory taken from `memory`, so that a memory category counts what a layer makes the
   * program hold, and refuses it at its limit.
   *
   * Fails as `read` does; when `memory` cannot give the bytes (a category at its limit throws `std::bad_alloc`) the
   * failure is `LimitExceeded`. The default reads with `read` and copies, which holds the file twice for a moment; a
   * source that can read straight into the buffer overrides it. A source that overrides `read` needs
   * `using Source::read;` so that this overload stays visible through it.
   */
  virtual std::expected<std::pmr::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize,
                                                                  std::pmr::memory_resource &memory) const;
};

/**
 * @brief A source that is a folder on disk, with everything below it.
 *
 * The folder is confined: a symbolic link or a junction anywhere inside it is skipped (reported as `Link`), not
 * followed, so what a mod folder holds cannot reach outside it. The check is made when the folder is scanned: a link
 * put in place after the scan is not noticed until the next one, and the files are read through ordinary paths.
 * Names that break the rules of Path.hpp are skipped too, together with everything under a directory of that name.
 * Nothing is entered that is nested deeper than the limits allow. The folder itself may be a link (a developer's mod
 * folder linked into the mods directory): only what is inside it is held to the rule.
 *
 * Nothing is read from disk when the source is made: a folder that is missing is reported by the first scan.
 */
std::shared_ptr<Source> directorySource(std::filesystem::path root);

/**
 * @brief A source that holds its files in memory: for tests, and for data the program generates.
 *
 * Every change of a file gets a new stamp, so a file set again with the same bytes counts as modified, as a touched
 * file on disk does. Safe to change from one thread while others read.
 */
class MemorySource final : public Source {
public:
  /** @brief Add a file, or replace it. The path is stored as given; the virtual file system decides whether it is
   * acceptable. */
  void set(std::string path, std::span<std::byte const> bytes);

  /** @brief Add a file, or replace it, from text. */
  void setText(std::string path, std::string_view text);

  /** @brief Remove a file. @return False if there was none. */
  bool remove(std::string_view path);

  std::expected<Scan, Error> scan(Limits const &limits) const override;
  using Source::read;
  std::expected<std::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize) const override;

private:
  struct File {
    std::vector<std::byte> bytes;
    std::int64_t stamp = 0;
  };

  mutable std::mutex mutex;
  std::map<std::string, File, std::less<>> files;
  std::int64_t lastStamp = 0;
};

} // namespace vfs
