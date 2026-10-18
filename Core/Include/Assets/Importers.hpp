#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Assets/Importer.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Type.hpp"

namespace serialization {
class TypeRegistry;
}

namespace assets {

/**
 * @brief The cooked form is the source, byte for byte: for data the engine reads as it is (text, a binary table). The
 * importer exists so that such a file is an asset all the same, with an id, a cache entry and a reload when it changes.
 */
class RawImporter final : public Importer {
public:
  /** @param suffixes The file name endings it takes (`.txt`, `.bin`). */
  explicit RawImporter(std::vector<std::string> suffixes, std::uint32_t version = 1);

  std::string_view name() const noexcept override { return "raw"; }
  std::uint32_t version() const noexcept override { return version_; }
  std::vector<std::string> suffixes() const override { return suffixes_; }
  std::expected<Bytes, std::string> import(ImportContext &context) const override;

private:
  std::vector<std::string> suffixes_;
  std::uint32_t version_;
};

/**
 * @brief JSON data: the file is read as JSON with comments (and trailing commas and a byte order mark) and cooked as
 * plain compact JSON, so a syntax error shows up when the file is imported, with its line and column, and what reads the
 * cooked form needs no more than a strict parser. The same meaning always gives the same bytes.
 */
class JsonImporter final : public Importer {
public:
  /** @param suffixes The file name endings it takes; `.json` by default. */
  explicit JsonImporter(std::vector<std::string> suffixes = {".json"}, std::uint32_t version = 1);

  std::string_view name() const noexcept override { return "json"; }
  std::uint32_t version() const noexcept override { return version_; }
  std::vector<std::string> suffixes() const override { return suffixes_; }
  std::expected<Bytes, std::string> import(ImportContext &context) const override;

private:
  std::vector<std::string> suffixes_;
  std::uint32_t version_;
};

/**
 * @brief What `TypedJsonImporter<T>` does, for a type that is not known at compile time: parse the source, read it into
 * `object` (a value of the type, in its default state), and write the object as compact JSON into memory from
 * `context.memory()`.
 */
std::expected<Bytes, std::string> importTyped(ImportContext &context, serialization::TypeDesc const &type, void *object,
                                              serialization::TypeRegistry const *registry);

/**
 * @brief Cooks JSON data of one described type: reads the file into a `T` (so a wrong type, a value out of range and an
 * unknown field are reported with their line, and an older `$version` is migrated), and writes the `T` back as compact
 * JSON. The cooked form is the canonical one: every field is there, with its default where the file left it out, in the
 * struct's order, at the current version, so a loader needs neither defaults nor migrations.
 *
 * Unknown fields are warnings on the log (channel `assets.import`); anything else that does not read is a failed import
 * with every problem in the message.
 */
template <class T> class TypedJsonImporter final : public Importer {
public:
  /**
   * @param name Written to the manifest: `json:block`. It must stay the same for the same kind of data.
   * @param suffixes The file name endings it takes (`.block.json`).
   * @param registry Where the migrations of older versions are found, or null when `T` has none.
   * @param version Raise it when the cooked form changes for the same file without `T` changing (a migration was added
   * is such a case: the data it upgrades was cooked before it existed).
   */
  TypedJsonImporter(std::string name, std::vector<std::string> suffixes,
                    serialization::TypeRegistry const *registry = nullptr, std::uint32_t version = 1)
      : name_(std::move(name)), suffixes_(std::move(suffixes)), registry_(registry), version_(version) {}

  std::string_view name() const noexcept override { return name_; }
  std::uint32_t version() const noexcept override { return version_; }
  std::vector<std::string> suffixes() const override { return suffixes_; }

  std::expected<Bytes, std::string> import(ImportContext &context) const override {
    T object{};
    return importTyped(context, serialization::typeOf<T>(), &object, registry_);
  }

private:
  std::string name_;
  std::vector<std::string> suffixes_;
  serialization::TypeRegistry const *registry_;
  std::uint32_t version_;
};

} // namespace assets
