#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Serialization/Utf8.hpp"
#include "Serialization/Value.hpp"

using serialization::Value;

TEST_CASE("a_value_knows_its_kind_and_gives_back_only_that_kind") {
  CHECK(Value().isNull());
  CHECK(Value::boolean(true).asBool() == true);
  CHECK(Value::integer(-5).asInt64() == -5);
  CHECK(Value::real(1.5).asReal() == 1.5);
  CHECK(*Value::string("hi").asString() == "hi");
  CHECK(Value::array().asArray() != nullptr);
  CHECK(Value::object().asObject() != nullptr);

  // Nothing converts silently: that is the typed side's rule to apply, not the Value's.
  CHECK_FALSE(Value::real(1.0).asInt64().has_value());
  CHECK_FALSE(Value::integer(1).asReal().has_value());
  CHECK_FALSE(Value::integer(1).asBool().has_value());
  CHECK_FALSE(Value::boolean(true).asInt64().has_value());
  CHECK(Value::string("x").asArray() == nullptr);
  CHECK(Value::integer(1).asString() == nullptr);
  CHECK(Value().asObject() == nullptr);
}

TEST_CASE("an_integer_keeps_all_its_64_bits_in_one_form") {
  Value const big = Value::unsignedInteger(std::numeric_limits<std::uint64_t>::max());
  CHECK(big.kind() == Value::Kind::UInt);
  CHECK(big.asUInt64() == std::numeric_limits<std::uint64_t>::max());
  CHECK_FALSE(big.asInt64().has_value());
  CHECK(big.isInteger());

  // Above int64's range it is UInt; anywhere it fits, it is Int, so one number has one form.
  CHECK(Value::unsignedInteger(5).kind() == Value::Kind::Int);
  CHECK(Value::unsignedInteger(5) == Value::integer(5));
  Value const edge = Value::unsignedInteger(std::uint64_t{std::numeric_limits<std::int64_t>::max()});
  CHECK(edge.kind() == Value::Kind::Int);
  Value const above = Value::unsignedInteger(std::uint64_t{std::numeric_limits<std::int64_t>::max()} + 1);
  CHECK(above.kind() == Value::Kind::UInt);

  Value const negative = Value::integer(-1);
  CHECK_FALSE(negative.asUInt64().has_value());
  CHECK(Value::integer(std::numeric_limits<std::int64_t>::min()).asInt64() == std::numeric_limits<std::int64_t>::min());
}

TEST_CASE("equality_is_identity_so_zeros_and_orders_differ_but_offsets_do_not_matter") {
  CHECK(Value::real(0.0) != Value::real(-0.0));
  CHECK(Value::real(1.0) == Value::real(1.0));
  CHECK(Value::integer(1) != Value::real(1.0));
  CHECK(Value::boolean(false) != Value());

  Value a = Value::object();
  a.set("x", Value::integer(1));
  a.set("y", Value::integer(2));
  Value b = Value::object();
  b.set("y", Value::integer(2));
  b.set("x", Value::integer(1));
  CHECK(a != b);

  Value c = a;
  c.setOffset(77);
  CHECK(a == c);
  CHECK(c.offset() == 77);
  CHECK(a.offset() == Value::noOffset);
}

TEST_CASE("two_objects_are_equal_only_when_both_the_keys_and_the_values_are") {
  auto make = [](char const *k0, std::int64_t v0, char const *k1, std::int64_t v1) {
    Value object = Value::object();
    object.set(k0, Value::integer(v0));
    object.set(k1, Value::integer(v1));
    return object;
  };
  Value const base = make("x", 1, "y", 2);
  CHECK(base == make("x", 1, "y", 2));
  CHECK(base != make("x", 1, "y", 3)); // the same keys, one value differs
  CHECK(base != make("x", 9, "y", 2));
  CHECK(base != make("x", 1, "z", 2)); // the same values, one key differs
  CHECK(base != make("w", 1, "y", 2));

  Value shorter = Value::object();
  shorter.set("x", Value::integer(1));
  CHECK(base != shorter);
  CHECK(shorter != base);

  // Arrays compare their elements, at any depth.
  Value left = Value::array();
  left.append(Value::object());
  left.asArray()->front().set("k", Value::real(1.0));
  Value right = left;
  CHECK(left == right);
  right.asArray()->front().set("k", Value::real(2.0));
  CHECK(left != right);
}

TEST_CASE("setting_a_key_replaces_it_in_place_and_new_keys_go_last") {
  Value object = Value::object();
  object.set("a", Value::integer(1));
  object.set("b", Value::integer(2));
  object.set("a", Value::integer(3));
  Value::Object const &members = *object.asObject();
  REQUIRE(members.size() == 2);
  CHECK(members.key(0) == "a");
  CHECK(members.value(0) == Value::integer(3));
  CHECK(members.key(1) == "b");
  CHECK(object.find("b") != nullptr);
  CHECK(object.find("missing") == nullptr);
  CHECK(Value::integer(1).find("a") == nullptr);
}

TEST_CASE("a_copy_is_deep_and_a_move_leaves_the_source_valid") {
  Value original = Value::array();
  original.append(Value::string("one"));
  Value inner = Value::object();
  inner.set("k", Value::array());
  original.append(inner);

  Value copy = original;
  copy.asArray()->push_back(Value::integer(9));
  (*copy.asArray())[0] = Value::string("changed");
  CHECK(original.asArray()->size() == 2);
  CHECK(*(*original.asArray())[0].asString() == "one");

  Value moved = std::move(copy);
  CHECK(moved.asArray()->size() == 3);

  // Values hold values: a long chain does not break the type (the destructor recurses, so the depth stays modest).
  Value chain = Value::array();
  for (int i = 0; i < 200; ++i) {
    Value outer = Value::array();
    outer.append(std::move(chain));
    chain = std::move(outer);
  }
  CHECK(chain.nodeCount() == 201);
}

TEST_CASE("a_node_count_includes_the_value_itself_and_everything_inside") {
  CHECK(Value().nodeCount() == 1);
  Value tree = Value::object();
  tree.set("list", Value::array());
  tree.find("list")->append(Value::integer(1));
  tree.find("list")->append(Value::integer(2));
  tree.set("n", Value::string("x"));
  CHECK(tree.nodeCount() == 1 + 1 + 2 + 1);

  // An element that is itself a container counts everything inside it (a leaf element cannot tell the difference).
  Value nested = Value::array();
  Value inner = Value::array();
  inner.append(Value::integer(1));
  inner.append(Value::integer(2));
  inner.append(Value::integer(3));
  nested.append(inner);
  nested.append(inner);
  CHECK(nested.nodeCount() == 1 + 2 * (1 + 3));
}

TEST_CASE("utf8_validation_follows_the_unicode_standard_exactly") {
  using serialization::firstInvalidUtf8;
  using serialization::isValidUtf8;
  constexpr auto npos = std::string_view::npos;

  CHECK(firstInvalidUtf8("") == npos);
  CHECK(firstInvalidUtf8("plain ascii") == npos);
  CHECK(isValidUtf8("caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80"));
  CHECK(isValidUtf8("\xEF\xBF\xBF"));         // U+FFFF
  CHECK(isValidUtf8("\xF4\x8F\xBF\xBF"));     // U+10FFFF, the last code point
  CHECK(isValidUtf8("\xED\x9F\xBF"));         // U+D7FF, just below the surrogates
  CHECK(isValidUtf8("\xEE\x80\x80"));         // U+E000, just above them

  CHECK(firstInvalidUtf8(std::string_view("a\x80", 2)) == 1);                // a continuation byte alone
  CHECK(firstInvalidUtf8("ab\xC0\x80") == 2);                                // overlong NUL
  CHECK(firstInvalidUtf8("\xC1\xBF") == 0);                                  // overlong
  CHECK(firstInvalidUtf8("\xE0\x80\x80") == 0);                              // overlong, 3 bytes
  CHECK(firstInvalidUtf8("\xE0\x9F\xBF") == 0);                              // overlong, just under U+0800
  CHECK(firstInvalidUtf8("\xF0\x80\x80\x80") == 0);                          // overlong, 4 bytes
  CHECK(firstInvalidUtf8("\xED\xA0\x80") == 0);                              // U+D800, a surrogate
  CHECK(firstInvalidUtf8("\xED\xBF\xBF") == 0);                              // U+DFFF
  CHECK(firstInvalidUtf8("\xF4\x90\x80\x80") == 0);                          // above U+10FFFF
  CHECK(firstInvalidUtf8("\xF5\x80\x80\x80") == 0);                          // lead byte too high
  CHECK(firstInvalidUtf8("\xFE") == 0);
  CHECK(firstInvalidUtf8("\xFF") == 0);
  CHECK(firstInvalidUtf8("xy\xE2\x82") == 2);                                // cut off in the middle
  CHECK(firstInvalidUtf8("\xE2\x82\x41") == 0);                              // a lead byte, then a non-continuation
  CHECK(firstInvalidUtf8("\xF0\x9F\x98") == 0);                              // 4-byte cut after 3
}

TEST_CASE("every_code_point_is_encoded_in_the_shortest_form_and_validates") {
  using serialization::appendUtf8;
  std::string text;
  appendUtf8(text, U'A');
  CHECK(text == "A");
  text.clear();
  appendUtf8(text, U'é');
  CHECK(text == "\xC3\xA9");
  text.clear();
  appendUtf8(text, U'€');
  CHECK(text == "\xE2\x82\xAC");
  text.clear();
  appendUtf8(text, U'\U0001F600');
  CHECK(text == "\xF0\x9F\x98\x80");

  // Every scalar value from one end to the other, in steps that cross every length boundary, decoded by a second
  // implementation (written out here from the definition) to see that the bits are the right ones.
  auto decode = [](std::string const &bytes) {
    auto const b = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])); };
    switch (bytes.size()) {
    case 1:
      return b(0);
    case 2:
      return ((b(0) & 0x1F) << 6) | (b(1) & 0x3F);
    case 3:
      return ((b(0) & 0x0F) << 12) | ((b(1) & 0x3F) << 6) | (b(2) & 0x3F);
    default:
      return ((b(0) & 0x07) << 18) | ((b(1) & 0x3F) << 12) | ((b(2) & 0x3F) << 6) | (b(3) & 0x3F);
    }
  };
  std::size_t checked = 0;
  for (char32_t cp = 1; cp <= 0x10FFFF; cp += (cp < 0x1000 ? 1 : 7)) {
    if (cp >= 0xD800 && cp <= 0xDFFF) {
      continue;
    }
    std::string encoded;
    appendUtf8(encoded, cp);
    CHECK(serialization::isValidUtf8(encoded));
    std::size_t const expectedLength = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    CHECK(encoded.size() == expectedLength);
    CHECK(decode(encoded) == cp);
    ++checked;
  }
  // The edges of every length, which the steps may jump over.
  for (char32_t cp : {char32_t{0x7F}, char32_t{0x80}, char32_t{0x7FF}, char32_t{0x800}, char32_t{0xD7FF},
                      char32_t{0xE000}, char32_t{0xFFFF}, char32_t{0x10000}, char32_t{0x10FFFF}}) {
    std::string encoded;
    appendUtf8(encoded, cp);
    CHECK(serialization::isValidUtf8(encoded));
    CHECK(decode(encoded) == cp);
  }
  CHECK(checked > 100000);
}
