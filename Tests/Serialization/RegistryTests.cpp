#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Logging/Log.hpp"
#include "Serialization/Registry.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;

namespace {

/** What the registry logged on its channel while a test ran. */
struct Capture {
  std::shared_ptr<logging::MemorySink> sink = std::make_shared<logging::MemorySink>(1000);
  logging::ScopedSink scope{sink};

  std::string text() const {
    std::string all;
    for (logging::MemorySink::Entry const &entry : sink->entries()) {
      if (entry.channel == "serialization") {
        all += entry.message + "\n";
      }
    }
    return all;
  }
};

/** A struct descriptor made by hand, for the shapes a macro would never produce. `Id` makes its storage unique. */
template <int Id> struct Handmade {
  static inline StructDesc desc;
  static inline std::array<FieldDesc, 4> fields;
  static inline TypeDesc type;

  static TypeDesc const &make(std::string_view name, std::uint32_t version, std::uint32_t size,
                              std::initializer_list<FieldDesc> list) {
    std::size_t count = 0;
    for (FieldDesc const &field : list) {
      fields[count++] = field;
    }
    desc.name = name;
    desc.version = version;
    desc.size = size;
    desc.fields = std::span<FieldDesc const>(fields.data(), count);
    type = TypeDesc{};
    type.kind = Kind::Struct;
    type.size = size;
    type.structure = []() noexcept -> StructDesc const & { return desc; };
    return type;
  }
};

FieldDesc field(std::string_view name, std::uint32_t offset, TypeRef type = &typeOf<std::int32_t>) {
  FieldDesc made;
  made.name = name;
  made.offset = offset;
  made.type = type;
  return made;
}

template <int Id> struct HandmadeEnum {
  static inline EnumDesc desc;
  static inline std::array<EnumValue, 4> values;
  static inline TypeDesc type;

  static TypeDesc const &make(std::string_view name, std::initializer_list<EnumValue> list) {
    std::size_t count = 0;
    for (EnumValue const &value : list) {
      values[count++] = value;
    }
    desc.name = name;
    desc.values = std::span<EnumValue const>(values.data(), count);
    type = TypeDesc{};
    type.kind = Kind::Enum;
    type.bytes = 4;
    type.size = 4;
    type.enumeration = []() noexcept -> EnumDesc const & { return desc; };
    return type;
  }
};

} // namespace

// Two different structs that claim one name, and a struct holding one of them.
namespace {

struct DupA {
  int a = 0;
};
ENGINE_TYPE(DupA, "test.registry.Dup", 1, ENGINE_FIELD(a))

struct DupB {
  int b = 0;
};
ENGINE_TYPE(DupB, "test.registry.Dup", 1, ENGINE_FIELD(b))

struct Extra {
  int e = 0;
};
ENGINE_TYPE(Extra, "test.registry.Extra", 1, ENGINE_FIELD(e))

struct HoldsDup {
  DupB dup;
  Extra extra;
};
ENGINE_TYPE(HoldsDup, "test.registry.HoldsDup", 1, ENGINE_FIELD(dup), ENGINE_FIELD(extra))

enum class ModeX : std::uint8_t { One };
ENGINE_ENUM(ModeX, "test.registry.Mode", ENGINE_ENUMERATOR(One))
enum class ModeY : std::uint8_t { Two };
ENGINE_ENUM(ModeY, "test.registry.Mode", ENGINE_ENUMERATOR(Two))

struct ModalA {
  ModeX mode = ModeX::One;
};
ENGINE_TYPE(ModalA, "test.registry.ModalA", 1, ENGINE_FIELD(mode))
struct ModalB {
  ModeY mode = ModeY::Two;
};
ENGINE_TYPE(ModalB, "test.registry.ModalB", 1, ENGINE_FIELD(mode))

struct SameNameInside {
  ModeX x = ModeX::One;
  ModeY y = ModeY::Two;
};
ENGINE_TYPE(SameNameInside, "test.registry.SameNameInside", 1, ENGINE_FIELD(x), ENGINE_FIELD(y))

} // namespace

TEST_CASE("a_type_added_brings_every_struct_reachable_from_it") {
  TypeRegistry registry;
  Capture log;
  CHECK(registry.add<Everything>());
  CHECK(registry.find("test.Everything") != nullptr);
  CHECK(registry.find("test.Stack") != nullptr); // through a field, a vector and an optional
  CHECK(registry.find("test.Light") == nullptr);
  CHECK(registry.find("nothing") == nullptr);
  CHECK(registry.find("test.Everything") == &typeOf<Everything>().structure());
  CHECK(registry.all().size() == 2);
  CHECK(log.text().empty());
}

TEST_CASE("adding_a_type_again_or_through_another_type_changes_nothing_and_a_self_reference_ends") {
  TypeRegistry registry;
  CHECK(registry.add<Room>());
  CHECK(registry.all().size() == 2); // Room and Light
  CHECK(registry.add<Room>());
  CHECK(registry.add<Light>());
  CHECK(registry.all().size() == 2);
  CHECK(registry.add<Node>()); // a struct that contains itself
  CHECK(registry.all().size() == 3);
  CHECK(registry.add(typeOf<std::vector<Node>>()));
  CHECK(registry.add(typeOf<std::int32_t>())); // nothing to add, and nothing wrong
}

TEST_CASE("the_list_of_types_is_sorted_by_name_whatever_the_order_they_were_added_in") {
  TypeRegistry first;
  first.add<Room>();
  first.add<Node>();
  first.add<Everything>();
  TypeRegistry second;
  second.add<Everything>();
  second.add<Node>();
  second.add<Room>();
  auto const names = [](TypeRegistry const &registry) {
    std::vector<std::string> list;
    for (StructDesc const *desc : registry.all()) {
      list.emplace_back(desc->name);
    }
    return list;
  };
  std::vector<std::string> const sorted = names(first);
  CHECK(sorted == names(second));
  CHECK(std::is_sorted(sorted.begin(), sorted.end()));
  CHECK(sorted.size() == 5);
}

TEST_CASE("two_structs_with_one_name_are_refused_and_what_came_first_stays") {
  TypeRegistry registry;
  Capture log;
  CHECK(registry.add<DupA>());
  CHECK_FALSE(registry.add<DupB>());
  CHECK(registry.find("test.registry.Dup") == &typeOf<DupA>().structure());
  CHECK(log.text().find("already used by another type") != std::string::npos);
  CHECK(log.text().find("test.registry.Dup") != std::string::npos);
}

TEST_CASE("a_refused_type_adds_nothing_not_even_the_good_structs_beside_it") {
  TypeRegistry registry;
  Capture log;
  REQUIRE(registry.add<DupA>());
  CHECK_FALSE(registry.add<HoldsDup>()); // its DupB clashes with the DupA that is there
  CHECK(registry.find("test.registry.HoldsDup") == nullptr);
  CHECK(registry.find("test.registry.Extra") == nullptr); // all or nothing
  CHECK(registry.all().size() == 1);

  // Two clashing structs reached from the same type: also refused whole.
  TypeRegistry other;
  CHECK_FALSE(other.add(Handmade<30>::make("test.registry.Both", 1, 8, {field("a", 0, &typeOf<DupA>),
                                                                       field("b", 4, &typeOf<DupB>)})));
  CHECK(other.all().empty());
  CHECK(log.text().find("used by two different types") != std::string::npos);
}

TEST_CASE("two_enums_with_one_name_are_refused_too") {
  TypeRegistry registry;
  Capture log;
  CHECK(registry.add<ModalA>());
  CHECK_FALSE(registry.add<ModalB>());
  CHECK(registry.find("test.registry.ModalB") == nullptr);
  CHECK(log.text().find("already used by another enum") != std::string::npos);
  TypeRegistry inside;
  CHECK_FALSE(inside.add<SameNameInside>()); // both in one call
  CHECK(inside.all().empty());
}

TEST_CASE("a_name_must_be_stable_text_a_mod_can_prefix_with_a_colon") {
  Capture log;
  // Each case gets its own handmade type, because the descriptors are static.
  TypeRegistry registry;
  CHECK(registry.add(Handmade<1>::make("engine.Light", 1, 4, {field("a", 0)})));
  CHECK(registry.add(Handmade<2>::make("somemod:Furnace-2_b", 1, 4, {field("a", 0)})));
  CHECK_FALSE(registry.add(Handmade<3>::make("1starts_with_digit", 1, 4, {field("a", 0)})));
  CHECK_FALSE(registry.add(Handmade<4>::make("has space", 1, 4, {field("a", 0)})));
  CHECK_FALSE(registry.add(Handmade<5>::make("", 1, 4, {field("a", 0)})));
  CHECK_FALSE(registry.add(Handmade<6>::make("sl/ash", 1, 4, {field("a", 0)})));
  CHECK_FALSE(registry.add(Handmade<7>::make("caf\xC3\xA9", 1, 4, {field("a", 0)})));
  std::string const longName(129, 'x');
  CHECK_FALSE(registry.add(Handmade<8>::make(longName, 1, 4, {field("a", 0)})));
  CHECK(registry.add(Handmade<9>::make(std::string_view(longName).substr(0, 128), 1, 4, {field("a", 0)})));
  CHECK(registry.all().size() == 3);
  CHECK(log.text().find("must start with a letter") != std::string::npos);
}

TEST_CASE("a_struct_with_a_bad_field_or_version_is_refused_with_the_reason_in_the_log") {
  Capture log;
  TypeRegistry registry;
  CHECK_FALSE(registry.add(Handmade<10>::make("bad.Version", 0, 4, {field("a", 0)})));
  CHECK(log.text().find("its version starts at 1") != std::string::npos);

  CHECK_FALSE(registry.add(Handmade<11>::make("bad.Dollar", 1, 8, {field("a", 0), field("$b", 4)})));
  CHECK(log.text().find("starts with '$'") != std::string::npos);

  CHECK_FALSE(registry.add(Handmade<12>::make("bad.Empty", 1, 8, {field("a", 0), field("", 4)})));

  CHECK_FALSE(registry.add(Handmade<13>::make("bad.Twice", 1, 8, {field("a", 0), field("a", 4)})));
  CHECK(log.text().find("the field name \"a\" is used twice") != std::string::npos);

  CHECK_FALSE(registry.add(Handmade<14>::make("bad.Outside", 1, 8, {field("a", 0), field("b", 6)})));
  CHECK(log.text().find("the field \"b\" is not inside the struct") != std::string::npos);

  FieldDesc clash = field("b", 4);
  clash.aliases[0] = "a";
  CHECK_FALSE(registry.add(Handmade<15>::make("bad.AliasClash", 1, 8, {field("a", 0), clash})));
  CHECK(log.text().find("former name \"a\" is also another name") != std::string::npos);

  FieldDesc dollarAlias = field("b", 4);
  dollarAlias.aliases[1] = "$old";
  CHECK_FALSE(registry.add(Handmade<16>::make("bad.AliasDollar", 1, 8, {field("a", 0), dollarAlias})));

  FieldDesc twiceAlias = field("b", 4);
  twiceAlias.aliases[0] = "old";
  twiceAlias.aliases[1] = "old";
  CHECK_FALSE(registry.add(Handmade<17>::make("bad.AliasTwice", 1, 8, {field("a", 0), twiceAlias})));

  FieldDesc fine = field("b", 4);
  fine.aliases[0] = "old";
  CHECK(registry.add(Handmade<18>::make("good.Aliased", 1, 8, {field("a", 0), fine})));
  CHECK(registry.all().size() == 1);
}

TEST_CASE("an_enum_with_no_values_or_repeated_names_or_numbers_is_refused") {
  Capture log;
  TypeRegistry registry;
  // Each enum is the one field of a struct, so that adding the struct reaches it.
  HandmadeEnum<1>::make("bad.NoValues", {});
  CHECK_FALSE(registry.add(Handmade<20>::make("holds.Enum1", 1, 4, {field("e", 0, []() noexcept -> TypeDesc const & {
                                                                      return HandmadeEnum<1>::type;
                                                                    })})));
  CHECK(log.text().find("it has no values") != std::string::npos);

  HandmadeEnum<2>::make("bad.SameName", {EnumValue{"a", 1}, EnumValue{"a", 2}});
  CHECK_FALSE(registry.add(Handmade<21>::make("holds.Enum2", 1, 4, {field("e", 0, []() noexcept -> TypeDesc const & {
                                                                      return HandmadeEnum<2>::type;
                                                                    })})));
  CHECK(log.text().find("used twice: \"a\"") != std::string::npos);

  HandmadeEnum<3>::make("bad.SameNumber", {EnumValue{"a", 1}, EnumValue{"b", 1}});
  CHECK_FALSE(registry.add(Handmade<22>::make("holds.Enum3", 1, 4, {field("e", 0, []() noexcept -> TypeDesc const & {
                                                                      return HandmadeEnum<3>::type;
                                                                    })})));
  CHECK(log.text().find("could not be written back") != std::string::npos);
  CHECK(registry.all().empty());
}

TEST_CASE("migrations_are_found_by_type_and_version_and_a_second_one_replaces_the_first") {
  TypeRegistry registry;
  CHECK(registry.migration("test.Light", 1) == nullptr);
  int which = 0;
  registry.addMigration("test.Light", 1, [&which](Value &, std::string &) {
    which = 1;
    return true;
  });
  registry.addMigration("test.Light", 2, [&which](Value &, std::string &) {
    which = 2;
    return true;
  });
  registry.addMigration("test.Stack", 1, [&which](Value &, std::string &) {
    which = 3;
    return true;
  });
  Value object = Value::object();
  std::string error;
  REQUIRE(registry.migration("test.Light", 1) != nullptr);
  (*registry.migration("test.Light", 1))(object, error);
  CHECK(which == 1);
  (*registry.migration("test.Light", 2))(object, error);
  CHECK(which == 2);
  (*registry.migration("test.Stack", 1))(object, error);
  CHECK(which == 3);
  CHECK(registry.migration("test.Light", 3) == nullptr);
  CHECK(registry.migration("test.Other", 1) == nullptr);

  registry.addMigration("test.Light", 1, [&which](Value &, std::string &) {
    which = 10;
    return true;
  });
  (*registry.migration("test.Light", 1))(object, error);
  CHECK(which == 10);
}
