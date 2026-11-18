#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace math {

/**
 * @brief Scramble 32 bits thoroughly (the finalizer of MurmurHash3).
 * @return A number that looks unrelated to `value`.
 */
constexpr std::uint32_t scramble(std::uint32_t value) noexcept {
  value ^= value >> 16;
  value *= 0x85ebca6bu;
  value ^= value >> 13;
  value *= 0xc2b2ae35u;
  value ^= value >> 16;
  return value;
}

namespace detail {

/**
 * The part of a 64-bit coordinate that its low 32 bits do not hold. It is 0 for every coordinate that fits in an
 * `int32_t`, so for those the position hashes below are exactly the 32-bit hashes of the first noise code, and a seed
 * gives the same lattice. Beyond that range the high half is mixed in, so the lattice does not repeat every 2^32 cells.
 */
constexpr std::uint32_t highWord(std::int64_t coordinate) noexcept {
  std::uint64_t const bits = static_cast<std::uint64_t>(coordinate);
  std::uint64_t const lowSignExtended =
      static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(static_cast<std::uint32_t>(bits))));
  return static_cast<std::uint32_t>((bits - lowSignExtended) >> 32);
}

/**
 * The 3D position hash in two parts, so that a caller that hashes many heights over one (x, y) does the part that does not depend on the height once: `hashPlane`
 * is everything of the sum that comes from x, y and the seed, and `hashWithHeight` adds z's share and scrambles. The sum is made of `uint32_t` terms, so it is the
 * same number whatever the order its terms are added in: `hash(x, y, z, seed)` is `hashWithHeight(hashPlane(x, y, seed), z)` to the bit.
 */
constexpr std::uint32_t hashPlane(std::int64_t x, std::int64_t y, std::uint32_t seed) noexcept {
  return static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u + scramble(seed * 2246822519u + 0x9e3779b9u) +
         highWord(x) * 0x27d4eb2fu + highWord(y) * 0x165667b1u;
}

constexpr std::uint32_t hashWithHeight(std::uint32_t plane, std::int64_t z) noexcept {
  return scramble(plane + static_cast<std::uint32_t>(z) * 3266489917u + highWord(z) * 0x85ebca77u);
}

} // namespace detail

/**
 * @brief Hash a position on a plane.
 * @param seed Different seeds give unrelated results.
 * @return A well-mixed 32-bit number, the same on every machine.
 */
constexpr std::uint32_t hash(std::int64_t x, std::int64_t y, std::uint32_t seed) noexcept {
  return scramble(static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u +
                  scramble(seed * 2246822519u + 0x9e3779b9u) + detail::highWord(x) * 0x27d4eb2fu +
                  detail::highWord(y) * 0x165667b1u);
}

/**
 * @brief Hash a position in space.
 * @param seed Different seeds give unrelated results.
 * @return A well-mixed 32-bit number, the same on every machine.
 */
constexpr std::uint32_t hash(std::int64_t x, std::int64_t y, std::int64_t z, std::uint32_t seed) noexcept {
  return detail::hashWithHeight(detail::hashPlane(x, y, seed), z);
}

/**
 * @brief Scramble 64 bits thoroughly (the finalizer of SplitMix64).
 *
 * A bijection: different inputs never collide. Every output bit depends on every input bit.
 */
constexpr std::uint64_t mix64(std::uint64_t value) noexcept {
  value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
  value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
  return value ^ (value >> 31);
}

/** @brief Fold `value` into the running hash `seed`. The order matters: `combine(a, b)` is not `combine(b, a)`. */
constexpr std::uint64_t combine(std::uint64_t seed, std::uint64_t value) noexcept {
  return mix64(seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2)));
}

/**
 * @brief The bits of a float, with every NaN made the same NaN and -0.0 made +0.0.
 *
 * Two floats that compare equal, or that are both NaN, give the same bits. This is what to hash instead of raw bytes
 * (rule 7 of Docs/adr/002-determinism.md).
 */
constexpr std::uint32_t canonicalBits(float value) noexcept {
  if (value != value) {
    return 0x7fc00000u;
  }
  if (value == 0.0f) {
    return 0u;
  }
  return std::bit_cast<std::uint32_t>(value);
}

/** @brief The same as `canonicalBits(float)` for a double. */
constexpr std::uint64_t canonicalBits(double value) noexcept {
  if (value != value) {
    return 0x7ff8000000000000ull;
  }
  if (value == 0.0) {
    return 0ull;
  }
  return std::bit_cast<std::uint64_t>(value);
}

/**
 * @brief An incremental 64-bit hash of a stream of bytes: xxHash64, the published algorithm, so its output can be
 * checked against any other implementation of it.
 *
 * It is for golden hashes (a result that has to be the same on every machine and every run) and for fingerprints. It is
 * not a cryptographic hash: do not use it where someone hostile picks the input and the output matters.
 *
 * The bytes are the bytes, nothing is added between calls: `update(a)` then `update(b)` is `update(a + b)`. Integers
 * are fed as their little-endian bytes whatever the machine, and floats only through `addFloat`, which makes them
 * canonical first.
 */
class Hasher64 {
public:
  /** @brief Start a hash. Different seeds give unrelated hashes of the same bytes. */
  explicit Hasher64(std::uint64_t seed = 0) noexcept;

  /** @brief Feed `size` bytes. */
  void update(void const *data, std::size_t size) noexcept;

  /** @brief Feed an integer as `sizeof(T)` little-endian bytes (the same on every machine). */
  template <std::integral T>
    requires(!std::same_as<T, bool>)
  void add(T value) noexcept {
    std::uint64_t const bits = static_cast<std::uint64_t>(value);
    unsigned char bytes[sizeof(T)];
    for (std::size_t i = 0; i < sizeof(T); ++i) {
      bytes[i] = static_cast<unsigned char>(bits >> (8 * i));
    }
    update(bytes, sizeof(T));
  }

  /** @brief Feed a float as the 4 bytes of `canonicalBits`. */
  void addFloat(float value) noexcept { add(canonicalBits(value)); }

  /** @brief Feed a double as the 8 bytes of `canonicalBits`. */
  void addFloat(double value) noexcept { add(canonicalBits(value)); }

  /** @brief The hash of everything fed so far. The hasher is unchanged: more can be fed after. */
  std::uint64_t digest() const noexcept;

private:
  std::uint64_t seed_;
  std::uint64_t lanes_[4];
  std::uint64_t length_ = 0;
  unsigned char buffer_[32];
  std::size_t buffered_ = 0;
};

/** @brief The xxHash64 of `size` bytes in one call. */
std::uint64_t hashBytes(void const *data, std::size_t size, std::uint64_t seed = 0) noexcept;

} // namespace math
