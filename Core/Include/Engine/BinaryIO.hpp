#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Builds a block of bytes from numbers and strings, stored the same way on every machine (little-endian).
 *
 * The counterpart of BinaryReader, used for the contents of save files.
 */
class BinaryWriter {
public:
  /** @brief Append one byte. */
  void writeU8(uint8_t value) { bytes.push_back(value); }
  /** @brief Append a boolean as one byte. */
  void writeBool(bool value) { writeU8(value ? 1 : 0); }
  /** @brief Append an unsigned 16-bit number. */
  void writeU16(uint16_t value);
  /** @brief Append an unsigned 32-bit number. */
  void writeU32(uint32_t value);
  /** @brief Append an unsigned 64-bit number. */
  void writeU64(uint64_t value);
  /** @brief Append a signed 32-bit number. */
  void writeI32(int32_t value) { writeU32(static_cast<uint32_t>(value)); }
  /** @brief Append a 32-bit floating point number. */
  void writeF32(float value);
  /** @brief Append raw bytes. */
  void writeBytes(std::span<uint8_t const> data) { bytes.insert(bytes.end(), data.begin(), data.end()); }
  /** @brief Append a string: its length, then its characters. */
  void writeString(std::string_view text);

  /**
   * @brief Get the bytes written so far.
   * @return The bytes.
   */
  std::vector<uint8_t> const &getBytes() const { return bytes; }

  /**
   * @brief Take the bytes, leaving the writer empty.
   * @return The bytes.
   */
  std::vector<uint8_t> takeBytes() { return std::move(bytes); }

private:
  std::vector<uint8_t> bytes;
};

/**
 * @brief Reads numbers and strings back out of bytes written by a BinaryWriter.
 *
 * Every read checks that enough bytes are left and throws std::runtime_error if not, so damaged or truncated
 * data is reported instead of read past the end.
 */
class BinaryReader {
public:
  /**
   * @brief Start reading at the beginning of some bytes.
   * @param data The bytes; they must outlive the reader.
   */
  explicit BinaryReader(std::span<uint8_t const> data) : data(data) {}

  /** @brief Read one byte. */
  uint8_t readU8();
  /** @brief Read a boolean. */
  bool readBool() { return readU8() != 0; }
  /** @brief Read an unsigned 16-bit number. */
  uint16_t readU16();
  /** @brief Read an unsigned 32-bit number. */
  uint32_t readU32();
  /** @brief Read an unsigned 64-bit number. */
  uint64_t readU64();
  /** @brief Read a signed 32-bit number. */
  int32_t readI32() { return static_cast<int32_t>(readU32()); }
  /** @brief Read a 32-bit floating point number. */
  float readF32();
  /** @brief Read a string written by writeString(). */
  std::string readString();

  /**
   * @brief Read a number of raw bytes.
   * @param count How many bytes.
   * @return A view of them, valid as long as the underlying data.
   */
  std::span<uint8_t const> readBytes(std::size_t count);

  /**
   * @brief Get how many bytes are left to read.
   * @return The number of unread bytes.
   */
  std::size_t remaining() const { return data.size() - position; }

private:
  std::span<uint8_t const> data;
  std::size_t position = 0;
};
