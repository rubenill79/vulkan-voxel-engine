#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include "Resources/AssetId.hpp"
#include "VFS/Types.hpp"

/**
 * The asset database's vocabulary: what an asset is called, the states it goes through and what is remembered about an
 * import (`Docs/adr/005-assets.md`).
 *
 * An **asset** is a file of the virtual file system that an importer knows how to turn into the form the engine reads
 * (the **cooked** form). It is named by its virtual path: `idOf(path)` is its id, so a mod that replaces a file by giving
 * it the same path replaces the asset under the same id.
 */
namespace assets {

/** @brief What is added to a file's path to name the file that holds its import settings: `grass.png.meta`. */
inline constexpr std::string_view sidecarSuffix = ".meta";

/**
 * @brief The version of what the cache writes: the layout of a cooked file and the meaning of a manifest. A manifest of
 * another version is ignored (every asset is imported again), and cooked files of another version are never found,
 * since the version is part of every key.
 */
inline constexpr std::uint32_t cookFormatVersion = 1;

/**
 * @brief The id of the asset at a virtual path: the xxHash64 of its bytes with a fixed seed (never 0, which is the
 * "no asset" id of a default `AssetId`). A pure function of the path, so the same on every machine and every run, and
 * known without asking the database. Two paths that give the same id (about one in 2^64 for any pair) cannot both be
 * assets: the database refuses the second and says so.
 */
resources::AssetId idOf(std::string_view path) noexcept;

/** @brief Bytes held for someone, taken from a memory category when the database has a tracker. */
using Bytes = std::pmr::vector<std::byte>;

/**
 * @brief Where an asset is in the importing of its file.
 */
enum class Status : std::uint8_t {
  /** @brief Nothing is known to be good for the file as it is now: it has not been imported, or it changed since. */
  Pending,
  /** @brief An import of it is queued or running. */
  Importing,
  /** @brief The cooked form matches the file as it is now. */
  Ready,
  /** @brief The last import failed (`error` says why). The cooked form of an earlier import, if there is one, is kept. */
  Failed,
};

/** @brief `Pending` as "pending", and so on. */
std::string_view statusName(Status status) noexcept;

/** @brief Why a call of the database failed. */
enum class ErrorCode : std::uint8_t {
  /** @brief There is no such asset: no file at the path, or none an importer takes. */
  NotFound,
  /** @brief The importer refused the file (a syntax error, a value out of range); the message has the reason. */
  ImportFailed,
  /** @brief A limit of the layer stopped it: a file over its size limit, or no room left in its memory budget. */
  LimitExceeded,
  /** @brief The cache could not be written or read. */
  Io,
  /** @brief Imports are running and the call needs there to be none. */
  Busy,
};

struct Error {
  ErrorCode code = ErrorCode::Io;
  std::string message;
};

/**
 * @brief A file an import read besides the source: what is needed to tell later whether the import is still good.
 */
struct Dependency {
  std::string path;
  /** @brief Whether the file was there. A file that was not is remembered too, so that adding it re-imports. */
  bool exists = false;
  /** @brief Its size and stamp when it was read; the file system's own, compared and never interpreted. */
  vfs::FileInfo info;
  /** @brief The xxHash64 of its bytes (0 when it was not there or could not be read). */
  std::uint64_t hash = 0;

  friend bool operator==(Dependency const &, Dependency const &) = default;
};

/**
 * @brief What is remembered of the last good import of an asset: enough to know, from the file system's index alone
 * and without reading anything, that the cooked form is still the right one.
 */
struct Record {
  /** @brief The layer the source came from. A mod that now replaces the file makes the record stale. */
  std::string layer;
  /** @brief The source file's size and stamp. */
  vfs::FileInfo source;
  /** @brief The xxHash64 of the source's bytes. Equal bytes under a new stamp (a touched file) cost no new import. */
  std::uint64_t sourceHash = 0;
  /** @brief The importer, and its version: a new version re-imports everything it made. */
  std::string importer;
  std::uint32_t importerVersion = 0;
  /** @brief Everything else the import read. The first is always the sidecar, there or not. */
  std::vector<Dependency> dependencies;
  /** @brief The name of the cooked file in the cache: a hash of everything above that decides the output. */
  std::uint64_t outputKey = 0;
  /** @brief The size of the cooked bytes. */
  std::uint64_t cookedSize = 0;

  friend bool operator==(Record const &, Record const &) = default;
};

} // namespace assets
