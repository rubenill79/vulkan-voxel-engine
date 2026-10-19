#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace serialization {

/**
 * @brief Bytes as base64 (RFC 4648, the standard alphabet, `=` padding): how a blob is written in a text document.
 *
 * The same bytes always give the same text, with no line breaks.
 */
std::string encodeBase64(std::span<std::uint8_t const> bytes);

/**
 * @brief The bytes of a base64 text, or what is wrong with it (with the offset of the first bad character).
 *
 * Strict, so that a text has one reading and one spelling: the length is a multiple of 4, the padding is there and only
 * at the end, nothing outside the alphabet (no white space, no line breaks), and the bits the last character does not
 * use are zero.
 */
std::expected<std::vector<std::uint8_t>, std::string> decodeBase64(std::string_view text);

} // namespace serialization
