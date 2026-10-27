#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

#include "Assets/Types.hpp"

/**
 * @file
 * Pictures made by the tests themselves, so that the importers' tests need no files: a 24-bit BMP and a PNG whose pixels are in
 * stored (uncompressed) deflate blocks. Not an encoder anyone should use: it writes what the decoder under test must read.
 */
namespace support {

inline void putLe32(std::vector<std::uint8_t> &out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
  }
}

inline void putBe32(std::vector<std::uint8_t> &out, std::uint32_t value) {
  for (int i = 3; i >= 0; --i) {
    out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
  }
}

/** @brief A top-down 24-bit BMP; `pixel(x, y)` gives red, green, blue. Its alpha is 255 once decoded. */
inline std::vector<std::uint8_t> bmp24(std::uint32_t width, std::uint32_t height,
                                       std::function<std::array<std::uint8_t, 3>(std::uint32_t, std::uint32_t)> const &pixel) {
  std::uint32_t const rowBytes = (width * 3 + 3) / 4 * 4;
  std::uint32_t const imageBytes = rowBytes * height;
  std::vector<std::uint8_t> out{'B', 'M'};
  putLe32(out, 54 + imageBytes);
  putLe32(out, 0);
  putLe32(out, 54);
  putLe32(out, 40);
  putLe32(out, width);
  putLe32(out, static_cast<std::uint32_t>(-static_cast<std::int32_t>(height)));
  out.push_back(1);
  out.push_back(0);
  out.push_back(24);
  out.push_back(0);
  putLe32(out, 0);
  putLe32(out, imageBytes);
  putLe32(out, 0);
  putLe32(out, 0);
  putLe32(out, 0);
  putLe32(out, 0);
  for (std::uint32_t y = 0; y < height; ++y) {
    std::uint32_t written = 0;
    for (std::uint32_t x = 0; x < width; ++x) {
      std::array<std::uint8_t, 3> const rgb = pixel(x, y);
      out.push_back(rgb[2]);
      out.push_back(rgb[1]);
      out.push_back(rgb[0]);
      written += 3;
    }
    while (written < rowBytes) {
      out.push_back(0);
      ++written;
    }
  }
  return out;
}

inline std::uint32_t crc32Of(std::span<std::uint8_t const> bytes, std::uint32_t crc = 0) {
  crc = ~crc;
  for (std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xEDB88320u & (~(crc & 1) + 1));
    }
  }
  return ~crc;
}

/** @brief An 8-bit RGBA PNG of `rgba` (width * height * 4 bytes, rows from the top). */
inline std::vector<std::uint8_t> png(std::uint32_t width, std::uint32_t height, std::span<std::uint8_t const> rgba) {
  std::vector<std::uint8_t> raw;
  for (std::uint32_t y = 0; y < height; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgba.begin() + std::size_t{y} * width * 4, rgba.begin() + std::size_t{y + 1} * width * 4);
  }
  std::vector<std::uint8_t> zlib{0x78, 0x01};
  std::size_t position = 0;
  do {
    std::size_t const block = std::min<std::size_t>(65535, raw.size() - position);
    bool const last = position + block == raw.size();
    zlib.push_back(last ? 1 : 0);
    zlib.push_back(static_cast<std::uint8_t>(block));
    zlib.push_back(static_cast<std::uint8_t>(block >> 8));
    zlib.push_back(static_cast<std::uint8_t>(~block));
    zlib.push_back(static_cast<std::uint8_t>(~block >> 8));
    zlib.insert(zlib.end(), raw.begin() + position, raw.begin() + position + block);
    position += block;
  } while (position < raw.size());
  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (std::uint8_t byte : raw) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  putBe32(zlib, (b << 16) | a);

  std::vector<std::uint8_t> out{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  auto chunk = [&out](std::string_view type, std::vector<std::uint8_t> const &data) {
    putBe32(out, static_cast<std::uint32_t>(data.size()));
    std::vector<std::uint8_t> body(type.begin(), type.end());
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    putBe32(out, crc32Of(body));
  };
  std::vector<std::uint8_t> header;
  putBe32(header, width);
  putBe32(header, height);
  header.insert(header.end(), {8, 6, 0, 0, 0});
  chunk("IHDR", header);
  chunk("IDAT", zlib);
  chunk("IEND", {});
  return out;
}

/** @brief Bytes held in the default memory resource, for an `ImportContext`. */
inline assets::Bytes toBytes(std::vector<std::uint8_t> const &bytes) {
  assets::Bytes result;
  result.resize(bytes.size());
  std::memcpy(result.data(), bytes.data(), bytes.size());
  return result;
}

} // namespace support
