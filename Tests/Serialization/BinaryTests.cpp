// The binary format: layout, round trips, agreement with the text path, versions, references and blobs.
// Strictness, limits and damaged documents are in BinaryStrictTests.cpp. Docs/adr/003-reflection-and-serialization.md.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Serialization/Binary.hpp"
#include "Serialization/Registry.hpp"
#include "Support/BinaryFixtures.hpp"
#include "Support/EcsFixtures.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace serialization;
using namespace fixtures;
using namespace binaryfixtures;

// ---- The layout, byte by byte ------------------------------------------------------------------------------------

TEST_CASE("binary_a_small_struct_has_exactly_these_bytes") {
  // Pinned by hand from the layout in Binary.hpp, not recorded from the writer.
  Stack const stack{"ab", 7};
  CHECK(hexOf(write(stack)) == "4542494e" "0100" "0000" "2300000000000000" // magic, version 1, flags 0, 35 bytes
                               "00" "01"                                     // no enums, one struct
                               "0a" "746573742e537461636b" "01" "02"         // test.Stack, version 1, two fields
                               "04" "6974656d" "04"                          // item: a string
                               "05" "636f756e74" "0201"                      // count: a uint of 1 byte
                               "0600"                                        // the root is struct 0
                               "026162" "07");                               // "ab", 7
}

TEST_CASE("binary_integers_are_zigzag_or_plain_varints_in_their_shortest_form") {
  auto const tail = [](auto number) { return valueHexOf(write(number), 2); };
  CHECK(tail(std::int32_t{0}) == "00");
  CHECK(tail(std::int32_t{-1}) == "01");
  CHECK(tail(std::int32_t{1}) == "02");
  CHECK(tail(std::int32_t{63}) == "7e");
  CHECK(tail(std::int32_t{-64}) == "7f");
  CHECK(tail(std::int32_t{64}) == "8001");
  CHECK(tail(std::int32_t{-65}) == "8101");
  CHECK(tail(std::numeric_limits<std::int32_t>::max()) == "feffffff0f");
  CHECK(tail(std::numeric_limits<std::int32_t>::min()) == "ffffffff0f");
  CHECK(tail(std::numeric_limits<std::int64_t>::max()) == "feffffffffffffffff01");
  CHECK(tail(std::numeric_limits<std::int64_t>::min()) == "ffffffffffffffffff01");
  CHECK(tail(std::int8_t{127}) == "fe01");
  CHECK(tail(std::int8_t{-128}) == "ff01");
  CHECK(tail(std::uint64_t{0}) == "00");
  CHECK(tail(std::uint64_t{127}) == "7f");
  CHECK(tail(std::uint64_t{128}) == "8001");
  CHECK(tail(std::uint64_t{300}) == "ac02");
  CHECK(tail(std::numeric_limits<std::uint64_t>::max()) == "ffffffffffffffffff01");
  CHECK(tail(std::uint16_t{65535}) == "ffff03");
  // The type before the value is a tag and a width.
  CHECK(restOf(write(std::int16_t{0})) == "010200");
  CHECK(restOf(write(std::uint32_t{0})) == "020400");
  CHECK(restOf(write(std::int64_t{0})) == "010800");
  CHECK(restOf(write(std::uint8_t{0})) == "020100");
}

TEST_CASE("binary_floats_are_their_bits_and_the_sign_of_zero_is_kept") {
  CHECK(hexOf(write(1.5f)) == "4542494e01000000" "0800000000000000" "0000" "0304" "0000c03f");
  CHECK(valueHexOf(write(-0.0f), 2) == "00000080");
  CHECK(valueHexOf(write(1.0), 2) == "000000000000f03f");
  CHECK(valueHexOf(write(-0.0), 2) == "0000000000000080");
  CHECK(restOf(write(1.0)) == "0308" "000000000000f03f");
  CHECK(std::bit_cast<std::uint32_t>(roundTrip(-0.0f)) == 0x80000000u);
  CHECK(std::bit_cast<std::uint64_t>(roundTrip(-0.0)) == 0x8000000000000000ull);
  CHECK(std::bit_cast<std::uint32_t>(roundTrip(std::bit_cast<float>(1u))) == 1u); // the smallest subnormal
  CHECK(std::bit_cast<std::uint32_t>(roundTrip(std::numeric_limits<float>::max())) ==
        std::bit_cast<std::uint32_t>(std::numeric_limits<float>::max()));
}

TEST_CASE("binary_each_container_and_kind_writes_what_the_layout_says") {
  CHECK(restOf(write(true)) == "00" "01");
  CHECK(restOf(write(false)) == "00" "00");
  CHECK(restOf(write(std::vector<std::int32_t>{1, -1, 0})) == "070104" "03" "020100");
  CHECK(restOf(write(std::array<std::uint8_t, 3>{1, 2, 3})) == "08030201" "010203");
  CHECK(restOf(write(std::optional<std::int32_t>{})) == "090104" "00");
  CHECK(restOf(write(std::optional<std::int32_t>{5})) == "090104" "010a");
  CHECK(restOf(write(std::string("h\xC3\xA9"))) == "04" "0368c3a9");
  CHECK(restOf(write(std::string())) == "04" "00");
  CHECK(restOf(write(std::vector<std::uint8_t>{1, 2, 3})) == "0d" "03010203");
  CHECK(restOf(write(std::vector<std::uint8_t>{})) == "0d" "00");
  std::map<std::string, std::int32_t> const map{{"b", 2}, {"a", 1}};
  CHECK(restOf(write(map)) == "0a0104" "02" "0161" "02" "0162" "04");
}

TEST_CASE("binary_an_enum_is_its_number_and_the_schema_lists_its_names") {
  CHECK(hexOf(write(Mode::Off)) == "4542494e01000000" "2100000000000000"
                                   "01"                                            // one enum
                                   "09" "746573742e4d6f6465"                       // test.Mode
                                   "03" "0446617374" "00" "04536c6f77" "02" "034f6666" "14" // Fast=0 Slow=1 Off=10
                                   "00"                                            // no structs
                                   "0500"                                          // the root is enum 0
                                   "14");                                          // Off = 10, zigzag 20
  CHECK(roundTrip(Mode::Off) == Mode::Off);
  CHECK(roundTrip(Signed::Low) == Signed::Low);
  CHECK(roundTrip(Huge::Big) == Huge::Big);
}

TEST_CASE("binary_types_are_listed_by_name_whatever_order_they_were_met_in") {
  // Everything meets Mode, Signed, Huge and Stack in that order; the schema has the enums by name, then the structs.
  Bytes const raw = write(Everything{});
  std::string const bytes(reinterpret_cast<char const *>(raw.data()), raw.size());
  auto const where = [&](std::string_view name) { return bytes.find(name); };
  REQUIRE(where("test.Huge") != std::string::npos);
  CHECK(where("test.Huge") < where("test.Mode"));
  CHECK(where("test.Mode") < where("test.Signed"));
  CHECK(where("test.Signed") < where("test.Everything"));
  CHECK(where("test.Everything") < where("test.Stack"));
}

TEST_CASE("binary_a_map_is_written_in_key_order") {
  Everything e;
  e.counts = {{"zz", 1}, {"a", 2}, {"m", 3}};
  Value const value = read(write(e)).value;
  Value const *counts = value.find("counts");
  REQUIRE(counts != nullptr);
  REQUIRE(counts->asObject() != nullptr);
  REQUIRE(counts->asObject()->size() == 3);
  CHECK(counts->asObject()->key(0) == "a");
  CHECK(counts->asObject()->key(1) == "m");
  CHECK(counts->asObject()->key(2) == "zz");
}

// ---- Round trips and agreement with the text path ----------------------------------------------------------------

TEST_CASE("binary_random_structs_come_back_with_every_bit_and_write_back_the_same_bytes") {
  math::Stream rng(9001, 1);
  for (int i = 0; i < 300; ++i) {
    Everything const original = randomEverything(rng);
    Bytes const bytes = write(original);
    Everything loaded;
    auto const report = loadBinary(bytes, loaded);
    REQUIRE(report.has_value());
    CHECK(report->issues.empty());
    CHECK(valueOf(loaded) == valueOf(original));
    CHECK(write(loaded) == bytes);
  }
}

TEST_CASE("binary_decoded_without_the_types_it_is_the_value_the_text_path_makes") {
  math::Stream rng(9002, 1);
  for (int i = 0; i < 200; ++i) {
    Everything const e = randomEverything(rng);
    BinaryDocument const document = read(write(e));
    CHECK(document.rootType == "test.Everything");
    CHECK(document.value == valueOf(e));
  }
}

TEST_CASE("binary_a_document_can_be_shown_as_text_without_the_code_that_wrote_it") {
  math::Stream rng(9003, 1);
  for (int i = 0; i < 20; ++i) {
    Everything const e = randomEverything(rng);
    auto const fromBinary = writeJson(read(write(e)).value, compactStyle());
    auto const fromObject = dumpJson(e, compactStyle());
    REQUIRE(fromBinary.has_value());
    REQUIRE(fromObject.has_value());
    CHECK(*fromBinary == *fromObject);
  }
}

TEST_CASE("binary_writing_the_same_object_twice_gives_the_same_bytes_and_the_same_hash") {
  math::Stream rng(9004, 1);
  math::Hasher64 hasher;
  for (int i = 0; i < 24; ++i) {
    Everything const e = randomEverything(rng);
    Bytes const first = write(e);
    CHECK(first == write(e));
    hasher.update(first.data(), first.size());
  }
  // What this pins: the bytes of 24 random structs through the whole path (schema, field order, varints, float bits),
  // the same on every system. Recorded from this code on Windows; the Linux jobs must get it too. Change it only when
  // the binary format is changed on purpose.
  CHECK(hasher.digest() == 0x0773dd6156d9b2a8ull);
}

TEST_CASE("binary_writers_on_many_threads_make_the_bytes_one_thread_makes") {
  math::Stream rng(9005, 1);
  std::vector<Everything> objects;
  std::vector<Bytes> expected;
  for (int i = 0; i < 96; ++i) {
    objects.push_back(randomEverything(rng));
    expected.push_back(write(objects.back()));
  }
  std::vector<Bytes> made(objects.size());
  std::vector<char> ok(objects.size(), 0);
  jobs::JobSystem pool(4);
  pool.parallelFor(objects.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
    for (std::size_t i = first; i < last; ++i) {
      auto const bytes = toBinary(objects[i]);
      if (bytes) {
        made[i] = *bytes;
        ok[i] = 1;
      }
    }
  });
  for (std::size_t i = 0; i < objects.size(); ++i) {
    CHECK(ok[i] == 1);
    CHECK(made[i] == expected[i]);
  }
}

TEST_CASE("binary_a_struct_that_contains_itself_and_other_roots_round_trip") {
  Node const tree{"root", {Node{"a", {Node{"a1", {}}}}, Node{"b", {}}}};
  Node const back = roundTrip(tree);
  CHECK(valueOf(back) == valueOf(tree));

  CHECK(roundTrip(std::vector<std::int32_t>{3, -4, 5}) == std::vector<std::int32_t>{3, -4, 5});
  CHECK(roundTrip(std::map<std::string, std::int32_t>{{"x", 1}, {"y", -2}}) ==
        std::map<std::string, std::int32_t>{{"x", 1}, {"y", -2}});
  CHECK(roundTrip(std::optional<std::string>("hi")) == std::optional<std::string>("hi"));
  CHECK(read(write(std::vector<std::int32_t>{})).rootType.empty());
}

TEST_CASE("binary_a_document_of_one_struct_is_not_read_as_another") {
  Bytes const stack = write(Stack{"x", 1});
  Light light;
  auto const result = loadBinary(stack, light);
  REQUIRE_FALSE(result.has_value());
  CHECK(contains(result.error().message, "test.Stack"));
  CHECK(contains(result.error().message, "test.Light"));
}

// ---- Versions, former names, and files from another build -----------------------------------------------------------

TEST_CASE("binary_a_file_of_an_older_version_is_migrated_like_a_text_one") {
  Bytes const old = write(LightV1{5, "lamp"});
  // The old file as it sits on disk, pinned by hand: this is what "committed old files still load" holds the format to.
  CHECK(hexOf(old) == "4542494e01000000" "2900000000000000"
                      "00" "01" "0a" "746573742e4c69676874" "01" "02"
                      "09" "696e74656e73697479" "0104"
                      "04" "6e616d65" "04"
                      "0600" "0a" "046c616d70");

  TypeRegistry registry;
  REQUIRE(registry.add<Light>());
  registry.addMigration("test.Light", 1, [](Value &object, std::string &error) {
    Value *intensity = object.find("intensity");
    if (intensity == nullptr || !intensity->isInteger()) {
      error = "there is no integer intensity to scale";
      return false;
    }
    object.set("intensity", Value::integer(*intensity->asInt64() * 10)); // version 1 counted in tens of lumens
    return true;
  });
  registry.addMigration("test.Light", 2, [](Value &object, std::string &) {
    object.set("channel", Value::integer(7));
    return true;
  });
  ReadOptions options;
  options.registry = &registry;
  Light light;
  auto const report = loadBinary(old, light, BinaryLimits::untrusted(), options);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  CHECK(report->issues.empty());
  CHECK(light.intensity == 50.0f);
  CHECK(light.label == "lamp"); // found under its former name
  CHECK(light.channel == 7);
  CHECK(light.color == glm::vec3(1, 1, 1));

  // Without migrations an old file is an error, as it is in text.
  Light plain;
  auto const refused = loadBinary(old, plain);
  REQUIRE(refused.has_value());
  CHECK_FALSE(refused->ok());
  REQUIRE_FALSE(refused->issues.empty());
  CHECK(contains(refused->issues[0].message, "older"));
}

TEST_CASE("binary_a_file_from_a_newer_build_is_an_error_and_not_half_read") {
  Bytes const newer = oneStruct("test.Light", 4, {{"intensity", typeOfTag(tFloat, 4)}}, Raw().repeat(0, 4));
  Light light;
  auto const report = loadBinary(newer, light);
  REQUIRE(report.has_value());
  CHECK_FALSE(report->ok());
  REQUIRE_FALSE(report->issues.empty());
  CHECK(contains(report->issues[0].message, "newer"));
}

TEST_CASE("binary_fields_are_found_by_name_widened_defaulted_and_reported_like_in_text") {
  SettingsOld old;
  old.a = -5;
  old.b = 0.1f;
  old.gone = "x";
  old.big = 7;
  Bytes const bytes = write(old);

  SettingsNew loaded;
  auto const report = loadBinary(bytes, loaded);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  CHECK(loaded.a == -5);         // an int32 into an int64
  CHECK(loaded.b == 0.1);        // a float into a double, through the float's shortest text, as in text
  CHECK(loaded.big == 7);        // an int64 into an int32, because it fits
  CHECK(loaded.added == "dflt"); // not in the file: its default
  REQUIRE(report->issues.size() == 1);
  CHECK(report->issues[0].severity == Severity::Warning); // "gone" is not in the new struct
  CHECK(report->issues[0].path == "$.gone");

  // A value that does not fit the narrower field is an error with a path and the byte it sits at; the field keeps its value.
  old.big = 5'000'000'000ll;
  Bytes const wide = write(old);
  SettingsNew narrowed;
  narrowed.big = 3;
  auto const bad = loadBinary(wide, narrowed);
  REQUIRE(bad.has_value());
  CHECK_FALSE(bad->ok());
  REQUIRE(bad->issues.size() == 2);
  Issue const &issue = bad->issues[1];
  CHECK(issue.path == "$.big");
  CHECK(narrowed.big == 3);
  // The value is the last in the document: 5'000'000'000 zigzags to a 5-byte varint.
  REQUIRE(issue.offset == wide.size() - 5);
  CHECK(formatBinary(issue, "settings.bin") ==
        "settings.bin: byte " + std::to_string(wide.size() - 5) + ": error: $.big: " + issue.message);
  CHECK(formatBinary(issue) == "byte " + std::to_string(wide.size() - 5) + ": error: $.big: " + issue.message);
  Issue const warning = bad->issues[0];
  CHECK(formatBinary(warning, "s.bin").starts_with("s.bin: byte "));
  CHECK(contains(formatBinary(warning, "s.bin"), ": warning: $.gone: "));
}

TEST_CASE("binary_every_value_knows_the_byte_it_started_at") {
  Bytes const bytes = write(Stack{"ab", 7});
  BinaryDocument const document = read(bytes);
  CHECK(document.value.offset() == bytes.size() - 4); // the root value starts at "ab", 7
  Value const *item = document.value.find("item");
  Value const *count = document.value.find("count");
  REQUIRE(item != nullptr);
  REQUIRE(count != nullptr);
  CHECK(item->offset() == bytes.size() - 4);
  CHECK(count->offset() == bytes.size() - 1);
}

// ---- Entities, assets and blobs -----------------------------------------------------------------------------------------

TEST_CASE("binary_entities_are_the_number_in_the_document_plus_one_and_null_is_zero") {
  Numbering numbering;
  numbering.known = {ecs::Entity{10, 0}, ecs::Entity{11, 2}, ecs::Entity{12, 5}};
  ecsfixtures::Chain const chain{{ecs::Entity{12, 5}, ecs::Entity{}, ecs::Entity{10, 0}}, ecs::Entity{11, 2}};

  BinaryWriteOptions writing;
  writing.references = &numbering;
  Bytes const bytes = write(chain, writing);
  // links: three elements, entity 2 (written 3), null (0), entity 0 (1); backup: present, entity 1 (2).
  CHECK(lastOf(bytes, 6) == "03" "030001" "0102");

  WriteOptions textWriting;
  textWriting.references = &numbering;
  auto const asValue = toValue(chain, textWriting);
  REQUIRE(asValue.has_value());
  CHECK(read(bytes).value == *asValue);

  ecsfixtures::Chain loaded;
  ReadOptions reading;
  reading.references = &numbering;
  auto const report = loadBinary(bytes, loaded, BinaryLimits::untrusted(), reading);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  CHECK(loaded.links == chain.links);
  CHECK(loaded.backup == chain.backup);
}

TEST_CASE("binary_an_entity_needs_a_numbering_to_be_written_and_to_be_read") {
  auto const alone = toBinary(ecsfixtures::Target{ecs::Entity{3, 1}});
  REQUIRE_FALSE(alone.has_value());
  CHECK(contains(alone.error().message, "numbers its entities"));
  CHECK(alone.error().path == "$.who");
  CHECK(toBinary(ecsfixtures::Target{}).has_value()); // the null entity is fine anywhere

  Numbering numbering;
  numbering.known = {ecs::Entity{1, 0}, ecs::Entity{2, 0}, ecs::Entity{3, 1}};
  BinaryWriteOptions writing;
  writing.references = &numbering;
  Bytes const bytes = write(ecsfixtures::Target{ecs::Entity{3, 1}}, writing);

  ecsfixtures::Target loaded;
  auto const withoutContext = loadBinary(bytes, loaded);
  REQUIRE(withoutContext.has_value());
  CHECK_FALSE(withoutContext->ok());

  Numbering smaller;
  smaller.known = {ecs::Entity{1, 0}};
  ReadOptions reading;
  reading.references = &smaller;
  auto const outOfRange = loadBinary(bytes, loaded, BinaryLimits::untrusted(), reading);
  REQUIRE(outOfRange.has_value());
  REQUIRE_FALSE(outOfRange->issues.empty());
  CHECK(outOfRange->issues[0].path == "$.who");
  CHECK(contains(outOfRange->issues[0].message, "no entity 2"));

  // A numbering that cannot number this entity fails the write, with the reason it gave.
  Numbering nobody;
  writing.references = &nobody;
  auto const unnumbered = toBinary(ecsfixtures::Target{ecs::Entity{3, 1}}, writing);
  REQUIRE_FALSE(unnumbered.has_value());
  CHECK(unnumbered.error().message == "nobody numbered this entity");
}

TEST_CASE("binary_an_asset_is_its_path_and_an_empty_path_is_null") {
  ecsfixtures::Sprite sprite;
  sprite.texture.path = "textures/a.png";
  sprite.extras = {assets::AssetRef<ecsfixtures::Texture>{""}, assets::AssetRef<ecsfixtures::Texture>{"b.png"}};
  sprite.scale = 2.5f;

  Numbering numbering;
  BinaryWriteOptions writing;
  writing.references = &numbering;
  Bytes const bytes = write(sprite, writing);
  CHECK(numbering.assets == std::set<std::string>{"textures/a.png", "b.png"});

  Value const value = read(bytes).value;
  Value const *extras = value.find("extras");
  REQUIRE(extras != nullptr);
  REQUIRE(extras->asArray() != nullptr);
  REQUIRE(extras->asArray()->size() == 2);
  CHECK((*extras->asArray())[0].isNull());
  CHECK(*(*extras->asArray())[1].asString() == "b.png");

  ecsfixtures::Sprite loaded;
  Numbering heard;
  ReadOptions reading;
  reading.references = &heard;
  auto const report = loadBinary(bytes, loaded, BinaryLimits::untrusted(), reading);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  CHECK(loaded.texture.path == "textures/a.png");
  REQUIRE(loaded.extras.size() == 2);
  CHECK(loaded.extras[0].path.empty());
  CHECK(loaded.extras[1].path == "b.png");
  CHECK(loaded.scale == 2.5f);
  CHECK(heard.assets == numbering.assets);

  CHECK(valueOf(sprite) == value);
}

TEST_CASE("binary_a_blob_is_one_block_of_bytes_and_never_goes_through_base64") {
  math::Stream rng(9006, 1);
  for (std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{127}, std::size_t{128}, std::size_t{70000}}) {
    Chunk chunk;
    chunk.name = "c" + std::to_string(size);
    for (std::size_t i = 0; i < size; ++i) {
      chunk.voxels.push_back(static_cast<std::uint8_t>(rng.next()));
    }
    chunk.layers = {{}, {1, 2, 3}, chunk.voxels};
    Bytes const bytes = write(chunk);
    // The blob is in the file as it is in memory, after its length.
    if (size > 0) {
      Bytes const needle = chunk.voxels;
      CHECK(std::search(bytes.begin(), bytes.end(), needle.begin(), needle.end()) != bytes.end());
    }
    BinaryDocument const document = read(bytes);
    Value const *voxels = document.value.find("voxels");
    REQUIRE(voxels != nullptr);
    REQUIRE(voxels->asBytes() != nullptr);
    CHECK(*voxels->asBytes() == chunk.voxels);

    Chunk loaded;
    auto const report = loadBinary(bytes, loaded);
    REQUIRE(report.has_value());
    CHECK(report->issues.empty());
    CHECK(loaded.voxels == chunk.voxels);
    CHECK(loaded.layers == chunk.layers);
    CHECK(write(loaded) == bytes);
  }
}

// ---- What the schema holds, and in which order -----------------------------------------------------------------------------

TEST_CASE("binary_a_type_found_only_through_a_container_is_in_the_schema_and_the_types_are_in_name_order") {
  Reach reach;
  reach.viaOptional = ReachD4{4};
  reach.viaArray = {ReachC3{3}, ReachC3{33}};
  reach.viaMap["k"] = ReachB2{2};
  reach.viaVector = {ReachA1{1}, ReachA1{11}};
  Bytes const bytes = write(reach);

  // Met in the order D4, C3, B2, A1 (and Reach first), written in the order of their names.
  std::string const text(reinterpret_cast<char const *>(bytes.data()), bytes.size());
  std::size_t previous = 0;
  for (std::string_view name : {"test.Reach", "test.Reach.A1", "test.Reach.B2", "test.Reach.C3", "test.Reach.D4"}) {
    std::size_t const at = text.find(name);
    INFO(name);
    REQUIRE(at != std::string::npos);
    CHECK(at > previous);
    previous = at;
  }

  Reach loaded;
  auto const report = loadBinary(bytes, loaded);
  REQUIRE(report.has_value());
  CHECK(report->issues.empty());
  REQUIRE(loaded.viaOptional.has_value());
  CHECK(loaded.viaOptional->x == 4);
  CHECK(loaded.viaArray[1].x == 33);
  CHECK(loaded.viaMap.at("k").x == 2);
  REQUIRE(loaded.viaVector.size() == 2);
  CHECK(loaded.viaVector[1].x == 11);
  CHECK(read(bytes).value == valueOf(reach));
}

TEST_CASE("binary_a_struct_is_written_with_its_own_version_and_each_struct_with_its_own") {
  Room room;
  room.name = "hall";
  room.lights.resize(2);
  Bytes const bytes = write(room);
  Value const value = read(bytes).value;
  CHECK(*value.find("$version")->asInt64() == 1);
  Value const *lights = value.find("lights");
  REQUIRE(lights != nullptr);
  REQUIRE(lights->asArray() != nullptr);
  REQUIRE(lights->asArray()->size() == 2);
  CHECK(*(*lights->asArray())[0].find("$version")->asInt64() == 3); // Light is at version 3
  CHECK(value == valueOf(room));

  // Light is met after Room and listed before it.
  std::string const text(reinterpret_cast<char const *>(bytes.data()), bytes.size());
  CHECK(text.find("test.Light") < text.find("test.Room"));
}

TEST_CASE("binary_an_enum_used_twice_is_in_the_schema_once") {
  Bytes const bytes = write(TwoModes{});
  std::string const text(reinterpret_cast<char const *>(bytes.data()), bytes.size());
  std::size_t count = 0;
  for (std::size_t at = text.find("test.Mode"); at != std::string::npos; at = text.find("test.Mode", at + 1)) {
    ++count;
  }
  CHECK(count == 1);
  TwoModes const back = roundTrip(TwoModes{});
  CHECK(back.first == Mode::Fast);
  CHECK(back.second == Mode::Off);
}

TEST_CASE("binary_an_unsigned_enum_value_that_would_be_negative_if_signed_is_not") {
  CHECK(restOf(write(Wide::High)).ends_with("90" "03")); // the value 200 as a zigzag varint: 400 = 0x90 0x03
  CHECK(roundTrip(Wide::High) == Wide::High);
  CHECK(roundTrip(Wide::Low) == Wide::Low);
}

TEST_CASE("binary_an_entity_the_numbering_calls_gone_is_null_and_the_largest_number_cannot_be_written") {
  Numbering numbering;
  numbering.known = {ecs::Entity{10, 0}};
  numbering.gone.insert(std::bit_cast<std::uint64_t>(ecs::Entity{7, 3}));
  BinaryWriteOptions writing;
  writing.references = &numbering;
  ecsfixtures::Chain const chain{{ecs::Entity{7, 3}, ecs::Entity{10, 0}}, ecs::Entity{7, 3}};
  Bytes const bytes = write(chain, writing);
  // links: two elements, a gone entity (0) and entity 0 (1); backup: present (1), and it is a gone entity (0).
  CHECK(lastOf(bytes, 5) == "02" "00" "01" "01" "00");
}

TEST_CASE("binary_the_number_after_the_largest_cannot_be_written") {
  Numbering numbering;
  numbering.largest = true;
  BinaryWriteOptions writing;
  writing.references = &numbering;
  auto const result = toBinary(ecsfixtures::Target{ecs::Entity{3, 1}}, writing);
  REQUIRE_FALSE(result.has_value());
  CHECK(contains(result.error().message, "too large to write"));
  CHECK(result.error().path == "$.who");
}

TEST_CASE("binary_assets_are_written_without_anybody_listening") {
  ecsfixtures::Sprite sprite;
  sprite.texture.path = "textures/a.png";
  sprite.extras = {assets::AssetRef<ecsfixtures::Texture>{"b.png"}};
  Bytes const bytes = write(sprite);
  ecsfixtures::Sprite loaded;
  auto const report = loadBinary(bytes, loaded);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  CHECK(loaded.texture.path == "textures/a.png");
  REQUIRE(loaded.extras.size() == 1);
  CHECK(loaded.extras[0].path == "b.png");
}
