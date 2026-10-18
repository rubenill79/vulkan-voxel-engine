#include "Assets/Manifest.hpp"

#include <format>
#include <utility>

#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"

namespace assets {

ManifestAsset toManifest(std::string_view path, Record const &record) {
  ManifestAsset entry;
  entry.path = std::string(path);
  entry.layer = record.layer;
  entry.importer = record.importer;
  entry.importerVersion = record.importerVersion;
  entry.size = record.source.size;
  entry.modified = record.source.modified;
  entry.sourceHash = record.sourceHash;
  entry.outputKey = record.outputKey;
  entry.cookedSize = record.cookedSize;
  entry.dependencies.reserve(record.dependencies.size());
  for (Dependency const &dependency : record.dependencies) {
    entry.dependencies.push_back(ManifestDependency{dependency.path, dependency.exists, dependency.info.size,
                                                    dependency.info.modified, dependency.hash});
  }
  return entry;
}

Record toRecord(ManifestAsset const &entry) {
  Record record;
  record.layer = entry.layer;
  record.source = vfs::FileInfo{entry.size, entry.modified};
  record.sourceHash = entry.sourceHash;
  record.importer = entry.importer;
  record.importerVersion = entry.importerVersion;
  record.outputKey = entry.outputKey;
  record.cookedSize = entry.cookedSize;
  record.dependencies.reserve(entry.dependencies.size());
  for (ManifestDependency const &dependency : entry.dependencies) {
    record.dependencies.push_back(Dependency{dependency.path, dependency.exists,
                                             vfs::FileInfo{dependency.size, dependency.modified}, dependency.hash});
  }
  return record;
}

std::string dumpManifest(Manifest const &manifest) {
  serialization::JsonStyle style;
  style.pretty = false;
  std::expected<std::string, serialization::Issue> text = serialization::dumpJson(manifest, style);
  // A manifest holds strings, integers and booleans only: the one way to fail is a path that is not UTF-8, which the
  // file system's index never holds.
  if (!text) {
    return {};
  }
  return std::move(*text);
}

std::expected<Manifest, std::string> parseManifest(std::string_view text) {
  Manifest manifest;
  // The manifest is the engine's own file in its own folder, however big it is (one entry for each asset), so it is read
  // with the limits of a trusted file.
  std::expected<serialization::ReadReport, serialization::Issue> const read =
      serialization::loadJson(text, manifest, serialization::ParseLimits::trusted());
  if (!read) {
    return std::unexpected(serialization::format(read.error(), "manifest.json", text));
  }
  if (!read->ok()) {
    for (serialization::Issue const &issue : read->issues) {
      if (issue.severity == serialization::Severity::Error) {
        return std::unexpected(serialization::format(issue, "manifest.json", text));
      }
    }
    return std::unexpected("manifest.json: it could not be read");
  }
  return manifest;
}

} // namespace assets
