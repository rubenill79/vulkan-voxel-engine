#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

#include "Platform/SharedMutex.hpp"
#include "VFS/Source.hpp"
#include "VFS/Types.hpp"

namespace vfs {

/**
 * @brief What a call that names a file says about it.
 */
struct FileStat {
  /** @brief The virtual path. */
  std::string path;
  /** @brief The layer the file is from: the one that wins for `stat` and `walk`, the one asked about for `layersOf`. */
  std::string layer;
  FileInfo info;
};

/**
 * @brief One entry of a directory listing.
 */
struct ListEntry {
  /** @brief The entry's own name, not the whole path. */
  std::string name;
  bool directory = false;
  /** @brief For a file, the layer it comes from. Empty for a directory, which may be in several. */
  std::string layer;
  /** @brief For a file. Zero for a directory. */
  FileInfo info;
};

/**
 * @brief The files of the game as one tree, built from layers put on top of each other.
 *
 * A layer is a source of files (a folder on disk, a table in memory) under a name. The first layer holds the base
 * game's files; a mod's folder is mounted on top of it, and where both have the same path the one on top wins. So a
 * mod can add files and replace the base game's by giving them the same path. It cannot delete one. The layers are
 * kept in the order they were mounted, the last on top; to change the order, unmount and mount again.
 *
 * Paths are virtual: names joined by '/', case-sensitive, nothing rewritten (see Path.hpp). What exists is decided by
 * an index made when a layer is mounted or rescanned, and every lookup is an exact match against it, never a question
 * to the operating system. So `Grass.png` is not `grass.png` on Windows either: a mod that gets a case wrong breaks
 * everywhere at once, not only on the machine that happens to care. Listings are sorted by byte, since the order a
 * directory comes in differs between systems.
 *
 * Watching files for changes is a rescan: scan again, compare with the index, and report what changed as seen
 * through all the layers together (a file hidden by a higher layer that changes is no change). Mounting and
 * unmounting report the same way, so loading a mod live and reloading an edited file are one path for the caller.
 * Native change notifications could replace the polling later behind the same call.
 *
 * Threads: every read (`read`, `stat`, `list`, ...) can be called from any thread, at any time, including while
 * another thread mounts, unmounts or rescans: a reader sees the files either as they were or as they are, never half
 * of a change. Mounting, unmounting and rescanning wait for each other, and do their scanning without holding up the
 * readers. A file is read from its source outside any lock.
 */
class Vfs {
public:
  Vfs() = default;
  Vfs(Vfs const &) = delete;
  Vfs &operator=(Vfs const &) = delete;

  /**
   * @brief Put a source on top of the layers.
   * @param name What to call the layer: a mod's id. Not empty, and not in use.
   * @param source Where its files come from. It is scanned now.
   * @param limits What the layer may make the file system do (see `Limits`). A layer is untrusted unless it is given
   * `Limits::trusted()`, which is for the base game and the editor.
   * @return What the new layer changed: its files that are new, and those that now hide a file below. An error if the
   * name is taken or empty, the source cannot be scanned, or the layer has more entries than its limits allow (then
   * nothing is mounted).
   */
  std::expected<Report, Error> mount(std::string name, std::shared_ptr<Source> source,
                                     Limits limits = Limits::untrusted());

  /**
   * @brief Take a layer away.
   * @return The paths that changed because of it: files that disappear, and files that go back to what a layer below
   * has. An error if there is no such layer.
   */
  std::expected<Report, Error> unmount(std::string_view name);

  /**
   * @brief Scan every layer again and report what changed.
   *
   * A layer that cannot be scanned (its folder was deleted, or it now has more entries than its limits allow) keeps
   * its last index and is reported in `errors`.
   * Two files that differ in size or modification stamp are different; a file rewritten with the same size inside
   * the file system's clock tick is not noticed.
   */
  Report rescan();

  /** @brief The names of the layers, bottom first. */
  std::vector<std::string> layers() const;

  /** @brief Check if a file exists. A directory does not count. */
  bool exists(std::string_view path) const;

  /** @brief Check if a directory exists: some file has a path below it. The empty path is the root, always there. */
  bool isDirectory(std::string_view path) const;

  /** @brief What is known about a file: which layer wins, and its size and stamp. */
  std::expected<FileStat, Error> stat(std::string_view path) const;

  /** @brief Read a whole file, from the layer that wins. A file over its layer's `maxFileSize` is refused
   * (`LimitExceeded`) before any memory is set aside for it, even if it has grown since the scan. */
  std::expected<std::vector<std::byte>, Error> read(std::string_view path) const;

  /**
   * @brief Read a whole file into memory taken from `memory`: the same file and the same refusals as `read`, with the
   * bytes counted where the caller says (a memory category with a limit is how a mod's files are held to a budget).
   * When `memory` cannot give them the failure is `LimitExceeded`, before anything is kept.
   */
  std::expected<std::pmr::vector<std::byte>, Error> read(std::string_view path, std::pmr::memory_resource &memory) const;

  /**
   * @brief The entries directly in a directory, sorted by name (a file before a directory of the same name, which two
   * layers can make).
   * @param directory A virtual path, or the empty string for the root.
   */
  std::expected<std::vector<ListEntry>, Error> list(std::string_view directory) const;

  /**
   * @brief Every file below a directory, however deep, sorted by path.
   * @param directory A virtual path, or the empty string for the whole tree.
   */
  std::expected<std::vector<FileStat>, Error> walk(std::string_view directory = {}) const;

  /**
   * @brief Every layer that has a file, the top one first. The first is the one a read gives. What a mod that patches
   * the base game's data (adds to a list instead of replacing it) reads to get all the versions.
   * @return Empty if no layer has it.
   */
  std::vector<FileStat> layersOf(std::string_view path) const;

  /**
   * @brief Groups of paths that differ only by the case of their ASCII letters. They are different files here, and
   * the same on a case-insensitive system, so a mod that replaces `Textures/grass.png` with `Textures/Grass.png`
   * replaces nothing: this is how to find such a mistake. Each group is sorted, and so are the groups.
   */
  std::vector<std::vector<std::string>> caseCollisions() const;

  /** @brief How many paths have a file. */
  std::size_t fileCount() const;

private:
  using LayerId = std::uint32_t;
  using LayerFiles = std::map<std::string, FileInfo, std::less<>>;

  struct Layer {
    LayerId id = 0;
    std::string name;
    std::shared_ptr<Source> source;
    Limits limits;
    LayerFiles files;
  };

  // The file a path gives: which layer, and what is known of the file there.
  struct Entry {
    LayerId layer = 0;
    FileInfo info;

    friend constexpr bool operator==(Entry const &, Entry const &) = default;
  };
  using Index = std::map<std::string, Entry, std::less<>>;

  // A layer's files as they will be, for building an index before installing it.
  struct LayerView {
    LayerId id = 0;
    LayerFiles const *files = nullptr;
  };

  struct Scanned {
    LayerFiles files;
    std::vector<Skipped> skipped;
  };

  // The source that holds a path's winning file, and how big a file of its layer may be.
  struct Located {
    std::shared_ptr<Source> source;
    std::uint64_t maxSize = 0;
  };

  std::expected<Located, Error> locate(std::string_view path) const;
  static std::expected<Scanned, Error> scanLayer(std::string const &name, Source const &source, Limits const &limits);
  static Index merge(std::vector<LayerView> const &bottomToTop);
  static std::vector<Change> diff(Index const &before, Index const &after);

  Layer const &layerById(LayerId id) const;
  std::expected<Index::const_iterator, Error> openDirectory(std::string_view directory, std::string &prefix) const;

  // `mutation` makes the three writers wait for each other. Only a writer changes `stack` and `effective`, and only
  // while holding `lock` exclusively, so a writer may read them without `lock` (nobody else is changing them) and
  // scan sources, which is slow, without keeping readers waiting. Readers take `lock` shared.
  std::mutex mutation;
  mutable platform::SharedMutex lock;
  LayerId nextId = 1;
  std::vector<Layer> stack;
  Index effective;
};

} // namespace vfs
