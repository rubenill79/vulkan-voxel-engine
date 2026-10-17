#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <string>

#include "Math/Random.hpp"
#include "Serialization/Utf8.hpp"
#include "Serialization/Value.hpp"

/** Random documents for the serialization tests: the same tree for the same seed on every machine. */
namespace support {

/** A valid UTF-8 string with all the awkward characters in it (quotes, backslashes, controls, every length). */
inline std::string randomText(math::Stream &rng, std::uint32_t maxLength) {
  std::string text;
  std::uint32_t const length = rng.below(maxLength + 1);
  for (std::uint32_t i = 0; i < length; ++i) {
    switch (rng.below(10u)) {
    case 0:
      text += rng.below(2u) != 0 ? '"' : '\\';
      break;
    case 1:
      serialization::appendUtf8(text, static_cast<char32_t>(1 + rng.below(31u))); // a control character, never NUL
      break;
    case 2:
      serialization::appendUtf8(text, static_cast<char32_t>(0x80 + rng.below(0x780u)));
      break;
    case 3: {
      char32_t cp = static_cast<char32_t>(0x800 + rng.below(0xF800u));
      if (cp >= 0xD800 && cp <= 0xDFFF) {
        cp = U'€';
      }
      serialization::appendUtf8(text, cp);
      break;
    }
    case 4:
      serialization::appendUtf8(text, static_cast<char32_t>(0x10000 + rng.below(0x100000u)));
      break;
    default:
      text += static_cast<char>(0x20 + rng.below(0x5Fu));
      break;
    }
  }
  return text;
}

inline serialization::Value randomValue(math::Stream &rng, unsigned depth = 0) {
  using serialization::Value;
  switch (rng.below(depth >= 4 ? 6u : 8u)) {
  case 0:
    return Value();
  case 1:
    return Value::boolean(rng.below(2u) != 0);
  case 2: {
    std::int64_t const magnitude = static_cast<std::int64_t>(rng.next() >> (1 + rng.below(63u)));
    return Value::integer(rng.below(2u) != 0 ? -magnitude : magnitude);
  }
  case 3:
    return Value::unsignedInteger(rng.next() | (std::uint64_t{1} << 63));
  case 4: {
    if (rng.below(3u) == 0) {
      return Value::real(static_cast<double>(rng.below(2000000u)) / 1000.0 - 1000.0); // short decimals
    }
    for (;;) {
      double const candidate = std::bit_cast<double>(rng.next());
      if (std::isfinite(candidate)) {
        return Value::real(candidate);
      }
    }
  }
  case 5:
    return Value::string(randomText(rng, 12));
  case 6: {
    Value array = Value::array();
    std::uint32_t const count = rng.below(5u);
    for (std::uint32_t i = 0; i < count; ++i) {
      array.append(randomValue(rng, depth + 1));
    }
    return array;
  }
  default: {
    Value object = Value::object();
    std::uint32_t const count = rng.below(5u);
    for (std::uint32_t i = 0; i < count; ++i) {
      std::string key = randomText(rng, 6);
      object.set(std::move(key), randomValue(rng, depth + 1));
    }
    return object;
  }
  }
}

} // namespace support
