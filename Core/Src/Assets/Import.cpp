#include "ImportInternal.hpp"

#include <format>
#include <new>
#include <utility>

#include "Assert/Assert.hpp"
#include "Math/Hash.hpp"

namespace assets::detail {

namespace {

/** "COOKKEY1": the seed of every output key. */
constexpr std::uint64_t keySeed = 0x434f4f4b4b455931ull;

void addText(math::Hasher64 &hasher, std::string_view text) {
  hasher.add(static_cast<std::uint64_t>(text.size()));
  hasher.update(text.data(), text.size());
}

void fail(ImportOutcome &outcome, ErrorCode code, std::string message) {
  outcome.ok = false;
  outcome.error = Error{code, std::move(message)};
}

ErrorCode fromVfs(vfs::ErrorCode code) noexcept {
  switch (code) {
  case vfs::ErrorCode::LimitExceeded:
    return ErrorCode::LimitExceeded;
  case vfs::ErrorCode::NotFound:
    return ErrorCode::NotFound;
  default:
    return ErrorCode::Io;
  }
}

/** What a file is now: whether it is there, its stamp, and the hash of its bytes (0 when they cannot be read). */
Dependency observe(Shared const &shared, std::pmr::memory_resource &memory, std::string const &path) {
  Dependency dependency;
  dependency.path = path;
  std::expected<vfs::FileStat, vfs::Error> const stat = shared.files.stat(path);
  if (!stat) {
    return dependency;
  }
  dependency.exists = true;
  dependency.info = stat->info;
  std::expected<Bytes, vfs::Error> const bytes = shared.files.read(path, memory);
  if (bytes) {
    dependency.hash = math::hashBytes(bytes->data(), bytes->size());
  }
  return dependency;
}

/**
 * The dependencies of `previous` as they are now, when every one of them is as it was and the result made from them is
 * still good; nothing when one differs. A file with the same stamp is taken as the same without a read; one with another
 * stamp is read and hashed, since a touched file is not a changed one. The sidecar was read already, as `sidecar`.
 */
std::optional<std::vector<Dependency>> unchangedDependencies(Shared const &shared, std::pmr::memory_resource &memory,
                                                             Record const &previous, Dependency const &sidecar) {
  std::vector<Dependency> current;
  current.reserve(previous.dependencies.size());
  current.push_back(sidecar);
  for (std::size_t i = 1; i < previous.dependencies.size(); ++i) {
    Dependency const &old = previous.dependencies[i];
    std::expected<vfs::FileStat, vfs::Error> const stat = shared.files.stat(old.path);
    if (stat.has_value() != old.exists) {
      return std::nullopt; // it appeared, or it is gone
    }
    if (!stat || stat->info == old.info) {
      current.push_back(old); // missing before and now, or the same stamp
      continue;
    }
    Dependency const now = observe(shared, memory, old.path);
    if (!now.exists || old.hash == 0 || now.hash != old.hash) {
      return std::nullopt;
    }
    current.push_back(now);
  }
  return current;
}

/** The whole import, which may throw: `runImport` turns that into a failed outcome. */
void importInto(Shared &shared, ImportTask const &task, ImportOutcome &outcome) {
  std::string const &path = task.path;
  Importer const &importer = *task.importer;

  // The stamp is read before the bytes (see ImportContext::readRecorded): a file rewritten in between is then recorded with
  // the older stamp, and the next check finds the difference.
  std::expected<vfs::FileStat, vfs::Error> const stat = shared.files.stat(path);
  if (!stat) {
    fail(outcome, ErrorCode::NotFound, std::format("{}: the file is gone", path));
    return;
  }
  std::expected<std::pmr::memory_resource *, Error> const resource = shared.resourceFor(stat->layer);
  if (!resource) {
    fail(outcome, resource.error().code, std::format("{}: {}", path, resource.error().message));
    return;
  }
  std::pmr::memory_resource &memory = **resource;

  std::expected<Bytes, vfs::Error> source = shared.files.read(path, memory);
  if (!source) {
    fail(outcome, fromVfs(source.error().code), std::format("{}: {}", path, source.error().message));
    return;
  }
  std::uint64_t const sourceHash = math::hashBytes(source->data(), source->size());

  ImportContext context(shared.files, memory, path, std::move(*source));
  if (std::expected<void, std::string> const sidecar = context.loadSidecar(); !sidecar) {
    fail(outcome, ErrorCode::ImportFailed, sidecar.error());
    return;
  }
  ENGINE_CHECK(!context.dependencies().empty(), "the sidecar is always the first dependency");
  if (context.dependencies().empty()) {
    fail(outcome, ErrorCode::ImportFailed, std::format("{}: the sidecar was not read", path));
    return;
  }
  Dependency const &sidecar = context.dependencies().front();

  // Nothing that decides the result changed (the file was touched, or an edit was undone): keep the cooked file.
  if (task.previous) {
    Record const &previous = *task.previous;
    bool const sameInputs = previous.sourceHash == sourceHash && previous.importer == importer.name() &&
                            previous.importerVersion == importer.version() && !previous.dependencies.empty() &&
                            previous.dependencies.front().path == sidecar.path &&
                            previous.dependencies.front().exists == sidecar.exists &&
                            previous.dependencies.front().hash == sidecar.hash;
    if (sameInputs && shared.cache.contains(previous.outputKey)) {
      if (std::optional<std::vector<Dependency>> dependencies = unchangedDependencies(shared, memory, previous, sidecar)) {
        outcome.ok = true;
        outcome.unchanged = true;
        outcome.record = previous;
        outcome.record.layer = stat->layer;
        outcome.record.source = stat->info;
        outcome.record.dependencies = *dependencies;
        outcome.dependencies = std::move(*dependencies);
        return;
      }
    }
  }

  std::expected<Bytes, std::string> cooked = importer.import(context);
  outcome.dependencies = context.dependencies();
  if (!cooked) {
    fail(outcome, ErrorCode::ImportFailed, std::move(cooked.error()));
    return;
  }

  std::uint64_t const key = outputKey(path, importer, sourceHash, outcome.dependencies);
  if (std::expected<void, Error> const stored = shared.cache.store(key, {cooked->data(), cooked->size()}); !stored) {
    fail(outcome, stored.error().code, std::format("{}: {}", path, stored.error().message));
    return;
  }

  outcome.ok = true;
  outcome.record.layer = stat->layer;
  outcome.record.source = stat->info;
  outcome.record.sourceHash = sourceHash;
  outcome.record.importer = std::string(importer.name());
  outcome.record.importerVersion = importer.version();
  outcome.record.dependencies = outcome.dependencies;
  outcome.record.outputKey = key;
  outcome.record.cookedSize = cooked->size();
}

} // namespace

Shared::Shared(vfs::Vfs const &filesToRead, std::filesystem::path cacheDirectory, memory::Tracker *tracker,
               std::function<std::uint64_t(std::string_view)> memoryLimit)
    : files(filesToRead), cache(std::move(cacheDirectory)), tracker_(tracker), memoryLimit_(std::move(memoryLimit)) {}

std::string categoryName(std::string_view layer) {
  std::string name = "assets.";
  for (char const c : layer) {
    bool const allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                         c == '.' || c == ':' || c == '-';
    name.push_back(allowed ? c : '_');
  }
  if (name.size() > memory::Tracker::maxNameBytes) {
    name.resize(memory::Tracker::maxNameBytes);
  }
  return name;
}

std::expected<std::pmr::memory_resource *, Error> Shared::resourceFor(std::string const &layer) {
  if (tracker_ == nullptr) {
    return std::pmr::get_default_resource();
  }
  memory::Category *category = nullptr;
  std::string problem;
  {
    std::lock_guard const lock(categoriesMutex_);
    if (auto const found = categories_.find(layer); found != categories_.end()) {
      category = found->second;
    } else {
      memory::CategoryOptions options;
      options.limit = memoryLimit_ ? memoryLimit_(layer) : 0;
      std::expected<memory::Category *, std::string> made = tracker_->tryCategory(categoryName(layer), options);
      if (made) {
        category = *made;
        categories_.emplace(layer, category);
      } else {
        problem = std::move(made.error());
      }
    }
  }
  if (category == nullptr) {
    return std::unexpected(Error{ErrorCode::LimitExceeded, std::move(problem)});
  }
  return category;
}

void Shared::push(ImportOutcome outcome) {
  std::lock_guard const lock(doneMutex_);
  done_.push_back(std::move(outcome));
}

std::vector<ImportOutcome> Shared::take() {
  std::vector<ImportOutcome> taken;
  {
    std::lock_guard const lock(doneMutex_);
    taken.swap(done_);
  }
  return taken;
}

ImportOutcome runImport(Shared &shared, ImportTask const &task) noexcept {
  ImportOutcome outcome;
  outcome.id = task.id;
  outcome.generation = task.generation;
  try {
    importInto(shared, task, outcome);
  } catch (std::bad_alloc const &) {
    fail(outcome, ErrorCode::LimitExceeded,
         std::format("{}: not enough memory for the import (the layer's memory budget, or the machine's)", task.path));
  } catch (std::exception const &error) {
    fail(outcome, ErrorCode::ImportFailed, std::format("{}: the importer failed with an exception: {}", task.path, error.what()));
  } catch (...) {
    fail(outcome, ErrorCode::ImportFailed, std::format("{}: the importer failed with an exception", task.path));
  }
  return outcome;
}

std::uint64_t outputKey(std::string_view path, Importer const &importer, std::uint64_t sourceHash,
                        std::vector<Dependency> const &dependencies) {
  math::Hasher64 hasher(keySeed);
  hasher.add(cookFormatVersion);
  addText(hasher, path);
  addText(hasher, importer.name());
  hasher.add(importer.version());
  hasher.add(sourceHash);
  hasher.add(static_cast<std::uint64_t>(dependencies.size()));
  for (Dependency const &dependency : dependencies) {
    addText(hasher, dependency.path);
    hasher.add(static_cast<std::uint8_t>(dependency.exists ? 1 : 0));
    hasher.add(dependency.hash);
  }
  return hasher.digest();
}

} // namespace assets::detail
