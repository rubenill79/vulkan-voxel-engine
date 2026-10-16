#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace platform {

/**
 * @brief What a directory entry is, as far as the engine cares.
 */
enum class EntryKind : std::uint8_t {
  /** @brief A regular file. */
  File,
  /** @brief A real directory. */
  Directory,
  /** @brief A symbolic link, or on Windows a junction: it points somewhere else, and nothing in the engine follows
   * it. */
  Link,
  /** @brief Anything else (a device, a pipe, a socket). */
  Other,
};

/**
 * @brief One entry of a directory.
 */
struct DirectoryEntry {
  /** @brief The entry's own name, in UTF-8. */
  std::string name;
  EntryKind kind = EntryKind::File;
  /** @brief Size in bytes. Only meaningful for a file. */
  std::uint64_t size = 0;
  /** @brief When the entry was last written, as a number that changes when it is. Its unit and epoch depend on the
   * operating system, so it is only good for comparing two readings of the same entry. */
  std::int64_t modified = 0;
  /** @brief False when the name cannot be written as UTF-8 (a lone surrogate in a Windows name). `name` then holds a
   * lossy form, good for a message and nothing else. */
  bool validName = true;
};

/**
 * @brief List the entries of one directory (without "." and ".."), in no particular order.
 *
 * It does not follow links: an entry that is a link is reported as one, with the attributes of the link itself. That
 * is the reason it exists next to std::filesystem: on Windows, libstdc++ reports a junction as an ordinary directory
 * and walks into it, which would let a folder of files reach outside itself. Here a junction or a symbolic link is
 * recognised from its reparse tag, and a cloud-sync placeholder (OneDrive and the like) stays an ordinary file.
 *
 * On Windows it is one native enumeration per directory, which hands over the size and time of every entry at once.
 * Elsewhere it is listDirectoryPortable().
 *
 * @param maxEntries Stops reading after `maxEntries + 1` entries: a folder with millions of files is not read to the
 * end and held in memory just to be refused. A caller that gets more than `maxEntries` back knows the directory has
 * more than it allows, and not how many more.
 * @return The entries, or what went wrong (the directory is missing, or cannot be read).
 */
std::expected<std::vector<DirectoryEntry>, std::string>
listDirectory(std::filesystem::path const &directory,
              std::size_t maxEntries = std::numeric_limits<std::size_t>::max());

/**
 * @brief The same as listDirectory(), written with std::filesystem alone.
 *
 * It is what runs where there is no native version, and it is compiled everywhere so that a test can hold the two
 * against each other on a Windows machine. Its one difference there: a junction comes out as a directory.
 */
std::expected<std::vector<DirectoryEntry>, std::string>
listDirectoryPortable(std::filesystem::path const &directory,
                      std::size_t maxEntries = std::numeric_limits<std::size_t>::max());

} // namespace platform
