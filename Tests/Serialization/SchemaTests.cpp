// The JSON Schema written out of the descriptors (`Serialization/Schema.hpp`, Docs/adr/003-reflection-and-serialization.md),
// judged by a validator of the tests' own for the subset of the draft it writes (`Support/SchemaValidator.hpp`).

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Math/Random.hpp"
#include "Serialization/Access.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Schema.hpp"
#include "Support/EcsFixtures.hpp"
#include "Support/RandomValue.hpp"
#include "Support/SchemaValidator.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;

namespace {

/** Notes on fields that are references (an enum and a struct), which have to be wrapped. */
struct Painted {
  Mode mode = Mode::Slow;
  Stack stack;
};
ENGINE_TYPE(Painted, "test.Painted", 1, ENGINE_FIELD(mode).unit("none"),
            ENGINE_FIELD(stack).tooltip("painted.stack").readOnly())

struct Packet {
  std::vector<std::uint8_t> bytes;
};
ENGINE_TYPE(Packet, "test.Packet", 1, ENGINE_FIELD(bytes))

/** Places of an `Everything` document of every shape: a whole, scalars, nested, elements, an optional, a map, vectors. */
constexpr std::array<std::string_view, 27> everythingPlaces{
    "$",          "$.flag",     "$.i8",         "$.i64",      "$.u64",        "$.f32",          "$.f64",
    "$.text",     "$.mode",     "$.signedMode", "$.huge",     "$.stack",      "$.stack.count",  "$.stack.item",
    "$.stacks",   "$.stacks[0]", "$.triple",    "$.triple[1]", "$.maybe",     "$.maybe.item",   "$.counts",
    "$.position", "$.position[2]", "$.exact",   "$.exact[0]", "$.rotation",   "$.rotation[3]"};

JsonStyle compact() {
  JsonStyle style;
  style.pretty = false;
  return style;
}

std::string textOf(Value const &value) {
  auto text = writeJson(value, compact());
  REQUIRE(text.has_value());
  return *text;
}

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

/** The member of an object by a chain of keys: `member(schema, "definitions", "test.Stack")`. */
template <class... Keys> Value const &member(Value const &root, Keys... keys) {
  Value const *at = &root;
  for (std::string_view const key : {std::string_view(keys)...}) {
    at = at->find(key);
    INFO("key " << key);
    REQUIRE(at != nullptr);
  }
  return *at;
}

/** The place at a path inside a document, for changing it: the keys of objects and the indexes of arrays. */
Value *placeAt(Value &document, std::string_view path) {
  auto steps = parsePath(path);
  REQUIRE(steps.has_value());
  Value *at = &document;
  for (PathStep const &step : *steps) {
    if (step.isIndex) {
      Value::Array *elements = at->asArray();
      REQUIRE(elements != nullptr);
      REQUIRE(step.index < elements->size());
      at = &(*elements)[step.index];
    } else {
      at = at->find(step.key);
      REQUIRE(at != nullptr);
    }
  }
  return at;
}

/** An `Everything` with something in every container, so that every place has a value in its document. */
Everything full() {
  Everything e;
  e.flag = true;
  e.i8 = -7;
  e.f32 = 0.1f;
  e.text = "hello";
  e.stacks = {Stack{"stone", 64}, Stack{"dirt", 8}};
  e.maybe = Stack{"gold", 3};
  e.counts = {{"a", 1}};
  return e;
}

} // namespace

TEST_CASE("the_schema_of_a_small_struct_is_a_reference_beside_its_definition_and_its_text_is_pinned") {
  Value const schema = jsonSchemaOf<Stack>();
  CHECK(textOf(schema) ==
        R"({"$schema":"http://json-schema.org/draft-07/schema#","title":"test.Stack","$ref":"#/definitions/test.Stack",)"
        R"("definitions":{"test.Stack":{"type":"object","properties":{"$version":{"type":"integer","minimum":1,"maximum":1},)"
        R"("item":{"type":"string"},"count":{"type":"integer","minimum":0,"maximum":255}}}}})");
}

TEST_CASE("the_extras_of_a_field_are_notes_in_the_schema_and_never_limits") {
  Value const schema = jsonSchemaOf<Light>();
  Value const &properties = member(schema, "definitions", "test.Light", "properties");
  CHECK(textOf(member(properties, "$version")) == R"({"type":"integer","minimum":1,"maximum":3})");
  CHECK(textOf(member(properties, "intensity")) ==
        R"({"type":"number","x-range":[0.0,100.0],"x-unit":"lm","x-tooltip":"light.intensity"})");
  CHECK(textOf(member(properties, "color")) ==
        R"({"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"x-color":true})");
  CHECK(textOf(member(properties, "label")) == R"({"type":"string","x-renamedFrom":["name","title"]})");
  CHECK(textOf(member(properties, "channel")) ==
        R"({"type":"integer","minimum":-2147483648,"maximum":2147483647,"x-hidden":true,"readOnly":true})");
  // A number outside the range the inspector offers is a valid document: the reader does not refuse it either.
  support::SchemaValidator const validator(schema);
  Value document = whole(Light{});
  *placeAt(document, "$.intensity") = Value::real(5000.0);
  CHECK(validator.accepts(document));
  Light light;
  CHECK(fromValue(document, light).ok());
  CHECK(light.intensity == 5000.0f);
}

TEST_CASE("a_reference_that_carries_notes_is_wrapped_because_the_draft_ignores_the_siblings_of_a_ref") {
  Value const painted = jsonSchemaOf<Painted>();
  Value const &properties = member(painted, "definitions", "test.Painted", "properties");
  CHECK(textOf(member(properties, "mode")) == R"({"allOf":[{"$ref":"#/definitions/test.Mode"}],"x-unit":"none"})");
  CHECK(textOf(member(properties, "stack")) ==
        R"({"allOf":[{"$ref":"#/definitions/test.Stack"}],"x-tooltip":"painted.stack","readOnly":true})");
  // Without notes a reference is just the reference.
  Value const schema = jsonSchemaOf<Everything>();
  Value const &plain = member(schema, "definitions", "test.Everything", "properties");
  CHECK(textOf(member(plain, "mode")) == R"({"$ref":"#/definitions/test.Mode"})");
  CHECK(textOf(member(plain, "stack")) == R"({"$ref":"#/definitions/test.Stack"})");
  // And the wrapped form still validates the way the reference does.
  support::SchemaValidator const validator(painted);
  CHECK(validator.accepts(whole(Painted{})));
  Value document = whole(Painted{});
  *placeAt(document, "$.mode") = Value::string("Nope");
  CHECK_FALSE(validator.accepts(document));
}

TEST_CASE("every_struct_and_enum_is_one_sorted_definition_and_a_struct_that_contains_itself_is_a_cycle") {
  Value const schema = jsonSchemaOf<Everything>();
  Value::Object const *definitions = member(schema, "definitions").asObject();
  REQUIRE(definitions != nullptr);
  std::vector<std::string> names;
  for (std::size_t i = 0; i < definitions->size(); ++i) {
    names.push_back(definitions->key(i));
  }
  CHECK(names == std::vector<std::string>{"test.Everything", "test.Huge", "test.Mode", "test.Signed", "test.Stack"});
  CHECK(textOf(member(schema, "definitions", "test.Mode")) == R"({"type":"string","enum":["Fast","Slow","Off"]})");

  Value const tree = jsonSchemaOf<Node>();
  CHECK(textOf(member(tree, "definitions", "test.Node", "properties", "children")) ==
        R"({"type":"array","items":{"$ref":"#/definitions/test.Node"}})");
  CHECK(jsonSchemaOf<Everything>() == schema); // the same descriptors give the same document
}

TEST_CASE("each_kind_has_its_schema_and_the_bounds_of_64_bit_integers_are_exact") {
  Value const schema = jsonSchemaOf<Everything>();
  Value const &properties = member(schema, "definitions", "test.Everything", "properties");
  CHECK(textOf(member(properties, "flag")) == R"({"type":"boolean"})");
  CHECK(textOf(member(properties, "i8")) == R"({"type":"integer","minimum":-128,"maximum":127})");
  CHECK(textOf(member(properties, "u16")) == R"({"type":"integer","minimum":0,"maximum":65535})");
  CHECK(textOf(member(properties, "i64")) ==
        R"({"type":"integer","minimum":-9223372036854775808,"maximum":9223372036854775807})");
  CHECK(textOf(member(properties, "u64")) == R"({"type":"integer","minimum":0,"maximum":18446744073709551615})");
  CHECK(textOf(member(properties, "f64")) == R"({"type":"number"})");
  CHECK(textOf(member(properties, "text")) == R"({"type":"string"})");
  CHECK(textOf(member(properties, "stacks")) == R"({"type":"array","items":{"$ref":"#/definitions/test.Stack"}})");
  CHECK(textOf(member(properties, "triple")) ==
        R"({"type":"array","items":{"type":"integer","minimum":-2147483648,"maximum":2147483647},"minItems":3,"maxItems":3})");
  CHECK(textOf(member(properties, "maybe")) ==
        R"({"anyOf":[{"type":"null"},{"$ref":"#/definitions/test.Stack"}]})");
  CHECK(textOf(member(properties, "counts")) ==
        R"({"type":"object","additionalProperties":{"type":"integer","minimum":-2147483648,"maximum":2147483647}})");
  CHECK(textOf(member(properties, "position")) ==
        R"({"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})");
  CHECK(textOf(member(properties, "rotation")) ==
        R"({"type":"array","items":{"type":"number"},"minItems":4,"maxItems":4})");

  using namespace ecsfixtures;
  Value const target = jsonSchemaOf<Target>();
  CHECK(textOf(member(target, "definitions", "test.Target", "properties", "who")) ==
        R"({"type":["integer","null"],"minimum":0})");
  Value const sprite = jsonSchemaOf<Sprite>();
  CHECK(textOf(member(sprite, "definitions", "test.Sprite", "properties", "texture")) ==
        R"({"type":["string","null"]})");
  Value const packet = jsonSchemaOf<Packet>();
  CHECK(textOf(member(packet, "definitions", "test.Packet", "properties", "bytes")) ==
        R"({"type":"string","contentEncoding":"base64"})");
}

TEST_CASE("a_root_that_is_not_a_struct_is_written_beside_the_definitions_it_reaches") {
  Value const list = jsonSchemaOf<std::vector<Stack>>();
  CHECK(list.find("title") == nullptr);
  CHECK(list.find("$ref") == nullptr);
  CHECK(textOf(*list.find("items")) == R"({"$ref":"#/definitions/test.Stack"})");
  CHECK(member(list, "definitions", "test.Stack").isObject());
  Value const number = jsonSchemaOf<std::int32_t>();
  CHECK(textOf(number) ==
        R"({"$schema":"http://json-schema.org/draft-07/schema#","type":"integer","minimum":-2147483648,"maximum":2147483647})");
  Value const mode = jsonSchemaOf<Mode>();
  CHECK(*member(mode, "title").asString() == "test.Mode");
  CHECK(member(mode, "$ref").asString()->ends_with("test.Mode"));
}

TEST_CASE("the_id_and_the_title_of_a_schema_can_be_given") {
  SchemaOptions options;
  options.id = "https://example.invalid/stack.schema.json";
  options.title = "A stack of items";
  Value const schema = jsonSchemaOf<Stack>(options);
  CHECK(*member(schema, "$id").asString() == options.id);
  CHECK(*member(schema, "title").asString() == options.title);
  CHECK(textOf(schema).starts_with(R"({"$schema":"http://json-schema.org/draft-07/schema#","$id":"https://example.invalid/stack.schema.json","title":"A stack of items","$ref")"));
}

TEST_CASE("a_schema_is_a_value_that_survives_its_own_text") {
  Value const schema = jsonSchemaOf<Everything>();
  CHECK(parsed(textOf(schema)) == schema);
  auto pretty = writeJson(schema, JsonStyle{});
  REQUIRE(pretty.has_value());
  CHECK(parsed(*pretty) == schema);
}

TEST_CASE("what_the_writer_makes_is_valid_for_every_type_with_every_kind_of_field") {
  support::SchemaValidator const validator(jsonSchemaOf<Everything>());
  math::Stream rng(31, 7);
  for (int i = 0; i < 400; ++i) {
    Value const document = whole(randomEverything(rng));
    auto const problems = validator.validate(document);
    INFO("document " << i << ": " << textOf(document));
    CHECK(problems.empty());
  }
  CHECK(support::SchemaValidator(jsonSchemaOf<Light>()).accepts(whole(Light{})));
  Room room;
  room.lights.resize(2);
  CHECK(support::SchemaValidator(jsonSchemaOf<Room>()).accepts(whole(room)));
  Node root;
  root.children.resize(2);
  root.children[1].children.resize(1);
  CHECK(support::SchemaValidator(jsonSchemaOf<Node>()).accepts(whole(root)));

  using namespace ecsfixtures;
  Chain chain;
  chain.links = {ecs::Entity{}, ecs::Entity{}};
  CHECK(support::SchemaValidator(jsonSchemaOf<Chain>()).accepts(whole(chain)));
  Sprite sprite;
  sprite.texture.path = "Textures/stone.png";
  sprite.extras.resize(2);
  CHECK(support::SchemaValidator(jsonSchemaOf<Sprite>()).accepts(whole(sprite)));
  CHECK(support::SchemaValidator(jsonSchemaOf<Selected>()).accepts(whole(Selected{})));
}

TEST_CASE("a_partial_document_an_unknown_key_and_a_former_name_are_valid_because_the_reader_takes_them") {
  support::SchemaValidator const validator(jsonSchemaOf<Light>());
  CHECK(validator.accepts(parsed("{}")));
  CHECK(validator.accepts(parsed(R"({"intensity": 3})")));
  CHECK(validator.accepts(parsed(R"({"nothing_of_the_kind": [1, 2]})")));
  CHECK(validator.accepts(parsed(R"({"name": "the old name of label"})")));
  CHECK(validator.accepts(parsed(R"({"$version": 1, "label": "older version"})")));
  CHECK(validator.accepts(parsed(R"({"$comment": "keys starting with $ are the format's own"})")));
}

TEST_CASE("a_document_the_reader_would_refuse_is_invalid_at_the_place_that_is_wrong") {
  support::SchemaValidator const validator(jsonSchemaOf<Everything>());
  Value const base = whole(full());
  REQUIRE(validator.accepts(base));
  struct Case {
    std::string_view path;
    std::string_view value;
  };
  Case const cases[] = {
      {"$.flag", "1"},
      {"$.i8", "128"},
      {"$.i8", "-129"},
      {"$.i8", "1.5"},
      {"$.u8", "-1"},
      {"$.u8", "256"},
      {"$.u64", "-1"},
      {"$.i64", "\"x\""},
      {"$.f32", "\"x\""},
      {"$.f64", "null"},
      {"$.text", "5"},
      {"$.mode", "\"Nope\""},
      {"$.mode", "3"},
      {"$.signedMode", "null"},
      {"$.stack", "\"x\""},
      {"$.stack.count", "256"},
      {"$.stack.item", "[]"},
      {"$.stacks", "{}"},
      {"$.stacks[0]", "5"},
      {"$.stacks[1].count", "-1"},
      {"$.triple", "[1, 2]"},
      {"$.triple", "[1, 2, 3, 4]"},
      {"$.triple[0]", "\"x\""},
      {"$.triple[2]", "2147483648"},
      {"$.maybe", "5"},
      {"$.maybe", "{\"count\": 300}"}, // an optional is an anyOf: a problem inside it is reported at the optional
      {"$.counts", "[]"},
      {"$.counts.a", "\"x\""},
      {"$.position", "[1, 2]"},
      {"$.position[1]", "\"y\""},
      {"$.rotation", "[1, 2, 3]"},
      {"$[\"$version\"]", "2"},
      {"$[\"$version\"]", "0"},
      {"$[\"$version\"]", "\"1\""},
      {"$.stack[\"$version\"]", "2"},
  };
  for (Case const &c : cases) {
    INFO("path " << c.path << " set to " << c.value);
    Value document = base;
    *placeAt(document, c.path) = parsed(c.value);
    auto const problems = validator.validate(document);
    CHECK_FALSE(problems.empty());
    // The problem is reported at the place, or at a place inside it (the validator writes `.$version` for `["$version"]`).
    std::string place(c.path);
    if (auto const quoted = place.find("[\"$version\"]"); quoted != std::string::npos) {
      place.replace(quoted, 12, ".$version");
    }
    bool atThePlace = false;
    for (std::string const &problem : problems) {
      atThePlace = atThePlace || problem.starts_with(place);
    }
    CHECK(atThePlace);
  }
  CHECK_FALSE(validator.accepts(Value::integer(1)));
  CHECK_FALSE(validator.accepts(Value::array()));
  CHECK_FALSE(validator.accepts(Value()));
}

TEST_CASE("the_bounds_of_every_integer_width_admit_the_extremes_and_refuse_one_past_them") {
  support::SchemaValidator const validator(jsonSchemaOf<Everything>());
  Value const base = whole(Everything{});
  struct Case {
    std::string_view path;
    Value inside;
    Value outside;
  };
  Case const cases[] = {
      {"$.i8", Value::integer(-128), Value::integer(-129)},
      {"$.i8", Value::integer(127), Value::integer(128)},
      {"$.i16", Value::integer(-32768), Value::integer(-32769)},
      {"$.i16", Value::integer(32767), Value::integer(32768)},
      {"$.i32", Value::integer(std::numeric_limits<std::int32_t>::min()), Value::integer(std::int64_t{std::numeric_limits<std::int32_t>::min()} - 1)},
      {"$.i32", Value::integer(std::numeric_limits<std::int32_t>::max()), Value::integer(std::int64_t{std::numeric_limits<std::int32_t>::max()} + 1)},
      {"$.i64", Value::integer(std::numeric_limits<std::int64_t>::min()), Value::unsignedInteger(std::uint64_t{1} << 63)},
      {"$.u8", Value::integer(255), Value::integer(256)},
      {"$.u16", Value::integer(65535), Value::integer(65536)},
      {"$.u32", Value::integer(4294967295), Value::integer(4294967296)},
      {"$.u64", Value::unsignedInteger(std::numeric_limits<std::uint64_t>::max()), Value::integer(-1)},
  };
  for (Case const &c : cases) {
    INFO("path " << c.path);
    Value inside = base;
    *placeAt(inside, c.path) = c.inside;
    CHECK(validator.accepts(inside));
    Value outside = base;
    *placeAt(outside, c.path) = c.outside;
    CHECK_FALSE(validator.accepts(outside));
  }
  Value largest = base;
  *placeAt(largest, "$.i64") = Value::integer(std::numeric_limits<std::int64_t>::max());
  CHECK(validator.accepts(largest));
}

TEST_CASE("a_builder_is_empty_again_after_it_hands_its_definitions_over") {
  SchemaBuilder builder;
  Value const first = builder.finish(builder.schemaOf(typeOf<Stack>()));
  REQUIRE(first.find("definitions") != nullptr);
  // The same struct again: its definition is written again and not looked for in a builder that still remembers it.
  Value const second = builder.finish(builder.schemaOf(typeOf<Stack>()));
  CHECK(second == first);
  Value const nothing = builder.finish(Value::object());
  CHECK(nothing.find("definitions") == nullptr);
}

TEST_CASE("a_real_with_no_fraction_passes_an_integer_field_in_the_schema_though_the_reader_refuses_it") {
  support::SchemaValidator const validator(jsonSchemaOf<Everything>());
  Value document = whole(Everything{});
  *placeAt(document, "$.i8") = Value::real(3.0);
  CHECK(validator.accepts(document)); // JSON Schema cannot tell 3.0 from 3
  Everything target;
  CHECK_FALSE(fromValue(document, target).ok()); // the reader's rule is stricter, and the doc of Schema.hpp says so
  *placeAt(document, "$.i8") = Value::real(300.0);
  CHECK_FALSE(validator.accepts(document)); // but the bounds still apply
  *placeAt(document, "$.i8") = Value::real(2.5);
  CHECK_FALSE(validator.accepts(document));
}

TEST_CASE("a_document_the_reader_accepts_is_never_refused_by_the_schema_and_most_that_it_refuses_are_refused_too") {
  support::SchemaValidator const validator(jsonSchemaOf<Everything>());
  math::Stream rng(808, 3);
  int readerRefused = 0;
  int bothRefused = 0;
  int readerAccepted = 0;
  for (int i = 0; i < 3000; ++i) {
    Value document = whole(randomEverything(rng));
    std::string_view const path = everythingPlaces[rng.below(static_cast<std::uint32_t>(everythingPlaces.size()))];
    if (path != "$") {
      auto steps = parsePath(path);
      REQUIRE(steps.has_value());
      Value *at = &document;
      bool reachable = true;
      for (PathStep const &step : *steps) {
        if (step.isIndex) {
          Value::Array *elements = at->asArray();
          reachable = elements != nullptr && step.index < elements->size();
          if (!reachable) break;
          at = &(*elements)[step.index];
        } else {
          at = at->find(step.key);
          reachable = at != nullptr;
          if (!reachable) break;
        }
      }
      if (!reachable) {
        continue;
      }
      *at = support::randomValue(rng);
    } else {
      document = support::randomValue(rng);
    }
    Everything target;
    ReadReport const report = fromValue(document, target);
    bool const schemaOk = validator.accepts(document);
    INFO("round " << i << ", path " << path << ", document " << textOf(document));
    if (report.ok()) {
      ++readerAccepted;
      CHECK(schemaOk);
    } else {
      ++readerRefused;
      bothRefused += schemaOk ? 0 : 1;
    }
  }
  CHECK(readerAccepted > 100);
  CHECK(bothRefused * 10 > readerRefused * 9);
}
