#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory_resource>
#include <span>
#include <string>
#include <vector>

#include "Assets/Types.hpp"

namespace assets {

/**
 * @brief The cooked files on disk: one file for each cooked result, named by its key, in a folder that can be thrown away
 * at any time (everything in it is made again from the sources).
 *
 * `<directory>/objects/<first two hex digits of the key>/<16 hex digits>.bin`. A file is a 24-byte header (a magic
 * number, the size of the payload and its xxHash64, little-endian) and the payload, written under a temporary name and
 * renamed into place, so a reader never sees half of one and a crash leaves at most a `.tmp` file. `load` checks all of
 * it, so a file cut short or changed by anything else is reported as damaged and is never used.
 *
 * A key is a hash of what decides the content (path, source, settings, dependencies, importer, format version), not of the
 * content: `store` of a key that is already there is a no-op, so the cache never overwrites, and when a file turns out to
 * be damaged the caller removes it and stores it again.
 *
 * Every call is safe from any thread, including the same key from two threads at once (each writer has a temporary name
 * of its own), and from two processes that share the folder.
 */
class CookedCache {
public:
  /** @brief The file's overhead: magic, payload size, payload hash. */
  static constexpr std::size_t headerBytes = 24;

  /** @brief A cooked file found on disk. */
  struct Object {
    std::uint64_t key = 0;
    /** @brief Its size on disk, header included. */
    std::uint64_t fileBytes = 0;
  };

  /** @param directory The cache's folder. Nothing is created until the first `store`. */
  explicit CookedCache(std::filesystem::path directory);

  std::filesystem::path const &directory() const noexcept { return directory_; }

  /** @brief Where the file of a key is (or would be). */
  std::filesystem::path objectPath(std::uint64_t key) const;

  /** @brief Where the manifest is: `<directory>/manifest.json`. */
  std::filesystem::path manifestPath() const;

  /**
   * @brief Put the cooked bytes of a key in the cache. Does nothing when a file of the right size is there already.
   * @return Whether it is there afterwards, or what went wrong (`Io`).
   */
  std::expected<void, Error> store(std::uint64_t key, std::span<std::byte const> bytes) const;

  /**
   * @brief Read the cooked bytes of a key into memory from `memory`.
   * @return The bytes; `NotFound` when there is no file; `Io` when it is damaged (message says how) or cannot be read;
   * `LimitExceeded` when `memory` refuses the payload.
   */
  std::expected<Bytes, Error> load(std::uint64_t key, std::pmr::memory_resource &memory) const;

  /** @brief Check that a file for the key is there. It does not read it: `load` is what proves it good. */
  bool contains(std::uint64_t key) const;

  /** @brief Delete the file of a key. @return Whether there was one. */
  bool remove(std::uint64_t key) const;

  /** @brief Every cooked file on disk, sorted by key. Names that are not a key (`.tmp` files, strangers) are left out. */
  std::vector<Object> objects() const;

  /** @brief Delete the temporary files a crashed writer left. Call it when nothing is writing. @return How many. */
  std::size_t removeTemporaries() const;

private:
  std::filesystem::path directory_;
};

} // namespace assets
