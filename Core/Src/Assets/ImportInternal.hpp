#pragma once

// What an import needs and what it gives back, apart from the table of assets that asks for it (AssetDatabase.cpp): the
// part that runs on a worker thread. Internal to the asset database; the importers' own interface is Assets/Importer.hpp.

#include <atomic>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/Cache.hpp"
#include "Assets/Importer.hpp"
#include "Assets/Types.hpp"
#include "Memory/Tracker.hpp"
#include "VFS/Vfs.hpp"

namespace assets::detail {

/** @brief Everything one import needs, copied, so that the job touches nothing the owner thread changes. */
struct ImportTask {
  std::string path;
  std::uint64_t id = 0;
  /** @brief The asset's generation when this was queued: a result of an older one is dropped. */
  std::uint64_t generation = 0;
  Importer const *importer = nullptr;
  /** @brief The last good import, if there is one and it may be used to skip the work when nothing changed. */
  std::optional<Record> previous;
};

/** @brief What an import came to. */
struct ImportOutcome {
  std::uint64_t id = 0;
  std::uint64_t generation = 0;
  bool ok = false;
  /** @brief Ok, and the cooked result of `previous` was found still good: no importer ran. */
  bool unchanged = false;
  /** @brief When not ok: why. Its message starts with the file's name. */
  Error error;
  /** @brief When ok: the new record. */
  Record record;
  /** @brief Every file the attempt read besides the source, ok or not (a failed import is retried when one changes). */
  std::vector<Dependency> dependencies;
};

/**
 * @brief What the jobs and the owner thread share: the file system to read, the cache, the memory categories and the
 * queue the results come back through. Held by the database and by every queued job.
 */
class Shared {
public:
  Shared(vfs::Vfs const &files, std::filesystem::path cacheDirectory, memory::Tracker *tracker,
         std::function<std::uint64_t(std::string_view)> memoryLimit);

  vfs::Vfs const &files;
  CookedCache const cache;
  /** @brief Set when the database is going away: a queued job that sees it does nothing. */
  std::atomic<bool> cancelled{false};

  /**
   * @brief Where the bytes of a layer's assets are allocated: the layer's memory category, made on first use with the
   * limit `memoryLimit` gives, or the default resource when there is no tracker.
   * @return The resource, or `LimitExceeded` when the tracker has no room for another category. Any thread.
   */
  std::expected<std::pmr::memory_resource *, Error> resourceFor(std::string const &layer);

  /** @brief A finished import, for the owner thread. Any thread. */
  void push(ImportOutcome outcome);

  /** @brief Every finished import so far, in the order they finished; empties the queue. Any thread. */
  std::vector<ImportOutcome> take();

  /**
   * @brief Finished imports that the owner thread has taken and not yet installed because its budget ran out, oldest first.
   * The owner thread's alone: nothing else touches it.
   */
  std::deque<ImportOutcome> awaitingInstall;

  /**
   * @brief Why the manifest job could not write, if it could not. A job that fails sets it before it finishes (one that
   * succeeds leaves it alone) and the owner thread reads and clears it after the job's group is done, so no lock is
   * needed: one job at a time, and the group orders them.
   */
  std::optional<Error> manifestFailure;

private:
  memory::Tracker *tracker_;
  std::function<std::uint64_t(std::string_view)> memoryLimit_;

  std::mutex categoriesMutex_;
  std::map<std::string, memory::Category *, std::less<>> categories_;

  std::mutex doneMutex_;
  std::vector<ImportOutcome> done_;
};

/** @brief The name of the memory category of a layer: `assets.<layer>` with what a category name cannot hold made `_`. */
std::string categoryName(std::string_view layer);

/**
 * @brief Do one import from beginning to end: read the source and the sidecar, return early when nothing that decides the
 * result changed, otherwise run the importer and store what it made in the cache. Never throws: an exception from the
 * importer, or an allocation the layer's budget refuses, is a failed outcome. Any thread.
 */
ImportOutcome runImport(Shared &shared, ImportTask const &task) noexcept;

/**
 * @brief The name of a cooked file: a hash of the format version, the path, the importer and its version, the source's
 * bytes, and every dependency's path, presence and bytes.
 */
std::uint64_t outputKey(std::string_view path, Importer const &importer, std::uint64_t sourceHash,
                        std::vector<Dependency> const &dependencies);

} // namespace assets::detail
