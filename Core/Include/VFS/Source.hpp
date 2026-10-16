#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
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
   * @return The files, or why the source cannot be listed at all (its folder is missing).
   */
  virtual std::expected<Scan, Error> scan() const = 0;

  /**
   * @brief Read a whole file.
   * @param path A path as `scan` gave it.
   */
  virtual std::expected<std::vector<std::byte>, Error> read(std::string_view path) const = 0;
};

/**
 * @brief A source that is a folder on disk, with everything below it.
 *
 * The folder is confined: a symbolic link or a junction anywhere inside it is skipped (reported as `Link`), not
 * followed, so what a mod folder holds cannot reach outside it. The check is made when the folder is scanned: a link
 * put in place after the scan is not noticed until the next one, and the files are read through ordinary paths.
 * Names that break the rules of Path.hpp are skipped too, together with everything under a directory of that name.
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

  std::expected<Scan, Error> scan() const override;
  std::expected<std::vector<std::byte>, Error> read(std::string_view path) const override;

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
