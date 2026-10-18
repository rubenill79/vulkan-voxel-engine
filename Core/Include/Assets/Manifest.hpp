#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/Types.hpp"
#include "Serialization/Type.hpp"

namespace assets {

/** @brief One file an import read, as the manifest writes it. */
struct ManifestDependency {
  std::string path;
  bool exists = false;
  std::uint64_t size = 0;
  std::int64_t modified = 0;
  std::uint64_t hash = 0;
};
ENGINE_TYPE(ManifestDependency, "assets.ManifestDependency", 1, ENGINE_FIELD(path), ENGINE_FIELD(exists),
            ENGINE_FIELD(size), ENGINE_FIELD(modified), ENGINE_FIELD(hash))

/** @brief The last good import of one asset, as the manifest writes it (a `Record` and the path it belongs to). */
struct ManifestAsset {
  std::string path;
  std::string layer;
  std::string importer;
  std::uint32_t importerVersion = 0;
  std::uint64_t size = 0;
  std::int64_t modified = 0;
  std::uint64_t sourceHash = 0;
  std::uint64_t outputKey = 0;
  std::uint64_t cookedSize = 0;
  std::vector<ManifestDependency> dependencies;
};
ENGINE_TYPE(ManifestAsset, "assets.ManifestAsset", 1, ENGINE_FIELD(path), ENGINE_FIELD(layer), ENGINE_FIELD(importer),
            ENGINE_FIELD(importerVersion), ENGINE_FIELD(size), ENGINE_FIELD(modified), ENGINE_FIELD(sourceHash),
            ENGINE_FIELD(outputKey), ENGINE_FIELD(cookedSize), ENGINE_FIELD(dependencies))

/**
 * @brief The cache's memory between runs: for every asset with a good import, what it was made from, so that the next run
 * finds from the file system's index alone which assets are still good and reads no source to find out.
 *
 * It is a hint, never the truth: a manifest that is missing, cut short, of another version or wrong in any way costs only
 * the imports it would have saved, and a cooked file it names that turns out missing or damaged is imported again when it
 * is read.
 */
struct Manifest {
  /** @brief `cookFormatVersion` when it was written. */
  std::uint32_t cookVersion = 0;
  std::vector<ManifestAsset> assets;
};
ENGINE_TYPE(Manifest, "assets.Manifest", 1, ENGINE_FIELD(cookVersion), ENGINE_FIELD(assets))

/** @brief The record of an asset as the manifest writes it. */
ManifestAsset toManifest(std::string_view path, Record const &record);

/** @brief What a manifest entry stands for. */
Record toRecord(ManifestAsset const &entry);

/** @brief The manifest as compact JSON text (one line; a viewer pretty-prints it). Entries keep the order they have. */
std::string dumpManifest(Manifest const &manifest);

/**
 * @brief Read a manifest from its text.
 * @return The manifest, or a sentence that says what is wrong with the text (with its line and column).
 */
std::expected<Manifest, std::string> parseManifest(std::string_view text);

} // namespace assets
