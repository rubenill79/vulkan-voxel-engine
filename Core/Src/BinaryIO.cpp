#include "Engine/BinaryIO.hpp"

#include <bit>
#include <stdexcept>

void BinaryWriter::writeU16(uint16_t value) {
  bytes.push_back(static_cast<uint8_t>(value));
  bytes.push_back(static_cast<uint8_t>(value >> 8));
}

void BinaryWriter::writeU32(uint32_t value) {
  for (int shift = 0; shift < 32; shift += 8) {
    bytes.push_back(static_cast<uint8_t>(value >> shift));
  }
}

void BinaryWriter::writeU64(uint64_t value) {
  for (int shift = 0; shift < 64; shift += 8) {
    bytes.push_back(static_cast<uint8_t>(value >> shift));
  }
}

void BinaryWriter::writeF32(float value) {
  writeU32(std::bit_cast<uint32_t>(value));
}

void BinaryWriter::writeString(std::string_view text) {
  writeU32(static_cast<uint32_t>(text.size()));
  bytes.insert(bytes.end(), text.begin(), text.end());
}

std::span<uint8_t const> BinaryReader::readBytes(std::size_t count) {
  if (count > remaining()) {
    throw std::runtime_error("the saved data is truncated!");
  }
  std::span<uint8_t const> result = data.subspan(position, count);
  position += count;
  return result;
}

uint8_t BinaryReader::readU8() {
  return readBytes(1)[0];
}

uint16_t BinaryReader::readU16() {
  std::span<uint8_t const> b = readBytes(2);
  return static_cast<uint16_t>(b[0] | (b[1] << 8));
}

uint32_t BinaryReader::readU32() {
  std::span<uint8_t const> b = readBytes(4);
  return uint32_t{b[0]} | (uint32_t{b[1]} << 8) | (uint32_t{b[2]} << 16) | (uint32_t{b[3]} << 24);
}

uint64_t BinaryReader::readU64() {
  std::span<uint8_t const> b = readBytes(8);
  uint64_t value = 0;
  for (int i = 7; i >= 0; --i) {
    value = (value << 8) | b[static_cast<std::size_t>(i)];
  }
  return value;
}

float BinaryReader::readF32() {
  return std::bit_cast<float>(readU32());
}

std::string BinaryReader::readString() {
  uint32_t length = readU32();
  std::span<uint8_t const> characters = readBytes(length);
  return std::string(characters.begin(), characters.end());
}
