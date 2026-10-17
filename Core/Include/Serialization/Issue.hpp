#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace serialization {

enum class Severity : unsigned char {
  Warning, ///< Something was left out or ignored, and the result is usable.
  Error,   ///< Something could not be read or written, and the result is not what the data said.
};

/**
 * @brief One thing wrong with a document, in terms a person who wrote it can find.
 *
 * `path` says where in the document (`$.drops[2].count`, `$` being the root; empty for a problem with the text itself),
 * `offset` where in the text it was read from (`noOffset` if there is none), and `message` what.
 */
struct Issue {
  static constexpr std::size_t noOffset = static_cast<std::size_t>(-1);

  Severity severity = Severity::Error;
  std::string path;
  std::size_t offset = noOffset;
  std::string message;
};

/** @brief A byte offset in a text as a line and a column, both counted from 1; the column counts bytes. */
struct LineColumn {
  std::size_t line = 1;
  std::size_t column = 1;
};

LineColumn lineColumn(std::string_view text, std::size_t offset) noexcept;

/** @brief Add `.name` to a path (or `["odd name"]` when the name is not a plain identifier, cut at 40 bytes). */
void appendPathKey(std::string &path, std::string_view key);

/** @brief Add `[index]` to a path. */
void appendPathIndex(std::string &path, std::size_t index);

/**
 * @brief An issue as one line: `file:14:9: error: $.drops[2].count: expected an integer, found a string`.
 *
 * The position is left out when the issue has no offset or `text` is empty; the file name when it is empty.
 */
std::string format(Issue const &issue, std::string_view file = {}, std::string_view text = {});

} // namespace serialization
