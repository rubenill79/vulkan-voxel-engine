// The binary format is read strictly: one spelling for each value, hostile documents refused with a reason and a place,
// limits that hold at their edge, and a damaged document never read as a different one.
// Docs/adr/003-reflection-and-serialization.md.

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Random.hpp"
#include "Serialization/Binary.hpp"
#include "Support/BinaryFixtures.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;
using namespace binaryfixtures;

namespace {

/** The document must be refused, and the reason must say this. */
void refused(char const *what, Bytes const &document, std::string_view fragment,
             BinaryLimits const &limits = BinaryLimits::untrusted()) {
  INFO(what);
  auto const result = readBinary(document, limits);
  REQUIRE_FALSE(result.has_value());
  CHECK_MESSAGE(contains(result.error().message, fragment),
                "the message is \"" << result.error().message << "\", and it should say \"" << fragment << "\"");
}

Raw structDef(std::string_view name, std::uint64_t version, std::vector<FieldSpec> const &fields = {}) {
  Raw def;
  def.text(name).varint(version).varint(fields.size());
  for (FieldSpec const &field : fields) {
    def.text(field.name).add(field.type);
  }
  return def;
}

Raw enumDef(std::string_view name, std::vector<std::pair<std::string, std::int64_t>> const &values) {
  Raw def;
  def.text(name).varint(values.size());
  for (auto const &[valueName, number] : values) {
    def.text(valueName).zigzag(number);
  }
  return def;
}

/** A whole document from a list of enum definitions and a list of struct definitions, then the root type and the value. */
Bytes schemaDoc(std::vector<Raw> const &enums, std::vector<Raw> const &structs, Raw const &root, Raw const &value) {
  Raw body;
  body.varint(enums.size());
  for (Raw const &def : enums) {
    body.add(def);
  }
  body.varint(structs.size());
  for (Raw const &def : structs) {
    body.add(def);
  }
  body.add(root).add(value);
  return documentOf(body);
}

/** A schema that is wrong in some way, with a root and a value that would be fine. */
Bytes schemaOnly(std::vector<Raw> const &enums, std::vector<Raw> const &structs) {
  return schemaDoc(enums, structs, typeOfTag(tBool), Raw().u8(0));
}

Bytes mapOfStrings(std::initializer_list<std::string_view> keys) {
  Raw value;
  value.varint(keys.size());
  for (std::string_view key : keys) {
    value.text(key).zigzag(1);
  }
  return simple(typeOfTag(tMap, typeOfTag(tInt, 4)), value);
}

Raw nestedSequences(std::size_t levels) {
  Raw type = typeOfTag(tBool);
  for (std::size_t i = 0; i < levels; ++i) {
    type = typeOfTag(tSequence, type);
  }
  return type;
}

} // namespace

// ---- The header ----------------------------------------------------------------------------------------------------

TEST_CASE("binary_every_one_of_the_four_magic_bytes_is_checked") {
  Bytes const good = write(Stack{"ab", 7});
  for (std::size_t at = 0; at < 4; ++at) {
    Bytes damaged = good;
    damaged[at] = static_cast<std::uint8_t>(damaged[at] ^ 0x20); // 'E' to 'e': one bit, still a letter
    INFO("byte " << at << " of the magic");
    refused("one magic byte changed", damaged, "does not start with EBIN");
  }
}

TEST_CASE("binary_the_header_is_checked_before_anything_else") {
  Bytes const good = write(Stack{"ab", 7});
  refused("empty", Bytes{}, "too short");
  refused("one byte short of a header", Bytes(good.begin(), good.begin() + 15), "too short");
  Bytes wrongMagic = good;
  wrongMagic[3] = 'M';
  refused("wrong magic", wrongMagic, "does not start with EBIN");
  refused("a text document", Bytes{'{', '"', 'a', '"', ':', '1', '}', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '},
          "does not start with EBIN");

  Raw const body = noTypes().add(typeOfTag(tBool)).u8(1);
  refused("version 0", documentOf(body, 0), "format version 0 does not exist");
  refused("version 2", documentOf(body, 2), "newer than the 1 this build reads");
  refused("version 65535", documentOf(body, 65535), "newer than");
  refused("flags 1", documentOf(body, 1, 1), "flags (0x1)");
  refused("flags 0x8000", documentOf(body, 1, 0x8000), "flags (0x8000)");

  Bytes cut = good;
  cut.pop_back();
  refused("body one byte short", cut, "cut short");
  Bytes longer = good;
  longer.push_back(0);
  refused("a byte after the body", longer, "the header says the body is");
  Bytes lying = good;
  lying[8] = 0xFF;
  lying[15] = 0x7F; // a body of 2^63 bytes
  refused("a body that cannot exist", lying, "cut short");
  CHECK(errorOf(wrongMagic).offset == 0);
  CHECK(errorOf(documentOf(body, 0)).offset == 4);
  CHECK(errorOf(documentOf(body, 1, 1)).offset == 6);
  CHECK(errorOf(cut).offset == 8);
}

TEST_CASE("binary_bytes_after_the_value_are_an_error_even_when_the_header_counts_them") {
  Bytes good = write(Stack{"ab", 7});
  good.push_back(0);
  good = withLength(good);
  refused("one byte after", good, "1 bytes follow the value");
  CHECK(errorOf(good).offset == good.size() - 1);
}

// ---- The schema -----------------------------------------------------------------------------------------------------

TEST_CASE("binary_a_schema_that_is_not_in_order_or_not_valid_is_refused") {
  refused("structs out of order", schemaOnly({}, {structDef("test.B", 1), structDef("test.A", 1)}),
          "increasing name order");
  refused("a struct twice", schemaOnly({}, {structDef("test.A", 1), structDef("test.A", 1)}), "increasing name order");
  refused("enums out of order",
          schemaOnly({enumDef("test.B", {{"x", 0}}), enumDef("test.A", {{"x", 0}})}, {}), "increasing name order");
  refused("a name of an enum and of a struct", schemaOnly({enumDef("test.X", {{"a", 0}})}, {structDef("test.X", 1)}),
          "used by an enum and a struct");
  refused("a name starting with a digit", schemaOnly({}, {structDef("1bad", 1)}), "is not a valid type name");
  refused("an empty name", schemaOnly({}, {structDef("", 1)}), "is not a valid type name");
  refused("a name with a space", schemaOnly({}, {structDef("a b", 1)}), "is not a valid type name");
  refused("a name over 128 bytes", schemaOnly({}, {structDef(std::string(129, 'a'), 1)}), "is not a valid type name");
  refused("version 0", schemaOnly({}, {structDef("test.A", 0)}), "must be from 1 to 4294967295");
  refused("version 2^32", schemaOnly({}, {structDef("test.A", std::uint64_t{1} << 32)}),
          "must be from 1 to 4294967295");
  refused("a field twice", schemaOnly({}, {structDef("test.A", 1, {{"a", typeOfTag(tBool)}, {"a", typeOfTag(tBool)}})}),
          "used twice");
  refused("a field that starts with $", schemaOnly({}, {structDef("test.D", 1, {{"$x", typeOfTag(tBool)}})}), "test.D");
  refused("an empty field name", schemaOnly({}, {structDef("test.E", 1, {{"", typeOfTag(tBool)}})}), "test.E");
  refused("an enum value twice", schemaOnly({enumDef("test.E", {{"a", 0}, {"a", 1}})}, {}), "empty or used twice");
  refused("an enum value with no name", schemaOnly({enumDef("test.E", {{"", 0}})}, {}), "empty or used twice");
  refused("a number twice in an enum", schemaOnly({enumDef("test.E", {{"a", 3}, {"b", 3}})}, {}), "have the number 3");

  // A good schema of the same shape passes, so the refusals above are about what they say.
  CHECK(readBinary(schemaOnly({enumDef("test.E", {{"a", 3}, {"b", 4}})}, {structDef("test.A", 1)})).has_value());
}

TEST_CASE("binary_a_type_the_format_does_not_have_is_refused_where_it_is") {
  refused("tag 14", simple(typeOfTag(14), Raw()), "the type tag 14 is not one this build knows");
  refused("tag 255", simple(typeOfTag(255), Raw()), "the type tag 255");
  refused("an int of 3 bytes", simple(typeOfTag(tInt, 3), Raw().u8(0)), "a number of 3 bytes is not one this format has");
  refused("a uint of 0 bytes", simple(typeOfTag(tUInt, 0), Raw().u8(0)), "a number of 0 bytes");
  refused("a uint of 16 bytes", simple(typeOfTag(tUInt, 16), Raw().u8(0)), "a number of 16 bytes");
  refused("a float of 2 bytes", simple(typeOfTag(tFloat, 2), Raw().u8(0)), "a number of 2 bytes");
  refused("a float of 1 byte", simple(typeOfTag(tFloat, 1), Raw().u8(0)), "a number of 1 bytes");
  refused("a struct that is not there", simple(Raw().u8(tStruct).varint(0), Raw()),
          "the type refers to struct number 0, and the schema has 0");
  refused("an enum that is not there", simple(Raw().u8(tEnum).varint(3), Raw().u8(0)),
          "the type refers to enum number 3");
  refused("a fixed array that cannot exist", simple(Raw().u8(tFixedArray).varint(std::uint64_t{1} << 40).u8(tBool), Raw()),
          "too long");
  refused("a type cut short", simple(Raw().u8(tSequence), Raw()), "the document ends inside");
  refused("two counts and nothing else", documentOf(noTypes()), "the document ends inside");

  CHECK(readBinary(simple(typeOfTag(tFloat, 8), Raw().repeat(0, 8))).has_value());
  CHECK(readBinary(simple(typeOfTag(tInt, 1), Raw().u8(0))).has_value());
}

TEST_CASE("binary_a_schema_cannot_ask_for_more_than_the_limits_allow") {
  Raw fiveThousandEnums;
  fiveThousandEnums.varint(5000);
  refused("five thousand enums", documentOf(fiveThousandEnums), "are more than the limit of 4096 types");
  Raw manyStructs = Raw().varint(0).varint(5000);
  refused("five thousand structs", documentOf(manyStructs), "more than the limit of 4096 types");
  Raw manyFields = Raw().varint(0).varint(1).text("test.A").varint(1).varint(5000);
  refused("five thousand fields", documentOf(manyFields), "over the limit of 4096");
  Raw manyValues = Raw().varint(1).text("test.E").varint(5000);
  refused("five thousand enum values", documentOf(manyValues), "over the limit of 4096");
  refused("a name of 2 MiB", documentOf(Raw().varint(0).varint(1).varint(std::size_t{2} << 20)),
          "over the limit of");
}

// ---- The values -----------------------------------------------------------------------------------------------------

TEST_CASE("binary_a_value_has_one_spelling_and_every_other_is_refused_with_its_place") {
  struct Case {
    char const *what;
    Bytes document;
    std::string_view fragment;
  };
  Raw const u64 = typeOfTag(tUInt, 8);
  Raw const i8 = typeOfTag(tInt, 1);
  Raw const u8 = typeOfTag(tUInt, 1);
  std::vector<Case> const cases{
      {"a bool that is 2", simple(typeOfTag(tBool), Raw().u8(2)), "a bool is 0 or 1, and this is 2"},
      {"a bool that is 255", simple(typeOfTag(tBool), Raw().u8(255)), "a bool is 0 or 1"},
      {"a varint with a zero byte after it", simple(u64, Raw().list({0x80, 0x00})), "not in its shortest form"},
      {"a varint with 0x7f 0x00", simple(u64, Raw().list({0xFF, 0x00})), "not in its shortest form"},
      {"a varint of eleven bytes", simple(u64, Raw().repeat(0xFF, 10).u8(1)), "larger than 64 bits"},
      {"a varint with a tenth byte of 2", simple(u64, Raw().repeat(0xFF, 9).u8(2)), "larger than 64 bits"},
      {"a varint cut short", simple(u64, Raw().u8(0x80)), "the document ends inside a number"},
      {"a number with no byte at all", simple(u64, Raw()), "the document ends inside a number"},
      {"an int8 of 128", simple(i8, Raw().zigzag(128)), "does not fit in 8 bits"},
      {"an int8 of -129", simple(i8, Raw().zigzag(-129)), "does not fit in 8 bits"},
      {"a uint8 of 256", simple(u8, Raw().varint(256)), "does not fit in 8 unsigned bits"},
      {"a uint16 of 65536", simple(typeOfTag(tUInt, 2), Raw().varint(65536)), "does not fit in 16 unsigned bits"},
      {"an int32 of 2^31", simple(typeOfTag(tInt, 4), Raw().zigzag(std::int64_t{1} << 31)), "does not fit in 32 bits"},
      {"a float that is NaN", simple(typeOfTag(tFloat, 4), Raw().list({0x00, 0x00, 0xC0, 0x7F})), "NaN or infinite"},
      {"a float that is infinite", simple(typeOfTag(tFloat, 4), Raw().list({0x00, 0x00, 0x80, 0x7F})),
       "NaN or infinite"},
      {"a double that is NaN", simple(typeOfTag(tFloat, 8), Raw().repeat(0, 6).list({0xF8, 0x7F})), "NaN or infinite"},
      {"a float cut short", simple(typeOfTag(tFloat, 4), Raw().repeat(0, 3)), "ends inside a float"},
      {"a string that is not UTF-8", simple(typeOfTag(tString), Raw().varint(2).list({0xC3, 0x28})),
       "not valid UTF-8"},
      {"a string with an overlong form", simple(typeOfTag(tString), Raw().varint(2).list({0xC0, 0x80})),
       "not valid UTF-8"},
      {"a string with a surrogate", simple(typeOfTag(tString), Raw().varint(3).list({0xED, 0xA0, 0x80})),
       "not valid UTF-8"},
      {"a string with a NUL", simple(typeOfTag(tString), Raw().varint(3).list({'a', 0, 'b'})), "NUL"},
      {"a string cut short", simple(typeOfTag(tString), Raw().varint(5).list({'a', 'b'})),
       "the document ends inside a string"},
      {"an asset with a NUL", simple(typeOfTag(tAsset), Raw().varint(1).u8(0)), "NUL"},
      {"an optional with a flag of 2", simple(typeOfTag(tOptional, typeOfTag(tBool)), Raw().u8(2).u8(0)),
       "the flag of an optional is 0 or 1, and this is 2"},
      {"a map out of order", mapOfStrings({"b", "a"}), "increasing byte order, each once"},
      {"a map with a key twice", mapOfStrings({"a", "a"}), "increasing byte order, each once"},
      {"a map in locale order", mapOfStrings({"a", "B"}), "increasing byte order"},
      {"a blob longer than the document", simple(typeOfTag(tBlob), Raw().varint(10).list({1, 2, 3})),
       "a blob of 10 bytes, and 3 are left in the document"},
      {"a sequence that promises what is not there",
       simple(typeOfTag(tSequence, typeOfTag(tBool)), Raw().varint(std::uint64_t{1} << 40).u8(0)),
       "the document ends inside a value"},
      {"a value cut short", simple(typeOfTag(tBool), Raw()), "the document ends inside a value"},
  };
  for (Case const &c : cases) {
    refused(c.what, c.document, c.fragment);
  }

  // Their good forms, so that each refusal above is about the one byte that was changed.
  CHECK(readBinary(simple(typeOfTag(tBool), Raw().u8(1))).has_value());
  CHECK(readBinary(simple(u64, Raw().list({0x80, 0x01}))).has_value());
  CHECK(readBinary(simple(u64, Raw().repeat(0xFF, 9).u8(1))).has_value());
  CHECK(readBinary(simple(i8, Raw().zigzag(127))).has_value());
  CHECK(readBinary(simple(i8, Raw().zigzag(-128))).has_value());
  CHECK(readBinary(simple(u8, Raw().varint(255))).has_value());
  CHECK(readBinary(mapOfStrings({"B", "a"})).has_value());
  CHECK(readBinary(simple(typeOfTag(tString), Raw().varint(2).list({0xC3, 0xA9}))).has_value());
  CHECK(readBinary(simple(typeOfTag(tFloat, 4), Raw().list({0x00, 0x00, 0x00, 0x80}))).has_value());
}

TEST_CASE("binary_an_enum_number_the_schema_does_not_list_is_refused") {
  Bytes const wrong =
      schemaDoc({enumDef("test.E", {{"a", 1}, {"b", -3}})}, {}, Raw().u8(tEnum).varint(0), Raw().zigzag(2));
  refused("2 is not listed", wrong, "the number 2 is not a value of the enum test.E");
  CHECK(readBinary(schemaDoc({enumDef("test.E", {{"a", 1}, {"b", -3}})}, {}, Raw().u8(tEnum).varint(0), Raw().zigzag(-3)))
            .has_value());
  Bytes const none = schemaDoc({enumDef("test.E", {})}, {}, Raw().u8(tEnum).varint(0), Raw().zigzag(0));
  refused("an enum with no values", none, "is not a value of the enum");
}

TEST_CASE("binary_a_problem_in_a_value_says_the_path_and_the_byte") {
  // A struct with a sequence of uint8: the fourth element is 300.
  Bytes const document =
      oneStruct("test.L", 1, {{"list", typeOfTag(tSequence, typeOfTag(tUInt, 1))}},
                Raw().varint(3).u8(1).u8(2).varint(300));
  Issue const issue = errorOf(document);
  CHECK(issue.path == "$.list[2]");
  CHECK(issue.offset == document.size() - 2);
  CHECK(contains(issue.message, "does not fit in 8 unsigned bits"));
  CHECK(formatBinary(issue, "a.bin") ==
        "a.bin: byte " + std::to_string(document.size() - 2) + ": error: $.list[2]: " + issue.message);

  Bytes const bare = simple(typeOfTag(tBool), Raw().u8(2));
  Issue const root = errorOf(bare);
  CHECK((root.path.empty() || root.path == "$"));
  CHECK(root.offset == binaryHeaderBytes + 3);

  Bytes const inMap = simple(typeOfTag(tMap, typeOfTag(tBool)), Raw().varint(1).text("key").u8(7));
  CHECK(errorOf(inMap).path == "$.key");
}

TEST_CASE("binary_a_count_never_allocates_what_it_promises") {
  // A sequence of 2^40 bools in a document of a few bytes: the reader reads one element at a time and stops at the end.
  auto const begin = std::chrono::steady_clock::now();
  refused("2^40 bools", simple(typeOfTag(tSequence, typeOfTag(tBool)), Raw().varint(std::uint64_t{1} << 40).u8(0)),
          "ends inside a value");
  refused("2^62 strings", simple(typeOfTag(tSequence, typeOfTag(tString)), Raw().varint(std::uint64_t{1} << 62)),
          "ends inside a number"); // the first string's length is where the document ends
  refused("2^40 map entries", simple(typeOfTag(tMap, typeOfTag(tBool)), Raw().varint(std::uint64_t{1} << 40)),
          "ends inside");
  // A blob of 2^40 bytes is refused before a byte is set aside.
  refused("a blob of 2^40", simple(typeOfTag(tBlob), Raw().varint(std::uint64_t{1} << 40)), "are left in the document");
  auto const took = std::chrono::steady_clock::now() - begin;
  CHECK(took < std::chrono::seconds(10)); // a generous bound: these are microseconds; a loop of 2^40 would be hours
}

TEST_CASE("binary_elements_that_take_no_bytes_are_stopped_by_the_count_of_values") {
  // A sequence of 2^40 empty structs takes no bytes per element, so the input cannot end it: the value budget does.
  Raw const root = Raw().u8(tSequence).u8(tStruct).varint(0);
  Raw const value = Raw().varint(std::uint64_t{1} << 40);
  Bytes const document = schemaDoc({}, {structDef("test.Empty", 1)}, root, value);
  refused("2^40 empty structs", document, "the document holds more than 1000000 values");

  // A struct is two values in the tree it makes: itself and its "$version" member. So a sequence of nine is 19.
  BinaryLimits small = BinaryLimits::untrusted();
  small.maxValues = 19;
  Bytes nine = schemaDoc({}, {structDef("test.Empty", 1)}, root, Raw().varint(9));
  CHECK(readBinary(nine, small).has_value());
  Bytes const ten = schemaDoc({}, {structDef("test.Empty", 1)}, root, Raw().varint(10));
  refused("21 values with a limit of 19", ten, "the document holds more than 19 values", small);
  small.maxValues = 18;
  refused("19 values with a limit of 18", nine, "the document holds more than 18 values", small);
}

// ---- Limits at their edge ------------------------------------------------------------------------------------------

TEST_CASE("binary_each_limit_holds_exactly_at_its_number") {
  Bytes const everything = write(Everything{});

  BinaryLimits limits = BinaryLimits::untrusted();
  limits.maxInputBytes = everything.size();
  CHECK(readBinary(everything, limits).has_value());
  limits.maxInputBytes = everything.size() - 1;
  refused("one byte over the input limit", everything, "over the limit of", limits);

  // Everything has three enums (Mode, Signed, Huge) and two structs (Everything, Stack): five types.
  limits = BinaryLimits::untrusted();
  limits.maxTypes = 5;
  CHECK(readBinary(everything, limits).has_value());
  limits.maxTypes = 4;
  refused("five types with a limit of four", everything, "more than the limit of 4 types", limits);

  // Its widest struct has 23 fields.
  limits = BinaryLimits::untrusted();
  limits.maxMembers = 23;
  CHECK(readBinary(everything, limits).has_value());
  limits.maxMembers = 22;
  refused("23 fields with a limit of 22", everything, "over the limit of 22", limits);

  std::vector<std::int32_t> const ten(10, 3);
  Bytes const sequence = write(ten);
  limits = BinaryLimits::untrusted();
  limits.maxValues = 11; // the sequence and its ten elements
  CHECK(readBinary(sequence, limits).has_value());
  limits.maxValues = 10;
  refused("11 values with a limit of 10", sequence, "more than 10 values", limits);

  Bytes const text = write(std::string("abcde"));
  limits = BinaryLimits::untrusted();
  limits.maxStringBytes = 5;
  CHECK(readBinary(text, limits).has_value());
  limits.maxStringBytes = 4;
  refused("5 bytes of text with a limit of 4", text, "over the limit of 4", limits);
}

TEST_CASE("binary_the_depth_limit_means_the_same_to_the_writer_and_the_reader") {
  // For a chain of nodes, the least depth the writer takes it at must be the least depth the reader takes its bytes at.
  // (A node is a struct, and its children are a sequence: two levels each, and the deepest node's own fields one more.)
  for (int count : {1, 2, 3, 5, 10, 31}) {
    Node const tree = deepTree(count);
    std::size_t writerNeeds = 0;
    for (std::size_t depth = 1; depth < 500 && writerNeeds == 0; ++depth) {
      BinaryWriteOptions writing;
      writing.maxDepth = depth;
      if (toBinary(tree, writing).has_value()) {
        writerNeeds = depth;
      }
    }
    BinaryWriteOptions wide;
    wide.maxDepth = 1000;
    Bytes const bytes = *toBinary(tree, wide);
    std::size_t readerNeeds = 0;
    for (std::size_t depth = 1; depth <= 256 && readerNeeds == 0; ++depth) {
      BinaryLimits reading = BinaryLimits::untrusted();
      reading.maxDepth = depth;
      if (readBinary(bytes, reading).has_value()) {
        readerNeeds = depth;
      }
    }
    INFO("a chain of " << count << " nodes");
    REQUIRE(writerNeeds > 0);
    REQUIRE(readerNeeds > 0);
    CHECK(writerNeeds == readerNeeds);
    CHECK(writerNeeds == static_cast<std::size_t>(2 * count));
  }

  BinaryWriteOptions three;
  three.maxDepth = 3;
  auto const refusal = toBinary(deepTree(2), three);
  REQUIRE_FALSE(refusal.has_value());
  CHECK(contains(refusal.error().message, "nested more than 3 levels deep"));
  BinaryLimits reading = BinaryLimits::untrusted();
  reading.maxDepth = 3;
  refused("a chain of 2 nodes with a limit of 3", *toBinary(deepTree(2)), "nested more than 3 levels deep", reading);
}

TEST_CASE("binary_no_limit_raises_the_depth_past_what_the_recursion_can_hold") {
  // A tree far deeper than 256 values, written with a writer that allows it.
  BinaryWriteOptions writing;
  writing.maxDepth = 100000;
  Bytes const bytes = *toBinary(deepTree(400), writing);
  BinaryLimits reading = BinaryLimits::untrusted();
  reading.maxDepth = 100000;
  refused("untrusted with a huge limit", bytes, "nested more than 256 levels deep", reading);
  CHECK(BinaryLimits::trusted().maxDepth == 256);
  refused("trusted", bytes, "nested more than 256 levels deep", BinaryLimits::trusted());

  // Types nest too: a type of 300 sequences inside one another.
  Bytes const typeBomb = simple(nestedSequences(300), Raw());
  refused("a type 300 deep", typeBomb, "a type nested more than 64 levels deep");
  reading.maxDepth = 100000;
  refused("a type 300 deep, huge limit", typeBomb, "a type nested more than 256 levels deep", reading);
}

TEST_CASE("binary_trusted_limits_take_what_untrusted_refuses") {
  // 70 KB of text in one string: over nothing for a trusted file, and a 2 MiB name is still the same story.
  std::string const big(2 << 20, 'x');
  Bytes const bytes = write(big);
  refused("untrusted: a string of 2 MiB", bytes, "over the limit of");
  auto const trusted = readBinary(bytes, BinaryLimits::trusted());
  REQUIRE(trusted.has_value());
  CHECK(*trusted->value.asString() == big);
}

// ---- Cut and damaged documents ---------------------------------------------------------------------------------------

TEST_CASE("binary_a_cut_document_is_always_an_error") {
  math::Stream rng(9100, 1);
  for (int i = 0; i < 6; ++i) {
    Bytes const document = write(randomEverything(rng));
    for (std::size_t length = 0; length < document.size(); ++length) {
      Bytes const cut(document.begin(), document.begin() + static_cast<std::ptrdiff_t>(length));
      // With the header as it was, the length no longer matches...
      CHECK_FALSE(readBinary(cut).has_value());
      // ...and with the header made to agree, the parse itself runs out of bytes, since it reads the same bytes in the
      // same order and needs all of them.
      if (length >= binaryHeaderBytes) {
        CHECK_FALSE(readBinary(withLength(cut)).has_value());
      }
    }
  }
}

TEST_CASE("binary_a_damaged_document_is_refused_or_is_a_document_that_writes_back_the_same_bytes") {
  // Where the value starts: the two documents differ first in the flag, the first field.
  Everything off;
  Everything on;
  on.flag = true;
  Bytes const withOff = write(off);
  Bytes const withOn = write(on);
  std::size_t valueStart = binaryHeaderBytes;
  while (valueStart < withOff.size() && withOff[valueStart] == withOn[valueStart]) {
    ++valueStart;
  }
  REQUIRE(valueStart < withOff.size());

  math::Stream rng(9101, 1);
  std::size_t refusedCount = 0;
  std::size_t acceptedCount = 0;
  for (int i = 0; i < 60; ++i) {
    Bytes const original = write(randomEverything(rng));
    for (int attempt = 0; attempt < 60; ++attempt) {
      Bytes damaged = original;
      std::size_t const at = valueStart + static_cast<std::size_t>(rng.below(damaged.size() - valueStart));
      switch (rng.below(3u)) {
      case 0:
        damaged[at] = static_cast<std::uint8_t>(damaged[at] ^ (1u << rng.below(8u)));
        break;
      case 1:
        damaged[at] = static_cast<std::uint8_t>(rng.next());
        break;
      default:
        damaged[at] = 0xFF;
        break;
      }
      Everything loaded;
      auto const result = loadBinary(damaged, loaded);
      if (!result || !result->ok() || !result->issues.empty()) {
        ++refusedCount;
        continue;
      }
      ++acceptedCount;
      // Read as a document, it must be the one document that writes back as these bytes.
      CHECK(write(loaded) == damaged);
    }
  }
  // The test must be able to tell something: both outcomes happen.
  CHECK(refusedCount > 100);
  CHECK(acceptedCount > 100);
}

TEST_CASE("binary_a_damaged_schema_never_crashes_the_reader") {
  math::Stream rng(9102, 1);
  Bytes const original = write(Everything{});
  std::size_t refusedCount = 0;
  for (int attempt = 0; attempt < 4000; ++attempt) {
    Bytes damaged = original;
    std::size_t const flips = 1 + rng.below(3u);
    for (std::size_t i = 0; i < flips; ++i) {
      std::size_t const at = static_cast<std::size_t>(rng.below(damaged.size()));
      damaged[at] = static_cast<std::uint8_t>(rng.next());
    }
    if (rng.below(2u) == 0 && damaged.size() > binaryHeaderBytes) {
      damaged = withLength(std::move(damaged)); // let it past the length check some of the time
    }
    Everything loaded;
    auto const result = loadBinary(damaged, loaded);
    if (!result || !result->ok()) {
      ++refusedCount;
    }
  }
  CHECK(refusedCount > 1000);
}

TEST_CASE("binary_random_bytes_behind_a_good_header_are_refused_without_trouble") {
  math::Stream rng(9103, 1);
  for (int attempt = 0; attempt < 2000; ++attempt) {
    Raw body;
    std::size_t const size = rng.below(200u);
    for (std::size_t i = 0; i < size; ++i) {
      body.u8(static_cast<unsigned>(rng.below(256u)));
    }
    Bytes const document = documentOf(body);
    (void)readBinary(document); // no crash, no hang; most are refused
  }
}

// ---- What the writer refuses --------------------------------------------------------------------------------------------

TEST_CASE("binary_the_writer_refuses_what_its_own_reader_would") {
  Everything nan;
  nan.f32 = std::numeric_limits<float>::quiet_NaN();
  auto const notANumber = toBinary(nan);
  REQUIRE_FALSE(notANumber.has_value());
  CHECK(contains(notANumber.error().message, "NaN or infinite"));
  CHECK(notANumber.error().path == "$.f32");

  Everything infinite;
  infinite.f64 = std::numeric_limits<double>::infinity();
  auto const tooBig = toBinary(infinite);
  REQUIRE_FALSE(tooBig.has_value());
  CHECK(tooBig.error().path == "$.f64");

  Everything nameless;
  nameless.mode = static_cast<Mode>(5);
  auto const noName = toBinary(nameless);
  REQUIRE_FALSE(noName.has_value());
  CHECK(contains(noName.error().message, "has no name"));
  CHECK(noName.error().path == "$.mode");

  Everything nul;
  nul.text = std::string("a\0b", 3);
  auto const withNul = toBinary(nul);
  REQUIRE_FALSE(withNul.has_value());
  CHECK(contains(withNul.error().message, "NUL"));
  CHECK(withNul.error().path == "$.text");

  Everything garbled;
  garbled.text = "\xC3\x28";
  auto const notUtf8 = toBinary(garbled);
  REQUIRE_FALSE(notUtf8.has_value());
  CHECK(contains(notUtf8.error().message, "UTF-8"));

  Everything badKey;
  badKey.counts["ok"] = 1;
  badKey.counts[std::string("a\0b", 3)] = 2;
  CHECK_FALSE(toBinary(badKey).has_value());

  // A map that does not iterate in the format's order cannot be written as it is.
  Backwards backwards;
  backwards.entries = {{"a", 1}, {"b", 2}};
  auto const unordered = toBinary(backwards);
  REQUIRE_FALSE(unordered.has_value());
  CHECK(contains(unordered.error().message, "increasing byte order"));
  Backwards one;
  one.entries = {{"a", 1}};
  CHECK(toBinary(one).has_value()); // one entry has no order to get wrong
  CHECK(toBinary(Backwards{}).has_value());

  // Two types with one name.
  auto const clash = toBinary(Clashing{});
  REQUIRE_FALSE(clash.has_value());
  CHECK(contains(clash.error().message, "used by two different types"));

  // Schemas the reader would refuse.
  std::int32_t value = 0;
  auto const dollar = writeBinary(handMade<dollarStruct>(), &value);
  REQUIRE_FALSE(dollar.has_value());
  CHECK(contains(dollar.error().message, "test.Dollar"));
  CHECK_FALSE(writeBinary(handMade<emptyNameStruct>(), &value).has_value());
  auto const twice = writeBinary(handMade<twiceStruct>(), &value);
  REQUIRE_FALSE(twice.has_value());
  CHECK(contains(twice.error().message, "used twice"));
  auto const zero = writeBinary(handMade<versionZeroStruct>(), &value);
  REQUIRE_FALSE(zero.has_value());
  CHECK(contains(zero.error().message, "starts at 1"));
  auto const badName = writeBinary(handMade<badNameStruct>(), &value);
  REQUIRE_FALSE(badName.has_value());
  CHECK(contains(badName.error().message, "not a valid type name"));
}

TEST_CASE("binary_a_failed_write_leaves_nothing_and_the_next_write_works") {
  Everything nan;
  nan.f32 = std::numeric_limits<float>::quiet_NaN();
  CHECK_FALSE(toBinary(nan).has_value());
  Everything fine;
  Bytes const first = write(fine);
  CHECK_FALSE(toBinary(nan).has_value());
  CHECK(write(fine) == first);
}

// ---- The edges of each rule ------------------------------------------------------------------------------------------------

TEST_CASE("binary_a_header_with_nothing_behind_it_is_read_as_far_as_it_goes") {
  Bytes const headerOnly = documentOf(Raw());
  REQUIRE(headerOnly.size() == binaryHeaderBytes);
  refused("a header and no body", headerOnly, "the document ends inside a number"); // not "too short"
  CHECK(errorOf(headerOnly).offset == binaryHeaderBytes);
}

TEST_CASE("binary_the_count_of_types_is_checked_against_the_limit_at_its_own_edge") {
  // Two enums and no structs.
  Bytes const twoEnums = schemaDoc({enumDef("test.A", {{"x", 0}}), enumDef("test.B", {{"x", 0}})}, {}, typeOfTag(tBool),
                                   Raw().u8(0));
  BinaryLimits limits = BinaryLimits::untrusted();
  limits.maxTypes = 2;
  CHECK(readBinary(twoEnums, limits).has_value());
  limits.maxTypes = 1;
  refused("two enums with a limit of one", twoEnums, "2 enums are more than the limit of 1", limits);

  // One enum and one struct.
  Bytes const mixed = schemaDoc({enumDef("test.A", {{"x", 0}})}, {structDef("test.S", 1)}, typeOfTag(tBool), Raw().u8(0));
  limits.maxTypes = 2;
  CHECK(readBinary(mixed, limits).has_value());
  limits.maxTypes = 1;
  refused("an enum and a struct with a limit of one", mixed, "1 structs and 1 enums are more than the limit of 1", limits);
}

TEST_CASE("binary_the_count_of_members_is_checked_against_the_limit_at_its_own_edge") {
  Bytes const mode = write(Mode::Off); // three values
  BinaryLimits limits = BinaryLimits::untrusted();
  limits.maxMembers = 3;
  CHECK(readBinary(mode, limits).has_value());
  limits.maxMembers = 2;
  refused("three values with a limit of two", mode, "the enum test.Mode has 3 values, over the limit of 2", limits);

  Bytes const stack = write(Stack{});
  limits.maxMembers = 2;
  CHECK(readBinary(stack, limits).has_value());
  limits.maxMembers = 1;
  refused("two fields with a limit of one", stack, "the struct test.Stack has 2 fields, over the limit of 1", limits);
}

TEST_CASE("binary_the_largest_version_there_is_can_be_written_and_read_and_one_more_cannot") {
  std::int32_t value = 5;
  auto const bytes = writeBinary(handMade<largestVersionStruct>(), &value);
  REQUIRE(bytes.has_value());
  BinaryDocument const document = read(*bytes);
  CHECK(*document.value.find("$version")->asUInt64() == 4294967295ull);
  CHECK(document.rootType == "test.LargestVersion");
  refused("version 2^32", schemaOnly({}, {structDef("test.A", std::uint64_t{1} << 32)}), "must be from 1 to 4294967295");
}

TEST_CASE("binary_a_fixed_array_may_have_as_many_elements_as_fit_in_32_bits_and_no_more") {
  // The type is accepted, and then the document is found to hold no elements for it.
  Bytes const largest = simple(Raw().u8(tFixedArray).varint(4294967295ull).u8(tBool), Raw());
  refused("2^32 - 1 elements", largest, "the document ends inside a value");
  Bytes const tooMany = simple(Raw().u8(tFixedArray).varint(4294967296ull).u8(tBool), Raw());
  refused("2^32 elements", tooMany, "a fixed array of 4294967296 elements is too long");
}

TEST_CASE("binary_a_type_may_nest_as_deep_as_the_limit_says_and_no_deeper") {
  // A sequence of nothing at all, so that no value nests: only the type does. k sequences around a bool are k + 1 levels.
  BinaryLimits limits = BinaryLimits::untrusted();
  for (std::size_t levels : {std::size_t{1}, std::size_t{5}, std::size_t{20}}) {
    Bytes const document = simple(nestedSequences(levels - 1), Raw().varint(0));
    limits.maxDepth = levels;
    // The value is a sequence with no elements when the type is a sequence; for one level it is a bool.
    Bytes const value = levels == 1 ? simple(nestedSequences(0), Raw().u8(0)) : document;
    CHECK(readBinary(value, limits).has_value());
    if (levels > 1) {
      limits.maxDepth = levels - 1;
      refused("one level less", value, "a type nested more than", limits);
    }
  }
}

TEST_CASE("binary_a_document_whose_root_is_not_a_struct_is_not_read_as_one") {
  Bytes const list = write(std::vector<std::int32_t>{1, 2});
  Stack stack;
  auto const result = loadBinary(list, stack);
  REQUIRE(result.has_value()); // the document is fine: it is the object that does not match
  CHECK_FALSE(result->ok());
  REQUIRE_FALSE(result->issues.empty());
  CHECK(result->issues[0].path == "$");
}

TEST_CASE("binary_trusted_limits_are_looser_than_untrusted_ones_where_they_say_so") {
  BinaryLimits const trusted = BinaryLimits::trusted();
  BinaryLimits const untrusted = BinaryLimits::untrusted();
  CHECK(trusted.maxInputBytes > untrusted.maxInputBytes);
  CHECK(trusted.maxDepth > untrusted.maxDepth);
  CHECK(trusted.maxValues == (std::size_t{1} << 28));
  CHECK(trusted.maxStringBytes > untrusted.maxStringBytes);
  CHECK(trusted.maxTypes > untrusted.maxTypes);
  CHECK(trusted.maxMembers > untrusted.maxMembers);

  // 1,500,000 values: over the untrusted number, nothing for a trusted file.
  Bytes const many = write(std::vector<std::int32_t>(1'500'000, 1));
  refused("untrusted: 1.5 million values", many, "the document holds more than 1000000 values");
  auto const result = readBinary(many, trusted);
  REQUIRE(result.has_value());
  CHECK(result->value.asArray()->size() == 1'500'000);
}

TEST_CASE("binary_the_writer_refuses_an_enum_that_its_reader_would") {
  auto const alias = toBinary(Alias::A);
  REQUIRE_FALSE(alias.has_value());
  CHECK(contains(alias.error().message, "two values of the enum test.Alias have the number 1"));

  auto const sameName = toBinary(SameName::A);
  REQUIRE_FALSE(sameName.has_value());
  CHECK(contains(sameName.error().message, "empty or used twice"));

  auto const noName = toBinary(NoName::A);
  REQUIRE_FALSE(noName.has_value());
  CHECK(contains(noName.error().message, "empty or used twice"));

  auto const nulName = toBinary(NulName::A);
  REQUIRE_FALSE(nulName.has_value());
  CHECK(contains(nulName.error().message, "NUL"));
}

TEST_CASE("binary_a_failure_inside_a_map_is_not_forgotten_by_the_entries_after_it") {
  std::map<std::string, double> map;
  map["a"] = std::numeric_limits<double>::quiet_NaN();
  map["b"] = 1.0;
  map["c"] = 2.0;
  auto const result = toBinary(map);
  REQUIRE_FALSE(result.has_value());
  CHECK(contains(result.error().message, "NaN or infinite"));
  CHECK(result.error().path == "$.a");
}

TEST_CASE("binary_the_writer_refuses_a_number_of_a_width_the_format_does_not_have") {
  std::int64_t value = 0;
  TypeDesc odd;
  odd.kind = Kind::Int;
  odd.bytes = 3;
  odd.size = 8;
  auto const integer = writeBinary(odd, &value);
  REQUIRE_FALSE(integer.has_value());
  CHECK(contains(integer.error().message, "an integer of 3 bytes cannot be written"));
  odd.kind = Kind::UInt;
  odd.bytes = 0;
  auto const unsignedInteger = writeBinary(odd, &value);
  REQUIRE_FALSE(unsignedInteger.has_value());
  CHECK(contains(unsignedInteger.error().message, "an integer of 0 bytes cannot be written"));
  odd.kind = Kind::Float;
  odd.bytes = 2;
  auto const real = writeBinary(odd, &value);
  REQUIRE_FALSE(real.has_value());
  CHECK(contains(real.error().message, "a float of 2 bytes cannot be written"));
  odd.kind = Kind::Int;
  odd.bytes = 8;
  CHECK(writeBinary(odd, &value).has_value());
}

TEST_CASE("binary_every_kind_of_wrapper_counts_toward_the_depth_of_a_type") {
  struct Wrapper {
    char const *name;
    Raw (*wrap)(Raw const &inner);
    Raw value; // the value of the outermost, which has nothing inside it
  };
  Wrapper const wrappers[] = {
      {"sequence", [](Raw const &inner) { return typeOfTag(tSequence, inner); }, Raw().varint(0)},
      {"optional", [](Raw const &inner) { return typeOfTag(tOptional, inner); }, Raw().u8(0)},
      {"map", [](Raw const &inner) { return typeOfTag(tMap, inner); }, Raw().varint(0)},
      {"fixed array", [](Raw const &inner) { return Raw().u8(tFixedArray).varint(0).add(inner); }, Raw()},
  };
  for (Wrapper const &wrapper : wrappers) {
    for (std::size_t levels : {std::size_t{3}, std::size_t{10}}) {
      Raw type = typeOfTag(tBool);
      for (std::size_t i = 0; i < levels; ++i) {
        type = wrapper.wrap(type);
      }
      Bytes const document = simple(type, wrapper.value);
      INFO(wrapper.name << " around a bool, " << levels << " times");
      BinaryLimits limits = BinaryLimits::untrusted();
      limits.maxDepth = levels + 1; // the bool at the bottom is one level too
      CHECK(readBinary(document, limits).has_value());
      limits.maxDepth = levels;
      refused("one level less", document, "a type nested more than", limits);
    }
  }
}

TEST_CASE("binary_the_documented_defaults_are_the_numbers_in_the_header") {
  BinaryLimits const limits = BinaryLimits::untrusted();
  CHECK(limits.maxInputBytes == (std::size_t{16} << 20));
  CHECK(limits.maxDepth == 64);
  CHECK(limits.maxValues == 1'000'000);
  CHECK(limits.maxStringBytes == (std::size_t{1} << 20));
  CHECK(limits.maxTypes == 4096);
  CHECK(limits.maxMembers == 4096);
  BinaryWriteOptions const writing;
  CHECK(writing.maxDepth == 64);
  // A chain of 32 nodes is 64 levels: the deepest the writer takes by default.
  CHECK(toBinary(deepTree(32)).has_value());
  CHECK_FALSE(toBinary(deepTree(33)).has_value());
}

TEST_CASE("binary_a_document_that_is_a_value_by_the_cut_of_its_header_cannot_be_forged_by_length_alone") {
  // The body length in the header is the only thing between two documents glued together and one: it must match exactly.
  Bytes const first = write(Stack{"a", 1});
  Bytes glued = first;
  glued.insert(glued.end(), first.begin(), first.end());
  refused("two documents in one", glued, "the header says the body is");
  CHECK(readBinary(withLength(glued)).has_value() == false);
}
