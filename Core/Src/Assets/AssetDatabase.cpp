#include "Assets/AssetDatabase.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <fstream>
#include <system_error>
#include <utility>

#include "Assert/Assert.hpp"
#include "Assets/Manifest.hpp"
#include "ImportInternal.hpp"
#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"

namespace assets {

namespace {

logging::Channel const channel{"assets"};

namespace fs = std::filesystem;

/** A manifest of more than this is not read: it has one entry for each asset, and a gigabyte is millions of them. */
constexpr std::uintmax_t maxManifestBytes = std::uintmax_t{1} << 30;

/** The last name of a path: what a suffix is matched against, so that a folder's name never counts. */
std::string_view fileName(std::string_view path) noexcept { return path.substr(path.rfind('/') + 1); } // npos + 1 is 0

/** A file with a name longer than the suffix: one that is only `.meta` is not the sidecar of anything. */
bool isSidecar(std::string_view path) noexcept {
  std::string_view const name = fileName(path);
  return name.size() > sidecarSuffix.size() && name.ends_with(sidecarSuffix);
}

std::string_view sidecarOwner(std::string_view sidecar) noexcept {
  return sidecar.substr(0, sidecar.size() - sidecarSuffix.size());
}

bool acceptableSuffix(std::string const &suffix) {
  return suffix.size() >= 2 && suffix.front() == '.' && suffix.find('/') == std::string::npos &&
         suffix.find('\\') == std::string::npos && !suffix.ends_with(sidecarSuffix);
}

/**
 * Sort the manifest by path, make its text and put it in `file` through a temporary file renamed over the old one. This is
 * nearly all of the cost of a manifest (the text), so it takes the manifest by value and touches nothing of the database: the
 * job that `update` starts and the synchronous `saveManifest` both run it. Any thread; nothing is thrown out of it.
 */
std::expected<void, Error> writeManifestFile(Manifest manifest, fs::path const &file) noexcept {
  try {
    std::ranges::sort(manifest.assets, {}, &ManifestAsset::path);
    std::string const text = dumpManifest(manifest);
    if (text.empty()) {
      return std::unexpected(Error{ErrorCode::Io, "the manifest could not be written as text"});
    }

    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    fs::path temporary = file;
    temporary += ".tmp";
    {
      std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
      out.write(text.data(), static_cast<std::streamsize>(text.size()));
      out.flush();
      if (!out) {
        out.close();
        fs::remove(temporary, error);
        return std::unexpected(Error{ErrorCode::Io, std::format("cannot write {}", temporary.string())});
      }
    }
    fs::rename(temporary, file, error);
    if (error) {
      std::string message = std::format("cannot replace {}: {}", file.string(), error.message());
      std::error_code ignored;
      fs::remove(temporary, ignored);
      return std::unexpected(Error{ErrorCode::Io, std::move(message)});
    }
    return {};
  } catch (std::exception const &exception) {
    return std::unexpected(Error{ErrorCode::Io, std::format("the manifest could not be written: {}", exception.what())});
  }
}

} // namespace

/** What the table knows of one asset. */
struct AssetDatabase::Asset {
  std::string path;
  resources::AssetId id;
  Importer const *importer = nullptr;
  /** The layer the source file comes from now. */
  std::string layer;
  Status status = Status::Pending;
  /** The last good import: what the cooked file is made from. Kept while a newer import fails or is on its way. */
  std::optional<Record> good;
  /** Goes up whenever what an import in flight saw is out of date, so that its result is dropped. */
  std::uint64_t generation = 0;
  std::uint32_t version = 0;
  std::string error;
  /** What kind of failure `error` is, so that `read` can give it back as it was. */
  ErrorCode errorCode = ErrorCode::ImportFailed;
  /** Something asked for it (`read`, `request`): from now on a change imports it again at once. */
  bool wanted = false;
  /** The keys of `dependents_` this asset is listed under. */
  std::vector<std::string> edges;
};

AssetDatabase::AssetDatabase(DatabaseConfig config) : config_(std::move(config)), owner_(std::this_thread::get_id()) {
  ENGINE_CHECK(config_.files != nullptr && config_.jobs != nullptr && !config_.cacheDirectory.empty(),
               "an AssetDatabase needs the files, the job system and a cache folder");
  shared_ = std::make_shared<detail::Shared>(*config_.files, config_.cacheDirectory, config_.memory, config_.memoryLimit);
}

AssetDatabase::~AssetDatabase() {
  // Queued imports see the flag and return at once; the running ones finish. Jobs hold `shared_` themselves, but the
  // importers they call are owned by this object.
  shared_->cancelled.store(true);
  config_.jobs->wait(group_);
  // A manifest write that was started is finished, not dropped: it carries what the last imports made, and a start that
  // lacks it imports those again.
  config_.jobs->wait(manifestGroup_);
}

void AssetDatabase::checkOwner() const {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the asset database belongs to one thread");
}

bool AssetDatabase::addImporter(std::unique_ptr<Importer> importer) {
  checkOwner();
  ENGINE_ASSERT(!scanned_, "importers are registered before scan()");
  if (!importer) {
    return false;
  }
  std::string const name(importer->name());
  if (name.empty() || byName_.contains(name)) {
    logging::warning(channel, "an importer called '{}' cannot be added: the name is empty or taken", name);
    return false;
  }
  std::vector<std::string> const suffixes = importer->suffixes();
  if (suffixes.empty()) {
    logging::warning(channel, "the importer '{}' takes no file names", name);
    return false;
  }
  std::set<std::string> seen;
  for (std::string const &suffix : suffixes) {
    if (!acceptableSuffix(suffix)) {
      logging::warning(channel,
                       "the importer '{}' cannot take '{}': a suffix starts with a dot, has no slash and does not end in {}",
                       name, suffix, sidecarSuffix);
      return false;
    }
    if (bySuffix_.contains(suffix) || !seen.insert(suffix).second) {
      logging::warning(channel, "the importer '{}' cannot take '{}': another importer has it", name, suffix);
      return false;
    }
  }
  for (std::string const &suffix : suffixes) {
    bySuffix_.emplace(suffix, importer.get());
  }
  byName_.emplace(name, importer.get());
  importers_.push_back(std::move(importer));
  return true;
}

Importer const *AssetDatabase::importerFor(std::string_view path) const {
  std::string_view const name = fileName(path);
  Importer const *best = nullptr;
  std::size_t bestLength = 0;
  for (auto const &[suffix, importer] : bySuffix_) {
    if (suffix.size() > bestLength && name.size() > suffix.size() && name.ends_with(suffix)) {
      best = importer;
      bestLength = suffix.size();
    }
  }
  return best;
}

AssetDatabase::Asset *AssetDatabase::find(std::string_view path) {
  auto const it = assets_.find(path);
  return it == assets_.end() ? nullptr : &it->second;
}

AssetDatabase::Asset const *AssetDatabase::find(std::string_view path) const {
  auto const it = assets_.find(path);
  return it == assets_.end() ? nullptr : &it->second;
}

void AssetDatabase::loadManifest(ScanSummary &summary) {
  fs::path const file = shared_->cache.manifestPath();
  std::error_code error;
  std::uintmax_t const size = fs::file_size(file, error);
  if (error) {
    return; // no manifest yet: the first run, or a cache that was thrown away
  }
  auto const problem = [&](std::string line) {
    logging::warning(channel, "{}", line);
    summary.problems.push_back(std::move(line));
  };
  if (size > maxManifestBytes) {
    problem(std::format("{}: {} bytes is too big for a manifest, so it is not used", file.string(), size));
    return;
  }
  std::string text(static_cast<std::size_t>(size), '\0');
  {
    std::ifstream in(file, std::ios::binary);
    if (!in.read(text.data(), static_cast<std::streamsize>(size))) {
      problem(std::format("{}: it could not be read, so it is not used", file.string()));
      return;
    }
  }
  std::expected<Manifest, std::string> parsed = parseManifest(text);
  if (!parsed) {
    problem(std::format("the manifest of the cache cannot be used (everything imports again): {}", parsed.error()));
    return;
  }
  if (parsed->cookVersion != cookFormatVersion) {
    logging::info(channel, "the cache was written in format {} and this program writes {}: everything imports again",
                  parsed->cookVersion, cookFormatVersion);
    return;
  }
  summary.manifestEntries = parsed->assets.size();
  for (ManifestAsset const &entry : parsed->assets) {
    saved_[entry.path] = toRecord(entry);
  }
}

AssetDatabase::Asset *AssetDatabase::add(vfs::FileStat const &file, Importer const &importer, ScanSummary *summary) {
  resources::AssetId const id = idOf(file.path);
  if (auto const clash = byId_.find(id.value); clash != byId_.end()) {
    std::string line = std::format("'{}' and '{}' have the same asset id, so the second is not an asset", clash->second->path,
                                   file.path);
    logging::warning(channel, "{}", line);
    if (summary != nullptr) {
      summary->problems.push_back(std::move(line));
    }
    return nullptr;
  }
  auto const [position, inserted] = assets_.try_emplace(file.path);
  ENGINE_ASSERT(inserted, "an asset is added once");
  Asset &asset = position->second;
  asset.path = file.path;
  asset.id = id;
  asset.importer = &importer;
  asset.layer = file.layer;
  byId_.emplace(id.value, &asset);

  if (auto const saved = saved_.find(file.path); saved != saved_.end()) {
    Record record = std::move(saved->second);
    saved_.erase(saved);
    bool const clean = isClean(asset, file.info, record);
    setEdges(asset, record.dependencies);
    asset.good = std::move(record);
    asset.version = 1;
    asset.status = clean ? Status::Ready : Status::Pending;
  }
  return &asset;
}

void AssetDatabase::remove(Asset &asset) {
  setEdges(asset, {});
  byId_.erase(asset.id.value);
  std::string const path = asset.path; // `asset` is gone after the erase
  assets_.erase(path);
}

bool AssetDatabase::isClean(Asset const &asset, vfs::FileInfo const &source, Record const &record) const {
  if (record.dependencies.empty() || record.dependencies.front().path != asset.path + std::string(sidecarSuffix)) {
    return false; // not a record this program wrote
  }
  if (record.layer != asset.layer || !(record.source == source) || record.importer != asset.importer->name() ||
      record.importerVersion != asset.importer->version()) {
    return false;
  }
  for (Dependency const &dependency : record.dependencies) {
    std::expected<vfs::FileStat, vfs::Error> const stat = config_.files->stat(dependency.path);
    if (stat.has_value() != dependency.exists) {
      return false;
    }
    if (stat && !(stat->info == dependency.info)) {
      return false;
    }
  }
  return true;
}

void AssetDatabase::setEdges(Asset &asset, std::vector<Dependency> const &dependencies) {
  for (std::string const &path : asset.edges) {
    if (auto const it = dependents_.find(path); it != dependents_.end()) {
      it->second.erase(asset.id.value);
      if (it->second.empty()) {
        dependents_.erase(it);
      }
    }
  }
  asset.edges.clear();
  // The sidecar is found by its name (`apply` maps `x.png.meta` to `x.png`), and a source is the asset's own change: neither
  // needs an edge, which keeps the table small for the many assets with no dependency but a missing sidecar.
  std::string const sidecar = asset.path + std::string(sidecarSuffix);
  for (Dependency const &dependency : dependencies) {
    if (dependency.path == sidecar || dependency.path == asset.path) {
      continue;
    }
    if (dependents_[dependency.path].insert(asset.id.value).second) {
      asset.edges.push_back(dependency.path);
    }
  }
}

ScanSummary AssetDatabase::scan() {
  checkOwner();
  ENGINE_ZONE("assets.scan");
  ENGINE_ASSERT(!scanned_, "scan() is called once");
  scanned_ = true;

  ScanSummary summary;
  loadManifest(summary);
  std::expected<std::vector<vfs::FileStat>, vfs::Error> const walked = config_.files->walk();
  if (!walked) {
    std::string line = std::format("the files cannot be listed: {}", walked.error().message);
    logging::error(channel, "{}", line);
    summary.problems.push_back(std::move(line));
    return summary;
  }
  for (vfs::FileStat const &file : *walked) {
    if (isSidecar(file.path)) {
      if (!config_.files->exists(sidecarOwner(file.path))) {
        ++summary.orphanSidecars;
      }
      continue;
    }
    Importer const *importer = importerFor(file.path);
    if (importer == nullptr) {
      ++summary.ignored;
      continue;
    }
    if (Asset const *asset = add(file, *importer, &summary)) {
      ++summary.assets;
      if (asset->status == Status::Ready) {
        ++summary.ready;
      } else {
        ++summary.pending;
      }
    }
  }
  if (summary.orphanSidecars > 0) {
    logging::warning(channel, "{} sidecar files have no source beside them", summary.orphanSidecars);
  }
  logging::info(channel, "{} assets: {} up to date from the cache, {} to import ({} other files, {} manifest entries)",
                summary.assets, summary.ready, summary.pending, summary.ignored, summary.manifestEntries);
  return summary;
}

ApplySummary AssetDatabase::apply(vfs::Report const &report) {
  checkOwner();
  ENGINE_ZONE("assets.apply");
  ApplySummary summary;
  if (!scanned_) {
    return summary;
  }

  std::set<std::uint64_t> dirty;
  for (vfs::Change const &change : report.changes) {
    std::string_view const path = change.path;
    if (isSidecar(path)) {
      if (Asset const *owner = find(sidecarOwner(path))) {
        dirty.insert(owner->id.value);
      }
    } else if (Importer const *importer = importerFor(path)) {
      Asset *asset = find(path);
      if (change.kind == vfs::ChangeKind::Removed) {
        if (asset != nullptr) {
          if (config_.bus != nullptr) {
            config_.bus->publish(Updated{asset->id, asset->path, UpdateKind::Removed, asset->version});
          }
          remove(*asset);
          ++summary.removed;
        }
      } else if (std::expected<vfs::FileStat, vfs::Error> const stat = config_.files->stat(path)) {
        if (asset == nullptr) {
          if (Asset const *const added = add(*stat, *importer, nullptr); added != nullptr) {
            ++summary.added;
            if (config_.bus != nullptr) {
              config_.bus->publish(Updated{added->id, added->path, UpdateKind::Added, 0});
            }
          }
        } else {
          asset->layer = stat->layer;
          dirty.insert(asset->id.value);
        }
      }
    }
    if (auto const readers = dependents_.find(path); readers != dependents_.end()) {
      dirty.insert(readers->second.begin(), readers->second.end());
    }
  }

  for (std::uint64_t const id : dirty) {
    auto const it = byId_.find(id);
    if (it == byId_.end()) {
      continue; // removed above
    }
    Asset &asset = *it->second;
    markDirty(asset);
    ++summary.changed;
    if (asset.status == Status::Importing) {
      ++summary.queued;
    }
  }
  return summary;
}

void AssetDatabase::markDirty(Asset &asset) {
  ++asset.generation; // an import in flight saw the old file
  asset.status = Status::Pending;
  if (asset.wanted) {
    queue(asset, jobs::Priority::Background);
  }
}

detail::ImportTask AssetDatabase::makeTask(Asset const &asset) const {
  detail::ImportTask task;
  task.path = asset.path;
  task.id = asset.id.value;
  task.generation = asset.generation;
  task.importer = asset.importer;
  task.previous = asset.good;
  return task;
}

void AssetDatabase::queue(Asset &asset, jobs::Priority priority) {
  asset.status = Status::Importing;
  ++inFlight_;
  config_.jobs->submit(
      group_,
      [shared = shared_, task = makeTask(asset)]() mutable noexcept {
        if (!shared->cancelled.load()) {
          shared->push(detail::runImport(*shared, task));
        }
      },
      priority, "asset import");
}

bool AssetDatabase::request(std::string_view path, jobs::Priority priority) {
  checkOwner();
  Asset *asset = find(path);
  if (asset == nullptr) {
    return false;
  }
  asset->wanted = true;
  if (asset->status == Status::Pending || asset->status == Status::Failed) {
    queue(*asset, priority);
  }
  return true;
}

std::size_t AssetDatabase::requestAll(jobs::Priority priority) {
  checkOwner();
  std::size_t queued = 0;
  for (auto &[path, asset] : assets_) {
    asset.wanted = true;
    if (asset.status == Status::Pending || asset.status == Status::Failed) {
      queue(asset, priority);
      ++queued;
    }
  }
  return queued;
}

bool AssetDatabase::install(detail::ImportOutcome outcome) {
  auto const found = byId_.find(outcome.id);
  if (found == byId_.end() || found->second->generation != outcome.generation) {
    ++counters_.stale; // the file changed again (or is gone) while this was made
    return false;
  }
  Asset &asset = *found->second;
  setEdges(asset, outcome.dependencies);

  if (outcome.ok) {
    bool const changed = !asset.good || asset.good->outputKey != outcome.record.outputKey;
    asset.good = std::move(outcome.record);
    asset.status = Status::Ready;
    asset.error.clear();
    asset.errorCode = ErrorCode::ImportFailed;
    manifestDirty_ = true;
    if (outcome.unchanged) {
      ++counters_.unchanged;
    } else {
      ++counters_.imported;
    }
    if (changed) {
      ++asset.version;
      logging::debug(channel, "{}: imported ({} bytes, version {})", asset.path, asset.good->cookedSize, asset.version);
      if (config_.bus != nullptr) {
        config_.bus->publish(Updated{asset.id, asset.path, UpdateKind::Imported, asset.version});
      }
    }
  } else {
    asset.status = Status::Failed;
    asset.error = outcome.error.message;
    asset.errorCode = outcome.error.code;
    ++counters_.failures;
    logging::warning(channel, "{}", outcome.error.message);
    if (config_.bus != nullptr) {
      config_.bus->publish(Updated{asset.id, asset.path, UpdateKind::Failed, asset.version});
    }
  }
  return true;
}

void AssetDatabase::importNow(Asset &asset) {
  detail::ImportTask const task = makeTask(asset);
  install(detail::runImport(*shared_, task));
}

std::size_t AssetDatabase::update(jobs::Budget budget) {
  checkOwner();
  if (!scanned_) {
    return 0;
  }
  ENGINE_ZONE("assets.update");
  // What finished since the last call goes behind what the last budget left, so the order stays the order they finished in.
  std::deque<detail::ImportOutcome> &waiting = shared_->awaitingInstall;
  for (detail::ImportOutcome &outcome : shared_->take()) {
    waiting.push_back(std::move(outcome));
  }
  std::size_t installed = 0;
  std::size_t taken = 0;
  while (!waiting.empty() && budget.allowsItem(taken)) {
    detail::ImportOutcome outcome = std::move(waiting.front());
    waiting.pop_front();
    ++taken;
    ENGINE_ASSERT(inFlight_ > 0, "a result came back for an import that was not queued");
    if (inFlight_ > 0) {
      --inFlight_;
    }
    if (install(std::move(outcome))) {
      ++installed;
    }
  }
  collectManifestWrite(false);
  if (manifestDirty_ && inFlight_ == 0 && !manifestWriting_) {
    startManifestWrite();
  }
  return installed;
}

void AssetDatabase::waitIdle() {
  checkOwner();
  while (inFlight_ > 0) {
    config_.jobs->wait(group_);
    update(); // every result is in the queue by the time the group is done
  }
  collectManifestWrite(true); // the last update may have started the write
}

std::expected<Bytes, Error> AssetDatabase::read(std::string_view path) {
  checkOwner();
  Asset *asset = find(path);
  if (asset == nullptr) {
    return std::unexpected(Error{ErrorCode::NotFound, std::format("there is no asset at '{}'", path)});
  }
  asset->wanted = true;
  if (asset->status == Status::Importing) {
    waitIdle();
  }
  if (asset->status == Status::Pending) {
    importNow(*asset);
  }

  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!asset->good) {
      return std::unexpected(Error{asset->error.empty() ? ErrorCode::ImportFailed : asset->errorCode,
                                   asset->error.empty() ? std::format("{}: it has no cooked form", path) : asset->error});
    }
    std::expected<std::pmr::memory_resource *, Error> const resource = shared_->resourceFor(asset->layer);
    if (!resource) {
      return std::unexpected(resource.error());
    }
    std::expected<Bytes, Error> bytes = shared_->cache.load(asset->good->outputKey, **resource);
    if (bytes) {
      return bytes;
    }
    if (bytes.error().code == ErrorCode::LimitExceeded) {
      return bytes; // the budget, not the file: importing again would not help
    }
    // The cooked file is missing or damaged. A damaged file must go: storing the new one would keep it, and the import would
    // take it for the good result of the last one. With it gone, that import finds nothing to skip the importer with.
    logging::warning(channel, "{}: the cooked file cannot be used ({}), so it is imported again", path, bytes.error().message);
    ++counters_.repaired;
    shared_->cache.remove(asset->good->outputKey);
    importNow(*asset);
    if (asset->status != Status::Ready) {
      return std::unexpected(Error{asset->errorCode, asset->error});
    }
  }
  return std::unexpected(Error{ErrorCode::Io, std::format("{}: the cooked file cannot be read even after importing it again", path)});
}

AssetInfo AssetDatabase::infoOf(Asset const &asset) const {
  AssetInfo info;
  info.path = asset.path;
  info.id = asset.id;
  info.layer = asset.layer;
  info.importer = std::string(asset.importer->name());
  info.status = asset.status;
  info.version = asset.version;
  info.error = asset.error;
  info.hasCooked = asset.good.has_value();
  if (asset.good) {
    info.cookedSize = asset.good->cookedSize;
    info.outputKey = asset.good->outputKey;
  }
  return info;
}

std::optional<AssetInfo> AssetDatabase::info(std::string_view path) const {
  checkOwner();
  Asset const *asset = find(path);
  return asset == nullptr ? std::nullopt : std::optional<AssetInfo>(infoOf(*asset));
}

std::optional<AssetInfo> AssetDatabase::info(resources::AssetId id) const {
  checkOwner();
  auto const it = byId_.find(id.value);
  return it == byId_.end() ? std::nullopt : std::optional<AssetInfo>(infoOf(*it->second));
}

std::vector<AssetInfo> AssetDatabase::list(std::string_view prefix) const {
  checkOwner();
  std::vector<AssetInfo> found;
  for (auto it = assets_.lower_bound(prefix); it != assets_.end() && it->first.starts_with(prefix); ++it) {
    found.push_back(infoOf(it->second));
  }
  return found;
}

std::vector<std::string> AssetDatabase::dependentsOf(std::string_view path) const {
  checkOwner();
  std::vector<std::string> paths;
  if (auto const it = dependents_.find(path); it != dependents_.end()) {
    for (std::uint64_t const id : it->second) {
      if (auto const asset = byId_.find(id); asset != byId_.end()) {
        paths.push_back(asset->second->path);
      }
    }
  }
  std::ranges::sort(paths);
  return paths;
}

DatabaseStats AssetDatabase::stats() const {
  checkOwner();
  DatabaseStats stats = counters_;
  stats.assets = assets_.size();
  stats.awaitingInstall = shared_->awaitingInstall.size();
  stats.manifestWriting = !manifestGroup_.isDone(); // a group with nothing in it is done, so this is false when no write ran
  for (auto const &[path, asset] : assets_) {
    switch (asset.status) {
    case Status::Pending:
      ++stats.pending;
      break;
    case Status::Importing:
      ++stats.importing;
      break;
    case Status::Ready:
      ++stats.ready;
      break;
    case Status::Failed:
      ++stats.failed;
      break;
    }
  }
  return stats;
}

Manifest AssetDatabase::snapshotManifest() const {
  checkOwner();
  ENGINE_ZONE("assets.manifest_snapshot");
  Manifest manifest;
  manifest.cookVersion = cookFormatVersion;
  manifest.assets.reserve(assets_.size() + saved_.size());
  for (auto const &[path, asset] : assets_) {
    if (asset.good) {
      manifest.assets.push_back(toManifest(path, *asset.good));
    }
  }
  for (auto const &[path, record] : saved_) {
    manifest.assets.push_back(toManifest(path, record)); // a mod that is not mounted this run keeps its entries
  }
  return manifest; // in table order; the writer sorts it
}

void AssetDatabase::startManifestWrite() {
  ENGINE_ASSERT(!manifestWriting_, "one manifest write at a time: they share a temporary file");
  // The copy has everything installed so far. A change after it makes the manifest dirty again, and the next `update` that
  // finds the write finished writes once more.
  manifestDirty_ = false;
  manifestWriting_ = true;
  config_.jobs->submit(
      manifestGroup_,
      [shared = shared_, file = shared_->cache.manifestPath(), manifest = snapshotManifest()]() mutable noexcept {
        if (std::expected<void, Error> written = writeManifestFile(std::move(manifest), file); !written) {
          shared->manifestFailure = std::move(written.error()); // the owner thread says it, once, and clears it
        }
      },
      jobs::Priority::Background, "assets manifest");
}

void AssetDatabase::collectManifestWrite(bool wait) {
  if (!manifestWriting_) {
    return;
  }
  if (wait) {
    config_.jobs->wait(manifestGroup_);
  } else if (!manifestGroup_.isDone()) {
    return;
  }
  manifestWriting_ = false;
  if (shared_->manifestFailure) {
    // Said once: the manifest is dirty again only by a change, so a write that keeps failing is not tried every frame.
    logging::warning(channel, "the manifest could not be written: {}", shared_->manifestFailure->message);
    shared_->manifestFailure.reset();
  }
}

std::expected<void, Error> AssetDatabase::saveManifest() {
  checkOwner();
  ENGINE_ZONE("assets.save_manifest");
  collectManifestWrite(true);
  if (std::expected<void, Error> written = writeManifestFile(snapshotManifest(), shared_->cache.manifestPath()); !written) {
    return written;
  }
  manifestDirty_ = false;
  return {};
}

std::expected<GarbageReport, Error> AssetDatabase::collectGarbage() {
  checkOwner();
  ENGINE_ZONE("assets.collect_garbage");
  if (inFlight_ > 0) {
    return std::unexpected(Error{ErrorCode::Busy, "imports are running: collect the garbage when they are done"});
  }
  if (std::expected<void, Error> const saved = saveManifest(); !saved) {
    return std::unexpected(saved.error());
  }
  std::set<std::uint64_t> live;
  for (auto const &[path, asset] : assets_) {
    if (asset.good) {
      live.insert(asset.good->outputKey);
    }
  }
  for (auto const &[path, record] : saved_) {
    live.insert(record.outputKey);
  }

  GarbageReport report;
  for (CookedCache::Object const &object : shared_->cache.objects()) {
    if (live.contains(object.key)) {
      ++report.keptFiles;
      report.keptBytes += object.fileBytes;
    } else if (shared_->cache.remove(object.key)) {
      ++report.removedFiles;
      report.removedBytes += object.fileBytes;
    }
  }
  report.temporaries = shared_->cache.removeTemporaries();
  logging::info(channel, "cache cleaned: {} files ({} bytes) removed, {} kept", report.removedFiles, report.removedBytes,
                report.keptFiles);
  return report;
}

} // namespace assets
