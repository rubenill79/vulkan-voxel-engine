#include "Serialization/Utf8.hpp"

#include <cstdint>

#include "Assert/Assert.hpp"

namespace serialization {

namespace {

bool isContinuation(unsigned char byte) noexcept { return (byte & 0xC0) == 0x80; }

} // namespace

std::size_t firstInvalidUtf8(std::string_view text) noexcept {
  std::size_t i = 0;
  std::size_t const size = text.size();
  while (i < size) {
    unsigned char const lead = static_cast<unsigned char>(text[i]);
    if (lead < 0x80) {
      ++i;
      continue;
    }
    std::size_t length = 0;
    unsigned char low = 0x80; // the allowed range of the byte after the lead, which rules out overlongs and surrogates
    unsigned char high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
      length = 2;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      length = 3;
      if (lead == 0xE0) {
        low = 0xA0; // not an overlong form of U+0800 and below
      } else if (lead == 0xED) {
        high = 0x9F; // not a surrogate
      }
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      length = 4;
      if (lead == 0xF0) {
        low = 0x90; // not an overlong form of U+10000 and below
      } else if (lead == 0xF4) {
        high = 0x8F; // not above U+10FFFF
      }
    } else {
      return i; // a continuation byte alone, 0xC0, 0xC1, or 0xF5 and up
    }
    if (size - i < length) {
      return i;
    }
    unsigned char const second = static_cast<unsigned char>(text[i + 1]);
    if (second < low || second > high) {
      return i;
    }
    for (std::size_t k = 2; k < length; ++k) {
      if (!isContinuation(static_cast<unsigned char>(text[i + k]))) {
        return i;
      }
    }
    i += length;
  }
  return std::string_view::npos;
}

void appendUtf8(std::string &out, char32_t codePoint) {
  ENGINE_ASSERT(codePoint <= 0x10FFFF && (codePoint < 0xD800 || codePoint > 0xDFFF), "not a Unicode scalar value");
  auto const put = [&out](std::uint32_t byte) { out.push_back(static_cast<char>(static_cast<unsigned char>(byte))); };
  std::uint32_t const c = codePoint;
  if (c < 0x80) {
    put(c);
  } else if (c < 0x800) {
    put(0xC0 | (c >> 6));
    put(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    put(0xE0 | (c >> 12));
    put(0x80 | ((c >> 6) & 0x3F));
    put(0x80 | (c & 0x3F));
  } else {
    put(0xF0 | (c >> 18));
    put(0x80 | ((c >> 12) & 0x3F));
    put(0x80 | ((c >> 6) & 0x3F));
    put(0x80 | (c & 0x3F));
  }
}

} // namespace serialization
