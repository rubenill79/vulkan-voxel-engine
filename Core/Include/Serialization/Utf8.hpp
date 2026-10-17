#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace serialization {

/**
 * @brief The offset of the first byte of `text` that is not valid UTF-8, or `npos` if all of it is.
 *
 * Valid is the Unicode standard's: no overlong forms, no surrogates (U+D800 to U+DFFF), nothing above U+10FFFF, and
 * no sequence cut short. A NUL byte is valid UTF-8 (the JSON code refuses it for other reasons).
 */
std::size_t firstInvalidUtf8(std::string_view text) noexcept;

inline bool isValidUtf8(std::string_view text) noexcept { return firstInvalidUtf8(text) == std::string_view::npos; }

/** @brief Add a code point (not a surrogate, at most U+10FFFF) to `out` as UTF-8. */
void appendUtf8(std::string &out, char32_t codePoint);

} // namespace serialization
