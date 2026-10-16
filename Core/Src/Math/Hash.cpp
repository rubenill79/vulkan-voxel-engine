#include "Math/Hash.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace math {

namespace {

constexpr std::uint64_t prime1 = 0x9E3779B185EBCA87ull;
constexpr std::uint64_t prime2 = 0xC2B2AE3D27D4EB4Full;
constexpr std::uint64_t prime3 = 0x165667B19E3779F9ull;
constexpr std::uint64_t prime4 = 0x85EBCA77C2B2AE63ull;
constexpr std::uint64_t prime5 = 0x27D4EB2F165667C5ull;

constexpr std::size_t stripe = 32;

// The algorithm reads its input as little-endian numbers. Assembling them byte by byte gives the same on any machine,
// and the compiler turns it into a plain load where that is the same thing.
std::uint64_t read64(unsigned char const *p) noexcept {
  std::uint64_t value = 0;
  for (int i = 7; i >= 0; --i) {
    value = (value << 8) | p[i];
  }
  return value;
}

std::uint32_t read32(unsigned char const *p) noexcept {
  std::uint32_t value = 0;
  for (int i = 3; i >= 0; --i) {
    value = (value << 8) | p[i];
  }
  return value;
}

std::uint64_t round(std::uint64_t accumulator, std::uint64_t input) noexcept {
  accumulator += input * prime2;
  accumulator = std::rotl(accumulator, 31);
  accumulator *= prime1;
  return accumulator;
}

std::uint64_t mergeRound(std::uint64_t accumulator, std::uint64_t lane) noexcept {
  accumulator ^= round(0, lane);
  return accumulator * prime1 + prime4;
}

std::uint64_t avalanche(std::uint64_t hash) noexcept {
  hash ^= hash >> 33;
  hash *= prime2;
  hash ^= hash >> 29;
  hash *= prime3;
  hash ^= hash >> 32;
  return hash;
}

} // namespace

Hasher64::Hasher64(std::uint64_t seed) noexcept
    : seed_(seed), lanes_{seed + prime1 + prime2, seed + prime2, seed, seed - prime1}, buffer_{} {}

void Hasher64::update(void const *data, std::size_t size) noexcept {
  if (size == 0) {
    return; // (and `data` may be null)
  }
  auto const *bytes = static_cast<unsigned char const *>(data);
  length_ += size;

  if (buffered_ + size < stripe) {
    std::memcpy(buffer_ + buffered_, bytes, size);
    buffered_ += size;
    return;
  }

  if (buffered_ > 0) {
    std::size_t const fill = stripe - buffered_;
    std::memcpy(buffer_ + buffered_, bytes, fill);
    for (int lane = 0; lane < 4; ++lane) {
      lanes_[lane] = round(lanes_[lane], read64(buffer_ + 8 * lane));
    }
    bytes += fill;
    size -= fill;
    buffered_ = 0;
  }

  while (size >= stripe) {
    for (int lane = 0; lane < 4; ++lane) {
      lanes_[lane] = round(lanes_[lane], read64(bytes + 8 * lane));
    }
    bytes += stripe;
    size -= stripe;
  }

  if (size > 0) {
    std::memcpy(buffer_, bytes, size);
    buffered_ = size;
  }
}

std::uint64_t Hasher64::digest() const noexcept {
  std::uint64_t hash;
  if (length_ >= stripe) {
    hash = std::rotl(lanes_[0], 1) + std::rotl(lanes_[1], 7) + std::rotl(lanes_[2], 12) + std::rotl(lanes_[3], 18);
    for (int lane = 0; lane < 4; ++lane) {
      hash = mergeRound(hash, lanes_[lane]);
    }
  } else {
    hash = seed_ + prime5;
  }
  hash += length_;

  unsigned char const *p = buffer_;
  std::size_t remaining = buffered_;
  while (remaining >= 8) {
    hash ^= round(0, read64(p));
    hash = std::rotl(hash, 27) * prime1 + prime4;
    p += 8;
    remaining -= 8;
  }
  if (remaining >= 4) {
    hash ^= static_cast<std::uint64_t>(read32(p)) * prime1;
    hash = std::rotl(hash, 23) * prime2 + prime3;
    p += 4;
    remaining -= 4;
  }
  while (remaining > 0) {
    hash ^= static_cast<std::uint64_t>(*p) * prime5;
    hash = std::rotl(hash, 11) * prime1;
    ++p;
    --remaining;
  }
  return avalanche(hash);
}

std::uint64_t hashBytes(void const *data, std::size_t size, std::uint64_t seed) noexcept {
  Hasher64 hasher(seed);
  hasher.update(data, size);
  return hasher.digest();
}

} // namespace math
