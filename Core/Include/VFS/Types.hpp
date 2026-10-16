#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vfs {

/**
 * @brief Why a call of the virtual file system failed.
 */
enum class ErrorCode : std::uint8_t {
  /** @brief The virtual path breaks the rules of Path.hpp. */
  InvalidPath,
  /** @brief There is no such file, directory or layer source. */
  NotFound,
  /** @brief The path names a directory where a file was needed, or a file where a directory was. */
  NotAFile,
  /** @brief The operating system failed to read it. */
  Io,
  /** @brief A call was given something it cannot take (an empty layer name). */
  InvalidArgument,
  /** @brief A layer with that name is already mounted. */
  LayerExists,
  /** @brief No layer has that name. */
  NoSuchLayer,
};

/**
 * @brief A failure: what kind, and a sentence a person can read.
 */
struct Error {
  ErrorCode code = ErrorCode::Io;
  std::string message;
};

/**
 * @brief What is known about a file without reading it. Two readings of a file that compare equal are taken to be the
 * same content.
 *
 * `modified` is a stamp that changes when the file is rewritten; its unit and epoch depend on where the file lives, so
 * it is only for comparing. A file rewritten with the same size inside the clock's resolution (the file system's
 * timestamps tick every few milliseconds at best) goes unnoticed.
 */
struct FileInfo {
  std::uint64_t size = 0;
  std::int64_t modified = 0;

  friend constexpr bool operator==(FileInfo const &, FileInfo const &) = default;
};

/**
 * @brief Why a file or directory of a layer was left out of the virtual file system.
 */
enum class SkipReason : std::uint8_t {
  /** @brief Its name breaks the rules of Path.hpp (it would not exist on every system, or is not UTF-8). */
  InvalidPath,
  /** @brief It is a symbolic link or a junction. A layer is confined to its own folder, so links are never followed. */
  Link,
  /** @brief It could not be read, or is not a regular file (a device, a pipe). */
  Unreadable,
};

/**
 * @brief One thing a layer has that the virtual file system does not show, and why.
 */
struct Skipped {
  /** @brief The layer it is in. */
  std::string layer;
  /** @brief Where, relative to the layer's root, as the layer's own source wrote it. */
  std::string path;
  SkipReason reason = SkipReason::InvalidPath;
};

/**
 * @brief How a path of the virtual file system changed: what a read of it gives is not what it gave before.
 */
enum class ChangeKind : std::uint8_t {
  /** @brief It did not exist and now does. */
  Added,
  /** @brief It exists in both, but the file that wins (or its content) is not the same. */
  Modified,
  /** @brief It existed and no longer does. */
  Removed,
};

/**
 * @brief A change to one path of the virtual file system, as seen through all the layers together.
 */
struct Change {
  std::string path;
  ChangeKind kind = ChangeKind::Modified;

  friend bool operator==(Change const &, Change const &) = default;
};

/**
 * @brief A layer that could not be scanned.
 */
struct LayerError {
  std::string layer;
  Error error;
};

/**
 * @brief What a mount, an unmount or a rescan found.
 */
struct Report {
  /** @brief The paths whose effective file changed, sorted by path. A change to a file that a higher layer hides is
   * not in it. */
  std::vector<Change> changes;
  /** @brief What the scanned layers have and the file system does not show. It describes the state of the scan, not a
   * change: a rescan lists again what it listed before. */
  std::vector<Skipped> skipped;
  /** @brief Layers whose scan failed in a rescan. Each keeps what it had at its last good scan. */
  std::vector<LayerError> errors;
};

} // namespace vfs
