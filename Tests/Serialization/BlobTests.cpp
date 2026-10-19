// Blobs (`std::vector<std::uint8_t>`), `Value::Bytes` and base64: the bulk-bytes kind, and how text shows it.
// Docs/adr/003-reflection-and-serialization.md.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Random.hpp"
#include "Serialization/Base64.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Value.hpp"
#include "Support/BinaryFixtures.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace binaryfixtures;

namespace {

std::string base64Of(std::string_view text) {
  Bytes bytes(text.begin(), text.end());
  return encodeBase64(bytes);
}

bool decodes(std::string_view text) { return decodeBase64(text).has_value(); }

std::string reasonOf(std::string_view text) {
  auto const decoded = decodeBase64(text);
  REQUIRE_FALSE(decoded.has_value());
  return decoded.error();
}

} // namespace

// ---- base64 ----------------------------------------------------------------------------------------------------------

TEST_CASE("base64_matches_the_vectors_of_rfc_4648") {
  CHECK(base64Of("") == "");
  CHECK(base64Of("f") == "Zg==");
  CHECK(base64Of("fo") == "Zm8=");
  CHECK(base64Of("foo") == "Zm9v");
  CHECK(base64Of("foob") == "Zm9vYg==");
  CHECK(base64Of("fooba") == "Zm9vYmE=");
  CHECK(base64Of("foobar") == "Zm9vYmFy");
  for (std::string_view text : {"", "f", "fo", "foo", "foob", "fooba", "foobar"}) {
    auto const decoded = decodeBase64(base64Of(text));
    REQUIRE(decoded.has_value());
    CHECK(std::string(decoded->begin(), decoded->end()) == text);
  }
}

TEST_CASE("base64_uses_the_standard_alphabet_for_every_value_of_six_bits") {
  // Bytes 0x00 0x10 0x83 ... walk the whole alphabet: 64 values in 48 bytes.
  Bytes all;
  for (unsigned i = 0; i < 64; i += 4) {
    unsigned const a = i, b = i + 1, c = i + 2, d = i + 3;
    all.push_back(static_cast<std::uint8_t>(a << 2 | b >> 4));
    all.push_back(static_cast<std::uint8_t>((b & 15) << 4 | c >> 2));
    all.push_back(static_cast<std::uint8_t>((c & 3) << 6 | d));
  }
  CHECK(encodeBase64(all) == "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
  Bytes const plus = {0xFB, 0xEF, 0xBE}; // 111110 111110 111110 111110: four '+' ... no: 62 is '+', 63 is '/'
  CHECK(encodeBase64(plus) == "++++");
  Bytes const slash = {0xFF, 0xFF, 0xFF};
  CHECK(encodeBase64(slash) == "////");
}

TEST_CASE("base64_random_bytes_of_every_length_round_trip") {
  math::Stream rng(9200, 1);
  for (std::size_t length = 0; length < 200; ++length) {
    Bytes bytes(length);
    for (std::uint8_t &byte : bytes) {
      byte = static_cast<std::uint8_t>(rng.next());
    }
    std::string const text = encodeBase64(bytes);
    CHECK(text.size() == (length + 2) / 3 * 4);
    auto const decoded = decodeBase64(text);
    REQUIRE(decoded.has_value());
    CHECK(*decoded == bytes);
  }
}

TEST_CASE("base64_has_one_spelling_and_anything_else_is_refused") {
  CHECK(decodes("Zm9v"));
  CHECK(decodes(""));
  CHECK(decodes("Zg=="));
  CHECK_FALSE(decodes("Zm9"));      // not a multiple of 4
  CHECK_FALSE(decodes("Zm9vY"));
  CHECK_FALSE(decodes("Zg="));      // padding short
  CHECK_FALSE(decodes("Zg"));       // padding missing
  CHECK_FALSE(decodes("Z==="));     // three pads: one character carries too few bits
  CHECK_FALSE(decodes("===="));
  CHECK_FALSE(decodes("Zg=A"));     // a character after padding
  CHECK_FALSE(decodes("Z=g="));     // padding inside
  CHECK_FALSE(decodes("=Zg="));
  CHECK_FALSE(decodes("Zh=="));     // the unused bits of the last character are not zero ('h' = 33, low 4 bits 0001)
  CHECK(decodes("Zg=="));           // 'g' = 32, low 4 bits 0000
  CHECK_FALSE(decodes("Zm9="));     // 'Y' would be needed: '9' has its low 2 bits set
  CHECK(decodes("Zm8="));
  CHECK_FALSE(decodes("Zm9v\n"));   // white space
  CHECK_FALSE(decodes("Zm 9v"));
  CHECK_FALSE(decodes("Zm9v\r\n"));
  CHECK_FALSE(decodes("Zg==Zm9v"));     // padding belongs to the last group only
  CHECK_FALSE(decodes("Zm8=Zm9v"));
  CHECK_FALSE(decodes("Zm9vZg==Zg=="));
  CHECK(decodes("Zm9vZg=="));
  CHECK_FALSE(decodes("Zm9-"));     // the URL alphabet is a different text
  CHECK_FALSE(decodes("Zm9_"));
  CHECK_FALSE(decodes(std::string("Zm9\xC3\xA9", 5)));
  CHECK_FALSE(decodes(std::string("Zm9\0", 4)));
}

TEST_CASE("base64_errors_say_where_the_first_bad_character_is") {
  CHECK(contains(reasonOf("Zm9"), "multiple of 4"));
  CHECK(contains(reasonOf("Zm9v!AAA"), "4")); // offset 4
  CHECK(contains(reasonOf("ZmAA=AAA"), "4"));
  CHECK(contains(reasonOf("Zh=="), "bits that no byte uses"));
}

// ---- The kind and the Value --------------------------------------------------------------------------------------------

TEST_CASE("value_bytes_is_a_kind_with_equality_by_content") {
  Value const a = Value::bytes({1, 2, 3});
  Value const b = Value::bytes({1, 2, 3});
  Value const c = Value::bytes({1, 2, 4});
  CHECK(a.kind() == Value::Kind::Bytes);
  CHECK(a.isBytes());
  CHECK_FALSE(a.isString());
  CHECK_FALSE(a.isArray());
  REQUIRE(a.asBytes() != nullptr);
  CHECK(*a.asBytes() == Bytes{1, 2, 3});
  CHECK(a == b);
  CHECK_FALSE(a == c);
  CHECK_FALSE(a == Value::string("AQID"));               // the same bytes as text are not the same value
  CHECK_FALSE(a == Value::array());
  CHECK(Value::bytes({}) == Value::bytes({}));
  CHECK_FALSE(Value::bytes({}) == Value::string(""));
  CHECK(Value::string("x").asBytes() == nullptr);
  CHECK(Value().asBytes() == nullptr);
  CHECK(a.nodeCount() == 1);
}

TEST_CASE("value_bytes_survives_a_move_and_a_copy_of_the_tree_around_it") {
  Value::Object object;
  object.set("blob", Value::bytes({9, 8, 7}));
  Value value = Value::object(std::move(object));
  Value moved = std::move(value);
  Value const *blob = moved.find("blob");
  REQUIRE(blob != nullptr);
  REQUIRE(blob->asBytes() != nullptr);
  CHECK(*blob->asBytes() == Bytes{9, 8, 7});
}

// ---- In text -------------------------------------------------------------------------------------------------------------

TEST_CASE("a_blob_is_base64_in_json_and_comes_back_as_the_same_bytes") {
  Chunk chunk;
  chunk.name = "c";
  chunk.voxels = {0, 1, 2, 254, 255};
  chunk.layers = {{}, {7}};
  auto const text = dumpJson(chunk, compactStyle());
  REQUIRE(text.has_value());
  CHECK(*text == R"({"$version":1,"name":"c","voxels":"AAEC/v8=","layers":["","Bw=="]})");
}

TEST_CASE("a_blob_read_from_json_is_checked_as_strictly_as_base64_is") {
  Chunk chunk;
  auto const good = loadJson(R"({"voxels": "AAEC/v8=", "layers": ["", "Bw=="]})", chunk);
  REQUIRE(good.has_value());
  CHECK(good->ok());
  CHECK(chunk.voxels == Bytes{0, 1, 2, 254, 255});
  REQUIRE(chunk.layers.size() == 2);
  CHECK(chunk.layers[0].empty());
  CHECK(chunk.layers[1] == Bytes{7});

  Chunk bad;
  bad.voxels = {1, 2, 3};
  auto const notBase64 = loadJson(R"({"voxels": "AAEC/v8"})", bad);
  REQUIRE(notBase64.has_value());
  CHECK_FALSE(notBase64->ok());
  REQUIRE_FALSE(notBase64->issues.empty());
  CHECK(notBase64->issues[0].path == "$.voxels");
  CHECK(contains(notBase64->issues[0].message, "a blob is base64 text"));
  CHECK(bad.voxels == Bytes{1, 2, 3}); // a field that could not be read keeps its value

  auto const array = loadJson(R"({"voxels": [1, 2, 3]})", bad);
  REQUIRE(array.has_value());
  CHECK_FALSE(array->ok());
  CHECK(array->issues[0].path == "$.voxels");

  auto const number = loadJson(R"({"voxels": 7})", bad);
  REQUIRE(number.has_value());
  CHECK_FALSE(number->ok());
}

TEST_CASE("a_blob_costs_the_read_budget_by_its_size") {
  Chunk chunk;
  Value::Object object;
  object.set("voxels", Value::bytes(Bytes(1000, 1)));
  Value const value = Value::object(std::move(object));
  ReadOptions options;
  options.maxBytes = 999;
  auto const refused = readObject(serialization::typeOf<Chunk>(), &chunk, value, options);
  CHECK_FALSE(refused.ok());
  options.maxBytes = 1000;
  Chunk again;
  auto const allowed = readObject(serialization::typeOf<Chunk>(), &again, value, options);
  CHECK(allowed.ok());
  CHECK(again.voxels.size() == 1000);
}

TEST_CASE("a_blob_written_to_a_value_is_bytes_and_a_string_only_when_it_reaches_text") {
  Chunk chunk;
  chunk.voxels = {1, 2, 3};
  auto const value = toValue(chunk);
  REQUIRE(value.has_value());
  Value const *voxels = value->find("voxels");
  REQUIRE(voxels != nullptr);
  CHECK(voxels->isBytes());
  CHECK(*voxels->asBytes() == Bytes{1, 2, 3});

  // Text and binary agree about what a document is, a blob included.
  Bytes const binary = write(chunk);
  CHECK(read(binary).value == *value);
  auto const parsed = parseJson(*dumpJson(chunk, compactStyle()));
  REQUIRE(parsed.has_value());
  CHECK_FALSE(parsed->find("voxels")->isBytes()); // the parser reads text, and the text is a string
  Chunk fromText;
  auto const report = readObject(serialization::typeOf<Chunk>(), &fromText, *parsed);
  CHECK(report.ok());
  CHECK(fromText.voxels == chunk.voxels);
}

// ---- The bits that no byte uses -------------------------------------------------------------------------------------------

TEST_CASE("base64_the_last_character_may_use_only_the_bits_a_byte_needs") {
  std::string_view const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (std::size_t value = 0; value < alphabet.size(); ++value) {
    std::string two = "Z";
    two += alphabet[value];
    two += "==";
    // One byte: the second character carries 2 bits of it and 4 that nothing uses.
    INFO("second character " << alphabet[value]);
    CHECK(decodes(two) == ((value & 15) == 0));

    std::string one = "Zm";
    one += alphabet[value];
    one += '=';
    // Two bytes: the third character carries 4 bits of the second and 2 that nothing uses.
    INFO("third character " << alphabet[value]);
    CHECK(decodes(one) == ((value & 3) == 0));
  }
}

TEST_CASE("base64_a_blob_read_from_text_costs_the_read_budget_by_its_size_too") {
  Value::Object object;
  object.set("voxels", Value::string(encodeBase64(Bytes(1000, 1))));
  Value const value = Value::object(std::move(object));
  Chunk chunk;
  ReadOptions options;
  options.maxBytes = 999;
  CHECK_FALSE(readObject(serialization::typeOf<Chunk>(), &chunk, value, options).ok());
  options.maxBytes = 1000;
  Chunk again;
  CHECK(readObject(serialization::typeOf<Chunk>(), &again, value, options).ok());
  CHECK(again.voxels.size() == 1000);
}
