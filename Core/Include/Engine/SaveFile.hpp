#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Builds a save file: a set of sections, each with a four-character tag and a version.
 *
 * The file is a small container so that what is saved can grow without breaking old saves: a reader finds the
 * sections it knows by tag and ignores the rest, and each section carries its own version number for its own
 * format changes. The whole file ends with a checksum, so damage and truncation are detected on load.
 */
class SaveWriter {
public:
  /**
   * @brief Add a section.
   * @param tag Exactly four characters naming the section (e.g. "CHNK").
   * @param version The version of the section's own format.
   * @param payload The section's bytes (see BinaryWriter).
   */
  void addSection(std::string_view tag, uint32_t version, std::vector<uint8_t> payload);

  /**
   * @brief Write the file. It is written to a temporary file next to the destination and moved into place, so
   * a crash part way through never destroys an existing save.
   * @param path The file to write; its directory must exist.
   */
  void writeToFile(std::filesystem::path const &path) const;

private:
  struct Section {
    std::string tag;
    uint32_t version;
    std::vector<uint8_t> payload;
  };
  std::vector<Section> sections;
};

/**
 * @brief Reads a save file written by SaveWriter.
 */
class SaveReader {
public:
  /**
   * @brief One section of the file.
   */
  struct Section {
    /** @brief The version of the section's own format, as saved. */
    uint32_t version;
    /** @brief The section's bytes; valid as long as the reader. */
    std::span<uint8_t const> data;
  };

  /**
   * @brief Read and check a whole file: its signature, format version, checksum and section table.
   * @param path The file.
   * @return The reader.
   * @throws std::runtime_error If the file can't be read, isn't a save file, was saved by a newer version of
   * the program, or is damaged.
   */
  static SaveReader fromFile(std::filesystem::path const &path);

  /**
   * @brief Find a section.
   * @param tag The section's four-character tag.
   * @return The section, or nothing if the file has none with that tag.
   */
  std::optional<Section> findSection(std::string_view tag) const;

  /**
   * @brief Get the size of the file.
   * @return The size in bytes.
   */
  std::size_t getSize() const { return bytes.size(); }

private:
  struct SectionEntry {
    uint32_t version;
    std::size_t offset;
    std::size_t size;
  };

  std::vector<uint8_t> bytes;
  std::map<std::string, SectionEntry, std::less<>> sections;
};
