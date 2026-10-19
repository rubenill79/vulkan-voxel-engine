#include "Serialization/Base64.hpp"

#include <array>
#include <format>

namespace serialization {

namespace {

constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/** The value of each character, or 255 for one outside the alphabet. */
constexpr std::array<std::uint8_t, 256> makeDecodeTable() {
  std::array<std::uint8_t, 256> table{};
  for (auto &entry : table) {
    entry = 255;
  }
  for (std::size_t i = 0; i < alphabet.size(); ++i) {
    table[static_cast<unsigned char>(alphabet[i])] = static_cast<std::uint8_t>(i);
  }
  return table;
}

constexpr std::array<std::uint8_t, 256> decodeTable = makeDecodeTable();

} // namespace

std::string encodeBase64(std::span<std::uint8_t const> bytes) {
  std::string text;
  text.reserve((bytes.size() + 2) / 3 * 4);
  std::size_t i = 0;
  for (; i + 3 <= bytes.size(); i += 3) {
    std::uint32_t const group = (std::uint32_t{bytes[i]} << 16) | (std::uint32_t{bytes[i + 1]} << 8) | bytes[i + 2];
    text += alphabet[group >> 18];
    text += alphabet[(group >> 12) & 63];
    text += alphabet[(group >> 6) & 63];
    text += alphabet[group & 63];
  }
  std::size_t const rest = bytes.size() - i;
  if (rest == 1) {
    std::uint32_t const group = std::uint32_t{bytes[i]} << 16;
    text += alphabet[group >> 18];
    text += alphabet[(group >> 12) & 63];
    text += "==";
  } else if (rest == 2) {
    std::uint32_t const group = (std::uint32_t{bytes[i]} << 16) | (std::uint32_t{bytes[i + 1]} << 8);
    text += alphabet[group >> 18];
    text += alphabet[(group >> 12) & 63];
    text += alphabet[(group >> 6) & 63];
    text += '=';
  }
  return text;
}

std::expected<std::vector<std::uint8_t>, std::string> decodeBase64(std::string_view text) {
  std::vector<std::uint8_t> bytes;
  if (text.size() % 4 != 0) {
    return std::unexpected(std::format("the length of base64 text is a multiple of 4, this is {}", text.size()));
  }
  bytes.reserve(text.size() / 4 * 3);
  for (std::size_t i = 0; i < text.size(); i += 4) {
    bool const last = i + 4 == text.size();
    std::uint32_t group = 0;
    std::size_t padding = 0;
    for (std::size_t k = 0; k < 4; ++k) {
      char const c = text[i + k];
      if (c == '=') {
        if (!last || k < 2) {
          return std::unexpected(std::format("misplaced '=' at offset {}", i + k));
        }
        ++padding;
        group <<= 6;
        continue;
      }
      if (padding != 0) {
        return std::unexpected(std::format("a character after the padding, at offset {}", i + k));
      }
      std::uint8_t const value = decodeTable[static_cast<unsigned char>(c)];
      if (value == 255) {
        return std::unexpected(std::format("not a base64 character, at offset {}", i + k));
      }
      group = (group << 6) | value;
    }
    // The bits that the padding stands in for must be zero, or two texts would give the same bytes.
    if ((padding == 1 && (group & 0xFF) != 0) || (padding == 2 && (group & 0xFFFF) != 0)) {
      return std::unexpected(std::format("the last character has bits that no byte uses, at offset {}",
                                         i + 3 - padding));
    }
    bytes.push_back(static_cast<std::uint8_t>(group >> 16));
    if (padding < 2) {
      bytes.push_back(static_cast<std::uint8_t>((group >> 8) & 0xFF));
    }
    if (padding < 1) {
      bytes.push_back(static_cast<std::uint8_t>(group & 0xFF));
    }
  }
  return bytes;
}

} // namespace serialization
