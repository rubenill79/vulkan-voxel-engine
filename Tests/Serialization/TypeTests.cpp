#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;

TEST_CASE("the_built_in_types_describe_themselves") {
  CHECK(typeOf<bool>().kind == Kind::Bool);
  CHECK(typeOf<std::int16_t>().kind == Kind::Int);
  CHECK(typeOf<std::int16_t>().bytes == 2);
  CHECK(typeOf<std::int16_t>().size == 2);
  CHECK(typeOf<std::uint64_t>().kind == Kind::UInt);
  CHECK(typeOf<std::uint64_t>().bytes == 8);
  CHECK(typeOf<std::uint8_t>().kind == Kind::UInt);
  CHECK(typeOf<float>().kind == Kind::Float);
  CHECK(typeOf<float>().bytes == 4);
  CHECK(typeOf<double>().bytes == 8);
  CHECK(typeOf<std::string>().kind == Kind::String);
  CHECK(typeOf<std::string>().size == sizeof(std::string));
  CHECK(&typeOf<int>() == &typeOf<std::int32_t>()); // one descriptor per type, so they can be compared by address
}

TEST_CASE("containers_describe_their_elements_and_how_to_reach_them") {
  TypeDesc const &sequence = typeOf<std::vector<Stack>>();
  CHECK(sequence.kind == Kind::Sequence);
  CHECK(sequence.element().kind == Kind::Struct);
  CHECK(sequence.sequence != nullptr);
  CHECK(sequence.size == sizeof(std::vector<Stack>));

  TypeDesc const &fixed = typeOf<std::array<std::int32_t, 3>>();
  CHECK(fixed.kind == Kind::FixedArray);
  CHECK(fixed.count == 3);
  CHECK(fixed.element().kind == Kind::Int);

  TypeDesc const &optional = typeOf<std::optional<Stack>>();
  CHECK(optional.kind == Kind::Optional);
  CHECK(optional.optional != nullptr);

  TypeDesc const &map = typeOf<std::map<std::string, double>>();
  CHECK(map.kind == Kind::Map);
  CHECK(map.element().kind == Kind::Float);
  CHECK(map.map != nullptr);
}

TEST_CASE("the_operations_of_a_container_work_on_the_real_container") {
  std::vector<std::int32_t> numbers{1, 2, 3};
  SequenceOps const &ops = *typeOf<std::vector<std::int32_t>>().sequence;
  CHECK(ops.size(&numbers) == 3);
  CHECK(*static_cast<std::int32_t const *>(ops.at(&numbers, 1)) == 2);
  *static_cast<std::int32_t *>(ops.atMutable(&numbers, 2)) = 30;
  CHECK(numbers[2] == 30);
  ops.resize(&numbers, 5);
  CHECK(numbers.size() == 5);
  CHECK(numbers[4] == 0);
  ops.resize(&numbers, 1);
  CHECK(numbers == std::vector<std::int32_t>{1});

  std::optional<std::int32_t> maybe;
  OptionalOps const &optionalOps = *typeOf<std::optional<std::int32_t>>().optional;
  CHECK_FALSE(optionalOps.has(&maybe));
  *static_cast<std::int32_t *>(optionalOps.emplace(&maybe)) = 9;
  CHECK(maybe == 9);
  CHECK(optionalOps.has(&maybe));
  CHECK(*static_cast<std::int32_t const *>(optionalOps.get(&maybe)) == 9);
  *static_cast<std::int32_t *>(optionalOps.emplace(&maybe)) += 1; // emplace on a full one keeps the value
  CHECK(maybe == 10);
  optionalOps.reset(&maybe);
  CHECK_FALSE(maybe.has_value());

  std::map<std::string, std::int32_t> counts{{"b", 2}, {"a", 1}};
  MapOps const &mapOps = *typeOf<std::map<std::string, std::int32_t>>().map;
  CHECK(mapOps.size(&counts) == 2);
  std::string order;
  mapOps.forEach(&counts, &order, [](void *context, std::string const &key, void const *value) {
    *static_cast<std::string *>(context) += key + std::to_string(*static_cast<std::int32_t const *>(value));
  });
  CHECK(order == "a1b2"); // key order
  *static_cast<std::int32_t *>(mapOps.insert(&counts, "c")) = 3;
  CHECK(counts.at("c") == 3);
  *static_cast<std::int32_t *>(mapOps.insert(&counts, "a")) += 10; // an existing key is reached, not replaced
  CHECK(counts.at("a") == 11);
  CHECK(mapOps.find(&counts, "c") == &counts.at("c")); // found: the entry itself
  CHECK(mapOps.find(&counts, "zz") == nullptr);        // not found: nothing is added
  CHECK(counts.size() == 3);
  mapOps.clear(&counts);
  CHECK(counts.empty());
}

TEST_CASE("an_enum_is_described_by_the_names_of_its_values_and_how_it_is_stored") {
  TypeDesc const &mode = typeOf<Mode>();
  CHECK(mode.kind == Kind::Enum);
  CHECK(mode.bytes == 1);
  CHECK_FALSE(mode.isSigned);
  EnumDesc const &desc = mode.enumeration();
  CHECK(desc.name == "test.Mode");
  REQUIRE(desc.values.size() == 3);
  CHECK(desc.values[0].name == "Fast");
  CHECK(desc.values[0].value == 0);
  CHECK(desc.values[2].name == "Off");
  CHECK(desc.values[2].value == 10);

  CHECK(typeOf<Signed>().isSigned);
  CHECK(typeOf<Signed>().bytes == 4);
  CHECK(typeOf<Signed>().enumeration().values[0].value == -5);
  CHECK(typeOf<Huge>().bytes == 8);
}

TEST_CASE("a_described_struct_lists_its_fields_with_names_offsets_and_types") {
  TypeDesc const &type = typeOf<Stack>();
  CHECK(type.kind == Kind::Struct);
  StructDesc const &desc = type.structure();
  CHECK(desc.name == "test.Stack");
  CHECK(desc.version == 1);
  CHECK(desc.size == sizeof(Stack));
  REQUIRE(desc.fields.size() == 2);
  CHECK(desc.fields[0].name == "item");
  CHECK(desc.fields[0].offset == offsetof(Stack, item));
  CHECK(&desc.fields[0].type() == &typeOf<std::string>());
  CHECK(desc.fields[1].name == "count");
  CHECK(desc.fields[1].offset == offsetof(Stack, count));
  CHECK(&desc.fields[1].type() == &typeOf<std::uint8_t>());
  CHECK(&type.structure() == &typeOf<Stack>().structure()); // the same descriptor every time
}

TEST_CASE("a_struct_with_every_kind_of_field_is_described_in_declaration_order") {
  StructDesc const &desc = typeOf<Everything>().structure();
  REQUIRE(desc.fields.size() == 23);
  CHECK(desc.fields[0].name == "flag");
  CHECK(desc.fields[9].name == "f32");
  CHECK(desc.fields[22].name == "rotation");
  for (FieldDesc const &field : desc.fields) {
    INFO("field " << field.name);
    CHECK(field.offset + field.type().size <= desc.size);
  }
  // The offsets are where the members really are (found without offsetof: glm's vectors are not standard layout).
  Everything const sample;
  auto const distance = [&](void const *member) {
    return static_cast<std::size_t>(static_cast<char const *>(member) - reinterpret_cast<char const *>(&sample));
  };
  CHECK(desc.fields[20].offset == distance(&sample.position));
  CHECK(desc.fields[21].offset == distance(&sample.exact));
  CHECK(desc.fields[22].offset == distance(&sample.rotation));
  CHECK(desc.fields[15].offset == distance(&sample.stack));
  CHECK(detail::memberCount<Everything> == 23);
  CHECK(detail::memberCount<Stack> == 2);
  CHECK(detail::memberCount<Room> == 2);
}

TEST_CASE("what_a_field_says_about_itself_beyond_name_and_type_is_kept") {
  StructDesc const &desc = typeOf<Light>().structure();
  CHECK(desc.version == 3);
  REQUIRE(desc.fields.size() == 4);

  FieldDesc const &intensity = desc.fields[0];
  CHECK(intensity.hasRange);
  CHECK(intensity.rangeMin == 0);
  CHECK(intensity.rangeMax == 100);
  CHECK(intensity.unitName == "lm");
  CHECK(intensity.tooltipKey == "light.intensity");
  CHECK(intensity.flags == 0);

  CHECK(desc.fields[1].flags == FieldColor);
  CHECK_FALSE(desc.fields[1].hasRange);

  FieldDesc const &label = desc.fields[2];
  CHECK(label.aliases[0] == "name");
  CHECK(label.aliases[1] == "title");
  CHECK(label.aliases[2].empty());

  CHECK(desc.fields[3].flags == (FieldHidden | FieldReadOnly));
}

TEST_CASE("math_types_of_glm_are_arrays_of_their_components_in_memory_order") {
  TypeDesc const &vec3 = typeOf<glm::vec3>();
  CHECK(vec3.kind == Kind::FixedArray);
  CHECK(vec3.count == 3);
  CHECK(vec3.size == sizeof(glm::vec3));
  CHECK(vec3.element().kind == Kind::Float);
  CHECK(vec3.element().bytes == 4);

  CHECK(typeOf<glm::vec2>().count == 2);
  CHECK(typeOf<glm::vec4>().count == 4);
  CHECK(typeOf<glm::quat>().count == 4);
  CHECK(typeOf<glm::dvec3>().element().bytes == 8);
  CHECK(typeOf<glm::ivec3>().element().kind == Kind::Int);
  // The field that holds one has the right offset and size.
  StructDesc const &desc = typeOf<Everything>().structure();
  CHECK(desc.fields[20].type().size == sizeof(glm::vec3));
}

TEST_CASE("a_struct_that_contains_itself_has_one_descriptor_that_points_back_at_it") {
  StructDesc const &node = typeOf<Node>().structure();
  REQUIRE(node.fields.size() == 2);
  TypeDesc const &children = node.fields[1].type();
  CHECK(children.kind == Kind::Sequence);
  CHECK(&children.element().structure() == &node);
  CHECK(&children.element() == &typeOf<Node>());
}
