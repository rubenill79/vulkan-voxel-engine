#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <memory_resource>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assets/AssetDatabase.hpp"
#include "Assets/Cache.hpp"
#include "Assets/Manifest.hpp"
#include "Events/EventBus.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Math/Hash.hpp"
#include "Memory/Category.hpp"
#include "Memory/Tracker.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/MemoryFiles.hpp"
#include "Support/TempDir.hpp"

namespace {

using support::contains;
using support::edit;
using support::erase;
using support::Heard;
using support::NamedImporter;
using support::readText;
using support::Setup;
using support::ShoutImporter;
using support::textOfBytes;

} // namespace

TEST_CASE("a_scan_makes_an_asset_of_each_file_an_importer_takes_and_imports_nothing") {
  Setup setup;
  setup.files.set("Text/a.txt", "alpha");
  setup.files.set("Text/b.txt", "beta");
  setup.files.set("Text/a.txt.meta", "{}");
  setup.files.set("Text/orphan.txt.meta", "{}");
  setup.files.set("Other/c.bin", "binary");
  setup.files.files.rescan();

  auto const database = setup.make();
  assets::ScanSummary const summary = database->scan();
  CHECK(summary.assets == 2);
  CHECK(summary.pending == 2);
  CHECK(summary.ready == 0);
  CHECK(summary.ignored == 1);
  CHECK(summary.orphanSidecars == 1);
  CHECK(summary.problems.empty());
  CHECK(setup.calls == 0);

  std::vector<assets::AssetInfo> const listed = database->list();
  REQUIRE(listed.size() == 2);
  CHECK(listed[0].path == "Text/a.txt");
  CHECK(listed[1].path == "Text/b.txt");
  CHECK(listed[0].status == assets::Status::Pending);
  CHECK(listed[0].importer == "shout");
  CHECK(listed[0].layer == "base");
  CHECK(listed[0].id == assets::idOf("Text/a.txt"));
  CHECK_FALSE(listed[0].hasCooked);
  CHECK(database->list("Text/b").size() == 1);
  CHECK(database->list("Text/a.txt").size() == 1); // a prefix that is a whole path lists that path
  CHECK(database->list("Nothing").empty());

  std::optional<assets::AssetInfo> const byId = database->info(assets::idOf("Text/b.txt"));
  REQUIRE(byId.has_value());
  CHECK(byId->path == "Text/b.txt");
  CHECK_FALSE(database->info("Other/c.bin").has_value());
  CHECK_FALSE(database->info("Text/a.txt.meta").has_value());
}

TEST_CASE("reading_an_asset_imports_it_on_the_spot_and_a_second_read_does_not_import_again") {
  Setup setup;
  setup.files.set("a.txt", "hello");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();

  CHECK(readText(*database, "a.txt") == "HELLO");
  CHECK(setup.calls == 1);
  std::optional<assets::AssetInfo> const info = database->info("a.txt");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Ready);
  CHECK(info->version == 1);
  CHECK(info->hasCooked);
  CHECK(info->cookedSize == 5);

  CHECK(readText(*database, "a.txt") == "HELLO");
  CHECK(setup.calls == 1);
  CHECK(database->stats().imported == 1);
}

TEST_CASE("reading_a_path_that_is_not_an_asset_says_not_found") {
  Setup setup;
  setup.files.set("c.bin", "x");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  auto const bytes = database->read("c.bin");
  REQUIRE_FALSE(bytes.has_value());
  CHECK(bytes.error().code == assets::ErrorCode::NotFound);
  CHECK_FALSE(database->request("c.bin"));
}

TEST_CASE("a_sidecar_gives_the_importer_its_settings") {
  Setup setup;
  setup.files.set("a.txt", "hello");
  setup.files.set("a.txt.meta", "{ // settings\n \"suffix\": \"!\" }");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  CHECK(readText(*database, "a.txt") == "HELLO!");
}

TEST_CASE("a_start_with_nothing_changed_finds_every_asset_up_to_date_and_imports_nothing") {
  Setup setup;
  for (int i = 0; i < 20; ++i) {
    setup.files.set("Text/" + std::to_string(i) + ".txt", "text " + std::to_string(i));
  }
  setup.files.set("Text/3.txt.meta", "{\"suffix\": \"?\"}");
  setup.files.set("Text/7.txt", "INCLUDE Text/dep.dat");
  setup.files.set("Text/dep.dat", "dependency");
  setup.files.files.rescan();

  {
    auto const first = setup.make();
    first->scan();
    CHECK(first->requestAll() == 20);
    first->waitIdle();
    CHECK(first->stats().ready == 20);
    CHECK(std::filesystem::exists(setup.manifest())); // written by update() when everything settled, not asked for
  }
  int const importsOfTheFirstRun = setup.calls;
  CHECK(importsOfTheFirstRun == 20);

  auto const second = setup.make();
  assets::ScanSummary const summary = second->scan();
  CHECK(summary.assets == 20);
  CHECK(summary.manifestEntries == 20);
  CHECK(summary.ready == 20);
  CHECK(summary.pending == 0);
  CHECK(readText(*second, "Text/3.txt") == "TEXT 3?");
  CHECK(readText(*second, "Text/7.txt") == "INCLUDE TEXT/DEP.DAT+dependency");
  CHECK(setup.calls == importsOfTheFirstRun); // read from the cache, not imported
  CHECK(second->stats().imported == 0);
}

TEST_CASE("an_asset_whose_source_changed_between_runs_is_pending_and_the_others_are_ready") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.set("b.txt", "two");
  setup.files.files.rescan();
  {
    auto const first = setup.make();
    first->scan();
    first->requestAll();
    first->waitIdle();
  }
  setup.files.set("a.txt", "one, edited");
  setup.files.files.rescan();

  auto const second = setup.make();
  assets::ScanSummary const summary = second->scan();
  CHECK(summary.ready == 1);
  CHECK(summary.pending == 1);
  CHECK(second->info("a.txt")->status == assets::Status::Pending);
  CHECK(second->info("b.txt")->status == assets::Status::Ready);
  CHECK(readText(*second, "a.txt") == "ONE, EDITED");
}

TEST_CASE("a_new_version_of_an_importer_imports_what_it_made_again") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  {
    auto const first = setup.make(1);
    first->scan();
    first->requestAll();
    first->waitIdle();
  }
  auto const second = setup.make(2);
  assets::ScanSummary const summary = second->scan();
  CHECK(summary.pending == 1);
  CHECK(summary.ready == 0);
  CHECK(readText(*second, "a.txt") == "ONE");
  CHECK(setup.calls == 2);
}

TEST_CASE("a_manifest_that_cannot_be_used_costs_the_imports_and_nothing_else") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();

  SUBCASE("garbage") {
    REQUIRE(setup.cache.write("assets/manifest.json", "this is not json"));
    auto const database = setup.make();
    assets::ScanSummary const summary = database->scan();
    CHECK(summary.pending == 1);
    CHECK(summary.manifestEntries == 0);
    REQUIRE(summary.problems.size() == 1);
    CHECK(contains(summary.problems[0], "manifest"));
    CHECK(readText(*database, "a.txt") == "ONE");
  }
  SUBCASE("a_manifest_of_another_cook_format") {
    assets::Manifest manifest;
    manifest.cookVersion = assets::cookFormatVersion + 1;
    assets::Record record;
    record.layer = "base";
    record.importer = "shout";
    record.importerVersion = 1;
    manifest.assets.push_back(assets::toManifest("a.txt", record));
    REQUIRE(setup.cache.write("assets/manifest.json", assets::dumpManifest(manifest)));
    auto const database = setup.make();
    assets::ScanSummary const summary = database->scan();
    CHECK(summary.pending == 1);
    CHECK(summary.manifestEntries == 0);
    CHECK(summary.problems.empty()); // a format that moved on is the normal case, not a problem
  }
  SUBCASE("no_manifest_at_all") {
    auto const database = setup.make();
    assets::ScanSummary const summary = database->scan();
    CHECK(summary.pending == 1);
    CHECK(summary.problems.empty());
  }
}

TEST_CASE("an_edit_imports_a_wanted_asset_again_and_publishes_one_event_for_the_new_result") {
  Setup setup;
  setup.files.set("a.txt", "first");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "FIRST");
  setup.bus.dispatch();
  CHECK(heard.count("a.txt", assets::UpdateKind::Imported) == 1);

  assets::ApplySummary const summary = edit(setup, *database, "a.txt", "second");
  CHECK(summary.changed == 1);
  CHECK(summary.queued == 1);
  CHECK(database->info("a.txt")->status == assets::Status::Importing);
  database->waitIdle();
  setup.bus.dispatch();
  CHECK(heard.count("a.txt", assets::UpdateKind::Imported) == 2);
  CHECK(heard.all.back().version == 2);
  CHECK(heard.all.back().id == assets::idOf("a.txt"));
  CHECK(database->info("a.txt")->version == 2);
  CHECK(readText(*database, "a.txt") == "SECOND");
}

TEST_CASE("an_edit_to_an_asset_nobody_asked_for_only_marks_it_pending") {
  Setup setup;
  setup.files.set("a.txt", "first");
  setup.files.files.rescan();
  {
    auto const first = setup.make();
    first->scan();
    first->requestAll();
    first->waitIdle();
  }
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->info("a.txt")->status == assets::Status::Ready);

  assets::ApplySummary const summary = edit(setup, *database, "a.txt", "second");
  CHECK(summary.changed == 1);
  CHECK(summary.queued == 0);
  CHECK(database->info("a.txt")->status == assets::Status::Pending);
  CHECK(database->idle());
  CHECK(readText(*database, "a.txt") == "SECOND"); // imported when something finally asks
}

TEST_CASE("a_touched_file_with_the_same_bytes_costs_no_import_and_gives_no_event") {
  Setup setup;
  setup.files.set("a.txt", "same");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "SAME");
  setup.bus.dispatch();
  REQUIRE(setup.calls == 1);

  assets::ApplySummary const summary = edit(setup, *database, "a.txt", "same"); // a new stamp, the same bytes
  CHECK(summary.changed == 1);
  database->waitIdle();
  setup.bus.dispatch();
  CHECK(setup.calls == 1);
  CHECK(database->stats().unchanged == 1);
  CHECK(database->info("a.txt")->version == 1);
  CHECK(database->info("a.txt")->status == assets::Status::Ready);
  CHECK(heard.all.size() == 1);

  // The new stamp was taken in: the next start does not look at the file again.
  REQUIRE(database->saveManifest().has_value());
  auto const again = setup.make();
  CHECK(again->scan().ready == 1);
}

TEST_CASE("an_edit_that_is_undone_returns_to_the_old_result_without_an_importer_run_if_the_bytes_match") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE");

  edit(setup, *database, "a.txt", "two");
  REQUIRE(readText(*database, "a.txt") == "TWO");
  CHECK(setup.calls == 2);
  edit(setup, *database, "a.txt", "one");
  CHECK(readText(*database, "a.txt") == "ONE");
  CHECK(setup.calls == 3); // the importer ran: only the latest import is kept as the one to compare with
  CHECK(database->info("a.txt")->version == 3); // and a result that differs from the last one is a new version
}

TEST_CASE("a_change_to_the_sidecar_imports_the_asset_again_and_so_does_adding_one") {
  Setup setup;
  setup.files.set("a.txt", "hello");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "HELLO");

  SUBCASE("adding_a_sidecar") {
    edit(setup, *database, "a.txt.meta", "{\"suffix\": \"1\"}");
    database->waitIdle();
    CHECK(readText(*database, "a.txt") == "HELLO1");
    edit(setup, *database, "a.txt.meta", "{\"suffix\": \"2\"}");
    database->waitIdle();
    CHECK(readText(*database, "a.txt") == "HELLO2");
    erase(setup, *database, "a.txt.meta");
    database->waitIdle();
    CHECK(readText(*database, "a.txt") == "HELLO");
    CHECK(setup.calls == 4);
  }
  SUBCASE("a_sidecar_that_is_not_json_fails_the_import_and_keeps_the_old_result") {
    edit(setup, *database, "a.txt.meta", "{ not json");
    database->waitIdle();
    std::optional<assets::AssetInfo> const info = database->info("a.txt");
    REQUIRE(info.has_value());
    CHECK(info->status == assets::Status::Failed);
    CHECK(contains(info->error, "a.txt.meta"));
    CHECK(readText(*database, "a.txt") == "HELLO");
    edit(setup, *database, "a.txt.meta", "{}");
    database->waitIdle();
    CHECK(database->info("a.txt")->status == assets::Status::Ready);
  }
}

TEST_CASE("a_change_to_a_file_an_import_read_imports_it_again_and_the_dependents_are_listed") {
  Setup setup;
  setup.files.set("a.txt", "INCLUDE parts/x.dat");
  setup.files.set("b.txt", "INCLUDE parts/x.dat");
  setup.files.set("c.txt", "plain");
  setup.files.set("parts/x.dat", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->requestAll() == 3);
  database->waitIdle();
  REQUIRE(readText(*database, "a.txt") == "INCLUDE PARTS/X.DAT+one");

  CHECK(database->dependentsOf("parts/x.dat") == std::vector<std::string>{"a.txt", "b.txt"});
  CHECK(database->dependentsOf("a.txt.meta").empty()); // the sidecar is the asset's own, not an edge
  CHECK(database->dependentsOf("c.txt").empty());

  int const before = setup.calls;
  assets::ApplySummary const summary = edit(setup, *database, "parts/x.dat", "two");
  CHECK(summary.changed == 2);
  database->waitIdle();
  CHECK(setup.calls == before + 2); // a and b, not c
  CHECK(readText(*database, "a.txt") == "INCLUDE PARTS/X.DAT+two");
  CHECK(readText(*database, "b.txt") == "INCLUDE PARTS/X.DAT+two");
}

TEST_CASE("a_dependency_that_was_missing_imports_the_asset_when_it_appears") {
  Setup setup;
  setup.files.set("a.txt", "INCLUDE later.dat");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->request("a.txt");
  database->waitIdle();
  std::optional<assets::AssetInfo> const failed = database->info("a.txt");
  REQUIRE(failed.has_value());
  CHECK(failed->status == assets::Status::Failed);
  CHECK(contains(failed->error, "later.dat"));
  CHECK(database->dependentsOf("later.dat") == std::vector<std::string>{"a.txt"});

  edit(setup, *database, "later.dat", "here");
  database->waitIdle();
  CHECK(database->info("a.txt")->status == assets::Status::Ready);
  CHECK(readText(*database, "a.txt") == "INCLUDE LATER.DAT+here");

  erase(setup, *database, "later.dat"); // and it fails again when it goes
  database->waitIdle();
  CHECK(database->info("a.txt")->status == assets::Status::Failed);
  CHECK(readText(*database, "a.txt") == "INCLUDE LATER.DAT+here"); // with the last good result still there
}

TEST_CASE("a_file_added_later_becomes_an_asset_and_a_removed_one_stops_being_one_with_an_event") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE");

  assets::ApplySummary const added = edit(setup, *database, "new.txt", "fresh");
  CHECK(added.added == 1);
  CHECK(database->info("new.txt")->status == assets::Status::Pending);
  CHECK(readText(*database, "new.txt") == "FRESH");

  assets::ApplySummary const removed = erase(setup, *database, "a.txt");
  CHECK(removed.removed == 1);
  CHECK_FALSE(database->info("a.txt").has_value());
  CHECK_FALSE(database->read("a.txt").has_value());
  setup.bus.dispatch();
  CHECK(heard.count("a.txt", assets::UpdateKind::Removed) == 1);
  CHECK(database->stats().assets == 1);

  // And it can come back: the same path is the same id.
  edit(setup, *database, "a.txt", "back");
  CHECK(readText(*database, "a.txt") == "BACK");
}

TEST_CASE("apply_before_the_scan_does_nothing_since_the_scan_sees_the_files_as_they_are") {
  Setup setup;
  setup.files.set("a.txt", "one");
  auto const database = setup.make();
  assets::ApplySummary const summary = database->apply(setup.files.files.rescan());
  CHECK(summary.added == 0);
  CHECK(summary.changed == 0);
  CHECK(database->scan().assets == 1);
}

TEST_CASE("a_layer_on_top_replaces_the_asset_under_the_same_id_and_taking_it_away_brings_the_old_one_back") {
  Setup setup;
  setup.files.set("a.txt", "base text");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "BASE TEXT");
  assets::AssetInfo const before = *database->info("a.txt");
  CHECK(before.layer == "base");

  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("a.txt", "mod text");
  mod->setText("mod_only.txt", "only in the mod");
  auto const mounted = setup.files.files.mount("mod", mod);
  REQUIRE(mounted.has_value());
  assets::ApplySummary const applied = database->apply(*mounted);
  CHECK(applied.added == 1);
  CHECK(applied.changed == 1);
  database->waitIdle();
  assets::AssetInfo const during = *database->info("a.txt");
  CHECK(during.layer == "mod");
  CHECK(during.id == before.id);
  CHECK(readText(*database, "a.txt") == "MOD TEXT");
  CHECK(readText(*database, "mod_only.txt") == "ONLY IN THE MOD");
  CHECK(database->info("mod_only.txt")->layer == "mod");

  auto const unmounted = setup.files.files.unmount("mod");
  REQUIRE(unmounted.has_value());
  assets::ApplySummary const gone = database->apply(*unmounted);
  CHECK(gone.removed == 1);
  CHECK(gone.changed == 1);
  database->waitIdle();
  CHECK(database->info("a.txt")->layer == "base");
  CHECK(readText(*database, "a.txt") == "BASE TEXT");
  CHECK_FALSE(database->info("mod_only.txt").has_value());
  setup.bus.dispatch();
  CHECK(heard.count("mod_only.txt", assets::UpdateKind::Removed) == 1);
  CHECK(heard.count("mod_only.txt", assets::UpdateKind::Added) == 1);
  CHECK(heard.count("a.txt", assets::UpdateKind::Added) == 0); // replaced by the mod, not new
}

TEST_CASE("a_file_that_appears_is_announced_as_added_with_nothing_imported_and_the_scan_announces_nothing") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  setup.bus.dispatch();
  CHECK(heard.all.empty()); // the files the scan finds are not news

  setup.files.set("b.txt", "two");
  setup.files.set("notes.dat", "no importer takes this");
  database->apply(setup.files.files.rescan());
  database->waitIdle();
  setup.bus.dispatch();
  REQUIRE(heard.all.size() == 1);
  CHECK(heard.all[0].path == "b.txt");
  CHECK(heard.all[0].kind == assets::UpdateKind::Added);
  CHECK(heard.all[0].id == assets::idOf("b.txt"));
  CHECK(heard.all[0].version == 0);
  CHECK(database->info("b.txt")->status == assets::Status::Pending);
  CHECK(database->stats().imported == 0);

  REQUIRE(setup.files.remove("b.txt"));
  database->apply(setup.files.files.rescan());
  setup.files.set("b.txt", "three"); // deleted and made again
  database->apply(setup.files.files.rescan());
  setup.bus.dispatch();
  CHECK(heard.count("b.txt", assets::UpdateKind::Added) == 2);
  CHECK(heard.count("b.txt", assets::UpdateKind::Removed) == 1);
}

TEST_CASE("a_broken_edit_keeps_the_last_good_result_and_fixing_the_file_imports_again") {
  Setup setup;
  setup.files.set("a.txt", "good");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "GOOD");

  edit(setup, *database, "a.txt", "FAIL here");
  database->waitIdle();
  std::optional<assets::AssetInfo> const info = database->info("a.txt");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK(contains(info->error, "a.txt:1:1"));
  CHECK(info->version == 1);
  CHECK(info->hasCooked);
  CHECK(readText(*database, "a.txt") == "GOOD");
  CHECK(database->stats().failed == 1);
  CHECK(database->stats().failures == 1);
  setup.bus.dispatch();
  CHECK(heard.count("a.txt", assets::UpdateKind::Failed) == 1);

  bool logged = false;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    logged = logged || (entry.channel == "assets" && entry.level == logging::Level::Warning && contains(entry.message, "a.txt:1:1"));
  }
  CHECK(logged);

  edit(setup, *database, "a.txt", "fixed");
  database->waitIdle();
  CHECK(database->info("a.txt")->status == assets::Status::Ready);
  CHECK(database->info("a.txt")->error.empty());
  CHECK(database->info("a.txt")->version == 2);
  CHECK(readText(*database, "a.txt") == "FIXED");
}

TEST_CASE("an_asset_that_never_imported_says_why_when_it_is_read") {
  Setup setup;
  setup.files.set("a.txt", "FAIL from the start");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  auto const bytes = database->read("a.txt");
  REQUIRE_FALSE(bytes.has_value());
  CHECK(bytes.error().code == assets::ErrorCode::ImportFailed);
  CHECK(contains(bytes.error().message, "a.txt:1:1"));
  CHECK_FALSE(database->info("a.txt")->hasCooked);
  CHECK(setup.calls == 1);

  CHECK_FALSE(database->read("a.txt").has_value()); // asking again does not run the importer again: the file has not changed
  CHECK(setup.calls == 1);
  database->request("a.txt"); // asking for it by name does try again
  database->waitIdle();
  CHECK(setup.calls == 2);
}

TEST_CASE("an_importer_that_throws_fails_its_import_and_the_program_goes_on") {
  Setup setup;
  setup.files.set("a.txt", "THROW");
  setup.files.set("b.txt", "fine");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->requestAll();
  database->waitIdle();
  CHECK(database->info("a.txt")->status == assets::Status::Failed);
  CHECK(contains(database->info("a.txt")->error, "the importer broke"));
  CHECK(database->info("b.txt")->status == assets::Status::Ready);
}

TEST_CASE("an_import_that_the_file_outran_is_dropped_and_the_newer_one_is_installed") {
  Setup setup(0); // no workers: the queued job waits until somebody runs it
  setup.files.set("a.txt", "old");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->request("a.txt"));
  CHECK(database->info("a.txt")->status == assets::Status::Importing);

  assets::ApplySummary const summary = edit(setup, *database, "a.txt", "new"); // before the first job has run
  CHECK(summary.queued == 1);
  database->waitIdle();
  CHECK(setup.calls == 2);
  assets::DatabaseStats const stats = database->stats();
  CHECK(stats.stale == 1);
  CHECK(stats.imported == 1);
  CHECK(readText(*database, "a.txt") == "NEW");
  CHECK(database->info("a.txt")->version == 1);
}

TEST_CASE("imports_in_the_background_give_the_same_cooked_files_at_any_number_of_workers") {
  std::vector<std::uint64_t> hashes;
  for (unsigned const workers : {0u, 1u, 3u, 8u}) {
    CAPTURE(workers);
    Setup setup(workers);
    for (int i = 0; i < 150; ++i) {
      setup.files.set("Text/" + std::to_string(i) + ".txt", i % 10 == 0 ? "INCLUDE Text/shared.dat" : "text number " + std::to_string(i));
    }
    setup.files.set("Text/shared.dat", "shared");
    setup.files.set("Text/5.txt.meta", "{\"suffix\": \"#\"}");
    setup.files.files.rescan();
    auto const database = setup.make();
    database->scan();
    CHECK(database->requestAll(jobs::Priority::Normal) == 150);
    database->waitIdle();
    CHECK(database->idle());

    assets::DatabaseStats const stats = database->stats();
    CHECK(stats.ready == 150);
    CHECK(stats.failed == 0);
    CHECK(stats.imported == 150);
    CHECK(setup.calls == 150);
    CHECK(database->dependentsOf("Text/shared.dat").size() == 15);

    math::Hasher64 hasher(1);
    for (assets::AssetInfo const &info : database->list()) {
      CHECK(info.status == assets::Status::Ready);
      hasher.add(static_cast<std::uint64_t>(info.path.size()));
      hasher.update(info.path.data(), info.path.size());
      hasher.add(info.outputKey);
      hasher.add(info.cookedSize);
      hasher.add(info.version);
    }
    hashes.push_back(hasher.digest());
  }
  for (std::uint64_t const hash : hashes) {
    CHECK(hash == hashes.front());
  }
}

TEST_CASE("a_read_while_the_imports_run_waits_for_them_and_gives_the_result") {
  Setup setup(3);
  for (int i = 0; i < 60; ++i) {
    setup.files.set(std::to_string(i) + ".txt", "text " + std::to_string(i));
  }
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->requestAll();
  CHECK(readText(*database, "30.txt") == "TEXT 30");
  CHECK(database->info("30.txt")->status == assets::Status::Ready);
  database->waitIdle();
  CHECK(setup.calls == 60);
}

TEST_CASE("requesting_an_asset_twice_queues_one_import") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  CHECK(database->request("a.txt"));
  CHECK(database->request("a.txt"));
  CHECK(database->requestAll() == 0);
  CHECK(database->stats().importing == 1);
  database->waitIdle();
  CHECK(setup.calls == 1);
}

TEST_CASE("a_cooked_file_that_is_damaged_or_gone_is_made_again_when_the_asset_is_read") {
  Setup setup;
  setup.files.set("a.txt", "precious");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "PRECIOUS");
  assets::CookedCache const cache(setup.cache.at("assets"));
  std::filesystem::path const file = cache.objectPath(database->info("a.txt")->outputKey);
  REQUIRE(std::filesystem::exists(file));

  SUBCASE("a_flipped_byte") {
    {
      std::fstream stream(file, std::ios::binary | std::ios::in | std::ios::out);
      stream.seekp(static_cast<std::streamoff>(assets::CookedCache::headerBytes + 2));
      stream.put('X');
    }
    CHECK(readText(*database, "a.txt") == "PRECIOUS");
  }
  SUBCASE("a_file_cut_short") {
    std::filesystem::resize_file(file, assets::CookedCache::headerBytes + 3);
    CHECK(readText(*database, "a.txt") == "PRECIOUS");
  }
  SUBCASE("a_file_deleted") {
    std::filesystem::remove(file);
    CHECK(readText(*database, "a.txt") == "PRECIOUS");
  }
  CHECK(setup.calls == 2);
  CHECK(database->stats().repaired == 1);
  CHECK(database->info("a.txt")->status == assets::Status::Ready);
  CHECK(readText(*database, "a.txt") == "PRECIOUS"); // and it stays mended
  CHECK(setup.calls == 2);
}

TEST_CASE("a_cooked_file_that_went_missing_between_runs_is_made_again_when_the_asset_is_read") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  std::uint64_t key = 0;
  {
    auto const first = setup.make();
    first->scan();
    first->requestAll();
    first->waitIdle();
    key = first->info("a.txt")->outputKey;
  }
  std::filesystem::remove(assets::CookedCache(setup.cache.at("assets")).objectPath(key));

  auto const second = setup.make();
  CHECK(second->scan().ready == 1); // the scan does not look for the file, so it believes the manifest
  CHECK(readText(*second, "a.txt") == "ONE");
  CHECK(second->stats().repaired == 1);
}

TEST_CASE("a_mod_that_is_not_mounted_in_a_run_keeps_its_manifest_entries_for_the_next") {
  Setup setup;
  setup.files.set("base.txt", "base");
  setup.files.files.rescan();
  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("mod.txt", "mod");
  REQUIRE(setup.files.files.mount("mod", mod).has_value());
  {
    auto const first = setup.make();
    first->scan();
    first->requestAll();
    first->waitIdle();
    CHECK(first->stats().ready == 2);
  }
  REQUIRE(setup.files.files.unmount("mod").has_value());
  int callsSoFar = setup.calls;
  {
    auto const second = setup.make();
    assets::ScanSummary const summary = second->scan();
    CHECK(summary.assets == 1);
    CHECK(summary.manifestEntries == 2);
    REQUIRE(second->saveManifest().has_value()); // writes the mod's entry back, as it was
    auto const cleaned = second->collectGarbage(); // and its cooked file is still wanted
    REQUIRE(cleaned.has_value());
    CHECK(cleaned->removedFiles == 0);
    CHECK(cleaned->keptFiles == 2);
  }
  REQUIRE(setup.files.files.mount("mod", mod).has_value());
  auto const third = setup.make();
  assets::ScanSummary const summary = third->scan();
  CHECK(summary.assets == 2);
  CHECK(summary.ready == 2);
  CHECK(readText(*third, "mod.txt") == "MOD");
  CHECK(setup.calls == callsSoFar);
}

TEST_CASE("collecting_garbage_removes_the_cooked_files_nothing_refers_to_and_the_temporary_ones") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.set("b.txt", "two");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE");
  REQUIRE(readText(*database, "b.txt") == "TWO");
  edit(setup, *database, "a.txt", "one again"); // leaves the first result of a.txt behind
  database->waitIdle();
  REQUIRE(setup.cache.write("assets/objects/ab/0123456789abcdef.bin.1234.tmp", "left by a crash"));

  auto const report = database->collectGarbage();
  REQUIRE(report.has_value());
  CHECK(report->removedFiles == 1);
  CHECK(report->keptFiles == 2);
  CHECK(report->removedBytes > 0);
  CHECK(report->keptBytes > 0);
  CHECK(report->temporaries == 1);
  CHECK(readText(*database, "a.txt") == "ONE AGAIN");
  CHECK(readText(*database, "b.txt") == "TWO");
  CHECK(setup.calls == 3);
  CHECK(database->collectGarbage()->removedFiles == 0);
}

TEST_CASE("garbage_is_not_collected_while_imports_are_running") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->request("a.txt");
  auto const refused = database->collectGarbage();
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == assets::ErrorCode::Busy);
  database->waitIdle();
  CHECK(database->collectGarbage().has_value());
}

TEST_CASE("the_assets_of_a_layer_are_counted_against_that_layers_memory_and_stopped_by_its_limit") {
  Setup setup;
  setup.limits["mod"] = 64 * 1024;
  setup.files.set("small.txt", "small");
  setup.files.files.rescan();
  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("fits.txt", "fits");
  mod->setText("huge.txt", "ALLOC 1000000");
  REQUIRE(setup.files.files.mount("mod", mod).has_value());
  auto const database = setup.make();
  database->scan();

  SUBCASE("a_result_over_the_limit_fails_that_import_only") {
    auto const huge = database->read("huge.txt");
    REQUIRE_FALSE(huge.has_value());
    CHECK(huge.error().code == assets::ErrorCode::LimitExceeded);
    CHECK(database->info("huge.txt")->status == assets::Status::Failed);
    CHECK(readText(*database, "fits.txt") == "FITS");
    CHECK(readText(*database, "small.txt") == "SMALL");
    memory::Category const *category = setup.tracker.find("assets.mod");
    REQUIRE(category != nullptr);
    CHECK(category->stats().refused >= 1);
    CHECK(category->stats().limit == 64 * 1024);
  }
  SUBCASE("the_bytes_a_read_hands_out_are_the_layers_until_they_are_dropped") {
    memory::Category const *category = nullptr;
    {
      auto const fits = database->read("fits.txt");
      REQUIRE(fits.has_value());
      category = setup.tracker.find("assets.mod");
      REQUIRE(category != nullptr);
      CHECK(category->stats().liveBytes >= fits->size());
      CHECK(fits->get_allocator().resource() != std::pmr::get_default_resource());
    }
    CHECK(category->stats().liveBytes == 0);
    CHECK(readText(*database, "small.txt") == "SMALL");
    memory::Category const *base = setup.tracker.find("assets.base");
    REQUIRE(base != nullptr);
    CHECK(base->stats().limit == 0); // the base game's layer is not limited
  }
}

TEST_CASE("a_layer_name_that_a_category_cannot_hold_still_gets_a_category") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto odd = std::make_shared<vfs::MemorySource>();
  odd->setText("odd.txt", "two");
  REQUIRE(setup.files.files.mount("My Mod (v2)", odd).has_value());
  auto const database = setup.make();
  database->scan();
  CHECK(readText(*database, "odd.txt") == "TWO");
  CHECK(setup.tracker.find("assets.My_Mod__v2_") != nullptr);
}

TEST_CASE("without_a_memory_tracker_nothing_is_counted_and_everything_works") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  assets::DatabaseConfig config = setup.config();
  config.memory = nullptr;
  config.bus = nullptr;
  assets::AssetDatabase database(config);
  REQUIRE(database.addImporter(std::make_unique<ShoutImporter>(setup.calls)));
  database.scan();
  CHECK(readText(database, "a.txt") == "ONE");
  CHECK(setup.tracker.find("assets.base") == nullptr);
}

TEST_CASE("destroying_the_database_drops_the_imports_that_have_not_started") {
  Setup setup(0); // nothing runs until somebody waits
  for (int i = 0; i < 40; ++i) {
    setup.files.set(std::to_string(i) + ".txt", "text");
  }
  setup.files.files.rescan();
  {
    auto const database = setup.make();
    database->scan();
    CHECK(database->requestAll() == 40);
    CHECK_FALSE(database->idle());
  }
  CHECK(setup.calls == 0);
}

TEST_CASE("importers_are_refused_for_a_taken_name_or_a_suffix_that_cannot_work_and_the_longest_suffix_wins") {
  Setup setup;
  assets::AssetDatabase database(setup.config());
  CHECK(database.addImporter(std::make_unique<NamedImporter>("plain", std::vector<std::string>{".json"})));
  CHECK(database.addImporter(std::make_unique<NamedImporter>("block", std::vector<std::string>{".block.json"})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("plain", std::vector<std::string>{".other"}))); // name taken
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("again", std::vector<std::string>{".json"}))); // suffix taken
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("nodot", std::vector<std::string>{"json2"})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("slash", std::vector<std::string>{".a/b"})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("sidecar", std::vector<std::string>{".meta"})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("none", std::vector<std::string>{})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("", std::vector<std::string>{".x"})));
  CHECK_FALSE(database.addImporter(nullptr));

  setup.files.set("Blocks/stone.block.json", "{}");
  setup.files.set("Data/config.json", "{}");
  setup.files.set(".json", "a file named like the suffix is not an asset");
  setup.files.files.rescan();
  assets::ScanSummary const summary = database.scan();
  CHECK(summary.assets == 2);
  CHECK(summary.ignored == 1);
  CHECK(database.info("Blocks/stone.block.json")->importer == "block");
  CHECK(database.info("Data/config.json")->importer == "plain");
  CHECK(readText(database, "Blocks/stone.block.json") == "block");
  CHECK(readText(database, "Data/config.json") == "plain");
}

TEST_CASE("the_database_is_used_from_the_thread_that_made_it_unless_it_is_handed_over") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  std::atomic<bool> handedOver{false};
  std::thread thread([&] {
    database->adoptCurrentThread();
    auto const bytes = database->read("a.txt");
    handedOver = bytes.has_value() && textOfBytes(*bytes) == "ONE";
    database->adoptCurrentThread(); // (the owner is this thread again after the next line only)
  });
  thread.join();
  database->adoptCurrentThread();
  CHECK(handedOver);
}
