#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

#include <doctest/doctest.h>
#include "Assets/Manifest.hpp"

namespace {

assets::Record sampleRecord() {
  assets::Record record;
  record.layer = "base";
  record.source = vfs::FileInfo{4096, 133'700'000'000'000'000};
  record.sourceHash = 0xfedcba9876543210ull; // above 2^63: the text must keep all 64 bits
  record.importer = "json:block";
  record.importerVersion = 3;
  record.dependencies.push_back(assets::Dependency{"Blocks/stone.block.json.meta", false, {}, 0});
  record.dependencies.push_back(
      assets::Dependency{"Blocks/shared.json", true, vfs::FileInfo{77, std::numeric_limits<std::int64_t>::min()}, 0x8000000000000001ull});
  record.outputKey = 0xaaaaaaaabbbbbbbbull;
  record.cookedSize = 1234;
  return record;
}

} // namespace

TEST_CASE("a_record_survives_the_manifest_form_and_back") {
  assets::Record const record = sampleRecord();
  assets::ManifestAsset const entry = assets::toManifest("Blocks/stone.block.json", record);
  CHECK(entry.path == "Blocks/stone.block.json");
  CHECK(assets::toRecord(entry) == record);
}

TEST_CASE("every_field_of_a_record_reaches_the_manifest_entry") {
  assets::ManifestAsset const entry = assets::toManifest("p", sampleRecord());
  CHECK(entry.layer == "base");
  CHECK(entry.importer == "json:block");
  CHECK(entry.importerVersion == 3);
  CHECK(entry.size == 4096);
  CHECK(entry.modified == 133'700'000'000'000'000);
  CHECK(entry.sourceHash == 0xfedcba9876543210ull);
  CHECK(entry.outputKey == 0xaaaaaaaabbbbbbbbull);
  CHECK(entry.cookedSize == 1234);
  REQUIRE(entry.dependencies.size() == 2);
  CHECK(entry.dependencies[0].path == "Blocks/stone.block.json.meta");
  CHECK_FALSE(entry.dependencies[0].exists);
  CHECK(entry.dependencies[1].path == "Blocks/shared.json");
  CHECK(entry.dependencies[1].exists);
  CHECK(entry.dependencies[1].size == 77);
  CHECK(entry.dependencies[1].modified == std::numeric_limits<std::int64_t>::min());
  CHECK(entry.dependencies[1].hash == 0x8000000000000001ull);
}

TEST_CASE("a_manifest_round_trips_through_its_text_with_every_bit_of_every_number") {
  assets::Manifest manifest;
  manifest.cookVersion = assets::cookFormatVersion;
  manifest.assets.push_back(assets::toManifest("A/one.json", sampleRecord()));
  assets::Record other = sampleRecord();
  other.dependencies.clear();
  other.outputKey = std::numeric_limits<std::uint64_t>::max();
  other.source.modified = -1;
  manifest.assets.push_back(assets::toManifest("B/two.bin", other));

  std::string const text = assets::dumpManifest(manifest);
  REQUIRE_FALSE(text.empty());
  CHECK(text.find('\n') == std::string::npos); // one line

  auto const parsed = assets::parseManifest(text);
  REQUIRE(parsed.has_value());
  CHECK(parsed->cookVersion == assets::cookFormatVersion);
  REQUIRE(parsed->assets.size() == 2);
  CHECK(assets::toRecord(parsed->assets[0]) == sampleRecord());
  CHECK(parsed->assets[0].path == "A/one.json");
  CHECK(assets::toRecord(parsed->assets[1]) == other);
  CHECK(parsed->assets[1].path == "B/two.bin");
  CHECK(assets::dumpManifest(*parsed) == text); // and the text is the same again
}

TEST_CASE("an_empty_manifest_is_valid") {
  assets::Manifest manifest;
  manifest.cookVersion = assets::cookFormatVersion;
  auto const parsed = assets::parseManifest(assets::dumpManifest(manifest));
  REQUIRE(parsed.has_value());
  CHECK(parsed->assets.empty());
  CHECK(parsed->cookVersion == assets::cookFormatVersion);
}

TEST_CASE("a_manifest_that_is_not_one_is_refused_with_a_reason_that_has_a_place_in_it") {
  auto const garbage = assets::parseManifest("{ this is not json");
  REQUIRE_FALSE(garbage.has_value());
  CHECK(garbage.error().find("manifest.json:1:") != std::string::npos);

  auto const empty = assets::parseManifest("");
  CHECK_FALSE(empty.has_value());

  auto const wrongType = assets::parseManifest(R"({"cookVersion": "one", "assets": []})");
  REQUIRE_FALSE(wrongType.has_value());
  CHECK(wrongType.error().find("cookVersion") != std::string::npos);

  auto const wrongEntry = assets::parseManifest(R"({"cookVersion": 1, "assets": [{"path": 5}]})");
  REQUIRE_FALSE(wrongEntry.has_value());
  CHECK(wrongEntry.error().find("assets[0].path") != std::string::npos);

  auto const tooBig = assets::parseManifest(R"({"cookVersion": 1, "assets": [{"size": -1}]})");
  CHECK_FALSE(tooBig.has_value());
}

TEST_CASE("a_manifest_with_fields_it_does_not_know_still_reads_and_a_missing_field_keeps_its_default") {
  auto const parsed = assets::parseManifest(
      R"({"$version": 1, "cookVersion": 1, "note": "from a newer build", "assets": [{"path": "x.json", "extra": true}]})");
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->assets.size() == 1);
  CHECK(parsed->assets[0].path == "x.json");
  CHECK(parsed->assets[0].outputKey == 0);
  CHECK(parsed->assets[0].dependencies.empty());
}

TEST_CASE("a_manifest_bigger_than_an_untrusted_file_may_be_still_reads_because_the_cache_is_the_programs_own") {
  assets::Manifest manifest;
  manifest.cookVersion = assets::cookFormatVersion;
  for (int i = 0; i < 20; ++i) {
    assets::ManifestAsset entry = assets::toManifest(std::string(900'000, static_cast<char>('a' + i)), sampleRecord());
    manifest.assets.push_back(std::move(entry));
  }
  std::string const text = assets::dumpManifest(manifest);
  REQUIRE(text.size() > std::size_t{16} * 1024 * 1024); // over what a mod's file may be
  auto const parsed = assets::parseManifest(text);
  REQUIRE(parsed.has_value());
  CHECK(parsed->assets.size() == 20);
}
