// Reaching one place inside an object by a path: `parsePath`, `formatPath`, `getValue` and `setValue`
// (`Serialization/Access.hpp`, Docs/adr/003-reflection-and-serialization.md).

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/Entity.hpp"
#include "Math/Random.hpp"
#include "Serialization/Access.hpp"
#include "Serialization/Registry.hpp"
#include "Support/EcsFixtures.hpp"
#include "Support/RandomValue.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;

namespace {

/** A struct with a blob, for the places a path cannot step into. */
struct Packet {
  std::vector<std::uint8_t> bytes;
  std::string name;
};
ENGINE_TYPE(Packet, "test.Packet", 1, ENGINE_FIELD(bytes), ENGINE_FIELD(name))

Value parsed(std::string_view text) {
  auto value = parseJson(text);
  REQUIRE(value.has_value());
  return std::move(*value);
}

template <class T> Value whole(T const &object) {
  auto value = toValue(object);
  REQUIRE(value.has_value());
  return std::move(*value);
}

template <class T> Value at(T const &object, std::string_view path) {
  auto value = getValue(object, path);
  INFO("path " << path);
  REQUIRE(value.has_value());
  return std::move(*value);
}

Path steps(std::string_view text) {
  auto path = parsePath(text);
  INFO("path " << text);
  REQUIRE(path.has_value());
  return std::move(*path);
}

/** An `Everything` with something in every container, so that every kind of step has somewhere to go. */
Everything sample() {
  Everything e;
  e.flag = true;
  e.i8 = -7;
  e.i32 = 123456;
  e.u8 = 200;
  e.f32 = 0.1f;
  e.f64 = 2.5;
  e.text = "hello";
  e.stack = Stack{"air", 1};
  e.stacks = {Stack{"stone", 64}, Stack{"dirt", 8}};
  e.triple = {1, 2, 3};
  e.maybe = Stack{"gold", 3};
  e.counts = {{"a", 1}, {"odd key", 2}};
  e.position = {1.0f, 2.0f, 3.0f};
  return e;
}

/** The first problem of a get that must fail. */
template <class T> Issue failureOf(T const &object, std::string_view path) {
  auto value = getValue(object, path);
  INFO("path " << path);
  REQUIRE_FALSE(value.has_value());
  return value.error();
}

/** A context with a fixed numbering: entity i of the document is `known[i]`. */
class Numbering final : public ReferenceContext {
public:
  std::vector<ecs::Entity> known;

  std::expected<std::optional<std::uint64_t>, std::string> writeEntity(std::uint64_t handle) override {
    for (std::size_t i = 0; i < known.size(); ++i) {
      if (std::bit_cast<std::uint64_t>(known[i]) == handle) {
        return std::optional<std::uint64_t>(i);
      }
    }
    return std::unexpected(std::string("nobody numbered this entity"));
  }

  std::expected<std::uint64_t, std::string> readEntity(std::uint64_t number) override {
    if (number >= known.size()) {
      return std::unexpected("no entity " + std::to_string(number));
    }
    return std::bit_cast<std::uint64_t>(known[static_cast<std::size_t>(number)]);
  }

  void noteAsset(std::string const &) override {}
};

/** Places of an `Everything` of every shape: a whole, scalars, nested, elements, an optional, a map, vectors. */
constexpr std::array<std::string_view, 27> everythingPaths{
    "$",          "$.flag",     "$.i8",         "$.i64",      "$.u64",        "$.f32",          "$.f64",
    "$.text",     "$.mode",     "$.signedMode", "$.huge",     "$.stack",      "$.stack.count",  "$.stack.item",
    "$.stacks",   "$.stacks[0]", "$.triple",    "$.triple[1]", "$.maybe",     "$.maybe.item",   "$.counts",
    "$.position", "$.position[2]", "$.exact",   "$.exact[0]", "$.rotation",   "$.rotation[3]"};

} // namespace

TEST_CASE("a_path_is_a_dollar_then_names_quoted_names_and_indexes") {
  CHECK(steps("$").empty());
  CHECK(steps("$.stacks[2].item") == Path{PathStep::name("stacks"), PathStep::at(2), PathStep::name("item")});
  CHECK(steps("$.a_1.B") == Path{PathStep::name("a_1"), PathStep::name("B")});
  CHECK(steps("$.Azaz_AZ09.a0") == Path{PathStep::name("Azaz_AZ09"), PathStep::name("a0")});
  CHECK(steps("$[0][9]") == Path{PathStep::at(0), PathStep::at(9)});
  CHECK(steps("$[\"odd name\"]") == Path{PathStep::name("odd name")});
  CHECK(steps(R"($["a\"b\\c"])") == Path{PathStep::name("a\"b\\c")});
  CHECK(steps(R"($[""])") == Path{PathStep::name("")});
  CHECK(steps(R"($["1"][0])") == Path{PathStep::name("1"), PathStep::at(0)});
  CHECK(steps("$[007]") == Path{PathStep::at(7)});
  CHECK(steps("$[18446744073709551615]") == Path{PathStep::at(std::numeric_limits<std::size_t>::max())});
  CHECK(steps("$[\"\xC3\xA9\"]") == Path{PathStep::name("\xC3\xA9")}); // UTF-8 goes through as it is
}

TEST_CASE("the_text_of_a_path_reads_back_to_the_same_path_for_any_name_that_can_be_shown") {
  constexpr std::array<std::string_view, 12> pieces{"abc", "x_1", "1",   "a b", "quote\"", "back\\slash",
                                                    "",     "é€😀", "9lives", "a.b", "[0]",  "$"};
  math::Stream rng(21, 2);
  for (int i = 0; i < 500; ++i) {
    Path path;
    for (std::uint32_t n = rng.below(7u); n > 0; --n) {
      if (rng.below(3u) == 0) {
        path.push_back(PathStep::at(rng.below(1000u)));
      } else {
        std::string key;
        for (std::uint32_t p = rng.below(3u); p > 0; --p) {
          key += pieces[rng.below(static_cast<std::uint32_t>(pieces.size()))];
        }
        path.push_back(PathStep::name(std::move(key)));
      }
    }
    std::string const text = formatPath(path);
    INFO("path " << text);
    auto const back = parsePath(text);
    REQUIRE(back.has_value());
    CHECK(*back == path);
  }
  CHECK(formatPath({}) == "$");
  CHECK(formatPath(Path{PathStep::name("a"), PathStep::at(3), PathStep::name("b c")}) == "$.a[3][\"b c\"]");
}

TEST_CASE("a_name_the_issues_would_shorten_or_hide_is_not_read_back_as_the_same_name") {
  std::string const longName(60, 'k');
  auto const back = parsePath(formatPath(Path{PathStep::name(longName)}));
  REQUIRE(back.has_value());
  REQUIRE(back->size() == 1);
  CHECK((*back)[0].key == longName.substr(0, 40) + "...");
  Path const control{PathStep::name("a\x01" "b")};
  CHECK(formatPath(control) == "$[\"a?b\"]");
}

TEST_CASE("a_path_that_is_not_one_says_the_byte_where_it_goes_wrong") {
  struct Case {
    std::string_view text;
    std::size_t offset;
    std::string_view message;
  };
  std::string const sixtyFive = [] {
    std::string text = "$";
    for (int i = 0; i < 65; ++i) {
      text += "[0]";
    }
    return text;
  }();
  Case const cases[] = {
      {"", 0, "starts with $"},
      {"a.b", 0, "starts with $"},
      {"$x", 1, "expected '.' or '[', found 'x'"},
      {"$.a b", 3, "expected '.' or '[', found the byte 0x20"},
      {"$\xC3\xA9", 1, "found the byte 0xC3"},
      {"$.", 2, "expected a field name after '.'"},
      {"$.a.", 4, "expected a field name after '.'"},
      {"$.a..b", 4, "expected a field name after '.'"},
      {"$.1a", 2, "cannot start with a digit"},
      {"$[", 2, "expected an index or a quoted name after '['"},
      {"$[]", 2, "expected an index or a quoted name after '['"},
      {"$[x]", 2, "expected an index or a quoted name after '['"},
      {"$[-1]", 2, "expected an index or a quoted name after '['"},
      {"$[1", 3, "expected ']'"},
      {"$[1x]", 3, "expected ']'"},
      {"$[\"a\"", 5, "expected ']'"},
      {"$[\"a\"x]", 5, "expected ']'"},
      {"$[\"a", 4, "not closed"},
      {"$[\"", 3, "not closed"},
      {"$[\"a\\", 4, "only \\\" and \\\\ can follow a backslash"},
      {"$[\"a\\n\"]", 4, "only \\\" and \\\\ can follow a backslash"},
      {"$[\"a\x01\"]", 4, "control character"},
      {"$[\"a\x7F\"]", 4, "control character"},
      {"$[\"a\x1F\"]", 4, "control character"},
      {"$\x7F", 1, "found the byte 0x7F"},
      {"$\x7E", 1, "found '~'"},
      {"$!", 1, "found '!'"},
      {"$[18446744073709551616]", 2, "too large"},
      {"$[99999999999999999999999]", 2, "too large"},
  };
  for (Case const &c : cases) {
    INFO("path " << c.text);
    auto const result = parsePath(c.text);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().offset == c.offset);
    CHECK(result.error().severity == Severity::Error);
    CHECK(result.error().path.empty());
    CHECK(result.error().message.find(c.message) != std::string::npos);
  }
  auto const tooLong = parsePath(sixtyFive);
  REQUIRE_FALSE(tooLong.has_value());
  CHECK(tooLong.error().offset == 1 + 64 * 3);
  CHECK(tooLong.error().message.find("at most 64 steps") != std::string::npos);
  CHECK(parsePath(sixtyFive.substr(0, 1 + 64 * 3)).has_value()); // 64 steps are fine
}

TEST_CASE("a_path_reaches_a_field_an_element_a_map_entry_and_through_an_optional") {
  Everything const e = sample();
  CHECK(at(e, "$") == whole(e));
  CHECK(at(e, "$.i32") == Value::integer(123456));
  CHECK(at(e, "$.i8") == Value::integer(-7));
  CHECK(at(e, "$.flag") == Value::boolean(true));
  CHECK(at(e, "$.text") == Value::string("hello"));
  CHECK(at(e, "$.f32") == Value::real(0.1));
  CHECK(at(e, "$.mode") == Value::string("Slow"));
  CHECK(at(e, "$.stack.item") == Value::string("air"));
  CHECK(at(e, "$.stack") == whole(e.stack));
  CHECK(at(e, "$.stacks") == whole(e.stacks));
  CHECK(at(e, "$.stacks[1]") == whole(e.stacks[1]));
  CHECK(at(e, "$.stacks[1].count") == Value::integer(8));
  CHECK(at(e, "$.triple[2]") == Value::integer(3));
  CHECK(at(e, "$.position[1]") == Value::real(2.0));
  CHECK(at(e, "$.counts.a") == Value::integer(1));
  CHECK(at(e, R"($.counts["odd key"])") == Value::integer(2));
  CHECK(at(e, "$.counts") == whole(e.counts));
  CHECK(at(e, "$.maybe") == whole(*e.maybe)); // the optional itself is its value
  CHECK(at(e, "$.maybe.item") == Value::string("gold")); // and a step goes through it
  Everything empty;
  CHECK(at(empty, "$.maybe").isNull());
  CHECK(getValue(typeOf<Everything>(), &e, steps("$.stacks[0].item")).value() == Value::string("stone"));
}

TEST_CASE("a_step_that_leads_nowhere_names_the_place_and_why") {
  struct Case {
    std::string_view path;
    std::string_view where;
    std::string_view message;
  };
  Everything e = sample();
  e.maybe.reset();
  Case const cases[] = {
      {"$.nope", "$.nope", "test.Everything has no field \"nope\""},
      {"$.stack.nope", "$.stack.nope", "test.Stack has no field \"nope\""},
      {"$[0]", "$[0]", "a struct is addressed by a field name, not by an index"},
      {"$.stacks.x", "$.stacks.x", "a sequence is addressed by an index, not by a name"},
      {"$.stacks[2]", "$.stacks[2]", "the sequence has 2 elements, so there is no element 2"},
      {"$.stacks[99].item", "$.stacks[99]", "the sequence has 2 elements, so there is no element 99"},
      {"$.triple[3]", "$.triple[3]", "the array has 3 elements, so there is no element 3"},
      {"$.triple.x", "$.triple.x", "a fixed array is addressed by an index, not by a name"},
      {"$.position.x", "$.position.x", "a fixed array is addressed by an index, not by a name"},
      {"$.counts.zz", "$.counts.zz", "the map has no entry \"zz\""},
      {"$.counts[0]", "$.counts[0]", "a map is addressed by a key, not by an index"},
      {"$.i32.x", "$.i32.x", "cannot step into an integer"},
      {"$.u8[0]", "$.u8[0]", "cannot step into an integer"},
      {"$.flag.x", "$.flag.x", "cannot step into a bool"},
      {"$.f32.x", "$.f32.x", "cannot step into a real number"},
      {"$.text[0]", "$.text[0]", "cannot step into a string"},
      {"$.mode.x", "$.mode.x", "cannot step into an enum"},
      {"$.maybe.item", "$.maybe.item", "this is inside an optional that holds nothing"},
      {"$.maybe[0]", "$.maybe[0]", "this is inside an optional that holds nothing"},
  };
  for (Case const &c : cases) {
    INFO("path " << c.path);
    Issue const issue = failureOf(e, c.path);
    CHECK(issue.path == c.where);
    CHECK(issue.message.find(c.message) != std::string::npos);
    CHECK(issue.severity == Severity::Error);
  }
  Packet packet;
  packet.bytes = {1, 2, 3};
  CHECK(failureOf(packet, "$.bytes[0]").message.find("cannot step into a blob") != std::string::npos);
  CHECK(at(packet, "$.bytes").isBytes());
}

TEST_CASE("a_step_into_something_with_no_parts_names_its_kind_exactly") {
  using namespace ecsfixtures;
  Everything const e = sample();
  CHECK(failureOf(e, "$.flag.x").message == "cannot step into a bool");
  CHECK(failureOf(e, "$.i8.x").message == "cannot step into an integer");
  CHECK(failureOf(e, "$.u8.x").message == "cannot step into an integer");
  CHECK(failureOf(e, "$.f32.x").message == "cannot step into a real number");
  CHECK(failureOf(e, "$.text.x").message == "cannot step into a string");
  CHECK(failureOf(e, "$.mode.x").message == "cannot step into an enum");
  CHECK(failureOf(Target{}, "$.who.x").message == "cannot step into an entity reference");
  CHECK(failureOf(Sprite{}, "$.texture.x").message == "cannot step into an asset path");
  CHECK(failureOf(Packet{}, "$.bytes.x").message == "cannot step into a blob");
}

TEST_CASE("a_field_under_its_former_name_is_not_a_place_but_the_error_says_what_it_is_now_called") {
  Light light;
  light.label = "lamp";
  CHECK(at(light, "$.label") == Value::string("lamp"));
  Issue const issue = failureOf(light, "$.name");
  CHECK(issue.path == "$.name");
  CHECK(issue.message.find("\"name\": that is a former name of \"label\"") != std::string::npos);
  CHECK(failureOf(light, "$.title").message.find("former name of \"label\"") != std::string::npos);
  CHECK(failureOf(light, "$.other").message.find("former name") == std::string::npos);
  // The unused slots of the list of former names are empty, and an empty name is not one of them.
  CHECK(failureOf(light, R"($[""])").message.find("former name") == std::string::npos);
}

TEST_CASE("a_long_name_in_a_message_is_cut_at_forty_bytes") {
  Everything e = sample();
  std::string const longName(100, 'k');
  std::string const shown(40, 'k');
  std::string const field = failureOf(e, "$." + longName).message;
  CHECK(field.find("has no field \"" + shown + "\"") != std::string::npos);
  std::string const entry = failureOf(e, "$.counts." + longName).message;
  CHECK(entry.find("the map has no entry \"" + shown + "\"") != std::string::npos);
}

TEST_CASE("a_path_that_is_not_text_of_a_path_is_the_error_of_the_text_not_of_the_object") {
  Everything const e = sample();
  Issue const issue = failureOf(e, "$.stack.");
  CHECK(issue.offset == 8);
  CHECK(issue.path.empty());
  Stack stack;
  SetResult const result = setValue(stack, "stack", Value::integer(1));
  CHECK_FALSE(result.applied);
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].offset == 0);
  CHECK(result.report.errors == 1);
}

TEST_CASE("a_value_that_cannot_be_written_is_an_error_at_its_whole_path_from_the_root") {
  Everything e = sample();
  e.position.y = std::numeric_limits<float>::quiet_NaN();
  CHECK(at(e, "$.position[0]") == Value::real(1.0));
  CHECK(failureOf(e, "$.position[1]").path == "$.position[1]");
  CHECK(failureOf(e, "$.position").path == "$.position[1]");
  CHECK(failureOf(e, "$").path == "$.position[1]");
  e.stacks[1].item = "bad \xC3"; // a Value can hold any bytes: this one is fine to get
  CHECK(at(e, "$.stacks[1].item").isString());
}

TEST_CASE("setting_a_field_changes_only_that_field_and_hands_back_what_was_there") {
  Everything e = sample();
  Everything const before = e;
  SetResult const result = setValue(e, "$.stack.item", Value::string("stone"));
  CHECK(result.applied);
  CHECK(result.report.ok());
  CHECK(result.report.issues.empty());
  CHECK(result.previous == Value::string("air"));
  CHECK(e.stack.item == "stone");
  CHECK(e.stack.count == before.stack.count);
  CHECK(e.text == before.text);
  CHECK(e.stacks.size() == before.stacks.size());

  SetResult const undone = setValue(e, "$.stack.item", result.previous);
  CHECK(undone.applied);
  CHECK(undone.previous == Value::string("stone"));
  CHECK(e.stack.item == "air");
}

TEST_CASE("an_edit_and_its_undo_leave_every_bit_as_it_was_for_a_place_of_every_shape") {
  math::Stream rng(77, 5);
  int edits = 0;
  for (int i = 0; i < 400; ++i) {
    Everything object = randomEverything(rng);
    Everything const donor = randomEverything(rng);
    std::string_view const path = everythingPaths[rng.below(static_cast<std::uint32_t>(everythingPaths.size()))];
    auto const oldValue = getValue(object, path);
    auto const newValue = getValue(donor, path);
    if (!oldValue || !newValue) {
      continue; // an element or an optional that this random object does not have
    }
    INFO("round " << i << ", path " << path);
    Value const before = whole(object);
    SetResult const result = setValue(object, path, *newValue);
    REQUIRE(result.applied);
    CHECK(result.report.ok());
    CHECK(result.previous == *oldValue);
    CHECK(at(object, path) == *newValue);
    if (path != "$") {
      // Every member of the object that is not the one the path goes through is untouched.
      std::string const top = steps(path).front().key;
      Value const now = whole(object);
      Value::Object const &members = *now.asObject();
      for (std::size_t m = 0; m < members.size(); ++m) {
        if (members.key(m) != top) {
          CHECK(members.value(m) == *before.find(members.key(m)));
        }
      }
    }
    SetResult const undone = setValue(object, path, result.previous);
    REQUIRE(undone.applied);
    CHECK(whole(object) == before);
    ++edits;
  }
  CHECK(edits > 250);
}

TEST_CASE("an_edit_that_fails_half_way_puts_back_what_it_had_already_written") {
  Everything e = sample();
  Value const before = whole(e);
  struct Case {
    std::string_view path;
    std::string_view value;
    std::string_view where;
  };
  Case const cases[] = {
      // The first field is good, the second does not fit: the struct must not keep the first.
      {"$.stack", R"({"item": "new", "count": 999})", "$.stack.count"},
      {"$.stacks", R"([{"item": "a"}, {"count": -1}])", "$.stacks[1].count"},
      {"$.counts", R"({"a": 5, "b": "x"})", "$.counts.b"},
      {"$.maybe", R"({"item": "x", "count": 999})", "$.maybe.count"},
      {"$.maybe.item", "17", "$.maybe.item"},
      {"$.i8", "300", "$.i8"},
      {"$.position", "[1, 2]", "$.position"},
      {"$.triple", R"([1, 2, "x"])", "$.triple[2]"},
      {"$.stack", R"("not a struct")", "$.stack"},
      {"$", R"({"flag": false, "i32": 5, "i8": 1000})", "$.i8"},
      {"$.mode", R"("Nope")", "$.mode"},
  };
  for (Case const &c : cases) {
    INFO("path " << c.path << ", value " << c.value);
    SetResult const result = setValue(e, c.path, parsed(c.value));
    CHECK_FALSE(result.applied);
    CHECK(result.previous.isNull());
    CHECK_FALSE(result.report.ok());
    REQUIRE_FALSE(result.report.issues.empty());
    CHECK(result.report.issues[0].path == c.where);
    CHECK(whole(e) == before);
  }
  Everything empty;
  Value const emptyBefore = whole(empty);
  SetResult const result = setValue(empty, "$.maybe", parsed(R"({"item": "x", "count": 999})"));
  CHECK_FALSE(result.applied);
  CHECK_FALSE(empty.maybe.has_value()); // an optional that was empty is empty again
  CHECK(whole(empty) == emptyBefore);
}

TEST_CASE("a_warning_does_not_stop_an_edit_and_its_path_is_from_the_root") {
  Everything e = sample();
  SetResult const result = setValue(e, "$.stack", parsed(R"({"item": "x", "nope": 1})"));
  CHECK(result.applied);
  CHECK(result.report.ok());
  CHECK(result.report.warnings == 1);
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].severity == Severity::Warning);
  CHECK(result.report.issues[0].path == "$.stack.nope");
  CHECK(e.stack.item == "x");
  CHECK(e.stack.count == 1); // not named: kept
}

TEST_CASE("a_sequence_or_map_is_set_whole_and_an_entry_that_is_not_there_cannot_be_reached") {
  Everything e = sample();
  SetResult const grown = setValue(e, "$.counts", parsed(R"({"a": 1, "b": 2, "c": 3})"));
  CHECK(grown.applied);
  CHECK(e.counts.size() == 3);
  CHECK(grown.previous == whole(std::map<std::string, std::int32_t>{{"a", 1}, {"odd key", 2}}));
  SetResult const missing = setValue(e, "$.counts.d", Value::integer(4));
  CHECK_FALSE(missing.applied);
  CHECK(e.counts.size() == 3);
  REQUIRE(missing.report.issues.size() == 1);
  CHECK(missing.report.issues[0].path == "$.counts.d");

  SetResult const shorter = setValue(e, "$.stacks", parsed(R"([{"item": "only"}])"));
  CHECK(shorter.applied);
  REQUIRE(e.stacks.size() == 1);
  CHECK(e.stacks[0].item == "only");
  CHECK(e.stacks[0].count == 1); // a new element starts from the struct's defaults
  CHECK(setValue(e, "$.stacks[1]", parsed(R"({"item": "x"})")).applied == false);
  CHECK(e.stacks.size() == 1);
}

TEST_CASE("an_optional_is_set_to_a_value_or_to_null_and_a_step_through_an_empty_one_is_refused") {
  Everything e = sample();
  SetResult const cleared = setValue(e, "$.maybe", Value());
  CHECK(cleared.applied);
  CHECK_FALSE(e.maybe.has_value());
  CHECK(cleared.previous == whole(Stack{"gold", 3}));

  SetResult const through = setValue(e, "$.maybe.item", Value::string("x"));
  CHECK_FALSE(through.applied);
  CHECK_FALSE(e.maybe.has_value());
  REQUIRE(through.report.issues.size() == 1);
  CHECK(through.report.issues[0].path == "$.maybe.item");

  SetResult const restored = setValue(e, "$.maybe", cleared.previous);
  CHECK(restored.applied);
  CHECK(restored.previous.isNull()); // there was nothing
  REQUIRE(e.maybe.has_value());
  CHECK(e.maybe->item == "gold");
  SetResult const inner = setValue(e, "$.maybe.count", Value::integer(9));
  CHECK(inner.applied);
  CHECK(inner.previous == Value::integer(3));
  CHECK(e.maybe->count == 9);
}

TEST_CASE("a_place_that_cannot_be_reached_is_not_changed_and_the_report_says_why") {
  Everything e = sample();
  Value const before = whole(e);
  for (std::string_view const path : {"$.nope", "$.stacks[9]", "$.i32.x", "$.counts.zz", "$.triple[3]"}) {
    INFO("path " << path);
    SetResult const result = setValue(e, path, Value::integer(1));
    CHECK_FALSE(result.applied);
    CHECK(result.previous.isNull());
    CHECK(result.report.errors == 1);
    CHECK(result.report.warnings == 0);
    REQUIRE(result.report.issues.size() == 1);
    CHECK(result.report.issues[0].path.starts_with(path.substr(0, 4)));
    CHECK(whole(e) == before);
  }
}

TEST_CASE("a_place_that_cannot_be_written_as_it_is_now_is_not_edited_because_it_could_not_be_undone") {
  Everything e = sample();
  e.position.y = std::numeric_limits<float>::quiet_NaN();
  SetResult const refused = setValue(e, "$.position", parsed("[7, 8, 9]"));
  CHECK_FALSE(refused.applied);
  CHECK(refused.previous.isNull());
  REQUIRE(refused.report.issues.size() == 1);
  CHECK(refused.report.issues[0].path == "$.position[1]");
  CHECK(refused.report.issues[0].message.find("could not be undone") != std::string::npos);
  CHECK(e.position.x == 1.0f);
  CHECK(std::isnan(e.position.y));
  CHECK(e.position.z == 3.0f);
  // A place beside it is fine: only the place being edited has to be writable.
  SetResult const beside = setValue(e, "$.position[0]", Value::real(4.0));
  CHECK(beside.applied);
  CHECK(e.position.x == 4.0f);
  CHECK(std::isnan(e.position.y));
}

TEST_CASE("an_entity_is_edited_as_its_number_in_the_context_and_an_undo_puts_the_same_handle_back") {
  using namespace ecsfixtures;
  Numbering numbering;
  numbering.known = {ecs::Entity{3, 1}, ecs::Entity{4, 2}, ecs::Entity{5, 1}};
  ReadOptions options;
  options.references = &numbering;

  Target target{numbering.known[0]};
  SetResult const result = setValue(target, "$.who", Value::integer(2), options);
  CHECK(result.applied);
  CHECK(result.previous.asUInt64().value_or(99) == 0u); // the old handle, as its number
  CHECK(target.who == numbering.known[2]);
  SetResult const undone = setValue(target, "$.who", result.previous, options);
  CHECK(undone.applied);
  CHECK(target.who == numbering.known[0]);
  CHECK(setValue(target, "$.who", Value(), options).applied);
  CHECK(target.who.isNull());

  // A sequence of them that fails on its last element is put back from the numbers it was written as.
  Chain chain;
  chain.links = {numbering.known[0], numbering.known[1]};
  chain.backup = numbering.known[2];
  SetResult const bad = setValue(chain, "$.links", parsed("[2, 7]"), options);
  CHECK_FALSE(bad.applied);
  REQUIRE(bad.report.issues.size() == 1);
  CHECK(bad.report.issues[0].path == "$.links[1]");
  REQUIRE(chain.links.size() == 2);
  CHECK(chain.links[0] == numbering.known[0]);
  CHECK(chain.links[1] == numbering.known[1]);
  CHECK(chain.backup == numbering.known[2]);
}

TEST_CASE("without_a_context_only_the_null_entity_can_be_edited_and_a_live_one_cannot_be_undone") {
  using namespace ecsfixtures;
  Target none;
  SetResult const fine = setValue(none, "$.who", Value());
  CHECK(fine.applied);
  CHECK(fine.previous.isNull());
  SetResult const number = setValue(none, "$.who", Value::integer(0));
  CHECK_FALSE(number.applied);
  CHECK(none.who.isNull());

  Target live{ecs::Entity{3, 1}};
  SetResult const refused = setValue(live, "$.who", Value());
  CHECK_FALSE(refused.applied);
  REQUIRE(refused.report.issues.size() == 1);
  CHECK(refused.report.issues[0].path == "$.who");
  CHECK(refused.report.issues[0].message.find("could not be undone") != std::string::npos);
  CHECK(live.who == ecs::Entity{3, 1});
  CHECK(failureOf(live, "$.who.index").message.find("cannot step into an entity reference") != std::string::npos);
}

TEST_CASE("an_asset_path_is_a_string_place_that_cannot_be_stepped_into") {
  using namespace ecsfixtures;
  Sprite sprite;
  CHECK(at(sprite, "$.texture").isNull()); // an empty path is null
  SetResult const set = setValue(sprite, "$.texture", Value::string("Textures/stone.png"));
  CHECK(set.applied);
  CHECK(set.previous.isNull());
  CHECK(sprite.texture.path == "Textures/stone.png");
  CHECK(failureOf(sprite, "$.texture.x").message.find("cannot step into an asset path") != std::string::npos);
  SetResult const extras = setValue(sprite, "$.extras", parsed(R"(["a.png", "b.png"])"));
  CHECK(extras.applied);
  CHECK(at(sprite, "$.extras[1]") == Value::string("b.png"));
  CHECK(setValue(sprite, "$.texture", set.previous).applied);
  CHECK(sprite.texture.empty());
}

TEST_CASE("an_old_version_of_a_struct_set_at_a_place_is_migrated_by_the_registry_of_the_options") {
  TypeRegistry registry;
  REQUIRE(registry.add<Room>());
  registry.addMigration("test.Light", 1, [](Value &object, std::string &) {
    object.set("intensity", Value::real(7.5));
    return true;
  });
  registry.addMigration("test.Light", 2, [](Value &, std::string &) { return true; });
  Room room;
  room.lights.resize(2);
  Value const old = parsed(R"({"$version": 1, "label": "old"})");

  ReadOptions options;
  options.registry = &registry;
  SetResult const migrated = setValue(room, "$.lights[1]", old, options);
  CHECK(migrated.applied);
  CHECK(room.lights[1].intensity == 7.5f);
  CHECK(room.lights[1].label == "old");
  CHECK(room.lights[0].intensity == 1.0f);

  Room other;
  other.lights.resize(1);
  Value const before = whole(other);
  SetResult const refused = setValue(other, "$.lights[0]", old); // no registry: an old version cannot be read
  CHECK_FALSE(refused.applied);
  REQUIRE_FALSE(refused.report.issues.empty());
  CHECK(refused.report.issues[0].path.starts_with("$.lights[0]"));
  CHECK(whole(other) == before);
}

TEST_CASE("the_options_of_the_read_apply_to_an_edit_the_issue_limit_and_the_memory_budget") {
  Everything e = sample();
  Value const before = whole(e);
  ReadOptions options;
  options.maxIssues = 2;
  SetResult const many = setValue(e, "$.stacks", parsed(R"([{"count": -1}, {"count": -2}, {"count": -3}, {"count": -4}])"),
                                  options);
  CHECK_FALSE(many.applied);
  CHECK(many.report.issues.size() == 2);
  CHECK(many.report.errors == 4);
  CHECK(many.report.suppressed() == 2);
  CHECK(many.report.issues[1].path == "$.stacks[1].count");
  CHECK(whole(e) == before);

  // The budget limits what a value may make, not what an edit puts back: the old contents come back even when they are
  // larger than the budget the value was read under.
  // Two stacks are 80 bytes of elements, over the 64 the edit may make; one stack, with a count that does not fit, is under.
  ReadOptions tight;
  tight.maxBytes = 64;
  SetResult const big = setValue(e, "$.stacks", parsed(R"([{"item": "a", "count": -1}])"), tight);
  REQUIRE_FALSE(big.report.issues.empty());
  CHECK(big.report.issues[0].path == "$.stacks[0].count");
  CHECK_FALSE(big.applied);
  CHECK(whole(e) == before);
}

TEST_CASE("a_path_may_be_built_in_code_and_a_deep_path_is_followed_to_the_end") {
  Node root;
  Node *tip = &root;
  Path path;
  for (int depth = 0; depth < 30; ++depth) {
    tip->children.resize(1);
    tip = &tip->children[0];
    path.push_back(PathStep::name("children"));
    path.push_back(PathStep::at(0));
  }
  tip->name = "deep";
  path.push_back(PathStep::name("name"));
  // 61 steps, under the path's limit of 64.
  auto const value = getValue(typeOf<Node>(), &root, path);
  REQUIRE(value.has_value());
  CHECK(*value == Value::string("deep"));
  SetResult const set = setValue(typeOf<Node>(), &root, path, Value::string("changed"));
  CHECK(set.applied);
  CHECK(set.previous == Value::string("deep"));
  CHECK(tip->name == "changed");
  CHECK(formatPath(path).starts_with("$.children[0].children[0]"));

  Path tooLong;
  for (int i = 0; i < 33; ++i) {
    tooLong.push_back(PathStep::name("children"));
    tooLong.push_back(PathStep::at(0));
  }
  auto const refused = getValue(typeOf<Node>(), &root, tooLong);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().message.find("at most 64 steps, this one has 66") != std::string::npos);
  SetResult const refusedSet = setValue(typeOf<Node>(), &root, tooLong, Value());
  CHECK_FALSE(refusedSet.applied);
  CHECK(refusedSet.report.errors == 1);
}

TEST_CASE("map_keys_with_quotes_backslashes_and_nothing_at_all_are_reached_by_their_quoted_names") {
  Everything e;
  e.counts = {{"a\"b", 1}, {"", 2}, {"back\\slash", 3}, {"é", 4}, {"9", 5}};
  for (auto const &[key, number] : e.counts) {
    std::string const text = formatPath(Path{PathStep::name("counts"), PathStep::name(key)});
    INFO("path " << text);
    CHECK(at(e, text) == Value::integer(number));
  }
  SetResult const set = setValue(e, R"($.counts["a\"b"])", Value::integer(10));
  CHECK(set.applied);
  CHECK(set.previous == Value::integer(1));
  CHECK(e.counts["a\"b"] == 10);
  CHECK(e.counts.size() == 5);
}

TEST_CASE("any_value_set_at_any_place_either_applies_and_undoes_exactly_or_leaves_the_object_alone") {
  math::Stream rng(404, 9);
  int applied = 0;
  int refused = 0;
  for (int i = 0; i < 1500; ++i) {
    Everything object = randomEverything(rng);
    std::string_view const path = everythingPaths[rng.below(static_cast<std::uint32_t>(everythingPaths.size()))];
    if (!getValue(object, path)) {
      continue;
    }
    Value const value = support::randomValue(rng);
    Value const before = whole(object);
    INFO("round " << i << ", path " << path);
    SetResult const result = setValue(object, path, value);
    if (result.applied) {
      ++applied;
      CHECK(result.report.ok());
      SetResult const undone = setValue(object, path, result.previous);
      CHECK(undone.applied);
      CHECK(whole(object) == before);
    } else {
      ++refused;
      CHECK_FALSE(result.report.ok());
      CHECK(whole(object) == before);
    }
  }
  CHECK(refused > 500);
  CHECK(applied > 50);
}

TEST_CASE("a_path_of_exactly_sixty_four_steps_is_followed_and_one_more_is_refused") {
  Node root;
  Node *tip = &root;
  Path path;
  for (int depth = 0; depth < 32; ++depth) {
    tip->children.resize(1);
    tip = &tip->children[0];
    path.push_back(PathStep::name("children"));
    path.push_back(PathStep::at(0));
  }
  tip->name = "tip";
  REQUIRE(path.size() == maxPathSteps);
  auto const value = getValue(typeOf<Node>(), &root, path);
  REQUIRE(value.has_value());
  CHECK(*value == whole(*tip));
  CHECK(setValue(typeOf<Node>(), &root, path, parsed(R"({"name": "set"})")).applied);
  CHECK(tip->name == "set");

  path.push_back(PathStep::name("name"));
  auto const refused = getValue(typeOf<Node>(), &root, path);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().message.find("at most 64 steps, this one has 65") != std::string::npos);
}

TEST_CASE("the_options_of_a_get_reach_the_walker_the_versions_and_the_numbering_of_entities") {
  using namespace ecsfixtures;
  Light light;
  light.label = "lamp";
  WriteOptions bare;
  bare.versions = false;
  auto const withoutVersion = getValue(light, "$", bare);
  REQUIRE(withoutVersion.has_value());
  CHECK(withoutVersion->find("$version") == nullptr);
  CHECK(withoutVersion->find("label") != nullptr);
  auto const withVersion = getValue(light, "$");
  REQUIRE(withVersion.has_value());
  CHECK(withVersion->find("$version") != nullptr);

  Numbering numbering;
  numbering.known = {ecs::Entity{3, 1}, ecs::Entity{4, 2}};
  Target target{numbering.known[1]};
  WriteOptions numbered;
  numbered.references = &numbering;
  auto const number = getValue(target, "$.who", numbered);
  REQUIRE(number.has_value());
  CHECK(number->asUInt64().value_or(99) == 1u);
  CHECK_FALSE(getValue(target, "$.who").has_value()); // without the context a live entity cannot be written
}

TEST_CASE("an_edit_is_written_and_read_within_the_depth_of_its_options_so_a_deep_place_is_refused_whole") {
  Node root;
  Node *tip = &root;
  for (int depth = 0; depth < 5; ++depth) {
    tip->children.resize(1);
    tip = &tip->children[0];
  }
  Value const before = whole(root);
  ReadOptions shallow;
  shallow.maxDepth = 3;
  SetResult const result = setValue(root, "$", parsed(R"({"name": "x"})"), shallow);
  CHECK_FALSE(result.applied);
  REQUIRE(result.report.issues.size() == 1);
  CHECK(result.report.issues[0].message.find("could not be undone") != std::string::npos);
  CHECK(result.report.issues[0].message.find("nested more than 3 levels deep") != std::string::npos);
  CHECK(root.name.empty());
  CHECK(whole(root) == before);

  // A struct, its sequence, an element and the element's field are four levels: the last one still fits in four.
  ReadOptions deep;
  deep.maxDepth = 4;
  Node leaf;
  SetResult const ok = setValue(leaf, "$", parsed(R"({"name": "x", "children": [{"name": "y"}]})"), deep);
  CHECK(ok.applied);
  SetResult const tooDeepValue = setValue(leaf, "$", parsed(R"({"children": [{"children": [{"children": [{}]}]}]})"), deep);
  CHECK_FALSE(tooDeepValue.applied);
  CHECK(leaf.name == "x"); // put back
  REQUIRE(leaf.children.size() == 1);
  CHECK(leaf.children[0].name == "y");
}

TEST_CASE("an_issue_limit_of_zero_keeps_no_issue_for_a_path_that_leads_nowhere_but_still_counts_it") {
  Everything e = sample();
  ReadOptions options;
  options.maxIssues = 0;
  SetResult const unreachable = setValue(e, "$.nope", Value::integer(1), options);
  CHECK_FALSE(unreachable.applied);
  CHECK(unreachable.report.issues.empty());
  CHECK(unreachable.report.errors == 1);
  SetResult const text = setValue(e, "nope", Value::integer(1), options);
  CHECK(text.report.issues.empty());
  CHECK(text.report.errors == 1);
  e.position.y = std::numeric_limits<float>::quiet_NaN();
  SetResult const unwritable = setValue(e, "$.position", parsed("[1, 2, 3]"), options);
  CHECK(unwritable.report.issues.empty());
  CHECK(unwritable.report.errors == 1);
}
