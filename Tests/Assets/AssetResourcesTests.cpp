// `AssetResources<T>`: the resource cache fed by the asset database, and reloaded in place when an asset changes. Every test
// runs the chain the application's frame runs, with no window and no files on disk: an edit to a file in memory, the VFS's
// rescan, the database's `apply`, the import, and the bus's `dispatch`.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Assets/Importers.hpp"
#include "Logging/Log.hpp"
#include "Resources/ResourceCache.hpp"
#include "Serialization/Registry.hpp"
#include "Serialization/Value.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/SerializationFixtures.hpp"
#include "VFS/Source.hpp"

namespace {

using assets::AssetResources;
using fixtures::Stack;
using resources::Ref;
using resources::ResourceState;
using support::contains;
using support::Setup;

/** A database with the test importers and one for `.stack.json` files, and the way to run a frame over it. */
struct Rig {
  Rig() : setup(0), database(setup.make()) {
    REQUIRE(database->addImporter(
        std::make_unique<assets::TypedJsonImporter<Stack>>("json:stack", std::vector<std::string>{".stack.json"})));
  }

  void put(std::string const &path, std::string_view text) { setup.files.set(path, text); }
  void remove(std::string_view path) { REQUIRE(setup.files.remove(path)); }

  void scan() {
    setup.files.files.rescan();
    database->scan();
  }

  /** What the application does in a frame for the files: see the changes, finish the imports. The events wait for `dispatch`. */
  void settle() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
  }

  /** The whole frame, the delivery of events included. */
  void frame() {
    settle();
    setup.bus.dispatch();
  }

  Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
};

assets::Decoder<std::string> textDecoder() {
  return [](std::span<std::byte const> cooked, std::string_view) -> std::expected<std::string, std::string> {
    return support::textOf(cooked);
  };
}

/** Refuses text that has BAD in it: cooked bytes that import well and still cannot be used. */
assets::Decoder<std::string> pickyDecoder(int *calls = nullptr) {
  return [calls](std::span<std::byte const> cooked, std::string_view path) -> std::expected<std::string, std::string> {
    if (calls != nullptr) {
      ++*calls;
    }
    std::string text = support::textOf(cooked);
    if (text.find("BAD") != std::string::npos) {
      return std::unexpected(std::string(path) + ": this text says BAD");
    }
    return text;
  };
}

std::size_t warningsAbout(std::shared_ptr<logging::MemorySink> const &sink, std::string_view channel, std::string_view part) {
  std::size_t count = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == channel && entry.level == logging::Level::Warning && contains(entry.message, part)) {
      ++count;
    }
  }
  return count;
}

} // namespace

TEST_CASE("a_resource_made_from_an_asset_has_the_decoded_data_the_id_of_its_path_and_is_shared_by_every_acquire") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone", "count": 3})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());

  Ref<Stack> const first = resources.acquire("a.stack.json");
  REQUIRE(first.isReady());
  CHECK(first->item == "stone");
  CHECK(first->count == 3);
  CHECK(first.version() == 1);
  CHECK(first.id() == assets::idOf("a.stack.json"));

  Ref<Stack> const second = resources.acquire(assets::idOf("a.stack.json"));
  CHECK(second.get() == first.get());
  CHECK(resources.cache().useCount(first.id()) == 2);
  CHECK(resources.cache().size() == 1);
  CHECK(rig.database->info("a.stack.json")->status == assets::Status::Ready);
}

TEST_CASE("the_import_that_an_acquire_made_does_not_make_the_event_load_the_resource_again") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());

  Ref<Stack> const stone = resources.acquire("a.stack.json"); // the asset was not imported yet: this imports it and queues Imported
  REQUIRE(stone.isReady());
  REQUIRE(rig.setup.bus.pendingCount() == 1);
  rig.setup.bus.dispatch();
  CHECK(stone.version() == 1);
}

TEST_CASE("an_edited_file_reloads_the_resource_in_place_at_the_dispatch_and_not_before") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone", "count": 3})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stone = resources.acquire("a.stack.json");
  REQUIRE(stone.isReady());

  rig.put("a.stack.json", R"({"item": "dirt", "count": 9})");
  rig.settle(); // imported and installed, its event is waiting on the bus
  CHECK(stone->item == "stone");
  CHECK(stone.version() == 1);

  rig.setup.bus.dispatch();
  CHECK(stone->item == "dirt");
  CHECK(stone->count == 9);
  CHECK(stone.version() == 2);
  CHECK(stone.isReady());
  CHECK(stone.error().empty());
}

TEST_CASE("two_results_waiting_at_the_dispatch_reload_the_resource_once_to_the_newest") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "one"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stack = resources.acquire("a.stack.json");
  rig.setup.bus.dispatch();

  rig.put("a.stack.json", R"({"item": "two"})");
  rig.settle();
  rig.put("a.stack.json", R"({"item": "three"})");
  rig.settle();
  REQUIRE(rig.setup.bus.pendingCount() == 2);
  rig.setup.bus.dispatch();
  CHECK(stack->item == "three");
  CHECK(stack.version() == 2); // one reload took both
}

TEST_CASE("a_touched_file_with_the_same_bytes_reloads_nothing") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone", "count": 3})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stone = resources.acquire("a.stack.json");
  rig.setup.bus.dispatch();

  rig.put("a.stack.json", R"({"item": "stone", "count": 3})"); // saved again: a new stamp, the same bytes
  rig.frame();
  CHECK(stone.version() == 1);
  CHECK(rig.database->stats().unchanged == 1);
}

TEST_CASE("a_broken_edit_keeps_the_data_and_fixing_the_file_reloads_it") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone", "count": 3})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stone = resources.acquire("a.stack.json");
  rig.setup.bus.dispatch();

  rig.put("a.stack.json", R"({"item": "dirt", "count": )"); // not JSON
  rig.frame();
  CHECK(stone.isReady());
  CHECK(stone->item == "stone");
  CHECK(stone.version() == 1);
  CHECK(rig.database->info("a.stack.json")->status == assets::Status::Failed);

  rig.put("a.stack.json", R"({"item": "dirt", "count": 4})");
  rig.frame();
  CHECK(stone->item == "dirt");
  CHECK(stone->count == 4);
  CHECK(stone.version() == 2);
}

TEST_CASE("cooked_bytes_the_decoder_refuses_keep_the_old_data_with_the_reason_and_one_warning") {
  Rig rig;
  rig.put("a.txt", "fine");
  rig.scan();
  int calls = 0;
  AssetResources<std::string> resources(*rig.database, rig.setup.bus, pickyDecoder(&calls));
  Ref<std::string> const text = resources.acquire("a.txt");
  REQUIRE(text.isReady());
  CHECK(*text == "FINE");
  rig.setup.bus.dispatch();
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);

  rig.put("a.txt", "bad");
  rig.frame();
  CHECK(calls == 2);
  CHECK(*text == "FINE");
  CHECK(text.version() == 1);
  CHECK(contains(text.error(), "a.txt: this text says BAD"));
  CHECK(warningsAbout(sink, "assets.resources", "a.txt: the new cooked data cannot be used, so the old data stays: a.txt: this text says BAD") == 1);

  rig.put("a.txt", "better");
  rig.frame();
  CHECK(*text == "BETTER");
  CHECK(text.version() == 2);
  CHECK(text.error().empty());
  CHECK(warningsAbout(sink, "assets.resources", "") == 1);
}

TEST_CASE("a_resource_whose_first_load_failed_is_loaded_when_the_file_is_fixed") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": )");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stack = resources.acquire("a.stack.json");
  CHECK(stack.state() == ResourceState::Failed);
  CHECK(stack.get() == nullptr);
  CHECK(stack.version() == 0);
  CHECK(contains(stack.error(), "a.stack.json:1:"));
  rig.setup.bus.dispatch();

  rig.put("a.stack.json", R"({"item": "stone", "count": 2})");
  rig.frame();
  REQUIRE(stack.isReady());
  CHECK(stack->item == "stone");
  CHECK(stack.version() == 1);
  CHECK(stack.error().empty());
}

TEST_CASE("a_path_with_no_asset_is_a_failed_resource_that_loads_when_a_file_appears_there") {
  Rig rig;
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const late = resources.acquire("late.stack.json");
  CHECK(late.state() == ResourceState::Failed);
  CHECK(contains(late.error(), "there is no asset with the id"));

  rig.put("late.stack.json", R"({"item": "late"})");
  rig.settle();
  CHECK(rig.database->info("late.stack.json")->status == assets::Status::Pending); // nothing asked for it: not imported yet
  rig.setup.bus.dispatch(); // the Added event: the resource is loaded now, which imports the asset
  REQUIRE(late.isReady());
  CHECK(late->item == "late");
  CHECK(late.version() == 1);
  CHECK(rig.database->info("late.stack.json")->status == assets::Status::Ready);
}

TEST_CASE("removing_the_file_keeps_the_data_with_one_warning_and_making_the_file_again_loads_it_again") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone"})");
  rig.put("unused.stack.json", R"({"item": "nobody asked"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stone = resources.acquire("a.stack.json");
  rig.setup.bus.dispatch();
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);

  rig.remove("a.stack.json");
  rig.remove("unused.stack.json"); // no resource was made from it: nothing to say
  rig.frame();
  CHECK_FALSE(rig.database->info("a.stack.json").has_value());
  REQUIRE(stone.isReady());
  CHECK(stone->item == "stone");
  CHECK(stone.version() == 1);
  CHECK(warningsAbout(sink, "assets.resources", "a.stack.json: the file is gone") == 1);

  rig.put("a.stack.json", R"({"item": "granite"})");
  rig.frame(); // Added: the asset is new, so its versions start again, and the resource must not take that for "already seen"
  CHECK(stone->item == "granite");
  CHECK(stone.version() == 2);
  CHECK(warningsAbout(sink, "assets.resources", "") == 1);
}

TEST_CASE("a_file_made_again_broken_loads_when_it_is_fixed_though_the_versions_of_the_new_asset_start_again") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stack = resources.acquire("a.stack.json");
  rig.setup.bus.dispatch();
  rig.put("a.stack.json", R"({"item": "dirt"})");
  rig.frame();
  REQUIRE(stack.version() == 2); // the database's version of the asset is 2 as well

  rig.remove("a.stack.json");
  rig.frame();
  rig.put("a.stack.json", R"({"item": )"); // back, and broken: the new asset has no result
  rig.frame();
  CHECK(stack->item == "dirt");
  CHECK(stack.version() == 2);

  rig.put("a.stack.json", R"({"item": "granite"})"); // its first result is version 1, below the 2 the resource was made from
  rig.frame();
  CHECK(stack->item == "granite");
  CHECK(stack.version() == 3);
}

TEST_CASE("an_edit_drops_a_resource_nobody_holds_and_the_next_acquire_loads_the_new_data") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  resources::AssetId id;
  {
    Ref<Stack> const stone = resources.acquire("a.stack.json");
    id = stone.id();
  }
  rig.setup.bus.dispatch();
  REQUIRE(resources.cache().contains(id));
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);

  rig.put("a.stack.json", R"({"item": "dirt"})");
  rig.frame();
  CHECK_FALSE(resources.cache().contains(id)); // the cache drops what nobody holds instead of loading it
  CHECK(warningsAbout(sink, "assets.resources", "") == 0);

  Ref<Stack> const dirt = resources.acquire("a.stack.json");
  CHECK(dirt->item == "dirt");
  CHECK(dirt.version() == 1);
}

TEST_CASE("collect_frees_what_nobody_holds_and_a_later_edit_still_reloads_what_is_held") {
  Rig rig;
  rig.put("held.stack.json", R"({"item": "held"})");
  rig.put("dropped.stack.json", R"({"item": "dropped"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const held = resources.acquire("held.stack.json");
  {
    Ref<Stack> const dropped = resources.acquire("dropped.stack.json");
  }
  CHECK(resources.collect() == 1); // before the events of the two imports are delivered
  CHECK(resources.cache().size() == 1);
  rig.setup.bus.dispatch();
  CHECK(held.version() == 1); // the import that made the held one is still known to be seen

  rig.put("held.stack.json", R"({"item": "held again"})");
  rig.frame();
  CHECK(held->item == "held again");
  CHECK(held.version() == 2);
}

TEST_CASE("a_layer_on_top_reloads_the_resource_with_its_file_and_taking_the_layer_away_brings_the_base_back") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "base"})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const stack = resources.acquire("a.stack.json");
  rig.setup.bus.dispatch();
  REQUIRE(stack->item == "base");

  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("a.stack.json", R"({"item": "mod"})");
  auto const mounted = rig.setup.files.files.mount("mod", mod);
  REQUIRE(mounted.has_value());
  rig.database->apply(*mounted);
  rig.database->waitIdle();
  rig.setup.bus.dispatch();
  CHECK(stack->item == "mod");
  CHECK(stack.version() == 2);
  CHECK(stack.id() == assets::idOf("a.stack.json")); // the same resource, not a second one

  auto const unmounted = rig.setup.files.files.unmount("mod");
  REQUIRE(unmounted.has_value());
  rig.database->apply(*unmounted);
  rig.database->waitIdle();
  rig.setup.bus.dispatch();
  CHECK(stack->item == "base");
  CHECK(stack.version() == 3);
}

TEST_CASE("resources_of_two_types_over_one_database_each_follow_their_own_assets") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone"})");
  rig.put("b.txt", "words");
  rig.scan();
  AssetResources<Stack> stacks(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  AssetResources<std::string> texts(*rig.database, rig.setup.bus, textDecoder());
  Ref<Stack> const stack = stacks.acquire("a.stack.json");
  Ref<std::string> const text = texts.acquire("b.txt");
  rig.setup.bus.dispatch();

  rig.put("b.txt", "other words");
  rig.frame();
  CHECK(*text == "OTHER WORDS");
  CHECK(text.version() == 2);
  CHECK(stack.version() == 1);

  rig.put("a.stack.json", R"({"item": "dirt"})");
  rig.frame();
  CHECK(stack->item == "dirt");
  CHECK(stack.version() == 2);
  CHECK(text.version() == 2);

  // A text is not a stack: the decoder says where the cooked JSON is wrong, and the other type's cache is not involved.
  Ref<Stack> const wrong = stacks.acquire("b.txt");
  CHECK(wrong.state() == ResourceState::Failed);
  CHECK(contains(wrong.error(), "b.txt:1:"));
  CHECK(texts.cache().size() == 1);
}

TEST_CASE("an_asset_whose_import_fails_gives_a_failed_resource_with_the_importers_reason") {
  Rig rig;
  rig.put("a.txt", "FAIL now");
  rig.scan();
  AssetResources<std::string> resources(*rig.database, rig.setup.bus, textDecoder());
  Ref<std::string> const text = resources.acquire("a.txt");
  CHECK(text.state() == ResourceState::Failed);
  CHECK(contains(text.error(), "a.txt:1:1: error: the file says FAIL"));
}

TEST_CASE("the_typed_decoder_reads_the_cooked_json_and_names_the_line_of_a_wrong_one") {
  auto const decode = assets::typedJsonDecoder<Stack>();
  auto const bytes = [](std::string_view text) { return support::bytesOf(text); };

  assets::Bytes const good = bytes(R"({"$version":1,"item":"stone","count":7})");
  auto const made = decode(std::span<std::byte const>(good.data(), good.size()), "a.stack.json");
  REQUIRE(made.has_value());
  CHECK(made->item == "stone");
  CHECK(made->count == 7);

  assets::Bytes const partial = bytes(R"({"item":"stone"})"); // a field the cooked form lacks keeps the default
  auto const defaulted = decode(std::span<std::byte const>(partial.data(), partial.size()), "a.stack.json");
  REQUIRE(defaulted.has_value());
  CHECK(defaulted->count == 1);

  assets::Bytes const tooBig = bytes(R"({"item":"stone","count":300})");
  auto const refused = decode(std::span<std::byte const>(tooBig.data(), tooBig.size()), "a.stack.json");
  REQUIRE_FALSE(refused.has_value());
  CHECK(contains(refused.error(), "a.stack.json:1:"));
  CHECK(contains(refused.error(), "count"));

  assets::Bytes const broken = bytes(R"({"item":)");
  auto const unreadable = decode(std::span<std::byte const>(broken.data(), broken.size()), "a.stack.json");
  REQUIRE_FALSE(unreadable.has_value());
  CHECK(contains(unreadable.error(), "a.stack.json:1:"));

  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  assets::Bytes const extra = bytes(R"({"item":"stone","gone":1})"); // a field T no longer has: a warning, not an error
  auto const tolerated = decode(std::span<std::byte const>(extra.data(), extra.size()), "a.stack.json");
  REQUIRE(tolerated.has_value());
  CHECK(warningsAbout(sink, "assets.resources", "gone") == 1);
}

TEST_CASE("the_typed_decoder_takes_cooked_data_beyond_the_limits_that_a_mods_own_file_is_read_with") {
  auto const decode = assets::typedJsonDecoder<Stack>();
  std::string const text = R"({"item":")" + std::string(2 * 1024 * 1024, 'x') + R"(","count":1})"; // strings over 1 MiB are refused in the untrusted limits
  assets::Bytes const bytes = support::bytesOf(text);
  auto const made = decode(std::span<std::byte const>(bytes.data(), bytes.size()), "big.stack.json");
  REQUIRE(made.has_value());
  CHECK(made->item.size() == 2 * 1024 * 1024);
}

TEST_CASE("the_typed_decoder_gives_each_problem_a_line_and_counts_those_it_did_not_keep") {
  auto const one = assets::typedJsonDecoder<Stack>();
  assets::Bytes const two = support::bytesOf(R"({"item": 5, "count": 300})");
  auto const refused = one(std::span<std::byte const>(two.data(), two.size()), "a.stack.json");
  REQUIRE_FALSE(refused.has_value());
  CHECK(std::ranges::count(refused.error(), '\n') == 1);
  CHECK(refused.error().find("a.stack.json:1:") == 0);
  CHECK_FALSE(contains(refused.error(), "more problems"));

  auto const many = assets::typedJsonDecoder<std::vector<Stack>>();
  std::string text = "[";
  for (int i = 0; i < 30; ++i) {
    text += R"({"count": 300},)";
  }
  text += "]";
  assets::Bytes const bytes = support::bytesOf(text);
  auto const flooded = many(std::span<std::byte const>(bytes.data(), bytes.size()), "many.json");
  REQUIRE_FALSE(flooded.has_value());
  CHECK(std::ranges::count(flooded.error(), '\n') == 20); // the first 20 problems, and a last line for the rest
  CHECK(flooded.error().ends_with("\nmany.json: and 10 more problems"));
}

TEST_CASE("the_typed_decoder_migrates_older_cooked_data_when_it_is_given_a_registry") {
  serialization::TypeRegistry registry;
  REQUIRE(registry.add<fixtures::Light>());
  registry.addMigration("test.Light", 1, [](serialization::Value &object, std::string &) {
    object.set("label", serialization::Value::string("migrated"));
    return true;
  });
  registry.addMigration("test.Light", 2, [](serialization::Value &, std::string &) { return true; });
  assets::Bytes const old = support::bytesOf(R"({"$version": 1, "intensity": 5})");

  auto const decode = assets::typedJsonDecoder<fixtures::Light>(&registry);
  auto const made = decode(std::span<std::byte const>(old.data(), old.size()), "a.light.json");
  REQUIRE(made.has_value());
  CHECK(made->label == "migrated");
  CHECK(made->intensity == 5.0f);

  auto const unaware = assets::typedJsonDecoder<fixtures::Light>();
  CHECK_FALSE(unaware(std::span<std::byte const>(old.data(), old.size()), "a.light.json").value_or(fixtures::Light{}).label == "migrated");
}

TEST_CASE("acquiring_by_an_asset_reference_is_acquiring_by_its_path") {
  Rig rig;
  rig.put("a.stack.json", R"({"item": "stone", "count": 3})");
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());

  assets::AssetRef<Stack> const reference{"a.stack.json"};
  Ref<Stack> const byReference = resources.acquire(reference);
  Ref<Stack> const byPath = resources.acquire("a.stack.json");
  REQUIRE(byReference.isReady());
  CHECK(byReference->item == "stone");
  CHECK(byReference.get() == byPath.get());
  CHECK(resources.cache().useCount(assets::idOf("a.stack.json")) == 2);
}

TEST_CASE("an_empty_asset_reference_acquires_a_failed_resource_and_not_a_crash") {
  Rig rig;
  rig.scan();
  AssetResources<Stack> resources(*rig.database, rig.setup.bus, assets::typedJsonDecoder<Stack>());
  Ref<Stack> const nothing = resources.acquire(assets::AssetRef<Stack>{});
  CHECK(nothing.state() == ResourceState::Failed);
  CHECK(nothing.get() == nullptr);
}
