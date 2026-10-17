#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Utf8.hpp"
#include "Serialization/Value.hpp"
#include "Support/RandomValue.hpp"

using serialization::Issue;
using serialization::JsonStyle;
using serialization::ParseLimits;
using serialization::Value;
using serialization::parseJson;
using serialization::writeJson;

namespace {

/**
 * A JSON string literal made only of unicode escapes, one for each group of four hexadecimal digits given. The
 * backslashes are made here from their character code, so that nothing between the author of the test and the compiler
 * can take an escape for the character it stands for (it has happened: the first version of these tests held the
 * characters, and so tested the raw UTF-8 path and never the escapes).
 */
std::string unicodeEscapes(std::initializer_list<std::string_view> units) {
  std::string text = "\"";
  for (std::string_view const unit : units) {
    text += static_cast<char>(92);
    text += 'u';
    text += unit;
  }
  text += '"';
  return text;
}

/** The text of a failed parse, `line:column: message`, for the tests that look at where and what. */
std::string failure(std::string_view text, ParseLimits const &limits = ParseLimits::untrusted()) {
  auto const parsed = parseJson(text, limits);
  if (parsed.has_value()) {
    return "(parsed)";
  }
  return serialization::format(parsed.error(), {}, text);
}

JsonStyle compact() {
  JsonStyle style;
  style.pretty = false;
  return style;
}

std::string written(Value const &value, JsonStyle const &style = {}) {
  auto const text = writeJson(value, style);
  REQUIRE(text.has_value());
  return *text;
}

} // namespace

TEST_CASE("scalars_parse_to_the_kind_they_look_like") {
  CHECK(parseJson("null")->isNull());
  CHECK(parseJson("true")->asBool() == true);
  CHECK(parseJson("false")->asBool() == false);
  CHECK(parseJson("\"text\"")->asString()->size() == 4);
  CHECK(parseJson("  \t\r\n 42 \n")->asInt64() == 42);
  CHECK(parseJson("[]")->asArray()->empty());
  CHECK(parseJson("{}")->asObject()->empty());
}

TEST_CASE("an_integer_is_an_integer_and_a_number_with_a_fraction_or_exponent_is_a_real") {
  CHECK(parseJson("7")->kind() == Value::Kind::Int);
  CHECK(parseJson("-7")->kind() == Value::Kind::Int);
  CHECK(parseJson("7.0")->kind() == Value::Kind::Real);
  CHECK(parseJson("7e0")->kind() == Value::Kind::Real);
  CHECK(parseJson("7E+2")->asReal() == 700.0);
  CHECK(parseJson("-1.25e-2")->asReal() == -0.0125);
  CHECK(parseJson("0")->asInt64() == 0);
  CHECK(parseJson("0.5")->asReal() == 0.5);
}

TEST_CASE("integers_keep_every_bit_up_to_64_and_beyond_that_are_an_error_not_a_real") {
  CHECK(parseJson("9223372036854775807")->asInt64() == std::numeric_limits<std::int64_t>::max());
  CHECK(parseJson("-9223372036854775808")->asInt64() == std::numeric_limits<std::int64_t>::min());
  Value const above = *parseJson("9223372036854775808");
  CHECK(above.kind() == Value::Kind::UInt);
  CHECK(above.asUInt64() == 9223372036854775808ull);
  CHECK(parseJson("18446744073709551615")->asUInt64() == std::numeric_limits<std::uint64_t>::max());

  CHECK(failure("18446744073709551616").find("above 18446744073709551615") != std::string::npos);
  CHECK(failure("-9223372036854775809").find("below -9223372036854775808") != std::string::npos);
  CHECK(failure("123456789012345678901234567890").find("write it as a real") != std::string::npos);
  // ... and 1e20 is how to say that you mean a real.
  CHECK(parseJson("1e20")->asReal() == 1e20);
}

TEST_CASE("minus_zero_is_the_integer_zero_but_minus_zero_point_zero_is_a_real_with_its_sign") {
  Value const integer = *parseJson("-0");
  CHECK(integer.kind() == Value::Kind::Int);
  CHECK(integer.asInt64() == 0);

  Value const real = *parseJson("-0.0");
  REQUIRE(real.isReal());
  CHECK(std::bit_cast<std::uint64_t>(*real.asReal()) == 0x8000000000000000ull);
  CHECK(std::bit_cast<std::uint64_t>(*parseJson("-0e0")->asReal()) == 0x8000000000000000ull);
}

TEST_CASE("numbers_out_of_the_range_of_a_double_are_errors_never_infinity_or_a_silent_zero") {
  CHECK(failure("1e400").find("out of the range") != std::string::npos);
  CHECK(failure("-1e400").find("out of the range") != std::string::npos);
  CHECK(failure("1e-400").find("out of the range") != std::string::npos);
  // The edges that are in range: the largest double, and the smallest denormal.
  CHECK(parseJson("1.7976931348623157e308")->asReal() == std::numeric_limits<double>::max());
  CHECK(std::bit_cast<std::uint64_t>(*parseJson("5e-324")->asReal()) == 1);
  CHECK(std::bit_cast<std::uint64_t>(*parseJson("2.2250738585072014e-308")->asReal()) == 0x0010000000000000ull);
}

TEST_CASE("a_number_may_not_start_with_a_zero_and_a_minus_needs_a_digit_and_the_error_says_so") {
  CHECK(failure("01").find("leading zeros") != std::string::npos);
  CHECK(failure("-01").find("leading zeros") != std::string::npos);
  CHECK(failure("[00]").find("leading zeros") != std::string::npos);
  CHECK(failure("-").find("a digit") != std::string::npos);
  CHECK(failure("-x").find("a digit") != std::string::npos);
  CHECK(failure("[-]").find("a digit") != std::string::npos);
  CHECK(failure("[-,1]").find("a digit") != std::string::npos);
  // A zero on its own, or before a point or an exponent, is fine.
  CHECK(parseJson("0")->asInt64() == 0);
  CHECK(parseJson("-0.5")->asReal() == -0.5);
  CHECK(parseJson("0e5")->asReal() == 0.0);
  CHECK(parseJson("[0,0]")->asArray()->size() == 2);
}

TEST_CASE("number_syntax_is_json_s_and_nothing_looser") {
  for (std::string_view bad : {"+1", "01", "-01", ".5", "5.", "1e", "1e+", "-", "--1", "0x10", "1.e5", "1_000", "NaN",
                               "Infinity", "-Infinity", "nan", "inf", "1 2"}) {
    INFO("text: " << bad);
    CHECK_FALSE(parseJson(bad).has_value());
  }
}

TEST_CASE("unicode_escapes_decode_in_either_case_and_a_surrogate_pair_is_one_character") {
  auto decoded = [](std::initializer_list<std::string_view> units) {
    auto const parsed = parseJson(unicodeEscapes(units));
    REQUIRE(parsed.has_value());
    return *parsed->asString();
  };
  CHECK(decoded({"0041", "00e9", "20AC"}) == "A\xC3\xA9\xE2\x82\xAC");
  CHECK(decoded({"00FF", "00ff", "0AF9", "A0fb"}) == "\xC3\xBF\xC3\xBF\xE0\xAB\xB9\xEA\x83\xBB");
  CHECK(decoded({"D83D", "DE00"}) == "\xF0\x9F\x98\x80");
  CHECK(decoded({"D83D", "DE00", "0041"}) == "\xF0\x9F\x98\x80"
                                            "A");
  CHECK(decoded({"DBFF", "DFFF"}) == "\xF4\x8F\xBF\xBF"); // the last code point
  CHECK(decoded({"D800", "DC00"}) == "\xF0\x90\x80\x80"); // the first one beyond the basic plane
  CHECK(decoded({"d801", "dc37"}) == "\xF0\x90\x90\xB7");
  CHECK(decoded({"D800", "DFFF"}) == "\xF0\x90\x8F\xBF"); // the low surrogate at the top of its range
  CHECK(decoded({"D7FF"}) == "\xED\x9F\xBF");             // just below the surrogates
  CHECK(decoded({"E000"}) == "\xEE\x80\x80");             // just above them

  // Every hexadecimal digit, in both cases, at each of the four places.
  for (char const digit : std::string_view("0123456789abcdefABCDEF")) {
    std::uint32_t const value = digit <= '9' ? static_cast<std::uint32_t>(digit - '0')
                                             : static_cast<std::uint32_t>((digit | 0x20) - 'a') + 10;
    for (std::uint32_t place = 0; place < 4; ++place) {
      std::string unit(4, '0');
      unit[3 - place] = digit;
      char32_t const codePoint = value << (4 * place);
      if (codePoint == 0) {
        continue; // U+0000 is refused, which is tested apart
      }
      std::string expected;
      serialization::appendUtf8(expected, codePoint);
      INFO("digit " << digit << " at place " << place);
      CHECK(decoded({unit}) == expected);
    }
  }
}

TEST_CASE("a_high_surrogate_needs_a_low_one_right_after_it") {
  auto const message = [](std::initializer_list<std::string_view> units) { return failure(unicodeEscapes(units)); };
  CHECK(message({"D800", "E000"}).find("high surrogate") != std::string::npos); // one above the low range
  CHECK(message({"D800", "DBFF"}).find("high surrogate") != std::string::npos); // one below it
  CHECK(message({"DBFF", "0041"}).find("high surrogate") != std::string::npos);
  CHECK(message({"DC00"}).find("low surrogate") != std::string::npos);
  CHECK(message({"DFFF"}).find("low surrogate") != std::string::npos);
}

TEST_CASE("string_escapes_decode_and_a_surrogate_pair_is_one_character") {
  CHECK(*parseJson(R"("a\"b\\c\/d\b\f\n\r\t")")->asString() == "a\"b\\c/d\b\f\n\r\t");
  CHECK(*parseJson("\"caf\xC3\xA9 \xF0\x9F\x98\x80\"")->asString() == "caf\xC3\xA9 \xF0\x9F\x98\x80"); // raw UTF-8
  CHECK(parseJson("\"\"")->asString()->empty());
}

TEST_CASE("strings_the_format_forbids_are_refused_with_the_reason") {
  CHECK(failure(R"("\u0000")").find("\\u0000 is not allowed") != std::string::npos);
  CHECK(failure(R"("\uD800")").find("high surrogate") != std::string::npos);
  CHECK(failure(R"("\uD800A")").find("high surrogate") != std::string::npos);
  CHECK(failure(R"("\uDC00")").find("low surrogate") != std::string::npos);
  CHECK(failure(R"("\uD800\uD800")").find("high surrogate") != std::string::npos);
  CHECK(failure(R"("\x41")").find("unknown escape") != std::string::npos);
  CHECK(failure(R"("\u12G4")").find("four hexadecimal digits") != std::string::npos);
  CHECK(failure(R"("\u12)").find("four hexadecimal digits") != std::string::npos);
  CHECK(failure("\"a\nb\"").find("control character") != std::string::npos);
  CHECK(failure("\"a\tb\"").find("control character") != std::string::npos); // a raw tab too: escape it
  CHECK(failure("\"a\x1f""b\"").find("control character") != std::string::npos); // the last control character
  CHECK(*parseJson("\"a b\x7f\"")->asString() == "a b\x7f");                     // a space and DEL are plain text
  CHECK(failure("\"unclosed").find("not closed") != std::string::npos);
  CHECK(failure("\"back\\").find("not closed") != std::string::npos);
  CHECK(failure("\"bad \xC0\x80 utf8\"").find("not valid UTF-8") != std::string::npos);
  CHECK(failure("\"\xED\xA0\x80\"").find("not valid UTF-8") != std::string::npos);
  CHECK(failure("\"cut \xE2\x82\"").find("not valid UTF-8") != std::string::npos);
  CHECK(failure(std::string("\"nul \0 inside\"", 14)).find("control character") != std::string::npos);
}

TEST_CASE("the_place_of_an_invalid_byte_in_a_string_is_the_byte") {
  std::string const text = "{\"k\": \"ab\xFF\"}";
  auto const parsed = parseJson(text);
  REQUIRE_FALSE(parsed.has_value());
  CHECK(parsed.error().offset == text.find('\xFF'));
}

TEST_CASE("comments_trailing_commas_and_a_byte_order_mark_are_accepted") {
  std::string const text = "\xEF\xBB\xBF// header\n{\n  /* the size */ \"size\": 3, // inline\n  \"list\": [1, 2, 3,],\n}\n";
  auto const parsed = parseJson(text);
  REQUIRE(parsed.has_value());
  CHECK(parsed->find("size")->asInt64() == 3);
  CHECK(parsed->find("list")->asArray()->size() == 3);

  CHECK(parseJson("/**/1")->asInt64() == 1);
  CHECK(parseJson("1 // no newline at the end")->asInt64() == 1);
  CHECK(parseJson("[/*a*/1/*b*/,/*c*/2/*d*/]")->asArray()->size() == 2);
}

TEST_CASE("bad_comments_commas_and_trailing_text_are_errors") {
  CHECK(failure("/* never closed 1").find("comment is not closed") != std::string::npos);
  CHECK(failure("/*/ 1").find("comment is not closed") != std::string::npos); // "/*/" does not close itself
  CHECK(failure("1 /").find("unexpected '/'") != std::string::npos);
  CHECK(failure("[1,,2]").find("unexpected ','") != std::string::npos);
  CHECK(failure("[,]").find("unexpected ','") != std::string::npos);
  CHECK(failure("{,}").find("a key") != std::string::npos);
  CHECK(failure("{\"a\":1,,}").find("a key") != std::string::npos);
  CHECK(failure("1 2").find("after the end of the document") != std::string::npos);
  CHECK(failure("{} {}").find("after the end of the document") != std::string::npos);
  CHECK(failure("").find("empty") != std::string::npos);
  CHECK(failure("  // only a comment\n").find("empty") != std::string::npos);
  CHECK(failure("\xEF\xBB\xBF").find("empty") != std::string::npos);
  CHECK(failure("[1, 2").find("unexpected end of the text") != std::string::npos);
  CHECK(failure("{\"a\" 1}").find("':'") != std::string::npos);
  CHECK(failure("{1: 2}").find("a key") != std::string::npos);
  CHECK(failure("{'a': 1}").find("a key") != std::string::npos);
  CHECK(failure("tru").find("a value") != std::string::npos);
  CHECK(failure("truex").find("after 'true'") != std::string::npos);
  CHECK(failure("nulll").find("after 'null'") != std::string::npos);
  CHECK(failure("True").find("a value") != std::string::npos);
}

TEST_CASE("a_key_used_twice_is_refused_at_the_second_use_for_small_and_large_objects") {
  CHECK(failure("{\"a\": 1, \"b\": 2, \"a\": 3}") == "1:18: error: the key \"a\" is used twice in this object");
  // The same key twice at the front and the back of an object too big for the pairwise check.
  std::string big = "{\"first\": 0";
  for (int i = 0; i < 100; ++i) {
    big += ", \"k" + std::to_string(i) + "\": " + std::to_string(i);
  }
  CHECK(parseJson(big + "}").has_value());
  std::string const withRepeat = big + ", \"first\": 1}";
  auto const parsed = parseJson(withRepeat);
  REQUIRE_FALSE(parsed.has_value());
  CHECK(parsed.error().offset == withRepeat.rfind("\"first\""));
  // With two repeats, the one that comes first in the file is the one reported, whichever sorts first by name.
  std::string const twice = big + ", \"k5\": 1, \"first\": 2}";
  auto const second = parseJson(twice);
  REQUIRE_FALSE(second.has_value());
  CHECK(second.error().offset == twice.rfind("\"k5\""));
  std::string const otherWay = big + ", \"first\": 2, \"k5\": 1}";
  auto const third = parseJson(otherWay);
  REQUIRE_FALSE(third.has_value());
  CHECK(third.error().offset == otherWay.rfind("\"first\""));
  // A repeat that is the last pair in sorted order, which a check that stops one pair early would miss.
  std::string const lastInOrder = big + ", \"k99\": 1}";
  auto const last = parseJson(lastInOrder);
  REQUIRE_FALSE(last.has_value());
  CHECK(last.error().offset == lastInOrder.rfind("\"k99\""));
  // And a small object with two repeats: the first of the later keys.
  CHECK(failure("{\"a\": 1, \"b\": 2, \"b\": 3, \"a\": 4}") == "1:18: error: the key \"b\" is used twice in this object");
  // The same text in nested objects is not a repeat.
  CHECK(parseJson("{\"a\": {\"a\": {\"a\": 1}}}").has_value());
  CHECK(parseJson("[{\"a\": 1}, {\"a\": 2}]").has_value());
}

TEST_CASE("an_object_with_a_great_many_keys_is_checked_for_repeats_in_less_than_quadratic_time") {
  // 300,000 keys: compared pair by pair that is 4.5e10 comparisons, minutes; sorted it is a fraction of a second. The
  // test has no clock of its own: a quadratic check runs into the 120 s limit CTest gives every test.
  std::string text = "{";
  for (int i = 0; i < 300000; ++i) {
    text += (i == 0 ? "\"k" : ",\"k") + std::to_string(i) + "\":0";
  }
  auto const once = parseJson(text + "}");
  REQUIRE(once.has_value());
  CHECK(once->asObject()->size() == 300000);
  std::string const repeated = text + ",\"k7\":1}";
  auto const twice = parseJson(repeated);
  REQUIRE_FALSE(twice.has_value());
  CHECK(twice.error().offset == repeated.rfind("\"k7\""));
}

TEST_CASE("an_error_says_where_in_line_and_column_and_what") {
  CHECK(failure("{\"a\": }") == "1:7: error: unexpected '}', a value was expected");
  CHECK(failure("[1,\n 2,\n  @]") == "3:3: error: unexpected '@', a value was expected");
  CHECK(failure("{\n  \"a\": 1\n  \"b\": 2\n}") == "3:3: error: unexpected '\"', ',' or '}' was expected");
  CHECK(failure("[1, 2") == "1:6: error: unexpected end of the text, ',' or ']' was expected");
  CHECK(failure("\x01") == "1:1: error: unexpected byte 0x01, a value was expected");

  Issue issue;
  issue.path = "$.drops[2].count";
  issue.offset = 13;
  issue.message = "expected an integer, found a string";
  CHECK(serialization::format(issue, "drops.json", "line one\nline two is here") ==
        "drops.json:2:5: error: $.drops[2].count: expected an integer, found a string");
  issue.severity = serialization::Severity::Warning;
  issue.offset = Issue::noOffset;
  CHECK(serialization::format(issue) == "warning: $.drops[2].count: expected an integer, found a string");
}

TEST_CASE("line_and_column_count_bytes_from_one_and_clamp_to_the_text") {
  using serialization::lineColumn;
  CHECK(lineColumn("abc", 0).line == 1);
  CHECK(lineColumn("abc", 0).column == 1);
  CHECK(lineColumn("abc\ndef", 4).line == 2);
  CHECK(lineColumn("abc\ndef", 4).column == 1);
  CHECK(lineColumn("abc\ndef", 6).column == 3);
  CHECK(lineColumn("abc\n", 4).line == 2);
  CHECK(lineColumn("abc", 99).column == 4); // clamped to the end
  CHECK(lineColumn("", 5).line == 1);
}

TEST_CASE("a_path_names_a_key_plainly_when_it_can_and_in_brackets_when_it_cannot") {
  auto path = [](std::string_view key) {
    std::string made = "$";
    serialization::appendPathKey(made, key);
    return made;
  };
  CHECK(path("name") == "$.name");
  CHECK(path("under_score9") == "$.under_score9");
  CHECK(path("9lives") == "$[\"9lives\"]");
  CHECK(path("") == "$[\"\"]");
  CHECK(path("two words") == "$[\"two words\"]");
  CHECK(path("quo\"te\\") == "$[\"quo\\\"te\\\\\"]");
  CHECK(path("caf\xC3\xA9") == "$[\"caf\xC3\xA9\"]");     // valid UTF-8 is shown as it is
  CHECK(path("bad\xFF") == "$[\"bad?\"]");                 // a byte that is not text is not
  CHECK(path("tab\there") == "$[\"tab?here\"]");
  CHECK(path(std::string(40, 'k')) == "$." + std::string(40, 'k'));
  CHECK(path(std::string(41, 'k')) == "$[\"" + std::string(40, 'k') + "...\"]");
  std::string indexed = "$";
  serialization::appendPathIndex(indexed, 12);
  serialization::appendPathKey(indexed, "x");
  CHECK(indexed == "$[12].x");
}

TEST_CASE("every_value_remembers_the_offset_it_started_at") {
  std::string const text = "{\"a\": [10, \"s\"], \"b\": {\"c\": true}}";
  Value const root = *parseJson(text);
  CHECK(root.offset() == 0);
  CHECK(root.find("a")->offset() == text.find('['));
  CHECK((*root.find("a")->asArray())[0].offset() == text.find("10"));
  CHECK((*root.find("a")->asArray())[1].offset() == text.find("\"s\""));
  CHECK(root.find("b")->find("c")->offset() == text.find("true"));
}

TEST_CASE("nesting_is_limited_by_the_limits_and_never_by_the_stack") {
  auto nested = [](std::size_t depth) { return std::string(depth, '[') + std::string(depth, ']'); };
  CHECK(parseJson(nested(64)).has_value());
  CHECK(failure(nested(65)).find("nested more than 64 deep") != std::string::npos);
  CHECK(failure(std::string(100000, '[')).find("nested more than 64 deep") != std::string::npos);

  // Trusted data goes to 256 and no further, whatever the limit says: the parser is recursive.
  CHECK(parseJson(nested(256), ParseLimits::trusted()).has_value());
  CHECK_FALSE(parseJson(nested(257), ParseLimits::trusted()).has_value());
  ParseLimits unlimited = ParseLimits::trusted();
  unlimited.maxDepth = std::numeric_limits<std::size_t>::max();
  CHECK_FALSE(parseJson(std::string(1000000, '['), unlimited).has_value());
  CHECK_FALSE(parseJson(std::string(1000000, '{'), unlimited).has_value());
  // Balanced, so that only the depth can stop it: the hard cap holds against any limit.
  CHECK(parseJson(nested(256), unlimited).has_value());
  CHECK(failure(nested(257), unlimited).find("nested more than 256 deep") != std::string::npos);
  CHECK_FALSE(parseJson(nested(1000), unlimited).has_value());
  // Objects count too.
  std::string objects;
  for (int i = 0; i < 65; ++i) {
    objects += "{\"k\":";
  }
  CHECK(failure(objects + "1" + std::string(65, '}')).find("nested more than 64 deep") != std::string::npos);
}

TEST_CASE("the_node_string_and_input_limits_stop_a_document_that_asks_for_too_much") {
  ParseLimits limits;
  limits.maxNodes = 5;
  CHECK(parseJson("[1, 2, 3, 4]", limits).has_value()); // the array and four numbers
  CHECK(failure("[1, 2, 3, 4, 5]", limits).find("more than 5 values") != std::string::npos);
  CHECK(failure("{\"a\": [1, 2, 3, 4]}", limits).find("more than 5 values") != std::string::npos);

  limits = ParseLimits::untrusted();
  limits.maxStringBytes = 4;
  CHECK(parseJson("\"abcd\"", limits).has_value());
  CHECK(failure("\"abcde\"", limits).find("longer than 4 bytes") != std::string::npos);
  CHECK(failure(R"("abéé")", limits).find("longer than 4 bytes") != std::string::npos); // 2 + 2 + 2 bytes
  CHECK(failure("{\"abcde\": 1}", limits).find("longer than 4 bytes") != std::string::npos);
  // Two bytes from escapes and a plain run that is itself short enough: only the whole string is too long.
  CHECK(parseJson(R"("\n\nab")", limits).has_value());
  CHECK(failure(R"("\n\nabc")", limits).find("longer than 4 bytes") != std::string::npos);

  limits = ParseLimits::untrusted();
  limits.maxInputBytes = 10;
  CHECK(parseJson("[1,2,3,4,5]", limits).has_value() == false);
  CHECK(parseJson("[1,2,3,4]", limits).has_value());
  CHECK(failure("[1,2,3,4,5]", limits).find("more than the limit of 10") != std::string::npos);
  limits.maxInputBytes = 9; // "[1,2,3,4]" is exactly 9 bytes: at the limit is allowed
  CHECK(parseJson("[1,2,3,4]", limits).has_value());
  limits.maxInputBytes = 8;
  CHECK_FALSE(parseJson("[1,2,3,4]", limits).has_value());
}

TEST_CASE("compact_text_has_no_extra_characters_and_pretty_text_ends_with_a_newline") {
  Value object = Value::object();
  object.set("name", Value::string("grass"));
  object.set("sizes", Value::array());
  object.find("sizes")->append(Value::integer(1));
  object.find("sizes")->append(Value::real(2.5));
  object.set("empty", Value::object());
  object.set("none", Value());
  CHECK(written(object, compact()) == R"({"name":"grass","sizes":[1,2.5],"empty":{},"none":null})");
  CHECK(written(object) == "{\n  \"name\": \"grass\",\n  \"sizes\": [1, 2.5],\n  \"empty\": {},\n  \"none\": null\n}\n");
  CHECK(written(Value::integer(5), compact()) == "5");
  CHECK(written(Value::integer(5)) == "5\n");
  CHECK(written(Value::array(), compact()) == "[]");
}

TEST_CASE("an_array_of_scalars_stays_on_one_line_while_it_fits_and_an_array_of_containers_never_does") {
  Value numbers = Value::array();
  for (int i = 0; i < 40; ++i) {
    numbers.append(Value::integer(i * 1000));
  }
  Value root = Value::object();
  root.set("n", numbers);
  std::string const text = written(root);
  CHECK(text.find("\"n\": [\n    0,\n    1000,") != std::string::npos); // too long for one line: one per line

  Value few = Value::object();
  few.set("n", Value::array());
  few.find("n")->append(Value::integer(1));
  few.find("n")->append(Value::string("two"));
  few.find("n")->append(Value());
  CHECK(written(few) == "{\n  \"n\": [1, \"two\", null]\n}\n");

  Value nested = Value::array();
  nested.append(Value::array());
  nested.asArray()->back().append(Value::integer(1));
  CHECK(written(nested) == "[\n  [1]\n]\n");

  JsonStyle width;
  Value list = Value::array();
  list.append(Value::integer(1));
  list.append(Value::integer(2));
  list.append(Value::integer(3));
  width.inlineWidth = 9; // "[1, 2, 3]" is exactly 9 characters
  CHECK(written(list, width) == "[1, 2, 3]\n");
  width.inlineWidth = 8;
  CHECK(written(list, width) == "[\n  1,\n  2,\n  3\n]\n");
}

TEST_CASE("the_width_a_line_may_have_counts_the_indentation_it_starts_after") {
  Value list = Value::array();
  list.append(Value::integer(1));
  list.append(Value::integer(2));
  list.append(Value::integer(3));
  Value inner = Value::object();
  inner.set("b", list);
  Value root = Value::object();
  root.set("a", inner);

  // "[1, 2, 3]" is 9 characters and sits two levels down, so the line is 2 * indent + 9 wide.
  JsonStyle style;
  style.indent = 2;
  style.inlineWidth = 13;
  CHECK(written(root, style) == "{\n  \"a\": {\n    \"b\": [1, 2, 3]\n  }\n}\n");
  style.inlineWidth = 12;
  CHECK(written(root, style) == "{\n  \"a\": {\n    \"b\": [\n      1,\n      2,\n      3\n    ]\n  }\n}\n");

  style.indent = 4;
  style.inlineWidth = 17;
  CHECK(written(root, style) == "{\n    \"a\": {\n        \"b\": [1, 2, 3]\n    }\n}\n");
  style.inlineWidth = 16;
  CHECK(written(root, style) ==
        "{\n    \"a\": {\n        \"b\": [\n            1,\n            2,\n            3\n        ]\n    }\n}\n");
}

TEST_CASE("reals_are_written_in_the_shortest_form_that_reads_back_and_always_look_like_reals") {
  CHECK(written(Value::real(1.0), compact()) == "1.0");
  CHECK(written(Value::real(-3.0), compact()) == "-3.0");
  CHECK(written(Value::real(0.0), compact()) == "0.0");
  CHECK(written(Value::real(-0.0), compact()) == "-0.0");
  CHECK(written(Value::real(0.1), compact()) == "0.1");
  CHECK(written(Value::real(1e300), compact()).find('e') != std::string::npos);
  CHECK(written(Value::real(1e20), compact()) == "1e+20");
  CHECK(written(Value::real(0.5), compact()) == "0.5");
  CHECK(written(Value::real(123456789.0), compact()) == "123456789.0");
  CHECK(written(Value::real(5e-324), compact()) == "5e-324");
  // An integer-valued real and the integer are different texts, so they read back as what they were.
  CHECK(*parseJson(written(Value::real(7.0), compact())) == Value::real(7.0));
  CHECK(*parseJson(written(Value::integer(7), compact())) == Value::integer(7));
}

TEST_CASE("strings_are_written_with_only_the_necessary_escapes") {
  CHECK(written(Value::string("a\"b\\c"), compact()) == R"("a\"b\\c")");
  CHECK(written(Value::string("tab\there\nline\rend\b\f"), compact()) == R"("tab\there\nline\rend\b\f")");
  CHECK(written(Value::string("\x01\x1f"), compact()) == R"("\u0001\u001f")");
  CHECK(written(Value::string("/ é € 😀"), compact()) == "\"/ \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80\"");
  CHECK(written(Value::string("\x7f"), compact()) == "\"\x7f\""); // DEL is legal in a string
}

TEST_CASE("a_string_that_is_not_text_is_a_write_error_with_the_path_of_the_value") {
  Value root = Value::object();
  root.set("list", Value::array());
  root.find("list")->append(Value::integer(1));
  root.find("list")->append(Value::string("bad \xC3"));
  auto const result = writeJson(root);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().path == "$.list[1]");
  CHECK(result.error().message.find("not valid UTF-8") != std::string::npos);

  auto const withNul = writeJson(Value::string(std::string("a\0b", 3)));
  REQUIRE_FALSE(withNul.has_value());
  CHECK(withNul.error().message.find("NUL") != std::string::npos);

  Value keyed = Value::object();
  keyed.set("bad\xFF", Value::integer(1));
  auto const badKey = writeJson(keyed);
  REQUIRE_FALSE(badKey.has_value());
  CHECK(badKey.error().path.find("[\"bad?") == 1); // `$["bad..."]`: the byte is shown as a plain mark
}

TEST_CASE("random_documents_survive_writing_and_parsing_in_both_layouts") {
  math::Stream rng(2026, 1);
  for (int i = 0; i < 400; ++i) {
    Value const original = support::randomValue(rng);
    for (bool pretty : {true, false}) {
      JsonStyle style;
      style.pretty = pretty;
      auto const text = writeJson(original, style);
      REQUIRE(text.has_value());
      auto const back = parseJson(*text);
      INFO("document " << i << " pretty " << pretty << ": " << *text);
      REQUIRE(back.has_value());
      CHECK(*back == original);
      // And the text is stable: writing what was read gives the same text.
      CHECK(written(*back, style) == *text);
    }
  }
}

TEST_CASE("half_a_million_random_doubles_come_back_with_every_bit") {
  math::Stream rng(77, 2);
  Value list = Value::array();
  std::vector<double> sent;
  while (sent.size() < 500000) {
    double const candidate = std::bit_cast<double>(rng.next());
    if (!std::isfinite(candidate)) {
      continue;
    }
    sent.push_back(candidate);
    list.append(Value::real(candidate));
  }
  auto const text = writeJson(list, compact());
  REQUIRE(text.has_value());
  auto const back = parseJson(*text);
  REQUIRE(back.has_value());
  REQUIRE(back->asArray()->size() == sent.size());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < sent.size(); ++i) {
    auto const received = (*back->asArray())[i].asReal();
    if (!received || std::bit_cast<std::uint64_t>(*received) != std::bit_cast<std::uint64_t>(sent[i])) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
}

TEST_CASE("mutated_documents_never_crash_the_parser_and_what_it_accepts_it_can_write_back") {
  std::string const base =
      "\xEF\xBB\xBF// config\n{\n  \"name\": \"caf\\u00e9 \\ud83d\\ude00 \xC3\xA9\", /* c */ \"n\": -12,\n"
      "  \"x\": [1.5e3, 0.25, true, null, {\"deep\": [[], {}]}],\n  \"u\": 18446744073709551615,\n"
      "  \"s\": \"\\\"quoted\\\" \\\\ \\n\\t\",\n}\n";
  REQUIRE(parseJson(base).has_value());
  math::Stream rng(31337, 3);
  std::size_t accepted = 0;
  for (int i = 0; i < 6000; ++i) {
    std::string text = base;
    std::uint32_t const edits = 1 + rng.below(4u);
    for (std::uint32_t e = 0; e < edits && !text.empty(); ++e) {
      std::size_t const at = rng.below(static_cast<std::uint64_t>(text.size()));
      switch (rng.below(5u)) {
      case 0:
        text[at] = static_cast<char>(rng.below(256u));
        break;
      case 1:
        text.erase(at, 1);
        break;
      case 2:
        text.insert(at, 1, static_cast<char>(rng.below(256u)));
        break;
      case 3:
        text.insert(at, text.substr(rng.below(static_cast<std::uint64_t>(text.size())), rng.below(12u)));
        break;
      default:
        text.resize(at);
        break;
      }
    }
    auto const parsed = parseJson(text);
    if (!parsed) {
      CHECK(parsed.error().offset <= text.size());
      CHECK_FALSE(parsed.error().message.empty());
      continue;
    }
    ++accepted;
    auto const again = writeJson(*parsed);
    REQUIRE(again.has_value());
    auto const reread = parseJson(*again);
    REQUIRE(reread.has_value());
    CHECK(*reread == *parsed);
  }
  CHECK(accepted > 100); // the mutations are not so wild that nothing is ever accepted
  CHECK(accepted < 5900);
}

TEST_CASE("the_text_of_a_fixed_document_has_this_hash_on_every_machine") {
  // What this pins: the layout, the escapes and the shortest-form reals of the writer, byte for byte, on every
  // system, compiler and build type. The value was recorded from this code on Windows (Debug and Release agree) and
  // is what the Linux jobs must also get. Change it only when the text format itself is changed on purpose.
  math::Stream rng(2026, 9);
  Value root = Value::array();
  for (int i = 0; i < 300; ++i) {
    root.append(support::randomValue(rng));
  }
  std::string const text = written(root);
  math::Hasher64 hasher;
  hasher.update(text.data(), text.size());
  CHECK(text.size() > 5000);
  CHECK(hasher.digest() == 0x310607bb805b4957ull);
}
