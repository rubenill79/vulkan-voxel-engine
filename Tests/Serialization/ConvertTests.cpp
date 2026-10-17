#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Registry.hpp"
#include "Support/RandomValue.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;

namespace {

JsonStyle compact() {
  JsonStyle style;
  style.pretty = false;
  return style;
}

/** Parse `text` and read it over `object`; the text itself must be valid JSON. */
template <class T> ReadReport load(std::string_view text, T &object, ReadOptions const &options = {}) {
  auto const result = loadJson(text, object, ParseLimits::untrusted(), options);
  REQUIRE(result.has_value());
  return *result;
}

template <class T> std::string dump(T const &object, JsonStyle const &style = compact(), WriteOptions options = {}) {
  auto const text = dumpJson(object, style, options);
  REQUIRE(text.has_value());
  return *text;
}

std::string describe(Issue const &issue) { return issue.path + ": " + issue.message; }

template <class T> std::uint64_t bitsOf(T value) {
  if constexpr (sizeof(T) == 4) {
    return std::bit_cast<std::uint32_t>(value);
  } else {
    return std::bit_cast<std::uint64_t>(value);
  }
}

template <class F> F randomFinite(math::Stream &rng) {
  for (;;) {
    F value;
    if constexpr (sizeof(F) == 4) {
      value = std::bit_cast<F>(static_cast<std::uint32_t>(rng.next()));
    } else {
      value = std::bit_cast<F>(rng.next());
    }
    if (std::isfinite(value)) {
      return value;
    }
  }
}

Everything randomEverything(math::Stream &rng) {
  Everything e;
  e.flag = rng.below(2u) != 0;
  e.i8 = static_cast<std::int8_t>(rng.next());
  e.i16 = static_cast<std::int16_t>(rng.next());
  e.i32 = static_cast<std::int32_t>(rng.next());
  e.i64 = static_cast<std::int64_t>(rng.next());
  e.u8 = static_cast<std::uint8_t>(rng.next());
  e.u16 = static_cast<std::uint16_t>(rng.next());
  e.u32 = static_cast<std::uint32_t>(rng.next());
  e.u64 = rng.next();
  e.f32 = randomFinite<float>(rng);
  e.f64 = randomFinite<double>(rng);
  e.text = support::randomText(rng, 10);
  e.mode = std::array{Mode::Fast, Mode::Slow, Mode::Off}[rng.below(3u)];
  e.signedMode = rng.below(2u) != 0 ? Signed::Low : Signed::High;
  e.huge = rng.below(2u) != 0 ? Huge::Small : Huge::Big;
  e.stack = Stack{support::randomText(rng, 5), static_cast<std::uint8_t>(rng.next())};
  for (std::uint32_t i = rng.below(4u); i > 0; --i) {
    e.stacks.push_back(Stack{support::randomText(rng, 5), static_cast<std::uint8_t>(rng.next())});
  }
  for (auto &number : e.triple) {
    number = static_cast<std::int32_t>(rng.next());
  }
  if (rng.below(2u) != 0) {
    e.maybe = Stack{support::randomText(rng, 5), static_cast<std::uint8_t>(rng.next())};
  }
  for (std::uint32_t i = rng.below(4u); i > 0; --i) {
    e.counts[support::randomText(rng, 4)] = static_cast<std::int32_t>(rng.next());
  }
  e.position = {randomFinite<float>(rng), randomFinite<float>(rng), randomFinite<float>(rng)};
  e.exact = {randomFinite<double>(rng), randomFinite<double>(rng), randomFinite<double>(rng)};
  e.rotation = glm::quat(randomFinite<float>(rng), randomFinite<float>(rng), randomFinite<float>(rng),
                         randomFinite<float>(rng));
  return e;
}

bool same(Stack const &a, Stack const &b) { return a.item == b.item && a.count == b.count; }

/** Every field, floats by their bits: a lost sign of zero or a rounded last digit is a difference. */
bool same(Everything const &a, Everything const &b) {
  if (a.stacks.size() != b.stacks.size() || a.maybe.has_value() != b.maybe.has_value()) {
    return false;
  }
  for (std::size_t i = 0; i < a.stacks.size(); ++i) {
    if (!same(a.stacks[i], b.stacks[i])) {
      return false;
    }
  }
  if (a.maybe && !same(*a.maybe, *b.maybe)) {
    return false;
  }
  auto const vec3 = [](glm::vec3 const &x, glm::vec3 const &y) {
    return bitsOf(x.x) == bitsOf(y.x) && bitsOf(x.y) == bitsOf(y.y) && bitsOf(x.z) == bitsOf(y.z);
  };
  return a.flag == b.flag && a.i8 == b.i8 && a.i16 == b.i16 && a.i32 == b.i32 && a.i64 == b.i64 && a.u8 == b.u8 &&
         a.u16 == b.u16 && a.u32 == b.u32 && a.u64 == b.u64 && bitsOf(a.f32) == bitsOf(b.f32) &&
         bitsOf(a.f64) == bitsOf(b.f64) && a.text == b.text && a.mode == b.mode && a.signedMode == b.signedMode &&
         a.huge == b.huge && same(a.stack, b.stack) && a.triple == b.triple && a.counts == b.counts &&
         vec3(a.position, b.position) && bitsOf(a.exact.x) == bitsOf(b.exact.x) &&
         bitsOf(a.exact.y) == bitsOf(b.exact.y) && bitsOf(a.exact.z) == bitsOf(b.exact.z) &&
         bitsOf(a.rotation.x) == bitsOf(b.rotation.x) && bitsOf(a.rotation.y) == bitsOf(b.rotation.y) &&
         bitsOf(a.rotation.z) == bitsOf(b.rotation.z) && bitsOf(a.rotation.w) == bitsOf(b.rotation.w);
}

} // namespace

// Types of the tests' own, for what the shared fixtures do not have.
namespace {

struct Floats {
  std::vector<float> singles;
  std::vector<double> doubles;
};
ENGINE_TYPE(Floats, "test.Floats", 1, ENGINE_FIELD(singles), ENGINE_FIELD(doubles))

/** Containers of things that are not numbers, for the budget, the element stride and the write paths. */
struct Names {
  std::array<std::string, 3> names;
  std::vector<std::vector<std::uint64_t>> groups;
  std::map<std::string, std::uint32_t> weights;
  std::map<std::string, float> measures;
};
ENGINE_TYPE(Names, "test.Names", 1, ENGINE_FIELD(names), ENGINE_FIELD(groups), ENGINE_FIELD(weights),
            ENGINE_FIELD(measures))

} // namespace

TEST_CASE("a_struct_with_every_kind_of_field_survives_text_with_every_bit") {
  math::Stream rng(11, 4);
  for (int i = 0; i < 300; ++i) {
    Everything const original = randomEverything(rng);
    std::string const text = dump(original, i % 2 == 0 ? JsonStyle{} : compact());
    Everything back;
    ReadReport const report = load(text, back);
    INFO("document " << i << ": " << text);
    CHECK(report.ok());
    CHECK(report.issues.empty());
    CHECK(same(original, back));
    CHECK(dump(back, i % 2 == 0 ? JsonStyle{} : compact()) == text);
  }
}

TEST_CASE("a_struct_is_written_with_its_version_and_its_fields_in_declaration_order") {
  Light light;
  light.label = "lamp";
  CHECK(dump(light) == R"({"$version":3,"intensity":1.0,"color":[1.0,1.0,1.0],"label":"lamp","channel":0})");
  CHECK(dump(light, JsonStyle{}) ==
        "{\n  \"$version\": 3,\n  \"intensity\": 1.0,\n  \"color\": [1.0, 1.0, 1.0],\n  \"label\": \"lamp\",\n"
        "  \"channel\": 0\n}\n");

  WriteOptions bare;
  bare.versions = false;
  CHECK(dump(light, compact(), bare) == R"({"intensity":1.0,"color":[1.0,1.0,1.0],"label":"lamp","channel":0})");

  Stack stack;
  CHECK(dump(stack) == R"({"$version":1,"item":"air","count":1})");
}

TEST_CASE("a_nested_struct_and_a_container_of_structs_each_carry_their_own_version") {
  Room room;
  room.name = "hall";
  room.lights.push_back(Light{});
  std::string const text = dump(room);
  CHECK(text == R"({"$version":1,"name":"hall","lights":[{"$version":3,"intensity":1.0,"color":[1.0,1.0,1.0],)"
                R"("label":"","channel":0}]})");
}

TEST_CASE("fields_missing_from_the_document_keep_what_the_object_had_so_a_partial_document_is_a_patch") {
  Everything target;
  target.i32 = 5;
  target.text = "kept";
  target.stack.count = 9;
  ReadReport const report = load(R"({"i32": 77, "stack": {"count": 3}})", target);
  CHECK(report.ok());
  CHECK(target.i32 == 77);
  CHECK(target.text == "kept");
  CHECK(target.stack.count == 3);
  CHECK(target.stack.item == "air");

  // A fresh object gets the struct's own defaults for what is missing.
  Light light;
  load("{}", light);
  CHECK(light.intensity == 1.0f);
  CHECK(light.color == glm::vec3(1, 1, 1));
}

TEST_CASE("a_sequence_or_map_in_the_document_replaces_the_whole_container_and_resets_its_elements") {
  Everything target;
  target.stacks = {Stack{"a", 9}, Stack{"b", 2}, Stack{"c", 3}};
  target.counts = {{"x", 1}, {"y", 2}};
  load(R"({"stacks": [{"item": "z"}], "counts": {"q": 7}})", target);
  REQUIRE(target.stacks.size() == 1);
  CHECK(target.stacks[0].item == "z");
  CHECK(target.stacks[0].count == 1); // the element is new, so its default; not the old element's 9
  CHECK(target.counts == std::map<std::string, std::int32_t>{{"q", 7}});

  load(R"({"stacks": [], "counts": {}})", target);
  CHECK(target.stacks.empty());
  CHECK(target.counts.empty());
}

TEST_CASE("an_unknown_field_is_a_warning_with_its_place_and_dollar_keys_are_the_formats_own") {
  Stack stack;
  ReadReport const report = load(R"({"$version": 1, "$comment": "hi", "item": "dirt", "colour": 3, "count": 4})", stack);
  CHECK(report.ok());
  CHECK(stack.item == "dirt");
  CHECK(stack.count == 4);
  REQUIRE(report.issues.size() == 1);
  CHECK(report.warnings == 1);
  CHECK(report.errors == 0);
  CHECK(report.issues[0].severity == Severity::Warning);
  CHECK(report.issues[0].path == "$.colour");
  CHECK(report.issues[0].message.find("test.Stack has no field \"colour\"") != std::string::npos);
}

TEST_CASE("a_field_found_under_a_former_name_is_read_and_the_current_name_wins_over_it") {
  Light light;
  ReadReport report = load(R"({"$version": 3, "name": "old name"})", light);
  CHECK(report.ok());
  CHECK(report.issues.empty());
  CHECK(light.label == "old name");

  light = Light{};
  load(R"({"$version": 3, "title": "older"})", light);
  CHECK(light.label == "older");

  light = Light{};
  report = load(R"({"$version": 3, "name": "former", "label": "current"})", light);
  CHECK(light.label == "current");
  REQUIRE(report.issues.size() == 1);
  CHECK(report.issues[0].severity == Severity::Warning);
  CHECK(report.issues[0].message.find("former name of \"label\"") != std::string::npos);

  // The same, whichever comes first in the file.
  light = Light{};
  load(R"({"$version": 3, "label": "current", "name": "former"})", light);
  CHECK(light.label == "current");

  // Two former names at once: the first one in the file is used and the other is reported.
  light = Light{};
  report = load(R"({"$version": 3, "title": "t", "name": "n"})", light);
  CHECK(light.label == "t");
  CHECK(report.warnings == 1);
}

TEST_CASE("integers_must_fit_the_width_of_the_field_and_a_real_is_never_an_integer") {
  Everything e;
  CHECK(load(R"({"i8": 127, "u8": 255, "i16": -32768, "u16": 65535})", e).ok());
  CHECK(e.i8 == 127);
  CHECK(e.u8 == 255);
  CHECK(e.i16 == -32768);
  CHECK(e.u16 == 65535);
  CHECK(load(R"({"i32": -2147483648, "u32": 4294967295})", e).ok());
  CHECK(e.i32 == std::numeric_limits<std::int32_t>::min());
  CHECK(e.u32 == std::numeric_limits<std::uint32_t>::max());
  CHECK(load(R"({"i64": -9223372036854775808, "u64": 18446744073709551615})", e).ok());
  CHECK(e.i64 == std::numeric_limits<std::int64_t>::min());
  CHECK(e.u64 == std::numeric_limits<std::uint64_t>::max());
  CHECK(load(R"({"i64": 9223372036854775807})", e).ok());
  CHECK(e.i64 == std::numeric_limits<std::int64_t>::max());

  Everything untouched;
  untouched.i8 = 3;
  for (std::string_view bad : {R"({"i8": 128})", R"({"i8": -129})", R"({"u8": 256})", R"({"u8": -1})",
                               R"({"i16": 32768})", R"({"u16": 65536})", R"({"i32": 2147483648})",
                               R"({"u32": 4294967296})", R"({"u32": -1})", R"({"i64": 9223372036854775808})",
                               R"({"u64": -1})", R"({"i8": 1.0})", R"({"i32": 1e3})", R"({"u8": "5"})",
                               R"({"i8": true})", R"({"i8": null})", R"({"i8": [1]})"}) {
    INFO("document " << bad);
    Everything target = untouched;
    ReadReport const report = load(bad, target);
    CHECK_FALSE(report.ok());
    CHECK(target.i8 == 3);
    CHECK(target.u8 == 0);
    CHECK(target.i32 == 0);
  }
}

TEST_CASE("an_integer_error_says_the_path_what_was_found_and_the_range") {
  Everything e;
  ReadReport report = load(R"({"i8": 300})", e);
  REQUIRE(report.issues.size() == 1);
  CHECK(describe(report.issues[0]) == "$.i8: the integer does not fit in 8 bits (from -128 to 127)");
  report = load(R"({"u8": -2})", e);
  CHECK(describe(report.issues[0]) == "$.u8: the integer does not fit in 8 unsigned bits (from 0 to 255)");
  report = load(R"({"i32": 1.5})", e);
  CHECK(describe(report.issues[0]) == "$.i32: expected an integer, found a real number");
  report = load(R"({"flag": 1})", e);
  CHECK(describe(report.issues[0]) == "$.flag: expected a bool, found an integer");
  report = load(R"({"text": 5})", e);
  CHECK(describe(report.issues[0]) == "$.text: expected a string, found an integer");
}

TEST_CASE("an_integer_goes_into_a_float_only_when_it_is_held_exactly") {
  Everything e;
  CHECK(load(R"({"f32": 16777216, "f64": 9007199254740992})", e).ok());
  CHECK(e.f32 == 16777216.0f);
  CHECK(e.f64 == 9007199254740992.0);
  CHECK(load(R"({"f32": -16777216, "f64": -9007199254740992, "i8": 4})", e).ok());
  CHECK(e.f32 == -16777216.0f);

  Everything target;
  ReadReport report = load(R"({"f32": 16777217})", target);
  CHECK_FALSE(report.ok());
  CHECK(target.f32 == 0.0f);
  CHECK(report.issues[0].message.find("not be held exactly") != std::string::npos);
  CHECK_FALSE(load(R"({"f64": 9007199254740993})", target).ok());
  CHECK_FALSE(load(R"({"f64": 18446744073709551615})", target).ok());
  CHECK_FALSE(load(R"({"f32": -16777217})", target).ok());
  CHECK(load(R"({"f64": 5})", target).ok());
  CHECK(target.f64 == 5.0);
}

TEST_CASE("a_real_goes_into_a_float_by_rounding_and_too_large_a_one_is_an_error") {
  Everything e;
  CHECK(load(R"({"f32": 0.1, "f64": 0.1})", e).ok());
  CHECK(e.f32 == 0.1f);
  CHECK(e.f64 == 0.1);
  CHECK(load(R"({"f32": 3.4028235e38})", e).ok());
  CHECK(e.f32 == FLT_MAX);
  CHECK(load(R"({"f32": -3.4028235e38})", e).ok());
  CHECK(e.f32 == -FLT_MAX);
  CHECK(load(R"({"f32": 1e-50})", e).ok()); // underflows to zero: a loss, not an error
  CHECK(e.f32 == 0.0f);
  CHECK(load(R"({"f32": 1e-40})", e).ok()); // a denormal float
  CHECK(bitsOf(e.f32) == bitsOf(1e-40f));

  Everything target;
  ReadReport report = load(R"({"f32": 3.4028236e38})", target); // past the middle between FLT_MAX and 2^128
  CHECK_FALSE(report.ok());
  CHECK(report.issues[0].message.find("too large for a float") != std::string::npos);
  CHECK_FALSE(load(R"({"f32": 3.4028235677973366e38})", target).ok()); // exactly the middle: ties to infinity
  CHECK(load(R"({"f32": 3.4028235677973362e38})", target).ok());       // the double just below it: FLT_MAX
  CHECK(target.f32 == FLT_MAX);
  CHECK_FALSE(load(R"({"f32": 1e39})", target).ok());
  CHECK_FALSE(load(R"({"f32": -1e39})", target).ok());
  CHECK(load(R"({"f64": 1e300})", target).ok());
  CHECK(target.f64 == 1e300);
  CHECK_FALSE(load(R"({"f64": "1.5"})", target).ok());
}

TEST_CASE("a_float_is_written_in_the_fewest_digits_that_still_give_the_same_float") {
  Floats floats;
  floats.singles = {0.1f, 1.0f / 3.0f, 16777216.0f, 3.4028235e38f, 1e-40f, -0.0f, 2.5f, 100.0f};
  floats.doubles = {0.1, 1.0 / 3.0, -0.0, 1e300, 5e-324};
  std::string const text = dump(floats);
  CHECK(text == R"({"$version":1,"singles":[0.1,0.33333334,16777216.0,3.4028235e+38,1e-40,-0.0,2.5,100.0],)"
                R"("doubles":[0.1,0.3333333333333333,-0.0,1e+300,5e-324]})");
  Floats back;
  CHECK(load(text, back).ok());
  REQUIRE(back.singles.size() == floats.singles.size());
  for (std::size_t i = 0; i < floats.singles.size(); ++i) {
    CHECK(bitsOf(back.singles[i]) == bitsOf(floats.singles[i]));
  }
  for (std::size_t i = 0; i < floats.doubles.size(); ++i) {
    CHECK(bitsOf(back.doubles[i]) == bitsOf(floats.doubles[i]));
  }
}

TEST_CASE("a_million_random_floats_and_doubles_come_back_with_every_bit_through_text") {
  math::Stream rng(2027, 5);
  Floats floats;
  for (int i = 0; i < 500000; ++i) {
    floats.singles.push_back(randomFinite<float>(rng));
    floats.doubles.push_back(randomFinite<double>(rng));
  }
  std::string const text = dump(floats);
  Floats back;
  // A million values are more nodes than the limits for untrusted text allow, so this is read as trusted.
  auto const loaded = loadJson(text, back, ParseLimits::trusted());
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->ok());
  REQUIRE(back.singles.size() == floats.singles.size());
  REQUIRE(back.doubles.size() == floats.doubles.size());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < floats.singles.size(); ++i) {
    wrong += bitsOf(back.singles[i]) != bitsOf(floats.singles[i]);
    wrong += bitsOf(back.doubles[i]) != bitsOf(floats.doubles[i]);
  }
  CHECK(wrong == 0);
}

TEST_CASE("the_two_floats_whose_shortest_text_rounds_the_wrong_way_through_a_double_are_still_exact") {
  // Of all 2^32 floats, exactly these two (found by trying every one, 20 s on 16 threads) have a shortest decimal text
  // that, read as a double and narrowed to a float, gives the neighbour: the double rounds to the tie between the two
  // floats, and the tie goes to the even one. The writer has to notice and write the float's own value instead.
  for (std::uint32_t const bits : {0x15ae43fdu, 0x95ae43fdu}) {
    INFO("float bits " << bits);
    Floats in;
    in.singles = {std::bit_cast<float>(bits)};
    Floats out;
    load(dump(in), out);
    REQUIRE(out.singles.size() == 1);
    CHECK(bitsOf(out.singles[0]) == bits);
  }
}

TEST_CASE("a_float_that_is_not_a_number_cannot_be_written_and_the_path_says_which") {
  Floats floats;
  floats.doubles = {1.0, 2.0, 3.0, std::numeric_limits<double>::infinity()};
  auto result = toValue(floats);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().path == "$.doubles[3]");
  CHECK(result.error().message.find("NaN or infinite") != std::string::npos);

  floats.doubles.clear();
  floats.singles = {std::numeric_limits<float>::quiet_NaN()};
  result = toValue(floats);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().path == "$.singles[0]");

  Everything e;
  e.position.y = -std::numeric_limits<float>::infinity();
  result = toValue(e);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().path == "$.position[1]");
  CHECK_FALSE(dumpJson(e).has_value());

  // The key of a map is part of the path too (a plain name after a dot, anything else in brackets).
  Names names;
  names.measures["bad"] = std::numeric_limits<float>::quiet_NaN();
  auto const inMap = toValue(names);
  REQUIRE_FALSE(inMap.has_value());
  CHECK(inMap.error().path == "$.measures.bad");
  names.measures.clear();
  names.measures["odd key"] = std::numeric_limits<float>::infinity();
  auto const odd = toValue(names);
  REQUIRE_FALSE(odd.has_value());
  CHECK(odd.error().path == "$.measures[\"odd key\"]");
}

TEST_CASE("an_enum_is_written_and_read_as_the_name_of_its_value") {
  Everything e;
  e.mode = Mode::Off;
  e.signedMode = Signed::Low;
  e.huge = Huge::Big;
  std::string const text = dump(e);
  CHECK(text.find(R"("mode":"Off","signedMode":"Low","huge":"Big")") != std::string::npos);

  Everything back;
  CHECK(load(text, back).ok());
  CHECK(back.mode == Mode::Off);
  CHECK(back.signedMode == Signed::Low);
  CHECK(back.huge == Huge::Big);
  CHECK(static_cast<std::uint64_t>(back.huge) == 0xFFFFFFFFFFFFFFF0ull);
}

TEST_CASE("a_name_that_is_not_one_of_the_values_is_an_error_that_lists_the_ones_there_are") {
  Everything e;
  ReadReport report = load(R"({"mode": "Medium"})", e);
  REQUIRE(report.issues.size() == 1);
  CHECK(describe(report.issues[0]) ==
        "$.mode: \"Medium\" is not a value of test.Mode (it has \"Fast\", \"Slow\", \"Off\")");
  CHECK(e.mode == Mode::Slow); // untouched
  CHECK_FALSE(load(R"({"mode": "fast"})", e).ok()); // names are case sensitive
  CHECK_FALSE(load(R"({"mode": 1})", e).ok());       // and a number is not a name
  CHECK_FALSE(load(R"({"mode": null})", e).ok());
}

TEST_CASE("a_value_of_an_enum_without_a_name_cannot_be_written") {
  Everything e;
  e.mode = static_cast<Mode>(3);
  auto const result = toValue(e);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().path == "$.mode");
  CHECK(result.error().message == "the value 3 of the enum test.Mode has no name");
}

TEST_CASE("fixed_arrays_need_exactly_their_number_of_elements_and_a_quaternion_is_x_y_z_w") {
  Everything e;
  e.rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f); // w first in the constructor
  CHECK(dump(e).find(R"("rotation":[0.0,0.0,0.0,1.0])") != std::string::npos);
  CHECK(load(R"({"rotation": [0.5, 0.25, 0.125, 2]})", e).ok());
  CHECK(e.rotation.x == 0.5f);
  CHECK(e.rotation.y == 0.25f);
  CHECK(e.rotation.z == 0.125f);
  CHECK(e.rotation.w == 2.0f);

  Everything target;
  target.position = {1, 2, 3};
  ReadReport report = load(R"({"position": [9, 9]})", target);
  CHECK_FALSE(report.ok());
  CHECK(describe(report.issues[0]) == "$.position: expected an array of exactly 3 elements, found 2");
  CHECK(target.position == glm::vec3(1, 2, 3));
  CHECK_FALSE(load(R"({"position": [1, 2, 3, 4]})", target).ok());
  CHECK_FALSE(load(R"({"position": 5})", target).ok());
  CHECK_FALSE(load(R"({"triple": [1, 2]})", target).ok());
  report = load(R"({"triple": [1, "x", 3]})", target);
  CHECK(describe(report.issues[0]) == "$.triple[1]: expected an integer, found a string");
  CHECK(target.triple[0] == 1); // the elements that read were kept
  CHECK(target.triple[2] == 3);
}

TEST_CASE("an_optional_is_null_or_a_value_and_a_bad_value_leaves_it_as_it_was") {
  Everything e;
  e.maybe = Stack{"old", 8};
  CHECK(load(R"({"maybe": null})", e).ok());
  CHECK_FALSE(e.maybe.has_value());
  CHECK(load(R"({"maybe": {"item": "new"}})", e).ok());
  REQUIRE(e.maybe.has_value());
  CHECK(e.maybe->item == "new");
  CHECK(dump(Everything{}).find(R"("maybe":null)") != std::string::npos);

  Everything empty;
  CHECK_FALSE(load(R"({"maybe": 5})", empty).ok());
  CHECK_FALSE(empty.maybe.has_value()); // it was empty before, and is again
  Everything full;
  full.maybe = Stack{"keep", 2};
  CHECK_FALSE(load(R"({"maybe": {"count": 999}})", full).ok());
  REQUIRE(full.maybe.has_value());
}

TEST_CASE("a_map_is_an_object_written_in_key_order_with_its_elements_read_at_their_keys") {
  Everything e;
  e.counts = {{"b", 2}, {"a", 1}, {"c", 3}};
  CHECK(dump(e).find(R"("counts":{"a":1,"b":2,"c":3})") != std::string::npos);

  Everything target;
  ReadReport const report = load(R"({"counts": {"a": 1, "b": "two", "c": 3}})", target);
  CHECK_FALSE(report.ok());
  CHECK(describe(report.issues[0]) == "$.counts.b: expected an integer, found a string");
  CHECK(target.counts.at("a") == 1);
  CHECK(target.counts.at("c") == 3);
  CHECK_FALSE(load(R"({"counts": [1, 2]})", target).ok());
}

TEST_CASE("a_problem_in_one_field_does_not_stop_the_others_and_the_path_is_exact") {
  Everything target;
  ReadReport const report = load(R"({
    "i8": 500,
    "text": "fine",
    "stacks": [{"item": "a"}, {"item": "b", "count": 300}, {"item": 7}],
    "i16": 12
  })", target);
  CHECK(report.errors == 3);
  CHECK(target.text == "fine");
  CHECK(target.i16 == 12);
  REQUIRE(target.stacks.size() == 3);
  CHECK(target.stacks[0].item == "a");
  CHECK(target.stacks[1].item == "b");
  REQUIRE(report.issues.size() == 3);
  CHECK(report.issues[0].path == "$.i8");
  CHECK(report.issues[1].path == "$.stacks[1].count");
  CHECK(report.issues[2].path == "$.stacks[2].item");
}

TEST_CASE("an_issue_carries_the_offset_in_the_text_and_formats_as_file_line_column") {
  std::string const text = "{\n  \"i8\": 1,\n  \"i16\": \"oops\",\n  \"extra\": 1\n}";
  Everything e;
  auto const result = loadJson(text, e);
  REQUIRE(result.has_value());
  REQUIRE(result->issues.size() == 2);
  CHECK(format(result->issues[0], "scene.json", text) ==
        "scene.json:3:10: error: $.i16: expected an integer, found a string");
  CHECK(format(result->issues[1], "scene.json", text) ==
        "scene.json:4:12: warning: $.extra: test.Everything has no field \"extra\" (ignored)");

  // A document that is not JSON at all is the error of loadJson, with its own place.
  auto const broken = loadJson("{\"i8\": }", e);
  REQUIRE_FALSE(broken.has_value());
  CHECK(broken.error().offset == 7);
}

TEST_CASE("a_hopeless_document_reports_the_first_issues_and_counts_the_rest") {
  Everything target;
  std::string text = "{\"stacks\": [";
  for (int i = 0; i < 100; ++i) {
    text += (i > 0 ? ", " : "") + std::string("{\"count\": -1}");
  }
  text += "], \"nothing\": 1}";
  ReadReport const report = load(text, target);
  CHECK(report.errors == 100);
  CHECK(report.warnings == 1);
  CHECK(report.issues.size() == 20);
  CHECK(report.suppressed() == 81);
  CHECK(report.issues[0].path == "$.stacks[0].count");
  CHECK(report.issues[19].path == "$.stacks[19].count");

  ReadOptions few;
  few.maxIssues = 0;
  ReadReport const silent = load(text, target, few);
  CHECK(silent.issues.empty());
  CHECK(silent.errors == 100);
}

TEST_CASE("a_value_of_the_wrong_kind_at_the_top_is_an_error_at_the_root") {
  Stack stack;
  ReadReport report = load("[1, 2]", stack);
  CHECK(describe(report.issues[0]) == "$: expected an object, found an array");
  report = load("5", stack);
  CHECK_FALSE(report.ok());
  std::int32_t number = 0;
  CHECK(fromValue(Value::integer(41), number).ok());
  CHECK(number == 41);
  std::vector<Stack> list;
  CHECK(fromValue(*parseJson(R"([{"item": "p"}, {"count": 2}])"), list).ok());
  CHECK(list.size() == 2);
  CHECK(list[1].count == 2);
}

TEST_CASE("a_tree_that_contains_itself_round_trips_and_a_hostile_depth_is_an_error_not_a_crash") {
  Node root{"root", {Node{"a", {Node{"a1", {}}, Node{"a2", {}}}}, Node{"b", {}}}};
  std::string const text = dump(root);
  Node back;
  CHECK(load(text, back).ok());
  REQUIRE(back.children.size() == 2);
  CHECK(back.children[0].children[1].name == "a2");
  CHECK(dump(back) == text);

  // A chain 100 deep: a struct level and a sequence level each, so 200 levels of document.
  Node chain{"leaf", {}};
  for (int i = 0; i < 100; ++i) {
    chain = Node{"n", {std::move(chain)}};
  }
  auto const tooDeep = toValue(chain);
  REQUIRE_FALSE(tooDeep.has_value());
  CHECK(tooDeep.error().message == "nested more than 64 levels deep");
  CHECK(tooDeep.error().path.size() > 100);

  WriteOptions deeper;
  deeper.maxDepth = 300;
  auto const written = toValue(chain, deeper);
  REQUIRE(written.has_value());

  Node read;
  ReadReport const refused = fromValue(*written, read);
  CHECK_FALSE(refused.ok());
  CHECK(refused.issues[0].message == "nested more than 64 levels deep");
  ReadOptions readDeeper;
  readDeeper.maxDepth = 300;
  Node accepted;
  CHECK(fromValue(*written, accepted, readDeeper).ok());
  CHECK(accepted.children.size() == 1);
}

TEST_CASE("a_document_cannot_ask_for_more_memory_than_the_limit_with_a_short_text") {
  Everything target;
  target.stacks = {Stack{"stays?", 1}};
  std::string text = "{\"stacks\": [";
  for (int i = 0; i < 100; ++i) {
    text += (i > 0 ? "," : "") + std::string("{}");
  }
  text += "]}";
  ReadOptions small;
  small.maxBytes = 1000; // 100 stacks are about 4000 bytes
  ReadReport const report = load(text, target, small);
  CHECK_FALSE(report.ok());
  CHECK(report.issues[0].message.find("more than 1000 bytes") != std::string::npos);
  CHECK(target.stacks.size() == 1); // refused before anything was changed
  CHECK(load(text, target).ok());
  CHECK(target.stacks.size() == 100);
}

TEST_CASE("the_memory_budget_is_spent_by_every_container_of_the_document_and_not_by_each_one_alone") {
  // Two groups of eight 64-bit numbers: the outer array takes two vectors' worth, each group 64 bytes.
  std::string const text = R"({"groups": [[1,2,3,4,5,6,7,8], [1,2,3,4,5,6,7,8]]})";
  std::size_t const needed = 2 * sizeof(std::vector<std::uint64_t>) + 2 * 64;
  Names names;
  ReadOptions options;
  options.maxBytes = needed;
  CHECK(load(text, names, options).ok()); // exactly the budget is allowed
  CHECK(names.groups.size() == 2);

  options.maxBytes = needed - 1; // each group alone fits; the two together do not
  Names refused;
  ReadReport const report = load(text, refused, options);
  CHECK_FALSE(report.ok());
  REQUIRE_FALSE(report.issues.empty());
  CHECK(report.issues[0].message.find("more than " + std::to_string(needed - 1) + " bytes") != std::string::npos);
  CHECK(report.issues[0].path == "$.groups[1]");

  // The entries of a map cost their size and a node's overhead (64 bytes, roughly) each.
  std::string const weights = R"({"weights": {"a": 1, "b": 2}})";
  std::size_t const mapNeeded = 2 * (sizeof(std::uint32_t) + 64);
  Names map;
  options.maxBytes = mapNeeded;
  CHECK(load(weights, map, options).ok());
  options.maxBytes = mapNeeded - 1;
  Names refusedMap;
  CHECK_FALSE(load(weights, refusedMap, options).ok());
  CHECK(refusedMap.weights.empty());
}

TEST_CASE("the_elements_of_a_fixed_array_of_strings_are_each_read_at_their_own_place") {
  Names names;
  CHECK(load(R"({"names": ["a", "bb", "ccc"]})", names).ok());
  CHECK(names.names[0] == "a");
  CHECK(names.names[1] == "bb");
  CHECK(names.names[2] == "ccc");
  CHECK(dump(names).find(R"("names":["a","bb","ccc"])") != std::string::npos);
}

TEST_CASE("an_error_in_a_value_a_migration_made_is_reported_at_the_struct_it_belongs_to") {
  // The migration builds a value in code, which has no place in the text: the error points at the closest value that
  // has one, the struct of the light.
  TypeRegistry registry;
  REQUIRE(registry.add<Room>());
  registry.addMigration("test.Light", 1, [](Value &object, std::string &) {
    object.set("intensity", Value::string("bright"));
    return true;
  });
  registry.addMigration("test.Light", 2, [](Value &, std::string &) { return true; });
  ReadOptions options;
  options.registry = &registry;
  std::string const text = R"({"lights": [ {"$version": 1} ]})";
  Room room;
  ReadReport const report = load(text, room, options);
  CHECK_FALSE(report.ok());
  REQUIRE_FALSE(report.issues.empty());
  CHECK(report.issues[0].path == "$.lights[0].intensity");
  CHECK(report.issues[0].offset == text.find("{\"$version\""));
}

TEST_CASE("text_that_is_not_utf8_in_a_string_field_is_caught_when_the_text_is_made") {
  Stack stack;
  stack.item = "bad \xC3";
  CHECK(toValue(stack).has_value()); // a Value can hold any bytes
  auto const text = dumpJson(stack);
  REQUIRE_FALSE(text.has_value());
  CHECK(text.error().path == "$.item");
  CHECK(text.error().message.find("not valid UTF-8") != std::string::npos);
}

TEST_CASE("writing_the_same_object_twice_gives_the_same_value_and_the_same_hash") {
  math::Stream rng(404, 6);
  math::Hasher64 hasher;
  for (int i = 0; i < 200; ++i) {
    Everything const e = randomEverything(rng);
    auto const first = toValue(e);
    auto const second = toValue(e);
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(*first == *second);
    std::string const text = dump(e);
    hasher.update(text.data(), text.size());
  }
  // What this pins: the text of 200 random structs through the whole typed path (field order, version keys, enum
  // names, the shortest form of floats), the same on every system. Recorded from this code on Windows; the Linux
  // jobs must get it too. Change it only when the text format is changed on purpose.
  CHECK(hasher.digest() == 0xa3989f8f35351349ull);
}

// ---- Versions and migrations ---------------------------------------------------------------------------------------

namespace {

/** A registry that knows how to bring a Light from version 1 to 3 (and counts how often each step ran). */
struct LightMigrations {
  TypeRegistry registry;
  int firstStep = 0;
  int secondStep = 0;

  LightMigrations() {
    REQUIRE(registry.add<Light>());
    registry.addMigration("test.Light", 1, [this](Value &object, std::string &error) {
      ++firstStep;
      Value *intensity = object.find("intensity");
      if (intensity == nullptr || !intensity->isInteger()) {
        error = "there is no integer intensity to scale";
        return false;
      }
      object.set("intensity", Value::integer(*intensity->asInt64() * 10)); // version 1 counted in tens of lumens
      return true;
    });
    registry.addMigration("test.Light", 2, [this](Value &object, std::string &) {
      ++secondStep;
      object.set("channel", Value::integer(7));
      return true;
    });
  }
};

} // namespace

TEST_CASE("data_of_an_older_version_is_migrated_one_step_at_a_time_before_it_is_read") {
  LightMigrations migrations;
  ReadOptions options;
  options.registry = &migrations.registry;
  Light light;
  ReadReport const report = load(R"({"$version": 1, "intensity": 5, "name": "lamp"})", light, options);
  CHECK(report.ok());
  CHECK(report.issues.empty());
  CHECK(light.intensity == 50.0f);
  CHECK(light.channel == 7);
  CHECK(light.label == "lamp");
  CHECK(migrations.firstStep == 1);
  CHECK(migrations.secondStep == 1);

  // From version 2 only the second step runs; from the current version none does; with no version, none does.
  Light two;
  load(R"({"$version": 2, "intensity": 5})", two, options);
  CHECK(two.intensity == 5.0f);
  CHECK(two.channel == 7);
  CHECK(migrations.firstStep == 1);
  CHECK(migrations.secondStep == 2);
  Light three;
  load(R"({"$version": 3, "intensity": 5, "channel": 1})", three, options);
  Light none;
  load(R"({"intensity": 5, "channel": 1})", none, options);
  CHECK(three.channel == 1);
  CHECK(none.channel == 1);
  CHECK(migrations.firstStep == 1);
  CHECK(migrations.secondStep == 2);
}

TEST_CASE("each_struct_in_a_container_is_migrated_by_its_own_version") {
  LightMigrations migrations;
  REQUIRE(migrations.registry.add<Room>());
  ReadOptions options;
  options.registry = &migrations.registry;
  Room room;
  ReadReport const report = load(R"({"$version": 1, "name": "hall", "lights": [
    {"$version": 1, "intensity": 1},
    {"$version": 3, "intensity": 2, "channel": 4},
    {"$version": 2, "intensity": 3}
  ]})", room, options);
  CHECK(report.ok());
  REQUIRE(room.lights.size() == 3);
  CHECK(room.lights[0].intensity == 10.0f);
  CHECK(room.lights[0].channel == 7);
  CHECK(room.lights[1].intensity == 2.0f);
  CHECK(room.lights[1].channel == 4);
  CHECK(room.lights[2].intensity == 3.0f);
  CHECK(room.lights[2].channel == 7);
}

TEST_CASE("a_version_the_build_cannot_migrate_is_an_error_that_says_why") {
  LightMigrations migrations;
  ReadOptions options;
  options.registry = &migrations.registry;
  Light light;
  light.channel = 99;

  // Newer than this build.
  ReadReport report = load(R"({"$version": 4, "channel": 1})", light, options);
  CHECK_FALSE(report.ok());
  CHECK(describe(report.issues[0]) ==
        R"($["$version"]: the data of test.Light is version 4, newer than the 3 this build reads)");
  CHECK(light.channel == 99);

  // Not a version at all.
  for (std::string_view bad : {R"({"$version": 0})", R"({"$version": -1})", R"({"$version": "2"})",
                               R"({"$version": 1.0})", R"({"$version": 4294967296})", R"({"$version": null})"}) {
    INFO("document " << bad);
    ReadReport const rejected = load(bad, light, options);
    CHECK_FALSE(rejected.ok());
    REQUIRE_FALSE(rejected.issues.empty());
    CHECK(describe(rejected.issues[0]) == R"($["$version"]: the version must be a whole number from 1)");
  }
  // The largest number that is still a version is only too new.
  CHECK(describe(load(R"({"$version": 4294967295})", light, options).issues[0]) ==
        R"($["$version"]: the data of test.Light is version 4294967295, newer than the 3 this build reads)");

  // Older, and nobody to migrate it.
  report = load(R"({"$version": 1, "intensity": 5})", light);
  CHECK_FALSE(report.ok());
  CHECK(report.issues[0].message.find("no registry with migrations was given") != std::string::npos);
  CHECK(light.channel == 99);

  // A step missing from the registry.
  TypeRegistry gaps;
  REQUIRE(gaps.add<Light>());
  gaps.addMigration("test.Light", 2, [](Value &, std::string &) { return true; });
  options.registry = &gaps;
  report = load(R"({"$version": 1, "intensity": 5})", light, options);
  CHECK_FALSE(report.ok());
  CHECK(report.issues[0].message == "there is no migration of test.Light from version 1 to 2");
}

TEST_CASE("a_migration_that_fails_or_breaks_the_object_stops_the_read_of_that_struct") {
  LightMigrations migrations;
  ReadOptions options;
  options.registry = &migrations.registry;
  Light light;
  light.intensity = 4;
  ReadReport report = load(R"({"$version": 1, "name": "no intensity here"})", light, options);
  CHECK_FALSE(report.ok());
  CHECK(report.issues[0].message ==
        "the migration of test.Light from version 1 to 2 failed: there is no integer intensity to scale");
  CHECK(light.intensity == 4.0f);
  CHECK(light.label.empty());
  CHECK(migrations.secondStep == 0);

  TypeRegistry breaking;
  REQUIRE(breaking.add<Light>());
  breaking.addMigration("test.Light", 1, [](Value &object, std::string &) {
    object = Value::integer(1);
    return true;
  });
  options.registry = &breaking;
  report = load(R"({"$version": 1})", light, options);
  CHECK_FALSE(report.ok());
  CHECK(report.issues[0].message.find("left something that is not an object") != std::string::npos);
}

TEST_CASE("migrating_leaves_the_document_it_was_read_from_untouched") {
  LightMigrations migrations;
  ReadOptions options;
  options.registry = &migrations.registry;
  Value const document = *parseJson(R"({"$version": 1, "intensity": 5})");
  Value const copy = document;
  Light light;
  CHECK(fromValue(document, light, options).ok());
  CHECK(document == copy);
}

TEST_CASE("a_map_of_structs_reads_each_entry_with_the_structs_own_defaults") {
  std::map<std::string, Stack> keyed;
  CHECK(fromValue(*parseJson(R"({"first": {"item": "a"}, "second": {"count": 5}})"), keyed).ok());
  CHECK(keyed.size() == 2);
  CHECK(keyed.at("second").count == 5);
  CHECK(keyed.at("second").item == "air");
}

// ---- Things the shared fixtures cannot show ------------------------------------------------------------------------

namespace {

constexpr std::size_t manyCount = 70;

struct Many {
  std::array<std::int32_t, manyCount> values{};
};

/** A struct of 70 int fields made by hand: the reader keeps its "already set" marks in one word up to 64 fields. */
TypeDesc const &manyType() {
  static std::vector<std::string> names = [] {
    std::vector<std::string> made;
    for (std::size_t i = 0; i < manyCount; ++i) {
      made.push_back("f" + std::to_string(i));
    }
    return made;
  }();
  static std::array<FieldDesc, manyCount> fields;
  static StructDesc desc;
  static TypeDesc type = [] {
    for (std::size_t i = 0; i < manyCount; ++i) {
      fields[i].name = names[i];
      fields[i].offset = static_cast<std::uint32_t>(i * sizeof(std::int32_t));
      fields[i].type = &typeOf<std::int32_t>;
    }
    desc = StructDesc{"test.Many", 1, sizeof(Many), std::span<FieldDesc const>(fields)};
    TypeDesc made;
    made.kind = Kind::Struct;
    made.size = sizeof(Many);
    made.structure = []() noexcept -> StructDesc const & { return desc; };
    return made;
  }();
  return type;
}

} // namespace

TEST_CASE("a_struct_of_more_than_64_fields_is_read_and_a_repeated_key_in_it_is_caught") {
  Value document = Value::object();
  for (std::size_t i = 0; i < manyCount; ++i) {
    document.set("f" + std::to_string(i), Value::integer(static_cast<std::int64_t>(i) * 10));
  }
  Many many;
  ReadReport report = readObject(manyType(), &many, document);
  CHECK(report.ok());
  CHECK(report.issues.empty());
  for (std::size_t i = 0; i < manyCount; ++i) {
    CHECK(many.values[i] == static_cast<std::int32_t>(i) * 10);
  }

  // Values made by hand can repeat a key (a parser never lets one through): the first is used, the second reported.
  Value repeated = Value::object();
  Value::Object &members = *repeated.asObject();
  members.add("f69", Value::integer(1));
  members.add("f3", Value::integer(5));
  members.add("f69", Value::integer(2));
  Many other;
  report = readObject(manyType(), &other, repeated);
  CHECK(report.ok());
  CHECK(other.values[69] == 1);
  CHECK(other.values[3] == 5);
  REQUIRE(report.issues.size() == 1);
  CHECK(report.issues[0].severity == Severity::Warning);
  CHECK(report.issues[0].message.find("sets the field \"f69\" again") != std::string::npos);

  Value small = Value::object();
  small.asObject()->add("count", Value::integer(1));
  small.asObject()->add("count", Value::integer(2));
  Stack stack;
  report = fromValue(small, stack);
  CHECK(stack.count == 1);
  CHECK(report.warnings == 1);
}

TEST_CASE("the_depth_limit_counts_every_level_and_is_exact_for_writing_and_for_reading") {
  // Three nodes: a struct, its children, a struct, its children, a struct, its children (empty): levels 0 to 5.
  Node chain{"a", {Node{"b", {Node{"c", {}}}}}};
  WriteOptions write;
  write.maxDepth = 6;
  auto const value = toValue(chain, write);
  REQUIRE(value.has_value());
  write.maxDepth = 5;
  CHECK_FALSE(toValue(chain, write).has_value());

  ReadOptions read;
  read.maxDepth = 6;
  Node back;
  CHECK(fromValue(*value, back, read).ok());
  read.maxDepth = 5;
  Node refused;
  CHECK_FALSE(fromValue(*value, refused, read).ok());
}
