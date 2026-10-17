#include "Serialization/Issue.hpp"

#include <algorithm>
#include <format>

#include "Serialization/Utf8.hpp"

namespace serialization {

namespace {

constexpr std::size_t maxShownKey = 40;

bool isSimpleKey(std::string_view key) noexcept {
  if (key.empty() || (key[0] >= '0' && key[0] <= '9')) {
    return false;
  }
  return std::ranges::all_of(key, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
  });
}

} // namespace

LineColumn lineColumn(std::string_view text, std::size_t offset) noexcept {
  offset = std::min(offset, text.size());
  LineColumn result;
  std::size_t lineStart = 0;
  for (std::size_t i = 0; i < offset; ++i) {
    if (text[i] == '\n') {
      ++result.line;
      lineStart = i + 1;
    }
  }
  result.column = offset - lineStart + 1;
  return result;
}

void appendPathKey(std::string &path, std::string_view key) {
  bool const shortened = key.size() > maxShownKey;
  std::string_view const shown = shortened ? key.substr(0, maxShownKey) : key;
  if (!shortened && isSimpleKey(shown)) {
    path += '.';
    path += shown;
    return;
  }
  bool const text = firstInvalidUtf8(shown) == std::string_view::npos; // if not, the high bytes are shown as '?'
  path += "[\"";
  for (char c : shown) {
    if (c == '"' || c == '\\') {
      path += '\\';
    }
    auto const byte = static_cast<unsigned char>(c);
    path += (byte < 0x20 || byte == 0x7F || (byte >= 0x80 && !text)) ? '?' : c;
  }
  if (shortened) {
    path += "...";
  }
  path += "\"]";
}

void appendPathIndex(std::string &path, std::size_t index) {
  path += '[';
  path += std::to_string(index);
  path += ']';
}

std::string format(Issue const &issue, std::string_view file, std::string_view text) {
  std::string out(file);
  if (issue.offset != Issue::noOffset && !text.empty()) {
    LineColumn const position = lineColumn(text, issue.offset);
    if (!out.empty()) {
      out += ':';
    }
    out += std::format("{}:{}", position.line, position.column);
  }
  if (!out.empty()) {
    out += ": ";
  }
  out += issue.severity == Severity::Warning ? "warning: " : "error: ";
  if (!issue.path.empty()) {
    out += issue.path;
    out += ": ";
  }
  out += issue.message;
  return out;
}

} // namespace serialization
