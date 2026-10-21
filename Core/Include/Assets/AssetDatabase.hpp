#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "Assets/Cache.hpp"
#include "Assets/Importer.hpp"
#include "Assets/Types.hpp"
#include "Events/EventBus.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"
#include "Memory/Tracker.hpp"
#include "Resources/AssetId.hpp"
#include "VFS/Vfs.hpp"

namespace assets {

struct Manifest;

namespace detail {
class Shared;
struct ImportTask;
struct ImportOutcome;
} // namespace detail

/** @brief What changed for an asset: the thing a `resources::ResourceCache` owner listens for. */
enum class UpdateKind : std::uint8_t {
  /**
   * @brief A file that an importer takes appeared (a new file, a mod's, or one that was deleted and made again): the asset
   * exists now and is not imported yet, since nothing asked for it. `apply` publishes it, `scan` does not. What was
   * waiting for the asset (a resource whose load failed because there was none) can load it now.
   */
  Added,
  /** @brief A new cooked result is there: reload what was made from the old one. */
  Imported,
  /** @brief The import of the changed file failed. The earlier cooked result, if any, is still what `read` gives. */
  Failed,
  /** @brief The file is gone, and the asset with it. */
  Removed,
};

/**
 * @brief Published on the event bus (when the database has one) when an asset's cooked result changes, fails or goes away.
 * Delivered at the bus's `dispatch()`, so a listener that calls `reload(id)` on a resource cache does it at the frame's
 * sync point.
 */
struct Updated {
  resources::AssetId id;
  std::string path;
  UpdateKind kind = UpdateKind::Imported;
  /** @brief The asset's `AssetInfo::version` after the change. */
  std::uint32_t version = 0;
};

/** @brief What the database is made of. The pointed-to things must outlive it. */
struct DatabaseConfig {
  /** @brief The files. Required. */
  vfs::Vfs *files = nullptr;
  /** @brief Where imports run. Required. */
  jobs::JobSystem *jobs = nullptr;
  /** @brief The cache's folder: cooked files and the manifest. Made when first written. Required. */
  std::filesystem::path cacheDirectory;
  /** @brief Where a layer's memory category comes from. Without it nothing is counted or limited. */
  memory::Tracker *memory = nullptr;
  /** @brief Where `Updated` events go. Without it nothing is published. */
  events::EventBus *bus = nullptr;
  /**
   * @brief How many bytes the assets of a layer may hold at once (while imported and while a read result lives), 0 for
   * no limit. Asked once for each layer, when its first file is imported, and from any thread, so it must be safe to call
   * from any (`Cvar::get` is). The base game's layer is usually left unlimited and a mod's is not.
   */
  std::function<std::uint64_t(std::string_view layer)> memoryLimit;
};

/** @brief What is known about one asset. */
struct AssetInfo {
  std::string path;
  resources::AssetId id;
  /** @brief The layer its source file comes from now. */
  std::string layer;
  std::string importer;
  Status status = Status::Pending;
  /**
   * @brief How many different cooked results the asset has had in this run: 0 while it has none, 1 for the first, and up
   * by one each time a new import gives other bytes. A re-import that gives the same bytes does not move it.
   */
  std::uint32_t version = 0;
  /** @brief Why the last import failed, empty if it did not. */
  std::string error;
  /** @brief Whether a cooked result exists (it may be out of date: see `status`). */
  bool hasCooked = false;
  std::uint64_t cookedSize = 0;
  std::uint64_t outputKey = 0;
};

/** @brief What `scan` found. */
struct ScanSummary {
  /** @brief Files an importer takes: the assets. */
  std::size_t assets = 0;
  /** @brief Of them, the ones the manifest says are up to date: no import needed. */
  std::size_t ready = 0;
  /** @brief The rest: they import when they are asked for, or all at once with `requestAll`. */
  std::size_t pending = 0;
  /** @brief Files no importer takes (they are still in the file system, read directly). */
  std::size_t ignored = 0;
  /** @brief Sidecar files with no source beside them. */
  std::size_t orphanSidecars = 0;
  /** @brief Manifest entries read, the ones that no longer match a file included. */
  std::size_t manifestEntries = 0;
  /** @brief What was wrong, one line each: a manifest that could not be used, two paths with one id. */
  std::vector<std::string> problems;
};

/** @brief What `apply` did with a report of changes. */
struct ApplySummary {
  std::size_t added = 0;
  std::size_t removed = 0;
  /** @brief Assets whose source, sidecar or dependency changed. */
  std::size_t changed = 0;
  /** @brief Of those, the ones imported again at once because something had asked for them. */
  std::size_t queued = 0;
};

/** @brief What the database holds and has done. */
struct DatabaseStats {
  std::size_t assets = 0;
  std::size_t pending = 0;
  std::size_t importing = 0;
  std::size_t ready = 0;
  std::size_t failed = 0;
  /** @brief Imports that ran an importer. */
  std::uint64_t imported = 0;
  /** @brief Imports that found the cooked result still good (a touched file, equal bytes) and ran no importer. */
  std::uint64_t unchanged = 0;
  /** @brief Imports that failed. */
  std::uint64_t failures = 0;
  /** @brief Results thrown away because the file changed again while they were made. */
  std::uint64_t stale = 0;
  /** @brief Cooked files read back that were missing or damaged, so that the asset imported again. */
  std::uint64_t repaired = 0;
  /** @brief Finished imports that a budgeted `update` left for the next one. */
  std::size_t awaitingInstall = 0;
  /** @brief Whether a job is writing the manifest right now (started by `update`, not finished). */
  bool manifestWriting = false;
};

/** @brief What `collectGarbage` found. */
struct GarbageReport {
  std::size_t removedFiles = 0;
  std::uint64_t removedBytes = 0;
  std::size_t keptFiles = 0;
  std::uint64_t keptBytes = 0;
  std::size_t temporaries = 0;
};

/**
 * @brief The assets of the game: the files of the virtual file system that an importer takes, each turned into its cooked
 * form once and again whenever what it was made from changes (`Docs/adr/005-assets.md`).
 *
 * - **Identity.** An asset is named by its virtual path (`idOf`), so a mod that replaces a file replaces the asset under
 *   the same id. An importer is chosen by the end of the file's name; a file no importer takes is not an asset.
 * - **Cooking.** An import reads the source and its **sidecar** (`name.ext.meta`, JSON settings) and anything else the
 *   importer asks for, runs the importer, and stores the result in the cache under a key made of all of that. What was
 *   read is remembered as **dependencies**, so that a change to any of it imports again, and the cache's manifest keeps the
 *   same from one run to the next: a start with nothing changed finds every asset up to date from the file system's index
 *   without reading a source. A source whose stamp changed but whose bytes did not costs a read and a hash, no import.
 * - **When.** `scan` makes the table and imports nothing. An asset is imported when something asks (`read`, which
 *   imports at once on the calling thread, or `request` and `requestAll`, which queue background jobs) and, once asked
 *   for, every time it changes: `apply` takes the VFS's report of changes (a rescan, a mod mounted) and queues the
 *   imports. Results come back through a queue that `update` drains, so all state stays on one thread, and are dropped if
 *   the file changed again meanwhile.
 * - **Failure.** A broken edit keeps the last good cooked result: `read` still gives it, the status says `Failed`, the
 *   reason is `AssetInfo::error` and on the log, with the file and line, and an `Updated` event of kind `Failed` is
 *   published. Fixing the file imports again.
 * - **Memory.** Everything an import holds, and what `read` hands out, comes from the memory category of the layer the
 *   file belongs to (`assets.<layer>`), so a mod's budget stops a mod, not the program.
 *
 * Importers are registered before `scan`. Every method belongs to one thread, the one that made the database (the thread
 * of the frame loop), except the imports themselves, which run on the job system. Destroying the database cancels the
 * queued imports and waits for the running ones.
 *
 * Not there yet: dependencies on another asset's cooked result (a material on its texture: a dependency is a file),
 * a cap on the cache's size (`collectGarbage` is called by hand), imports that give several outputs, importers for
 * images and models (phase 2), reading the manifest in the background.
 */
class AssetDatabase {
public:
  explicit AssetDatabase(DatabaseConfig config);
  ~AssetDatabase();
  AssetDatabase(AssetDatabase const &) = delete;
  AssetDatabase &operator=(AssetDatabase const &) = delete;

  /**
   * @brief Register an importer. Before `scan`.
   * @return False, with the reason on the log, if its name or one of its suffixes is taken, or a suffix is not
   * acceptable (it must start with a dot, hold no `/`, and not end in `.meta`).
   */
  bool addImporter(std::unique_ptr<Importer> importer);

  /**
   * @brief Make the table of assets from the files as they are: read the manifest, walk the file system, decide for each
   * asset from the index alone whether the manifest's cooked result is still good. Imports nothing. Once.
   */
  ScanSummary scan();

  /**
   * @brief Take the changes the file system reported (`mount`, `unmount`, `rescan`): new assets appear, gone ones go,
   * changed ones (source, sidecar or a dependency) become pending, and the ones something asked for are queued. Before
   * `scan` it does nothing, since the scan will see the files as they are.
   */
  ApplySummary apply(vfs::Report const &report);

  /**
   * @brief Queue the import of one asset, unless it is up to date or already queued. A failed one is tried again. Marks it
   * as wanted, so that it imports again whenever it changes.
   * @return False if there is no such asset.
   */
  bool request(std::string_view path, jobs::Priority priority = jobs::Priority::Normal);

  /** @brief `request` for every asset that is not up to date, all of them marked as wanted. @return How many were queued. */
  std::size_t requestAll(jobs::Priority priority = jobs::Priority::Background);

  /**
   * @brief Take the results of the imports that finished: install them, publish `Updated` for each, and write the
   * manifest when everything has settled and something changed. Call it once a frame.
   *
   * With a budget it stops installing when the time is up (always after at least one result, `Budget::allowsItem`) and
   * leaves the rest for the next call, in the order they finished; `stats().awaitingInstall` says how many wait. The manifest
   * is written only when none is left, and **on a job**: this call copies what the manifest says (a fraction of a microsecond
   * an asset, outside the budget) and a Background job sorts it, makes the text and writes the file (3 to 4 microseconds an
   * asset, nearly all of it the text). One write runs at a time; a change that comes while it runs is written by the next one, and a write
   * that failed is said once, by the `update` that notices. `waitIdle` and `read` do not stop: they install everything they
   * wait for.
   * @param budget The time this call may take; unlimited by default.
   * @return How many finished imports were installed (one that the file outran, because it changed again meanwhile, is
   * dropped and not counted).
   */
  std::size_t update(jobs::Budget budget = jobs::Budget::unlimited());

  /** @brief Whether no import is queued or running (their results may still wait for `update`). */
  bool idle() const noexcept { return inFlight_ == 0; }

  /**
   * @brief Run and wait until every queued import is done and its result installed, and until the manifest write that
   * `update` started, if there is one, has finished (so the file is there when this returns, as it always was).
   */
  void waitIdle();

  /**
   * @brief The cooked bytes of an asset, imported now on the calling thread if it is not up to date (and waited for, if an
   * import of it is running). Marks it as wanted. A failed asset gives its last good result if it has one.
   * @return The bytes, from the layer's memory category; or why not: `NotFound` (no such asset), `ImportFailed` (with the
   * importer's reason and nothing earlier to give), `LimitExceeded` (the layer's budget), `Io` (the cache).
   */
  std::expected<Bytes, Error> read(std::string_view path);

  /** @brief What is known about an asset, or nothing if there is none at that path. */
  std::optional<AssetInfo> info(std::string_view path) const;

  /** @brief The same by id. */
  std::optional<AssetInfo> info(resources::AssetId id) const;

  /** @brief Every asset whose path starts with `prefix`, sorted by path. */
  std::vector<AssetInfo> list(std::string_view prefix = {}) const;

  /** @brief The assets whose import read this file (not counting its own sidecar), sorted by path. */
  std::vector<std::string> dependentsOf(std::string_view path) const;

  DatabaseStats stats() const;

  /**
   * @brief Write the manifest now, on the calling thread, after waiting for the write that `update` started if one is
   * running (two writers would share the temporary file). `update` writes it on a job when everything has settled.
   * @return What went wrong, if anything.
   */
  std::expected<void, Error> saveManifest();

  /**
   * @brief Delete the cooked files nothing refers to any more (an edit leaves its old result behind), and the temporary
   * files a crash left. Only when idle; the manifest is written first, so that what it names is kept.
   * @return What was found, or why not (not idle, or the cache cannot be listed).
   */
  std::expected<GarbageReport, Error> collectGarbage();

  /** @brief The cache's folder, as the configuration gave it. */
  std::filesystem::path const &cacheDirectory() const noexcept { return config_.cacheDirectory; }

  /** @brief Hand the database to the calling thread. */
  void adoptCurrentThread() noexcept { owner_ = std::this_thread::get_id(); }

private:
  struct Asset;

  Importer const *importerFor(std::string_view path) const;
  void checkOwner() const;
  void loadManifest(ScanSummary &summary);
  Manifest snapshotManifest() const;
  void startManifestWrite();
  void collectManifestWrite(bool wait);
  Asset *find(std::string_view path);
  Asset const *find(std::string_view path) const;
  Asset *add(vfs::FileStat const &file, Importer const &importer, ScanSummary *summary);
  void remove(Asset &asset);
  bool isClean(Asset const &asset, vfs::FileInfo const &source, Record const &record) const;
  void setEdges(Asset &asset, std::vector<Dependency> const &dependencies);
  void markDirty(Asset &asset);
  void queue(Asset &asset, jobs::Priority priority);
  detail::ImportTask makeTask(Asset const &asset) const;
  bool install(detail::ImportOutcome outcome);
  void importNow(Asset &asset);
  AssetInfo infoOf(Asset const &asset) const;

  DatabaseConfig config_;
  std::shared_ptr<detail::Shared> shared_;
  std::thread::id owner_;
  bool scanned_ = false;
  bool manifestDirty_ = false;
  /** A manifest write was started and `update` has not yet noticed that it finished. */
  bool manifestWriting_ = false;
  std::size_t inFlight_ = 0;
  jobs::JobGroup group_;
  /** The manifest write, a group of its own so that waiting for it does not wait for the imports. */
  jobs::JobGroup manifestGroup_;

  std::vector<std::unique_ptr<Importer>> importers_;
  std::map<std::string, Importer const *, std::less<>> byName_;
  std::map<std::string, Importer const *, std::less<>> bySuffix_;

  // Nodes of a map do not move, so `byId_` can point into `assets_`.
  std::map<std::string, Asset, std::less<>> assets_;
  std::map<std::uint64_t, Asset *> byId_;
  // For each file that some import read (other than its own sidecar), the assets that read it.
  std::map<std::string, std::set<std::uint64_t>, std::less<>> dependents_;
  // What the manifest had for paths that are not assets (yet): a mod that is not mounted this run keeps its records.
  std::map<std::string, Record, std::less<>> saved_;

  DatabaseStats counters_;
};

} // namespace assets
