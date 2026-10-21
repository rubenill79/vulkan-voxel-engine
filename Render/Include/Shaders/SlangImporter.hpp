#pragma once

#include <memory>
#include <mutex>

#include "Assets/Importer.hpp"
#include "Shaders/SlangCompiler.hpp"

/**
 * @file
 * Shaders as assets (Docs/adr/009-graphics-foundation.md, section F): a `.slang` file is imported into the SPIR-V of all its entry
 * points, and a file it includes is a dependency of the import, so editing either one imports again. A shader that does not
 * compile is a failed import: the asset database keeps the last good result and puts the compiler's message (file and line) in the
 * log and in `AssetInfo::error`, so the picture stays as it was and the author sees why.
 */
namespace shaders {

class SlangImporter final : public assets::Importer {
public:
  /** @brief The compiler is loaded by the first import, not here: a program that never imports a shader pays nothing. */
  SlangImporter() = default;

  std::string_view name() const noexcept override { return "slang"; }
  /** @brief 1: raise it when the compiler's options or the cooked layout change, so the cache imports again. */
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".slang"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override;

private:
  /** The compiler, made on the first import (any worker thread) and shared by every later one. */
  mutable std::mutex mutex_;
  mutable std::unique_ptr<SlangCompiler> compiler_;
  mutable std::string failure_;
};

} // namespace shaders
