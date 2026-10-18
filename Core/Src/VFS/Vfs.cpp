#include "VFS/Vfs.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>
#include <utility>

#include "Assert/Assert.hpp"
#include "Profiler/Profiler.hpp"
#include "VFS/Path.hpp"

namespace vfs {

namespace {

Error invalidPath(std::string_view path, std::string_view problem) {
  return Error{ErrorCode::InvalidPath, std::format("invalid path '{}': {}", path, problem)};
}

// Only ASCII letters are folded: deciding what a case-insensitive file system would take for the same name needs a
// Unicode table, and the mistake worth catching is `Grass.png` for `grass.png`.
char foldCase(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool startsWith(std::string_view text, std::string_view prefix) noexcept { return text.starts_with(prefix); }

// How many names a valid path has: "a/b/c.txt" has three.
std::size_t pathDepth(std::string_view path) noexcept {
  return static_cast<std::size_t>(std::ranges::count(path, '/')) + 1;
}

Error noFile(std::string_view path, bool isDirectory) {
  if (isDirectory) {
    return Error{ErrorCode::NotAFile, std::format("'{}' is a directory, not a file", path)};
  }
  return Error{ErrorCode::NotFound, std::format("no file '{}'", path)};
}

Error noDirectory(std::string_view path, bool isFile) {
  if (isFile) {
    return Error{ErrorCode::NotAFile, std::format("'{}' is a file, not a directory", path)};
  }
  return Error{ErrorCode::NotFound, std::format("no directory '{}'", path)};
}

} // namespace

std::expected<Vfs::Scanned, Error> Vfs::scanLayer(std::string const &name, Source const &source,
                                                  Limits const &limits) {
  auto scan = source.scan(limits);
  if (!scan) {
    return std::unexpected(std::move(scan.error()));
  }

  // A source is asked to stop early, but this is the check that counts: the source may not know the limits, or not
  // care.
  if (scan->files.size() + scan->skipped.size() > limits.maxEntries) {
    return std::unexpected(
        Error{ErrorCode::LimitExceeded,
              std::format("the layer has more than the {} entries a layer may have", limits.maxEntries)});
  }

  Scanned result;
  for (SourceSkip &skip : scan->skipped) {
    result.skipped.push_back({name, std::move(skip.path), skip.reason});
  }
  for (SourceFile &file : scan->files) {
    if (!pathProblem(file.path).empty()) {
      result.skipped.push_back({name, std::move(file.path), SkipReason::InvalidPath});
      continue;
    }
    if (pathDepth(file.path) > limits.maxDepth) {
      result.skipped.push_back({name, std::move(file.path), SkipReason::TooDeep});
      continue;
    }
    if (file.info.size > limits.maxFileSize) {
      result.skipped.push_back({name, std::move(file.path), SkipReason::TooLarge});
      continue;
    }
    result.files.insert_or_assign(std::move(file.path), file.info);
  }
  // Sources list in whatever order they like, and a report has to come out the same on every system.
  std::ranges::stable_sort(result.skipped, {}, &Skipped::path);
  return result;
}

Vfs::Index Vfs::merge(std::vector<LayerView> const &bottomToTop) {
  Index index;
  for (LayerView const &layer : bottomToTop) {
    for (auto const &[path, info] : *layer.files) {
      index.insert_or_assign(path, Entry{layer.id, info});
    }
  }
  return index;
}

std::vector<Change> Vfs::diff(Index const &before, Index const &after) {
  std::vector<Change> changes;
  auto a = before.begin();
  auto b = after.begin();
  while (a != before.end() || b != after.end()) {
    if (b == after.end() || (a != before.end() && a->first < b->first)) {
      changes.push_back({a->first, ChangeKind::Removed});
      ++a;
    } else if (a == before.end() || b->first < a->first) {
      changes.push_back({b->first, ChangeKind::Added});
      ++b;
    } else {
      // The same path in both. A different layer is a change even if the file looks the same: a read gives other bytes.
      if (a->second != b->second) {
        changes.push_back({b->first, ChangeKind::Modified});
      }
      ++a;
      ++b;
    }
  }
  return changes;
}

Vfs::Layer const &Vfs::layerById(LayerId id) const {
  auto const it = std::ranges::find(stack, id, &Layer::id);
  ENGINE_ASSERT(it != stack.end(), "an index entry names a layer that is not mounted");
  return *it;
}

std::expected<Report, Error> Vfs::mount(std::string name, std::shared_ptr<Source> source, Limits limits) {
  ENGINE_ZONE("vfs.mount");
  if (name.empty()) {
    return std::unexpected(Error{ErrorCode::InvalidArgument, "a layer needs a name"});
  }
  if (!source) {
    return std::unexpected(Error{ErrorCode::InvalidArgument, std::format("layer '{}' has no source", name)});
  }

  std::lock_guard const mutate(mutation);
  if (std::ranges::any_of(stack, [&](Layer const &layer) { return layer.name == name; })) {
    return std::unexpected(Error{ErrorCode::LayerExists, std::format("a layer named '{}' is already mounted", name)});
  }

  auto scanned = scanLayer(name, *source, limits);
  if (!scanned) {
    return std::unexpected(
        Error{scanned.error().code, std::format("cannot mount '{}': {}", name, scanned.error().message)});
  }

  LayerId const id = nextId++;
  std::vector<LayerView> views;
  for (Layer const &layer : stack) {
    views.push_back({layer.id, &layer.files});
  }
  views.push_back({id, &scanned->files});

  Index merged = merge(views);
  Report report;
  report.changes = diff(effective, merged);
  report.skipped = std::move(scanned->skipped);

  std::unique_lock const install(lock);
  stack.push_back(Layer{id, std::move(name), std::move(source), limits, std::move(scanned->files)});
  effective = std::move(merged);
  return report;
}

std::expected<Report, Error> Vfs::unmount(std::string_view name) {
  std::lock_guard const mutate(mutation);
  auto const gone = std::ranges::find(stack, name, &Layer::name);
  if (gone == stack.end()) {
    return std::unexpected(Error{ErrorCode::NoSuchLayer, std::format("no layer named '{}'", name)});
  }

  std::vector<LayerView> views;
  for (auto it = stack.begin(); it != stack.end(); ++it) {
    if (it != gone) {
      views.push_back({it->id, &it->files});
    }
  }

  Index merged = merge(views);
  Report report;
  report.changes = diff(effective, merged);

  std::unique_lock const install(lock);
  stack.erase(gone);
  effective = std::move(merged);
  return report;
}

Report Vfs::rescan() {
  ENGINE_ZONE("vfs.rescan");
  std::lock_guard const mutate(mutation);
  Report report;

  // Scanning is the slow part and happens here, with no lock that a reader needs.
  std::vector<std::optional<LayerFiles>> fresh(stack.size());
  bool anyChange = false;
  for (std::size_t i = 0; i < stack.size(); ++i) {
    auto scanned = scanLayer(stack[i].name, *stack[i].source, stack[i].limits);
    if (!scanned) {
      report.errors.push_back({stack[i].name, std::move(scanned.error())});
      continue;
    }
    std::ranges::move(scanned->skipped, std::back_inserter(report.skipped));
    if (scanned->files != stack[i].files) {
      fresh[i] = std::move(scanned->files);
      anyChange = true;
    }
  }
  if (!anyChange) {
    return report;
  }

  std::vector<LayerView> views;
  for (std::size_t i = 0; i < stack.size(); ++i) {
    views.push_back({stack[i].id, fresh[i] ? &*fresh[i] : &stack[i].files});
  }
  Index merged = merge(views);
  report.changes = diff(effective, merged);

  std::unique_lock const install(lock);
  for (std::size_t i = 0; i < stack.size(); ++i) {
    if (fresh[i]) {
      stack[i].files = std::move(*fresh[i]);
    }
  }
  effective = std::move(merged);
  return report;
}

std::vector<std::string> Vfs::layers() const {
  std::shared_lock const readers(lock);
  std::vector<std::string> names;
  names.reserve(stack.size());
  for (Layer const &layer : stack) {
    names.push_back(layer.name);
  }
  return names;
}

bool Vfs::exists(std::string_view path) const {
  if (!isValidPath(path)) {
    return false;
  }
  std::shared_lock const readers(lock);
  return effective.contains(path);
}

bool Vfs::isDirectory(std::string_view path) const {
  if (path.empty()) {
    return true;
  }
  std::string prefix;
  std::shared_lock const readers(lock);
  return openDirectory(path, prefix).has_value();
}

std::expected<FileStat, Error> Vfs::stat(std::string_view path) const {
  if (std::string_view const problem = pathProblem(path); !problem.empty()) {
    return std::unexpected(invalidPath(path, problem));
  }

  std::shared_lock const readers(lock);
  auto const it = effective.find(path);
  if (it == effective.end()) {
    std::string prefix;
    return std::unexpected(noFile(path, openDirectory(path, prefix).has_value()));
  }
  return FileStat{std::string(path), layerById(it->second.layer).name, it->second.info};
}

std::expected<Vfs::Located, Error> Vfs::locate(std::string_view path) const {
  if (std::string_view const problem = pathProblem(path); !problem.empty()) {
    return std::unexpected(invalidPath(path, problem));
  }

  std::shared_lock const readers(lock);
  auto const it = effective.find(path);
  if (it == effective.end()) {
    std::string prefix;
    return std::unexpected(noFile(path, openDirectory(path, prefix).has_value()));
  }
  Layer const &layer = layerById(it->second.layer);
  return Located{layer.source, layer.limits.maxFileSize};
}

std::expected<std::vector<std::byte>, Error> Vfs::read(std::string_view path) const {
  std::expected<Located, Error> const found = locate(path);
  if (!found) {
    return std::unexpected(found.error());
  }
  // The bytes come from disk, outside the lock: a slow read must not hold up a mount, or the readers behind it.
  return found->source->read(path, found->maxSize);
}

std::expected<std::pmr::vector<std::byte>, Error> Vfs::read(std::string_view path,
                                                            std::pmr::memory_resource &memory) const {
  std::expected<Located, Error> const found = locate(path);
  if (!found) {
    return std::unexpected(found.error());
  }
  return found->source->read(path, found->maxSize, memory);
}

std::expected<Vfs::Index::const_iterator, Error> Vfs::openDirectory(std::string_view directory,
                                                                    std::string &prefix) const {
  prefix.clear();
  if (!directory.empty()) {
    if (std::string_view const problem = pathProblem(directory); !problem.empty()) {
      return std::unexpected(invalidPath(directory, problem));
    }
    prefix.assign(directory);
    prefix += '/';
  }

  auto const first = effective.lower_bound(prefix);
  if (!directory.empty() && (first == effective.end() || !startsWith(first->first, prefix))) {
    return std::unexpected(noDirectory(directory, effective.contains(directory)));
  }
  return first;
}

std::expected<std::vector<ListEntry>, Error> Vfs::list(std::string_view directory) const {
  std::string prefix;
  std::shared_lock const readers(lock);
  auto opened = openDirectory(directory, prefix);
  if (!opened) {
    return std::unexpected(std::move(opened.error()));
  }

  std::vector<ListEntry> entries;
  auto it = *opened;
  while (it != effective.end() && startsWith(it->first, prefix)) {
    std::string_view const rest = std::string_view(it->first).substr(prefix.size());
    std::size_t const slash = rest.find('/');
    if (slash == std::string_view::npos) {
      entries.push_back({std::string(rest), false, layerById(it->second.layer).name, it->second.info});
      ++it;
    } else {
      std::string_view const name = rest.substr(0, slash);
      entries.push_back({std::string(name), true, {}, {}});
      // Skip everything below this directory in one step. Its files all sort before "<prefix><name>0": '0' is the
      // character right after '/', and no name can sit between them.
      std::string next = prefix;
      next += name;
      next += '0';
      it = effective.lower_bound(next);
    }
  }

  // A file and a directory of one name (two layers can do that) both show; the file first.
  std::ranges::sort(entries, [](ListEntry const &a, ListEntry const &b) {
    return a.name != b.name ? a.name < b.name : (!a.directory && b.directory);
  });
  return entries;
}

std::expected<std::vector<FileStat>, Error> Vfs::walk(std::string_view directory) const {
  std::string prefix;
  std::shared_lock const readers(lock);
  auto opened = openDirectory(directory, prefix);
  if (!opened) {
    return std::unexpected(std::move(opened.error()));
  }

  std::vector<FileStat> files;
  for (auto it = *opened; it != effective.end() && startsWith(it->first, prefix); ++it) {
    files.push_back({it->first, layerById(it->second.layer).name, it->second.info});
  }
  return files;
}

std::vector<FileStat> Vfs::layersOf(std::string_view path) const {
  std::vector<FileStat> found;
  if (!isValidPath(path)) {
    return found;
  }
  std::shared_lock const readers(lock);
  for (auto layer = stack.rbegin(); layer != stack.rend(); ++layer) {
    if (auto const file = layer->files.find(path); file != layer->files.end()) {
      found.push_back({std::string(path), layer->name, file->second});
    }
  }
  return found;
}

std::vector<std::vector<std::string>> Vfs::caseCollisions() const {
  std::map<std::string, std::vector<std::string>> groups;
  {
    std::shared_lock const readers(lock);
    for (auto const &[path, entry] : effective) {
      std::string folded = path;
      std::ranges::transform(folded, folded.begin(), foldCase);
      groups[std::move(folded)].push_back(path);
    }
  }

  std::vector<std::vector<std::string>> collisions;
  for (auto &[folded, paths] : groups) {
    if (paths.size() > 1) {
      collisions.push_back(std::move(paths));
    }
  }
  std::ranges::sort(collisions);
  return collisions;
}

std::size_t Vfs::fileCount() const {
  std::shared_lock const readers(lock);
  return effective.size();
}

} // namespace vfs
