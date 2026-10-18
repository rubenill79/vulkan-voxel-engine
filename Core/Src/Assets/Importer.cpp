#include "Assets/Importer.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include "Math/Hash.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"

namespace assets {

ImportContext::ImportContext(vfs::Vfs const &files, std::pmr::memory_resource &memory, std::string path, Bytes source)
    : files_(files), memory_(memory), path_(std::move(path)), source_(std::move(source)) {}

void ImportContext::record(Dependency dependency) {
  auto const same = std::ranges::find(dependencies_, dependency.path, &Dependency::path);
  if (same == dependencies_.end()) {
    dependencies_.push_back(std::move(dependency));
  } else {
    *same = std::move(dependency);
  }
}

std::expected<Bytes, vfs::Error> ImportContext::readRecorded(std::string_view path) {
  // The stamp is taken before the bytes: a file rewritten in between is then recorded with the older stamp, so the next
  // check finds a difference and reads it again, where the other order would remember new stamp and old bytes for good.
  std::expected<vfs::FileStat, vfs::Error> const stat = files_.stat(path);
  if (!stat) {
    if (stat.error().code != vfs::ErrorCode::InvalidPath) { // a path that cannot name a file is nothing to wait for
      record(Dependency{std::string(path), false, {}, 0});
    }
    return std::unexpected(stat.error());
  }
  std::expected<Bytes, vfs::Error> bytes = files_.read(path, memory_);
  if (!bytes) {
    record(Dependency{std::string(path), true, stat->info, 0});
    return std::unexpected(std::move(bytes.error()));
  }
  record(Dependency{std::string(path), true, stat->info, math::hashBytes(bytes->data(), bytes->size())});
  return bytes;
}

std::expected<Bytes, std::string> ImportContext::readDependency(std::string_view path) {
  std::expected<Bytes, vfs::Error> bytes = readRecorded(path);
  if (!bytes) {
    return std::unexpected(std::move(bytes.error().message));
  }
  return std::move(*bytes);
}

std::expected<void, std::string> ImportContext::loadSidecar() {
  std::string const sidecar = path_ + std::string(sidecarSuffix);
  std::expected<Bytes, vfs::Error> bytes = readRecorded(sidecar);
  if (!bytes) {
    if (bytes.error().code == vfs::ErrorCode::InvalidPath) {
      // A name too long to have a sidecar: it has none, and that is recorded all the same (the first dependency is always
      // the sidecar).
      record(Dependency{sidecar, false, {}, 0});
      return {};
    }
    if (bytes.error().code == vfs::ErrorCode::NotFound) {
      return {};
    }
    return std::unexpected(std::move(bytes.error().message));
  }
  std::string_view const text(reinterpret_cast<char const *>(bytes->data()), bytes->size());
  std::expected<serialization::Value, serialization::Issue> parsed =
      serialization::parseJson(text, serialization::ParseLimits::untrusted());
  if (!parsed) {
    return std::unexpected(serialization::format(parsed.error(), sidecar, text));
  }
  if (!parsed->isObject()) {
    return std::unexpected(std::format("{}: the import settings must be a JSON object", sidecar));
  }
  settings_ = std::move(*parsed);
  return {};
}

} // namespace assets
