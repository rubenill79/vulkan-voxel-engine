#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Assets/Importer.hpp"
#include "Assets/Importers.hpp"
#include "Logging/Log.hpp"
#include "Math/Hash.hpp"
#include "Memory/Category.hpp"
#include "Serialization/Registry.hpp"
#include "Support/MemoryFiles.hpp"
#include "Support/SerializationFixtures.hpp"

namespace {

using support::bytesOf;
using support::textOf;

std::pmr::memory_resource &heap() { return *std::pmr::get_default_resource(); }

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

assets::ImportContext contextFor(support::MemoryFiles &files, std::string path, std::string_view source) {
  return assets::ImportContext(files.files, heap(), std::move(path), bytesOf(source));
}

} // namespace

TEST_CASE("a_context_shows_the_importer_its_path_and_its_source_as_bytes_and_as_text") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, "Data/a.json", "{\"a\": 1}");
  CHECK(context.path() == "Data/a.json");
  CHECK(textOf(context.source()) == "{\"a\": 1}");
  CHECK(context.sourceText() == "{\"a\": 1}");
  CHECK(context.settings().isObject());
  CHECK(context.settings().asObject()->empty());
  CHECK(context.dependencies().empty());
}

TEST_CASE("a_dependency_that_is_read_is_remembered_with_what_was_there") {
  support::MemoryFiles files;
  files.set("Data/shared.txt", "shared text");
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "Data/a.json", "{}");

  auto const bytes = context.readDependency("Data/shared.txt");
  REQUIRE(bytes.has_value());
  CHECK(textOf({bytes->data(), bytes->size()}) == "shared text");

  REQUIRE(context.dependencies().size() == 1);
  assets::Dependency const &dependency = context.dependencies()[0];
  CHECK(dependency.path == "Data/shared.txt");
  CHECK(dependency.exists);
  CHECK(dependency.info == files.files.stat("Data/shared.txt")->info);
  CHECK(dependency.hash == math::hashBytes("shared text", 11));
}

TEST_CASE("a_dependency_that_is_missing_is_an_error_and_is_remembered_as_missing") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, "Data/a.json", "{}");
  auto const missing = context.readDependency("Data/not_there.txt");
  REQUIRE_FALSE(missing.has_value());
  CHECK(contains(missing.error(), "not_there.txt"));
  REQUIRE(context.dependencies().size() == 1);
  CHECK(context.dependencies()[0].path == "Data/not_there.txt");
  CHECK_FALSE(context.dependencies()[0].exists);
  CHECK(context.dependencies()[0].hash == 0);
}

TEST_CASE("a_path_that_cannot_name_a_file_is_an_error_and_is_not_remembered") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, "Data/a.json", "{}");
  CHECK_FALSE(context.readDependency("../outside.txt").has_value());
  CHECK_FALSE(context.readDependency("a\\b.txt").has_value());
  CHECK(context.dependencies().empty());
}

TEST_CASE("reading_the_same_dependency_twice_is_remembered_once_and_in_the_order_first_read") {
  support::MemoryFiles files;
  files.set("one.txt", "1");
  files.set("two.txt", "2");
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "a.json", "{}");
  REQUIRE(context.readDependency("one.txt").has_value());
  REQUIRE(context.readDependency("two.txt").has_value());
  REQUIRE(context.readDependency("one.txt").has_value());
  REQUIRE(context.dependencies().size() == 2);
  CHECK(context.dependencies()[0].path == "one.txt");
  CHECK(context.dependencies()[1].path == "two.txt");
}

TEST_CASE("a_dependency_that_changes_between_two_reads_is_remembered_as_the_later_read") {
  support::MemoryFiles files;
  files.set("one.txt", "first");
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "a.json", "{}");
  REQUIRE(context.readDependency("one.txt").has_value());
  files.set("one.txt", "second version");
  files.files.rescan();
  REQUIRE(context.readDependency("one.txt").has_value());
  REQUIRE(context.dependencies().size() == 1);
  CHECK(context.dependencies()[0].hash == math::hashBytes("second version", 14));
}

TEST_CASE("a_dependency_is_read_into_the_contexts_memory_and_counted_there") {
  support::MemoryFiles files;
  files.set("big.txt", std::string(10'000, 'x'));
  files.files.rescan();
  memory::Category category("test.import.counted");
  {
    assets::ImportContext context(files.files, category, "a.json", bytesOf("{}", category));
    CHECK(category.liveBytes() == 2);
    auto const bytes = context.readDependency("big.txt");
    REQUIRE(bytes.has_value());
    CHECK(category.liveBytes() == 10'002);
  }
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("a_dependency_over_the_memory_budget_is_refused_and_remembered_with_no_hash") {
  support::MemoryFiles files;
  files.set("big.txt", std::string(10'000, 'x'));
  files.files.rescan();
  memory::Category category("test.import.refused", memory::CategoryOptions{.limit = 1000});
  assets::ImportContext context(files.files, category, "a.json", bytesOf("{}", category));
  auto const refused = context.readDependency("big.txt");
  REQUIRE_FALSE(refused.has_value());
  REQUIRE(context.dependencies().size() == 1);
  CHECK(context.dependencies()[0].exists);
  CHECK(context.dependencies()[0].hash == 0);
}

TEST_CASE("a_missing_sidecar_leaves_empty_settings_and_is_the_first_dependency") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, "Textures/grass.png", "png bytes");
  REQUIRE(context.loadSidecar().has_value());
  CHECK(context.settings().asObject()->empty());
  REQUIRE(context.dependencies().size() == 1);
  CHECK(context.dependencies()[0].path == "Textures/grass.png.meta");
  CHECK_FALSE(context.dependencies()[0].exists);
}

TEST_CASE("a_sidecar_gives_the_settings_and_comes_before_every_other_dependency") {
  support::MemoryFiles files;
  files.set("Textures/grass.png.meta", "// settings\n{\"srgb\": true, \"mips\": 4,}\n");
  files.set("Textures/other.txt", "x");
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "Textures/grass.png", "png bytes");
  REQUIRE(context.loadSidecar().has_value());
  REQUIRE(context.readDependency("Textures/other.txt").has_value());
  serialization::Value const *srgb = context.settings().find("srgb");
  REQUIRE(srgb != nullptr);
  CHECK(srgb->asBool() == true);
  REQUIRE(context.settings().find("mips") != nullptr);
  CHECK(context.settings().find("mips")->asInt64() == 4);
  REQUIRE(context.dependencies().size() == 2);
  CHECK(context.dependencies()[0].path == "Textures/grass.png.meta");
  CHECK(context.dependencies()[0].exists);
  CHECK(context.dependencies()[1].path == "Textures/other.txt");
}

TEST_CASE("a_sidecar_that_is_not_json_or_not_an_object_fails_with_its_name_and_place") {
  support::MemoryFiles files;
  files.set("a.bin.meta", "{\n  \"mips\": ,\n}");
  files.set("b.bin.meta", "[1, 2]");
  files.set("c.bin.meta", "");
  files.files.rescan();

  assets::ImportContext broken = contextFor(files, "a.bin", "x");
  auto const syntax = broken.loadSidecar();
  REQUIRE_FALSE(syntax.has_value());
  CHECK(contains(syntax.error(), "a.bin.meta:2:"));
  CHECK(broken.settings().asObject()->empty());

  assets::ImportContext array = contextFor(files, "b.bin", "x");
  auto const notObject = array.loadSidecar();
  REQUIRE_FALSE(notObject.has_value());
  CHECK(contains(notObject.error(), "b.bin.meta"));
  CHECK(contains(notObject.error(), "object"));

  assets::ImportContext empty = contextFor(files, "c.bin", "x");
  CHECK_FALSE(empty.loadSidecar().has_value());
}

TEST_CASE("a_sidecar_that_is_a_folder_is_an_error_not_a_missing_file") {
  support::MemoryFiles files;
  files.set("a.bin.meta/inside.txt", "x"); // `a.bin.meta` is a directory
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "a.bin", "x");
  CHECK_FALSE(context.loadSidecar().has_value());
}

TEST_CASE("the_raw_importer_gives_back_the_source_byte_for_byte") {
  support::MemoryFiles files;
  std::string source;
  for (int i = 0; i < 256; ++i) {
    source.push_back(static_cast<char>(i));
  }
  assets::ImportContext context = contextFor(files, "Data/table.bin", source);
  assets::RawImporter const importer({".bin", ".txt"});
  CHECK(importer.name() == "raw");
  CHECK(importer.version() == 1);
  CHECK(importer.suffixes() == std::vector<std::string>{".bin", ".txt"});
  auto const cooked = importer.import(context);
  REQUIRE(cooked.has_value());
  CHECK(textOf({cooked->data(), cooked->size()}) == source);

  assets::ImportContext none = contextFor(files, "Data/empty.bin", "");
  auto const nothing = importer.import(none);
  REQUIRE(nothing.has_value());
  CHECK(nothing->empty());
}

TEST_CASE("the_raw_importer_makes_its_result_in_the_contexts_memory_and_takes_its_version") {
  support::MemoryFiles files;
  memory::Category category("test.import.raw");
  assets::RawImporter const importer({".bin"}, 7);
  CHECK(importer.version() == 7);
  assets::ImportContext context(files.files, category, "a.bin", bytesOf("hello", category));
  CHECK(category.liveBytes() == 5);
  auto const cooked = importer.import(context);
  REQUIRE(cooked.has_value());
  CHECK(category.liveBytes() == 10); // the source and the copy
  CHECK(cooked->get_allocator().resource() == &category);
}

TEST_CASE("an_importer_that_allocates_over_the_layers_budget_throws_bad_alloc") {
  // Not an error value: the database turns the exception into a refusal of the layer's memory budget.
  support::MemoryFiles files;
  memory::Category tight("test.import.rawtight", memory::CategoryOptions{.limit = 8});
  assets::RawImporter const importer({".bin"});
  assets::ImportContext context(files.files, tight, "a.bin", bytesOf("hello", tight));
  CHECK_THROWS_AS(static_cast<void>(importer.import(context)), std::bad_alloc);
  CHECK(tight.liveBytes() == 5);
}

TEST_CASE("the_json_importer_strips_comments_and_writes_compact_json") {
  support::MemoryFiles files;
  std::string const source = "\xEF\xBB\xBF// a block\n{\n  \"name\": \"stone\", /* hardness */ \"hardness\": 1.5,\n  \"tags\": [\"a\", \"b\",],\n}\n";
  assets::ImportContext context = contextFor(files, "Blocks/stone.json", source);
  assets::JsonImporter const importer;
  CHECK(importer.name() == "json");
  CHECK(importer.suffixes() == std::vector<std::string>{".json"});
  auto const cooked = importer.import(context);
  REQUIRE(cooked.has_value());
  CHECK(textOf({cooked->data(), cooked->size()}) == R"({"name":"stone","hardness":1.5,"tags":["a","b"]})");
}

TEST_CASE("the_same_json_meaning_gives_the_same_cooked_bytes_however_it_was_written") {
  support::MemoryFiles files;
  assets::JsonImporter const importer;
  assets::ImportContext spread = contextFor(files, "a.json", "{ \"x\" : [ 1 , 2 ] ,\n \"y\":true }");
  assets::ImportContext tight = contextFor(files, "b.json", "{\"x\":[1,2],\"y\":true}//c");
  auto const one = importer.import(spread);
  auto const two = importer.import(tight);
  REQUIRE(one.has_value());
  REQUIRE(two.has_value());
  CHECK(textOf({one->data(), one->size()}) == textOf({two->data(), two->size()}));
}

TEST_CASE("the_json_importer_reports_a_syntax_error_with_the_file_and_the_line") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, "Blocks/broken.json", "{\n  \"a\": 1,\n  \"b\": oops\n}");
  assets::JsonImporter const importer;
  auto const cooked = importer.import(context);
  REQUIRE_FALSE(cooked.has_value());
  CHECK(contains(cooked.error(), "Blocks/broken.json:3:"));
  CHECK(contains(cooked.error(), "error"));
}

TEST_CASE("the_json_importer_takes_the_suffixes_it_is_given") {
  assets::JsonImporter const importer({".block.json", ".item.json"}, 4);
  CHECK(importer.suffixes() == std::vector<std::string>{".block.json", ".item.json"});
  CHECK(importer.version() == 4);
}

TEST_CASE("the_typed_importer_cooks_the_canonical_form_with_defaults_and_the_version") {
  support::MemoryFiles files;
  assets::TypedJsonImporter<fixtures::Stack> const importer("json:stack", {".stack.json"});
  CHECK(importer.name() == "json:stack");
  CHECK(importer.suffixes() == std::vector<std::string>{".stack.json"});
  CHECK(importer.version() == 1);

  assets::ImportContext partial = contextFor(files, "a.stack.json", "{\"count\": 5} // item left out");
  auto const cooked = importer.import(partial);
  REQUIRE(cooked.has_value());
  CHECK(textOf({cooked->data(), cooked->size()}) == R"({"$version":1,"item":"air","count":5})");

  assets::ImportContext full = contextFor(files, "b.stack.json", "{\"count\": 5, \"item\": \"air\"}");
  auto const same = importer.import(full);
  REQUIRE(same.has_value());
  CHECK(textOf({same->data(), same->size()}) == textOf({cooked->data(), cooked->size()}));
}

TEST_CASE("the_typed_importer_refuses_a_wrong_value_with_its_place_and_lists_every_problem") {
  support::MemoryFiles files;
  assets::TypedJsonImporter<fixtures::Stack> const importer("json:stack", {".stack.json"});
  assets::ImportContext context =
      contextFor(files, "bad.stack.json", "{\n  \"count\": 300,\n  \"item\": 5\n}");
  auto const cooked = importer.import(context);
  REQUIRE_FALSE(cooked.has_value());
  CHECK(contains(cooked.error(), "bad.stack.json:2:"));
  CHECK(contains(cooked.error(), "count"));
  CHECK(contains(cooked.error(), "bad.stack.json:3:"));
  CHECK(contains(cooked.error(), "item"));
}

TEST_CASE("the_typed_importer_reports_a_syntax_error_of_the_text_itself") {
  support::MemoryFiles files;
  assets::TypedJsonImporter<fixtures::Stack> const importer("json:stack", {".stack.json"});
  assets::ImportContext context = contextFor(files, "bad.stack.json", "{\"count\": }");
  auto const cooked = importer.import(context);
  REQUIRE_FALSE(cooked.has_value());
  CHECK(contains(cooked.error(), "bad.stack.json:1:"));
}

TEST_CASE("the_typed_importer_warns_about_an_unknown_field_and_still_cooks") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  support::MemoryFiles files;
  assets::TypedJsonImporter<fixtures::Stack> const importer("json:stack", {".stack.json"});
  assets::ImportContext context = contextFor(files, "w.stack.json", "{\"count\": 2, \"colour\": \"red\"}");
  auto const cooked = importer.import(context);
  REQUIRE(cooked.has_value());
  CHECK(textOf({cooked->data(), cooked->size()}) == R"({"$version":1,"item":"air","count":2})");

  bool warned = false;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == "assets.import" && entry.level == logging::Level::Warning && contains(entry.message, "w.stack.json") &&
        contains(entry.message, "colour")) {
      warned = true;
    }
  }
  CHECK(warned);
}

TEST_CASE("the_typed_importer_brings_old_data_up_to_date_with_the_registry_migrations") {
  serialization::TypeRegistry registry;
  REQUIRE(registry.add<fixtures::Light>());
  registry.addMigration("test.Light", 1, [](serialization::Value &object, std::string &) {
    object.set("intensity", serialization::Value::real(5.0));
    return true;
  });
  registry.addMigration("test.Light", 2, [](serialization::Value &, std::string &) { return true; });

  support::MemoryFiles files;
  assets::TypedJsonImporter<fixtures::Light> const importer("json:light", {".light.json"}, &registry);
  assets::ImportContext old = contextFor(files, "old.light.json", "{\"$version\": 1, \"label\": \"lamp\"}");
  auto const cooked = importer.import(old);
  REQUIRE(cooked.has_value());
  std::string const text = textOf({cooked->data(), cooked->size()});
  CHECK(contains(text, "\"$version\":3"));
  CHECK(contains(text, "\"intensity\":5.0"));
  CHECK(contains(text, "\"label\":\"lamp\""));

  // Without the registry the old version cannot be read, and that is an error, not a silent guess.
  assets::TypedJsonImporter<fixtures::Light> const blind("json:light", {".light.json"});
  assets::ImportContext again = contextFor(files, "old.light.json", "{\"$version\": 1, \"label\": \"lamp\"}");
  CHECK_FALSE(blind.import(again).has_value());
}

TEST_CASE("the_json_importer_refuses_a_document_nested_deeper_than_an_untrusted_file_may_be") {
  support::MemoryFiles files;
  std::string source(100, '[');
  source += std::string(100, ']');
  assets::ImportContext context = contextFor(files, "deep.json", source);
  assets::JsonImporter const importer;
  CHECK_FALSE(importer.import(context).has_value());

  std::string fine(40, '[');
  fine += std::string(40, ']');
  assets::ImportContext shallow = contextFor(files, "shallow.json", fine);
  CHECK(importer.import(shallow).has_value());
}

namespace fixtures {

struct ByteList {
  std::vector<std::int8_t> values; // not uint8_t: a vector of those is a blob (base64 text), not a list of numbers
};
ENGINE_TYPE(ByteList, "test.ImporterBytes", 1, ENGINE_FIELD(values))

} // namespace fixtures

TEST_CASE("the_typed_importer_lists_each_problem_on_a_line_of_its_own_and_counts_the_ones_it_cut") {
  support::MemoryFiles files;
  assets::TypedJsonImporter<fixtures::ByteList> const importer("json:bytes", {".bytes.json"});
  std::string source = "{\"values\": [";
  for (int i = 0; i < 25; ++i) {
    source += i == 0 ? "300" : ", 300"; // each is too big for a byte
  }
  source += "]}";
  assets::ImportContext context = contextFor(files, "many.bytes.json", source);
  auto const cooked = importer.import(context);
  REQUIRE_FALSE(cooked.has_value());
  CHECK(std::ranges::count(cooked.error(), '\n') == 20); // 20 problems are kept: 19 line ends between them, one before the count
  CHECK(contains(cooked.error(), "many.bytes.json:1:"));
  CHECK(contains(cooked.error(), "many.bytes.json: and 5 more problems"));
}
