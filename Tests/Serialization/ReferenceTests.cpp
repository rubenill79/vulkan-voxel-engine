// `Kind::Entity` and `Kind::Asset`: how the walker reads and writes the two kinds of reference through a
// `ReferenceContext`, without any ECS registry. Docs/adr/006-world-snapshots.md.

#include <bit>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Serialization/Convert.hpp"
#include "Serialization/Reference.hpp"
#include "Support/EcsFixtures.hpp"

namespace {

using namespace ecsfixtures;
using ecs::Entity;
using serialization::Kind;
using serialization::ReadOptions;
using serialization::ReadReport;
using serialization::Value;
using serialization::WriteOptions;

/** A context with a fixed numbering: entity i of the document is `known[i]`, and `gone` handles write as null. */
class Numbering final : public serialization::ReferenceContext {
public:
  std::vector<Entity> known;
  std::set<std::uint64_t> gone;
  std::set<std::string> assets;
  std::size_t assetCalls = 0;

  std::expected<std::optional<std::uint64_t>, std::string> writeEntity(std::uint64_t handle) override {
    if (gone.contains(handle)) {
      return std::optional<std::uint64_t>();
    }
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

  void noteAsset(std::string const &path) override {
    ++assetCalls;
    assets.insert(path);
  }
};

Value parsed(std::string_view text) {
  auto value = serialization::parseJson(text);
  REQUIRE(value.has_value());
  return std::move(*value);
}

} // namespace

TEST_CASE("an_entity_and_an_asset_reference_have_their_own_kinds_and_sizes") {
  CHECK(serialization::typeOf<Entity>().kind == Kind::Entity);
  CHECK(serialization::typeOf<Entity>().size == 8);
  CHECK(serialization::typeOf<assets::AssetRef<Texture>>().kind == Kind::Asset);
  CHECK(serialization::typeOf<assets::AssetRef<Texture>>().size == sizeof(std::string));
}

TEST_CASE("a_struct_with_no_members_is_described_as_a_struct_with_no_fields_and_round_trips") {
  CHECK(serialization::typeOf<Selected>().kind == Kind::Struct);
  CHECK(serialization::typeOf<Selected>().structure().fields.empty());
  Selected marker;
  auto written = serialization::toValue(marker);
  REQUIRE(written.has_value());
  CHECK(*written == parsed(R"({"$version": 1})"));
  CHECK(serialization::fromValue(parsed("{}"), marker).ok());
  ReadReport const unknown = serialization::fromValue(parsed(R"({"extra": 1})"), marker);
  CHECK(unknown.ok());
  CHECK(unknown.warnings == 1);
}

TEST_CASE("a_null_entity_is_written_as_null_and_read_back_as_the_null_handle_with_no_context") {
  Target target;
  auto written = serialization::toValue(target);
  REQUIRE(written.has_value());
  CHECK(*written == parsed(R"({"$version": 1, "who": null})"));
  Target other{Entity{3, 4}};
  CHECK(serialization::fromValue(*written, other).ok());
  CHECK(other.who.isNull());
  // A null handle is null whatever its generation.
  Target stale{Entity{Entity::nullIndex, 9}};
  auto again = serialization::toValue(stale);
  REQUIRE(again.has_value());
  CHECK(*again->find("who") == Value());
}

TEST_CASE("a_live_entity_cannot_be_written_or_read_without_a_context_that_numbers_entities") {
  Target target{Entity{2, 0}};
  auto written = serialization::toValue(target);
  REQUIRE_FALSE(written.has_value());
  CHECK(written.error().path == "$.who");
  CHECK(written.error().message.find("numbers its entities") != std::string::npos);

  Target read;
  ReadReport const report = serialization::fromValue(parsed(R"({"who": 0})"), read);
  CHECK_FALSE(report.ok());
  CHECK(report.issues.front().path == "$.who");
  CHECK(report.issues.front().message.find("no document") != std::string::npos);
  CHECK(read.who.isNull());
}

TEST_CASE("the_context_numbers_the_entities_that_are_written") {
  Numbering numbering;
  numbering.known = {Entity{10, 0}, Entity{11, 2}};
  WriteOptions options;
  options.references = &numbering;
  Chain chain{{Entity{11, 2}, Entity{}, Entity{10, 0}}, Entity{11, 2}};
  auto written = serialization::toValue(chain, options);
  REQUIRE(written.has_value());
  CHECK(*written == parsed(R"({"$version": 1, "links": [1, null, 0], "backup": 1})"));
}

TEST_CASE("the_context_may_turn_a_handle_into_null_or_refuse_it") {
  Numbering numbering;
  numbering.known = {Entity{1, 0}};
  Entity const dead{5, 1};
  numbering.gone.insert(std::bit_cast<std::uint64_t>(dead));
  WriteOptions options;
  options.references = &numbering;
  Target gone{dead};
  auto asNull = serialization::toValue(gone, options);
  REQUIRE(asNull.has_value());
  CHECK(*asNull->find("who") == Value());

  Target unknown{Entity{8, 8}};
  auto refused = serialization::toValue(unknown, options);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().path == "$.who");
  CHECK(refused.error().message == "nobody numbered this entity");
}

TEST_CASE("an_entity_number_is_read_through_the_context_into_the_field_wherever_it_sits") {
  Numbering numbering;
  numbering.known = {Entity{4, 1}, Entity{9, 3}};
  ReadOptions options;
  options.references = &numbering;
  Chain chain;
  ReadReport const report =
      serialization::fromValue(parsed(R"({"links": [1, null, 0], "backup": 1})"), chain, options);
  REQUIRE(report.ok());
  REQUIRE(chain.links.size() == 3);
  CHECK(chain.links[0] == Entity{9, 3});
  CHECK(chain.links[1].isNull());
  CHECK(chain.links[2] == Entity{4, 1});
  CHECK(chain.backup == std::optional<Entity>(Entity{9, 3}));
}

TEST_CASE("an_entity_number_the_context_does_not_know_is_an_error_at_the_number_and_the_field_keeps_its_value") {
  Numbering numbering;
  numbering.known = {Entity{4, 1}};
  ReadOptions options;
  options.references = &numbering;
  Target target{Entity{7, 7}};
  std::string const text = "{\n  \"who\": 3\n}";
  auto document = serialization::parseJson(text);
  REQUIRE(document.has_value());
  ReadReport const report = serialization::fromValue(*document, target, options);
  CHECK_FALSE(report.ok());
  REQUIRE(report.issues.size() == 1);
  CHECK(serialization::format(report.issues[0], "t.json", text) == "t.json:2:10: error: $.who: no entity 3");
  CHECK(target.who == Entity{7, 7});
}

TEST_CASE("an_entity_must_be_null_or_a_whole_non_negative_number_and_the_largest_one_reaches_the_context") {
  Numbering numbering;
  numbering.known = {Entity{4, 1}};
  ReadOptions options;
  options.references = &numbering;
  Target target;
  for (char const *wrong : {R"({"who": "0"})", R"({"who": 0.0})", R"({"who": true})", R"({"who": []})"}) {
    ReadReport const report = serialization::fromValue(parsed(wrong), target, options);
    INFO(wrong);
    CHECK_FALSE(report.ok());
    REQUIRE_FALSE(report.issues.empty());
    CHECK(report.issues.front().message.find("whole number") != std::string::npos);
  }
  // The number just past the last entity is not an entity.
  ReadReport const past = serialization::fromValue(parsed(R"({"who": 1})"), target, options);
  CHECK_FALSE(past.ok());
  CHECK(past.issues.front().message == "no entity 1");
  ReadReport const negative = serialization::fromValue(parsed(R"({"who": -1})"), target, options);
  CHECK_FALSE(negative.ok());
  CHECK(negative.issues.front().message.find("not negative") != std::string::npos);
  // Above int64's range a whole number is still a number: the context decides, and here has no such entity.
  ReadReport const huge = serialization::fromValue(parsed(R"({"who": 18446744073709551615})"), target, options);
  CHECK_FALSE(huge.ok());
  CHECK(huge.issues.front().message == "no entity 18446744073709551615");
  CHECK(serialization::fromValue(parsed(R"({"who": 0})"), target, options).ok());
  CHECK(target.who == Entity{4, 1});
}

TEST_CASE("an_asset_reference_is_its_path_as_a_string_and_empty_is_null") {
  Sprite sprite{{"Textures/a.png"}, {{"b.png"}, {}}, 1.0f};
  auto written = serialization::toValue(sprite);
  REQUIRE(written.has_value());
  CHECK(*written ==
        parsed(R"({"$version": 1, "texture": "Textures/a.png", "extras": ["b.png", null], "scale": 1.0})"));

  Sprite read;
  read.texture.path = "old.png";
  CHECK(serialization::fromValue(*written, read).ok());
  CHECK(read.texture.path == "Textures/a.png");
  REQUIRE(read.extras.size() == 2);
  CHECK(read.extras[0].path == "b.png");
  CHECK(read.extras[1].empty());
  CHECK(serialization::fromValue(parsed(R"({"texture": null})"), read).ok());
  CHECK(read.texture.empty());
  read.texture.path = "again.png";
  CHECK(serialization::fromValue(parsed(R"({"texture": ""})"), read).ok());
  CHECK(read.texture.empty());
}

TEST_CASE("an_asset_reference_that_is_not_a_string_is_an_error_and_keeps_its_path") {
  Sprite sprite;
  sprite.texture.path = "keep.png";
  ReadReport const report = serialization::fromValue(parsed(R"({"texture": 4})"), sprite);
  CHECK_FALSE(report.ok());
  CHECK(report.issues.front().path == "$.texture");
  CHECK(report.issues.front().message.find("virtual path") != std::string::npos);
  CHECK(sprite.texture.path == "keep.png");
}

TEST_CASE("the_context_hears_of_every_non_empty_asset_path_read_or_written_and_of_no_empty_one") {
  Numbering writing;
  Sprite sprite{{"a.png"}, {{"b.png"}, {}, {"a.png"}}, 1.0f};
  WriteOptions writeOptions;
  writeOptions.references = &writing;
  REQUIRE(serialization::toValue(sprite, writeOptions).has_value());
  CHECK(writing.assetCalls == 3);
  CHECK(writing.assets == std::set<std::string>{"a.png", "b.png"});

  Numbering reading;
  ReadOptions readOptions;
  readOptions.references = &reading;
  Sprite read;
  REQUIRE(serialization::fromValue(parsed(R"({"texture": "c.png", "extras": ["d.png", null, ""]})"), read, readOptions)
              .ok());
  CHECK(reading.assetCalls == 2);
  CHECK(reading.assets == std::set<std::string>{"c.png", "d.png"});
}

TEST_CASE("a_handle_is_null_by_the_low_half_of_its_bits_alone_and_a_near_miss_is_not_null") {
  using serialization::isNullEntity;
  CHECK(isNullEntity(0xFFFFFFFFull));
  CHECK(isNullEntity(0x0000000700000000ull | 0xFFFFFFFFull)); // whatever the generation
  CHECK(isNullEntity(0xFFFFFFFFFFFFFFFFull));
  CHECK_FALSE(isNullEntity(0xFFFFFFFEull));
  CHECK_FALSE(isNullEntity(0xFFFF0000ull)); // the high half of the index all ones is still an index
  CHECK_FALSE(isNullEntity(0x0000FFFFull));
  CHECK_FALSE(isNullEntity(0xFFFFFFFF00000000ull)); // index 0 of the largest generation
  CHECK_FALSE(isNullEntity(0ull));
}
