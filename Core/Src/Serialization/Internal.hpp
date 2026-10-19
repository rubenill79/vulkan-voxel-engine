#pragma once

// What the serialization sources share and nothing else should call: how numbers sit in memory, and what a stable type
// name may be. Internal to Core/Src/Serialization; the public side is Core/Include/Serialization/.

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

namespace serialization::detail {

static_assert(std::endian::native == std::endian::little,
              "numbers are stored by their low bytes, as on a little-endian machine");

/** The `bytes` low bytes of the memory at `source`, as the low bits of a number (`bytes` is 1 to 8). */
inline std::uint64_t loadBits(void const *source, unsigned bytes) noexcept {
  std::uint64_t bits = 0;
  std::memcpy(&bits, source, bytes);
  return bits;
}

inline std::int64_t signExtend(std::uint64_t bits, unsigned bytes) noexcept {
  if (bytes >= 8) {
    return static_cast<std::int64_t>(bits);
  }
  unsigned const shift = 64 - 8 * bytes;
  return static_cast<std::int64_t>(bits << shift) >> shift;
}

inline void storeBits(void *target, unsigned bytes, std::uint64_t bits) noexcept { std::memcpy(target, &bits, bytes); }

inline std::int64_t minimumOf(unsigned bytes) noexcept {
  return bytes >= 8 ? std::numeric_limits<std::int64_t>::min() : -(std::int64_t{1} << (8 * bytes - 1));
}

inline std::int64_t maximumOf(unsigned bytes) noexcept {
  return bytes >= 8 ? std::numeric_limits<std::int64_t>::max() : (std::int64_t{1} << (8 * bytes - 1)) - 1;
}

inline std::uint64_t unsignedMaximumOf(unsigned bytes) noexcept {
  return bytes >= 8 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{1} << (8 * bytes)) - 1;
}

inline constexpr std::size_t maxTypeNameBytes = 128;

/** A stable name: starts with a letter, then letters, digits and `_ . : -` (a mod's types are `mod:Name`). */
inline bool isValidTypeName(std::string_view name) noexcept {
  if (name.empty() || name.size() > maxTypeNameBytes) {
    return false;
  }
  auto const letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (!letter(name[0])) {
    return false;
  }
  return std::ranges::all_of(name, [&](char c) {
    return letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
  });
}

} // namespace serialization::detail
