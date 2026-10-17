#pragma once

#include <cstddef>
#include <expected>
#include <limits>
#include <string>
#include <string_view>

#include "Serialization/Issue.hpp"
#include "Serialization/Value.hpp"

namespace serialization {

/**
 * @brief What a document may be, so that a hostile file costs a bounded amount of time and memory.
 *
 * The numbers are proposals (like the virtual file system's), not measurements. The parser is recursive, so the
 * depth is capped at 256 whatever the limits say.
 */
struct ParseLimits {
  /** @brief The most bytes of text. */
  std::size_t maxInputBytes = std::size_t{16} << 20;
  /** @brief The most arrays and objects inside one another. */
  std::size_t maxDepth = 64;
  /** @brief The most values in the document, containers included (an object's keys are not values). */
  std::size_t maxNodes = 1'000'000;
  /** @brief The most bytes of one string or key, after its escapes are decoded. */
  std::size_t maxStringBytes = std::size_t{1} << 20;

  /** @brief The limits of a mod's file: what the parse functions use unless told otherwise. */
  static constexpr ParseLimits untrusted() { return {}; }

  /** @brief For the files the game ships with: no limit on size, nodes or strings (the depth stays bounded). */
  static constexpr ParseLimits trusted() {
    return {std::numeric_limits<std::size_t>::max(), 256, std::numeric_limits<std::size_t>::max(),
            std::numeric_limits<std::size_t>::max()};
  }
};

/**
 * @brief Read a document: JSON with comments and trailing commas.
 *
 * The grammar is JSON (RFC 8259) plus `//` line comments and block comments, trailing commas in arrays and objects,
 * and a UTF-8 byte order mark at the start. Not accepted: a number with a plus sign, leading zeros, `.5`, `5.`,
 * hexadecimal, `NaN`, `Infinity`; a raw control character, a lone surrogate or invalid UTF-8 in a string; `\u0000`; a
 * key twice in one object; anything after the document.
 *
 * Numbers: without a fraction or exponent it is an integer (`Int`, or `UInt` above `int64_t`, and an error above
 * `uint64_t`: write `1e20` if a real is meant); `-0` is the integer 0. With either it is a real, read by
 * `std::from_chars`, so correctly rounded and the same on every system; one out of the range of a `double` (too large
 * or too small to represent) is an error and never an infinity or a zero.
 *
 * Every value carries the byte offset it started at, for `format(Issue, ...)`. The first problem found is the error.
 */
std::expected<Value, Issue> parseJson(std::string_view text, ParseLimits const &limits = ParseLimits::untrusted());

/** @brief How `writeJson` lays out its text. */
struct JsonStyle {
  /** @brief Indented over several lines, with a newline at the end; otherwise one line with nothing extra. */
  bool pretty = true;
  /** @brief Spaces per level when pretty. */
  unsigned indent = 2;
  /** @brief When pretty, an array of only numbers, strings, bools and nulls stays on one line if it fits in this. */
  unsigned inlineWidth = 100;
};

/**
 * @brief Write a document as JSON.
 *
 * The same value always gives the same text: members in their order, integers as digits, a real as the shortest text
 * that reads back to the same bits (with a `.0` when it would look like an integer, so it stays a real), a string with
 * only `"`, `\` and the control characters escaped. Fails, with the path of the value, for a string that is not UTF-8
 * or has a NUL in it (the parser would refuse it).
 */
std::expected<std::string, Issue> writeJson(Value const &value, JsonStyle const &style = {});

} // namespace serialization
