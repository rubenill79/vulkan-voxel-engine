#pragma once

#include <cmath>
#include <cstdint>

#include "Assert/Assert.hpp"
#include "Math/Exact.hpp"
#include "Math/Hash.hpp"
#include "Math/Trig.hpp"

namespace math {

/*
 * Random numbers that are a function of where you are, not of what was asked before. A value is `draw(key, counter)`:
 * the same inputs give the same bits on every machine, in any order, on any thread, so a generator can ask for the
 * numbers of one chunk without having made those of the chunks before it. (This is SplitMix64 with a stream key as its
 * starting state: `draw(0, 0)`, `draw(0, 1)`, ... are the published SplitMix64 outputs for seed 0.)
 *
 * It is a fast, well-mixed generator for terrain, scattering and tests. It is not cryptographic, and it makes no claim
 * about the strongest statistical test suites.
 */

/** @brief The step between counters, 2^64 divided by the golden ratio. */
inline constexpr std::uint64_t goldenGamma = 0x9e3779b97f4a7c15ull;

/**
 * @brief The key of one stream of numbers.
 *
 * Streams of the same seed with different numbers are unrelated to each other, and so are the same stream of different
 * seeds. A stream can be a chunk, a feature of the world, a kind of decision: anything that wants its own numbers.
 */
constexpr std::uint64_t streamKey(std::uint64_t seed, std::uint64_t stream) noexcept {
  return mix64(seed ^ mix64(stream + goldenGamma));
}

/** @brief The `counter`-th number of the stream with this `key`. Any counter, in any order. */
constexpr std::uint64_t draw(std::uint64_t key, std::uint64_t counter) noexcept {
  return mix64(key + (counter + 1) * goldenGamma);
}

/** @brief The `counter`-th number of a stream of a seed. */
constexpr std::uint64_t draw(std::uint64_t seed, std::uint64_t stream, std::uint64_t counter) noexcept {
  return draw(streamKey(seed, stream), counter);
}

/** @brief A float from 0 up to (not including) 1, from the top 24 bits. Every value is a multiple of 2^-24. */
constexpr float toUnitFloat(std::uint64_t bits) noexcept {
  return static_cast<float>(bits >> 40) * 0x1p-24f;
}

/** @brief A double from 0 up to (not including) 1, from the top 53 bits. Every value is a multiple of 2^-53. */
constexpr double toUnitDouble(std::uint64_t bits) noexcept {
  return static_cast<double>(bits >> 11) * 0x1p-53;
}

/** @brief A float from 0 up to (not including) 1 from a 32-bit hash (the way the first noise code turned hashes into numbers). */
constexpr float toUnit(std::uint32_t hash) noexcept {
  return static_cast<float>(hash >> 8) * 0x1p-24f;
}

/**
 * @brief A normal (Gauss) number, mean 0 and variance 1, from two 64-bit random numbers.
 *
 * Box and Muller's method, the cosine half only: `sqrt(-2 ln(1 - u)) * cos(2 pi v)`, with `u` and `v` the unit doubles of
 * `radiusBits` and `angleBits`. `1 - u` is from 2^-53 up to 1 (never 0, so the logarithm is always defined), which makes
 * the result at most 8.572 in size, and exactly 0 for the number `u = 0` gives. Made of the operations of `Exact.hpp` and
 * `Trig.hpp`, in `double`, so it is the same on every machine; the angle is counted in quarter turns, which a double holds
 * exactly, so it needs no reduction. A value costs two random numbers.
 */
inline double toNormalDouble(std::uint64_t radiusBits, std::uint64_t angleBits) noexcept {
  double const w = 1.0 - toUnitDouble(radiusBits);
  double const radius = std::sqrt(0.0 - 2.0 * (detail::log2OfDouble(w) * detail::ln2));
  double const turns = 4.0 * toUnitDouble(angleBits);
  double const nearest = std::floor(turns + 0.5);
  double const r = (turns - nearest) * detail::halfPi;
  return radius * detail::cosOfQuadrant(static_cast<unsigned>(nearest) & 3u, r);
}

/** @brief As `toNormalDouble`, rounded to a float. */
inline float toNormalFloat(std::uint64_t radiusBits, std::uint64_t angleBits) noexcept {
  return static_cast<float>(toNormalDouble(radiusBits, angleBits));
}

/**
 * @brief The `index`-th normal number of a stream of a seed: any index, in any order. It is made of the numbers `2 * index`
 * and `2 * index + 1` of the stream (the first for the radius, the second for the angle).
 */
inline double normalDouble(std::uint64_t seed, std::uint64_t stream, std::uint64_t index) noexcept {
  std::uint64_t const key = streamKey(seed, stream);
  return toNormalDouble(draw(key, 2 * index), draw(key, 2 * index + 1));
}

/** @brief As `normalDouble`, rounded to a float. */
inline float normalFloat(std::uint64_t seed, std::uint64_t stream, std::uint64_t index) noexcept {
  return static_cast<float>(normalDouble(seed, stream, index));
}

/**
 * @brief The numbers of one stream, one after the other: for code that wants a sequence.
 *
 * It only keeps a counter, so copying it copies the position, and `seek` goes anywhere. Code that is run in pieces, in
 * any order, should take its numbers with `draw` from a counter it owns, not share a Stream between pieces.
 */
class Stream {
public:
  constexpr explicit Stream(std::uint64_t seed, std::uint64_t stream = 0) noexcept : key_(streamKey(seed, stream)) {}

  /** @brief The next 64 random bits. */
  constexpr std::uint64_t next() noexcept { return draw(key_, counter_++); }

  /** @brief The next float, from 0 up to (not including) 1. */
  constexpr float nextFloat() noexcept { return toUnitFloat(next()); }

  /** @brief The next double, from 0 up to (not including) 1. */
  constexpr double nextDouble() noexcept { return toUnitDouble(next()); }

  /**
   * @brief The next normal number (mean 0, variance 1). It takes two numbers of the stream: on a stream that only draws
   * normals, the n-th call gives `normalDouble(seed, stream, n)`.
   */
  double nextNormalDouble() noexcept {
    std::uint64_t const radiusBits = next();
    return toNormalDouble(radiusBits, next());
  }

  /** @brief As `nextNormalDouble`, rounded to a float. */
  float nextNormalFloat() noexcept { return static_cast<float>(nextNormalDouble()); }

  /**
   * @brief The next whole number from 0 up to (not including) `bound`, every one equally likely (no modulo bias).
   *
   * Lemire's method: the product of a random number and `bound` has the answer in its high half, and the few random
   * numbers that would favour some answers are thrown away and drawn again.
   *
   * @param bound More than 0.
   */
  constexpr std::uint32_t below(std::uint32_t bound) noexcept {
    ENGINE_ASSERT(bound > 0);
    std::uint32_t x = static_cast<std::uint32_t>(next() >> 32);
    std::uint64_t product = static_cast<std::uint64_t>(x) * bound;
    std::uint32_t low = static_cast<std::uint32_t>(product);
    if (low < bound) {
      std::uint32_t const threshold = (0u - bound) % bound;
      while (low < threshold) {
        x = static_cast<std::uint32_t>(next() >> 32);
        product = static_cast<std::uint64_t>(x) * bound;
        low = static_cast<std::uint32_t>(product);
      }
    }
    return static_cast<std::uint32_t>(product >> 32);
  }

  /** @brief As above for a 64-bit bound. @param bound More than 0. */
  constexpr std::uint64_t below(std::uint64_t bound) noexcept {
    ENGINE_ASSERT(bound > 0);
    std::uint64_t high = 0;
    std::uint64_t low = multiply(next(), bound, high);
    if (low < bound) {
      std::uint64_t const threshold = (0ull - bound) % bound;
      while (low < threshold) {
        low = multiply(next(), bound, high);
      }
    }
    return high;
  }

  /** @brief How many numbers have been taken. */
  constexpr std::uint64_t position() const noexcept { return counter_; }

  /** @brief Go to a position: the next number is the one with that counter. */
  constexpr void seek(std::uint64_t position) noexcept { counter_ = position; }

private:
  // The 128-bit product of two 64-bit numbers: returns the low half and puts the high half in `high`. (Four 32-bit
  // products: no compiler extension, and the same on every machine.)
  static constexpr std::uint64_t multiply(std::uint64_t a, std::uint64_t b, std::uint64_t &high) noexcept {
    std::uint64_t const aLow = a & 0xffffffffull;
    std::uint64_t const aHigh = a >> 32;
    std::uint64_t const bLow = b & 0xffffffffull;
    std::uint64_t const bHigh = b >> 32;
    std::uint64_t const lowLow = aLow * bLow;
    std::uint64_t const highLow = aHigh * bLow;
    std::uint64_t const lowHigh = aLow * bHigh;
    std::uint64_t const highHigh = aHigh * bHigh;
    std::uint64_t const middle = (lowLow >> 32) + (highLow & 0xffffffffull) + lowHigh;
    high = highHigh + (highLow >> 32) + (middle >> 32);
    return (middle << 32) | (lowLow & 0xffffffffull);
  }

  std::uint64_t key_;
  std::uint64_t counter_ = 0;
};

} // namespace math
