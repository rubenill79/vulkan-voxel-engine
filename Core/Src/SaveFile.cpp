#include "Engine/SaveFile.hpp"

#include <array>
#include <fstream>
#include <stdexcept>
#include <utility>

#include "Engine/BinaryIO.hpp"

namespace {

constexpr std::array<char, 4> MAGIC = {'V', 'X', 'S', 'V'};
constexpr uint32_t FORMAT_VERSION = 1;
constexpr std::size_t TAG_SIZE = 4;

// The standard CRC-32 (as used by zip and PNG) of some bytes.
uint32_t crc32(std::span<uint8_t const> data) {
  static const std::array<uint32_t, 256> TABLE = [] {
    std::array<uint32_t, 256> table;
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t value = i;
      for (int bit = 0; bit < 8; ++bit) {
        value = (value & 1) ? 0xEDB88320u ^ (value >> 1) : value >> 1;
      }
      table[i] = value;
    }
    return table;
  }();

  uint32_t crc = 0xFFFFFFFFu;
  for (uint8_t byte : data) {
    crc = TABLE[(crc ^ byte) & 0xFF] ^ (crc >> 8);
  }
  return ~crc;
}

} // namespace

void SaveWriter::addSection(std::string_view tag, uint32_t version, std::vector<uint8_t> payload) {
  if (tag.size() != TAG_SIZE) {
    throw std::invalid_argument("a save section tag must be four characters!");
  }
  sections.push_back(Section{std::string(tag), version, std::move(payload)});
}

void SaveWriter::writeToFile(std::filesystem::path const &path) const {
  BinaryWriter out;
  out.writeBytes(std::span<uint8_t const>(reinterpret_cast<uint8_t const *>(MAGIC.data()), MAGIC.size()));
  out.writeU32(FORMAT_VERSION);
  out.writeU32(static_cast<uint32_t>(sections.size()));
  for (Section const &section : sections) {
    out.writeBytes(std::span<uint8_t const>(reinterpret_cast<uint8_t const *>(section.tag.data()), TAG_SIZE));
    out.writeU32(section.version);
    out.writeU64(section.payload.size());
    out.writeBytes(section.payload);
  }
  out.writeU32(crc32(out.getBytes()));

  // Write next to the destination first, then move it over: an interrupted write leaves the old file alone.
  std::filesystem::path temporary = path;
  temporary += ".tmp";
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<char const *>(out.getBytes().data()), static_cast<std::streamsize>(out.getBytes().size()));
    file.flush();
    if (!file) {
      throw std::runtime_error("failed to write " + temporary.string());
    }
  }
  std::error_code error;
  std::filesystem::rename(temporary, path, error);
  if (error) {
    // Some platforms won't rename over an existing file.
    std::filesystem::remove(path, error);
    std::filesystem::rename(temporary, path); // throws if it still fails
  }
}

SaveReader SaveReader::fromFile(std::filesystem::path const &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    throw std::runtime_error("couldn't open " + path.string());
  }
  SaveReader reader;
  reader.bytes.resize(static_cast<std::size_t>(file.tellg()));
  file.seekg(0);
  file.read(reinterpret_cast<char *>(reader.bytes.data()), static_cast<std::streamsize>(reader.bytes.size()));
  if (!file) {
    throw std::runtime_error("couldn't read " + path.string());
  }

  constexpr std::size_t HEADER_SIZE = MAGIC.size() + 4 + 4;
  constexpr std::size_t CHECKSUM_SIZE = 4;
  if (reader.bytes.size() < HEADER_SIZE + CHECKSUM_SIZE ||
      !std::equal(MAGIC.begin(), MAGIC.end(), reader.bytes.begin())) {
    throw std::runtime_error(path.filename().string() + " is not a save file!");
  }

  // The checksum covers everything before it.
  std::span<uint8_t const> all(reader.bytes);
  std::span<uint8_t const> body = all.first(all.size() - CHECKSUM_SIZE);
  BinaryReader checksumReader(all.last(CHECKSUM_SIZE));
  if (crc32(body) != checksumReader.readU32()) {
    throw std::runtime_error(path.filename().string() + " is damaged!");
  }

  BinaryReader in(body.subspan(MAGIC.size()));
  uint32_t formatVersion = in.readU32();
  if (formatVersion > FORMAT_VERSION) {
    throw std::runtime_error(path.filename().string() + " was saved by a newer version of the game!");
  }
  uint32_t sectionCount = in.readU32();
  std::size_t offset = HEADER_SIZE;
  for (uint32_t i = 0; i < sectionCount; ++i) {
    std::span<uint8_t const> tag = in.readBytes(TAG_SIZE);
    uint32_t version = in.readU32();
    uint64_t size = in.readU64();
    offset += TAG_SIZE + 4 + 8;
    in.readBytes(static_cast<std::size_t>(size)); // checks that it fits
    reader.sections[std::string(tag.begin(), tag.end())] = SectionEntry{version, offset, static_cast<std::size_t>(size)};
    offset += static_cast<std::size_t>(size);
  }
  return reader;
}

std::optional<SaveReader::Section> SaveReader::findSection(std::string_view tag) const {
  auto it = sections.find(tag);
  if (it == sections.end()) {
    return std::nullopt;
  }
  return Section{it->second.version, std::span<uint8_t const>(bytes).subspan(it->second.offset, it->second.size)};
}
