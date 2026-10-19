#include "Serialization/Json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <numeric>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include "Serialization/Base64.hpp"
#include "Serialization/Utf8.hpp"

namespace serialization {

namespace {

// ---- Reading ----------------------------------------------------------------------------------------------------

/** The parser is recursive; this is how deep it may go whatever the limits say. */
constexpr std::size_t hardMaxDepth = 256;

/** Objects of this many members or fewer are checked for a repeated key pairwise; bigger ones by sorting. */
constexpr std::size_t pairwiseKeyCheck = 16;

constexpr std::size_t maxShownKeyInMessage = 40;

bool isDigit(char c) noexcept { return c >= '0' && c <= '9'; }

std::string describeChar(char c) {
  auto const byte = static_cast<unsigned char>(c);
  if (byte >= 0x20 && byte < 0x7F) {
    return std::format("'{}'", c);
  }
  return std::format("byte 0x{:02x}", byte);
}

class Parser {
public:
  Parser(std::string_view text, ParseLimits const &limits) : text_(text), limits_(limits) {
    limits_.maxDepth = std::min(limits_.maxDepth, hardMaxDepth);
  }

  std::expected<Value, Issue> run() {
    if (text_.size() > limits_.maxInputBytes || text_.size() >= Value::noOffset) {
      fail(0, std::format("the text is {} bytes, more than the limit of {}", text_.size(),
                          std::min<std::size_t>(limits_.maxInputBytes, Value::noOffset - 1)));
      return std::unexpected(std::move(*failure_));
    }
    pos_ = text_.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    Value root;
    if (!skipSpace()) {
      return std::unexpected(std::move(*failure_));
    }
    if (atEnd()) {
      fail(pos_, "the document is empty");
      return std::unexpected(std::move(*failure_));
    }
    if (!parseValue(root) || !skipSpace()) {
      return std::unexpected(std::move(*failure_));
    }
    if (!atEnd()) {
      fail(pos_, "unexpected " + describeChar(text_[pos_]) + " after the end of the document");
      return std::unexpected(std::move(*failure_));
    }
    return root;
  }

private:
  bool atEnd() const noexcept { return pos_ >= text_.size(); }

  bool fail(std::size_t offset, std::string message) {
    if (!failure_) {
      Issue issue;
      issue.severity = Severity::Error;
      issue.offset = offset;
      issue.message = std::move(message);
      failure_ = std::move(issue);
    }
    return false;
  }

  /** The text from here on is not what was expected: `what` is what was. */
  bool unexpected(std::string_view expected) {
    if (atEnd()) {
      return fail(pos_, "unexpected end of the text, " + std::string(expected) + " was expected");
    }
    return fail(pos_, "unexpected " + describeChar(text_[pos_]) + ", " + std::string(expected) + " was expected");
  }

  bool skipSpace() {
    while (pos_ < text_.size()) {
      char const c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else if (c == '/') {
        if (pos_ + 1 < text_.size() && text_[pos_ + 1] == '/') {
          pos_ += 2;
          while (pos_ < text_.size() && text_[pos_] != '\n') {
            ++pos_;
          }
        } else if (pos_ + 1 < text_.size() && text_[pos_ + 1] == '*') {
          std::size_t const end = text_.find("*/", pos_ + 2);
          if (end == std::string_view::npos) {
            return fail(pos_, "the comment is not closed");
          }
          pos_ = end + 2;
        } else {
          return fail(pos_, "unexpected '/', a comment starts with // or /*");
        }
      } else {
        break;
      }
    }
    return true;
  }

  bool parseValue(Value &out) {
    if (++nodes_ > limits_.maxNodes) {
      return fail(pos_, std::format("the document has more than {} values", limits_.maxNodes));
    }
    if (atEnd()) {
      return unexpected("a value");
    }
    std::size_t const start = pos_;
    bool ok = false;
    switch (text_[pos_]) {
    case '{':
      ok = parseObject(out);
      break;
    case '[':
      ok = parseArray(out);
      break;
    case '"': {
      std::string text;
      ok = parseString(text);
      if (ok) {
        out = Value::string(std::move(text));
      }
      break;
    }
    case 't':
      ok = parseWord("true", Value::boolean(true), out);
      break;
    case 'f':
      ok = parseWord("false", Value::boolean(false), out);
      break;
    case 'n':
      ok = parseWord("null", Value(), out);
      break;
    case '-':
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9':
      ok = parseNumber(out);
      break;
    default:
      return unexpected("a value");
    }
    if (ok) {
      out.setOffset(static_cast<std::uint32_t>(start));
    }
    return ok;
  }

  bool parseWord(std::string_view word, Value value, Value &out) {
    if (!text_.substr(pos_).starts_with(word)) {
      return unexpected("a value");
    }
    std::size_t const after = pos_ + word.size();
    if (after < text_.size() && ((text_[after] >= 'a' && text_[after] <= 'z') || isDigit(text_[after]))) {
      return fail(pos_, "unexpected text after '" + std::string(word) + "'");
    }
    pos_ = after;
    out = std::move(value);
    return true;
  }

  bool enter(char opened) {
    if (depth_ >= limits_.maxDepth) {
      return fail(pos_, std::format("arrays and objects are nested more than {} deep (at '{}')", limits_.maxDepth,
                                    opened));
    }
    ++depth_;
    ++pos_;
    return true;
  }

  bool parseArray(Value &out) {
    if (!enter('[')) {
      return false;
    }
    Value::Array elements;
    for (;;) {
      if (!skipSpace()) {
        return false;
      }
      if (!atEnd() && text_[pos_] == ']') {
        ++pos_;
        break;
      }
      Value element;
      if (!parseValue(element)) {
        return false;
      }
      elements.push_back(std::move(element));
      if (!skipSpace()) {
        return false;
      }
      if (!atEnd() && text_[pos_] == ',') {
        ++pos_;
      } else if (!atEnd() && text_[pos_] == ']') {
        ++pos_;
        break;
      } else {
        return unexpected("',' or ']'");
      }
    }
    --depth_;
    out = Value::array(std::move(elements));
    return true;
  }

  bool parseObject(Value &out) {
    if (!enter('{')) {
      return false;
    }
    Value::Object members;
    std::vector<std::uint32_t> keyOffsets;
    for (;;) {
      if (!skipSpace()) {
        return false;
      }
      if (!atEnd() && text_[pos_] == '}') {
        ++pos_;
        break;
      }
      if (atEnd() || text_[pos_] != '"') {
        return unexpected("a key (a string) or '}'");
      }
      std::size_t const keyStart = pos_;
      std::string key;
      if (!parseString(key)) {
        return false;
      }
      if (!skipSpace()) {
        return false;
      }
      if (atEnd() || text_[pos_] != ':') {
        return unexpected("':'");
      }
      ++pos_;
      if (!skipSpace()) {
        return false;
      }
      Value value;
      if (!parseValue(value)) {
        return false;
      }
      members.add(std::move(key), std::move(value));
      keyOffsets.push_back(static_cast<std::uint32_t>(keyStart));
      if (!skipSpace()) {
        return false;
      }
      if (!atEnd() && text_[pos_] == ',') {
        ++pos_;
      } else if (!atEnd() && text_[pos_] == '}') {
        ++pos_;
        break;
      } else {
        return unexpected("',' or '}'");
      }
    }
    --depth_;
    if (!checkKeysAreDistinct(members, keyOffsets)) {
      return false;
    }
    out = Value::object(std::move(members));
    return true;
  }

  /** Fails at the second use of the first key that is used twice (the order of the file, whatever the method). */
  bool checkKeysAreDistinct(Value::Object const &members, std::vector<std::uint32_t> const &keyOffsets) {
    std::size_t duplicate = std::string_view::npos; // the index of the later of the two members
    if (members.size() <= pairwiseKeyCheck) {
      for (std::size_t later = 1; later < members.size() && duplicate == std::string_view::npos; ++later) {
        for (std::size_t earlier = 0; earlier < later; ++earlier) {
          if (members.key(earlier) == members.key(later)) {
            duplicate = later;
            break;
          }
        }
      }
    } else {
      std::vector<std::size_t> order(members.size());
      std::iota(order.begin(), order.end(), std::size_t{0});
      std::ranges::sort(order, [&members](std::size_t a, std::size_t b) {
        int const compared = members.key(a).compare(members.key(b));
        return compared != 0 ? compared < 0 : a < b;
      });
      for (std::size_t i = 0; i + 1 < order.size(); ++i) {
        if (members.key(order[i]) == members.key(order[i + 1])) {
          duplicate = std::min(duplicate, order[i + 1]);
        }
      }
    }
    if (duplicate == std::string_view::npos) {
      return true;
    }
    std::string shown = members.key(duplicate).substr(0, maxShownKeyInMessage);
    if (members.key(duplicate).size() > maxShownKeyInMessage) {
      shown += "...";
    }
    return fail(keyOffsets[duplicate], "the key \"" + shown + "\" is used twice in this object");
  }

  /** Append the valid UTF-8 text between `from` and `to` to `out`. */
  bool appendRun(std::size_t from, std::size_t to, std::string &out) {
    if (to > from) {
      std::string_view const run = text_.substr(from, to - from);
      std::size_t const bad = firstInvalidUtf8(run);
      if (bad != std::string_view::npos) {
        return fail(from + bad, "the string is not valid UTF-8");
      }
      out.append(run);
    }
    return true;
  }

  bool parseString(std::string &out) {
    std::size_t const start = pos_; // the opening quote
    ++pos_;
    out.clear();
    std::size_t runStart = pos_;
    for (;;) {
      if (atEnd()) {
        return fail(start, "the string is not closed");
      }
      auto const c = static_cast<unsigned char>(text_[pos_]);
      if (c == '"') {
        if (!appendRun(runStart, pos_, out)) {
          return false;
        }
        ++pos_;
        break;
      }
      if (c < 0x20) {
        return fail(pos_, std::format("a control character (0x{:02x}) must be written as an escape in a string", c));
      }
      if (c == '\\') {
        if (!appendRun(runStart, pos_, out) || !parseEscape(out)) {
          return false;
        }
        runStart = pos_;
      } else {
        ++pos_;
      }
      if (out.size() > limits_.maxStringBytes || pos_ - runStart > limits_.maxStringBytes) {
        return fail(start, std::format("the string is longer than {} bytes", limits_.maxStringBytes));
      }
    }
    if (out.size() > limits_.maxStringBytes) {
      return fail(start, std::format("the string is longer than {} bytes", limits_.maxStringBytes));
    }
    return true;
  }

  /** Four hex digits at `pos_`, as a number; moves past them. */
  bool parseHex4(std::uint32_t &out) {
    if (text_.size() - pos_ < 4) {
      return fail(pos_, "a \\u escape needs four hexadecimal digits");
    }
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      char const c = text_[pos_ + i];
      std::uint32_t digit = 0;
      if (c >= '0' && c <= '9') {
        digit = static_cast<std::uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        digit = static_cast<std::uint32_t>(c - 'a') + 10;
      } else if (c >= 'A' && c <= 'F') {
        digit = static_cast<std::uint32_t>(c - 'A') + 10;
      } else {
        return fail(pos_ + i, "a \\u escape needs four hexadecimal digits");
      }
      value = value * 16 + digit;
    }
    pos_ += 4;
    out = value;
    return true;
  }

  /** At a backslash: decode the escape into `out`. */
  bool parseEscape(std::string &out) {
    std::size_t const escapeStart = pos_;
    ++pos_;
    if (atEnd()) {
      return fail(escapeStart, "the string is not closed");
    }
    char const c = text_[pos_++];
    switch (c) {
    case '"':
      out += '"';
      return true;
    case '\\':
      out += '\\';
      return true;
    case '/':
      out += '/';
      return true;
    case 'b':
      out += '\b';
      return true;
    case 'f':
      out += '\f';
      return true;
    case 'n':
      out += '\n';
      return true;
    case 'r':
      out += '\r';
      return true;
    case 't':
      out += '\t';
      return true;
    case 'u':
      break;
    default:
      return fail(escapeStart, "unknown escape " + describeChar(c) + " in a string");
    }
    std::uint32_t unit = 0;
    if (!parseHex4(unit)) {
      return false;
    }
    char32_t codePoint = unit;
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      if (text_.size() - pos_ < 2 || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
        return fail(escapeStart, "a high surrogate (\\uD800 to \\uDBFF) must be followed by a low one");
      }
      pos_ += 2;
      std::uint32_t low = 0;
      if (!parseHex4(low)) {
        return false;
      }
      if (low < 0xDC00 || low > 0xDFFF) {
        return fail(escapeStart, "a high surrogate (\\uD800 to \\uDBFF) must be followed by a low one");
      }
      codePoint = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
    } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
      return fail(escapeStart, "a low surrogate (\\uDC00 to \\uDFFF) must come after a high one");
    } else if (unit == 0) {
      return fail(escapeStart, "\\u0000 is not allowed in a string");
    }
    appendUtf8(out, codePoint);
    return true;
  }

  bool parseNumber(Value &out) {
    std::size_t const start = pos_;
    std::size_t p = pos_;
    bool const negative = text_[p] == '-';
    if (negative) {
      ++p;
    }
    if (p >= text_.size() || !isDigit(text_[p])) {
      pos_ = p;
      return unexpected("a digit");
    }
    if (text_[p] == '0') {
      ++p;
      if (p < text_.size() && isDigit(text_[p])) {
        return fail(p, "a number cannot have leading zeros");
      }
    } else {
      while (p < text_.size() && isDigit(text_[p])) {
        ++p;
      }
    }
    bool isReal = false;
    if (p < text_.size() && text_[p] == '.') {
      isReal = true;
      ++p;
      if (p >= text_.size() || !isDigit(text_[p])) {
        pos_ = p;
        return unexpected("a digit after the decimal point");
      }
      while (p < text_.size() && isDigit(text_[p])) {
        ++p;
      }
    }
    if (p < text_.size() && (text_[p] == 'e' || text_[p] == 'E')) {
      isReal = true;
      ++p;
      if (p < text_.size() && (text_[p] == '+' || text_[p] == '-')) {
        ++p;
      }
      if (p >= text_.size() || !isDigit(text_[p])) {
        pos_ = p;
        return unexpected("a digit in the exponent");
      }
      while (p < text_.size() && isDigit(text_[p])) {
        ++p;
      }
    }
    char const *const first = text_.data() + start;
    char const *const last = text_.data() + p;
    if (!isReal) {
      if (negative) {
        std::int64_t value = 0;
        auto const result = std::from_chars(first, last, value);
        if (result.ec != std::errc{}) {
          return fail(start, "the integer is below -9223372036854775808; write it as a real (-1e20) if that is meant");
        }
        out = Value::integer(value);
      } else {
        std::uint64_t value = 0;
        auto const result = std::from_chars(first, last, value);
        if (result.ec != std::errc{}) {
          return fail(start, "the integer is above 18446744073709551615; write it as a real (1e20) if that is meant");
        }
        out = Value::unsignedInteger(value);
      }
    } else {
      double value = 0;
      auto const result = std::from_chars(first, last, value);
      if (result.ec != std::errc{} || !std::isfinite(value)) {
        return fail(start, "the number is out of the range of a double");
      }
      out = Value::real(value);
    }
    pos_ = p;
    return true;
  }

  std::string_view text_;
  ParseLimits limits_;
  std::size_t pos_ = 0;
  std::size_t depth_ = 0;
  std::size_t nodes_ = 0;
  std::optional<Issue> failure_;
};

// ---- Writing ----------------------------------------------------------------------------------------------------

class Writer {
public:
  explicit Writer(JsonStyle const &style) : style_(style) {}

  std::expected<std::string, Issue> run(Value const &root) {
    if (!write(root, 0, out_)) {
      return std::unexpected(std::move(*failure_));
    }
    if (style_.pretty) {
      out_ += '\n';
    }
    return std::move(out_);
  }

private:
  bool fail(std::string message) {
    if (!failure_) {
      Issue issue;
      issue.severity = Severity::Error;
      issue.path = path_;
      issue.message = std::move(message);
      failure_ = std::move(issue);
    }
    return false;
  }

  void newline(std::size_t level, std::string &out) const {
    out += '\n';
    out.append(level * style_.indent, ' ');
  }

  static bool isScalar(Value const &value) noexcept { return !value.isArray() && !value.isObject(); }

  bool writeString(std::string const &text, std::string &out) {
    if (std::size_t const bad = firstInvalidUtf8(text); bad != std::string_view::npos) {
      return fail(std::format("the string is not valid UTF-8 (byte {})", bad));
    }
    out += '"';
    for (char const c : text) {
      auto const byte = static_cast<unsigned char>(c);
      switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (byte == 0) {
          return fail("the string has a NUL (U+0000) in it, which a document cannot hold");
        }
        if (byte < 0x20) {
          out += std::format("\\u{:04x}", byte);
        } else {
          out += c;
        }
      }
    }
    out += '"';
    return true;
  }

  static void writeReal(double value, std::string &out) {
    char buffer[64];
    auto const result = std::to_chars(buffer, buffer + sizeof buffer, value);
    std::string_view const text(buffer, static_cast<std::size_t>(result.ptr - buffer));
    out.append(text);
    if (text.find_first_of(".eE") == std::string_view::npos) {
      out += ".0"; // so that it reads back as a real
    }
  }

  bool write(Value const &value, std::size_t level, std::string &out) {
    switch (value.kind()) {
    case Value::Kind::Null:
      out += "null";
      return true;
    case Value::Kind::Bool:
      out += *value.asBool() ? "true" : "false";
      return true;
    case Value::Kind::Int:
      out += std::to_string(*value.asInt64());
      return true;
    case Value::Kind::UInt:
      out += std::to_string(*value.asUInt64());
      return true;
    case Value::Kind::Real:
      writeReal(*value.asReal(), out);
      return true;
    case Value::Kind::String:
      return writeString(*value.asString(), out);
    case Value::Kind::Array:
      return writeArray(*value.asArray(), level, out);
    case Value::Kind::Object:
      return writeObject(*value.asObject(), level, out);
    case Value::Kind::Bytes:
      out += '"';
      out += encodeBase64(*value.asBytes());
      out += '"';
      return true;
    }
    return false;
  }

  bool writeArray(Value::Array const &elements, std::size_t level, std::string &out) {
    if (elements.empty()) {
      out += "[]";
      return true;
    }
    std::size_t const pathLength = path_.size();
    bool const allScalar = std::ranges::all_of(elements, isScalar);
    if (!style_.pretty || allScalar) {
      std::string line = "[";
      for (std::size_t i = 0; i < elements.size(); ++i) {
        if (i > 0) {
          line += style_.pretty ? ", " : ",";
        }
        appendPathIndex(path_, i);
        bool const ok = write(elements[i], level + 1, line);
        path_.resize(pathLength);
        if (!ok) {
          return false;
        }
      }
      line += ']';
      if (!style_.pretty || level * style_.indent + line.size() <= style_.inlineWidth) {
        out += line;
        return true;
      }
    }
    out += '[';
    for (std::size_t i = 0; i < elements.size(); ++i) {
      newline(level + 1, out);
      appendPathIndex(path_, i);
      bool const ok = write(elements[i], level + 1, out);
      path_.resize(pathLength);
      if (!ok) {
        return false;
      }
      if (i + 1 < elements.size()) {
        out += ',';
      }
    }
    newline(level, out);
    out += ']';
    return true;
  }

  bool writeObject(Value::Object const &members, std::size_t level, std::string &out) {
    if (members.empty()) {
      out += "{}";
      return true;
    }
    std::size_t const pathLength = path_.size();
    out += '{';
    for (std::size_t i = 0; i < members.size(); ++i) {
      if (style_.pretty) {
        newline(level + 1, out);
      }
      appendPathKey(path_, members.key(i));
      if (!writeString(members.key(i), out)) {
        return false;
      }
      out += style_.pretty ? ": " : ":";
      bool const ok = write(members.value(i), level + 1, out);
      path_.resize(pathLength);
      if (!ok) {
        return false;
      }
      if (i + 1 < members.size()) {
        out += ',';
      }
    }
    if (style_.pretty) {
      newline(level, out);
    }
    out += '}';
    return true;
  }

  JsonStyle style_;
  std::string out_;
  std::string path_ = "$";
  std::optional<Issue> failure_;
};

} // namespace

std::expected<Value, Issue> parseJson(std::string_view text, ParseLimits const &limits) {
  return Parser(text, limits).run();
}

std::expected<std::string, Issue> writeJson(Value const &value, JsonStyle const &style) {
  return Writer(style).run(value);
}

} // namespace serialization
