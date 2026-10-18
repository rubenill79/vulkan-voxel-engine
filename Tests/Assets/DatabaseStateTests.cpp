// More of the asset database's contract: what it does with the cache's memory of an earlier run, the table of what reads
// what, the order of imports and their results, and what a failed import leaves behind. The fixtures are in
// `Support/AssetFixtures.hpp`; `DatabaseTests.cpp` has the main paths.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <memory_resource>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <doctest/doctest.h>
#include "Assets/AssetDatabase.hpp"
#include "Assets/Cache.hpp"
#include "Assets/Manifest.hpp"
#include "Logging/Log.hpp"
#include "Memory/Category.hpp"
#include "Memory/Tracker.hpp"
#include "Support/AssetFixtures.hpp"

namespace {

namespace fs = std::filesystem;
using support::contains;
using support::edit;
using support::erase;
using support::Gate;
using support::GateImporter;
using support::Heard;
using support::NamedImporter;
using support::readText;
using support::Setup;
using support::tweakManifest;
using support::WhisperImporter;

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

// ---- choosing an importer

TEST_CASE("a_suffix_is_matched_at_the_end_of_the_file_name_the_longest_wins_and_a_name_that_is_only_the_suffix_is_no_asset") {
  Setup setup;
  assets::AssetDatabase database(setup.config());
  REQUIRE(database.addImporter(std::make_unique<NamedImporter>("plain", std::vector<std::string>{".json"})));
  REQUIRE(database.addImporter(std::make_unique<NamedImporter>("tile", std::vector<std::string>{".tile.json"})));

  setup.files.set("Data/map.tile.json", "{}"); // both suffixes fit; the longer one wins, though it sorts after the shorter
  setup.files.set("Data/map.json", "{}");
  setup.files.set("Data/map.json.bak", "{}"); // the suffix is inside the name, not at its end
  setup.files.set("Data/.json", "{}");        // a file named like the suffix, in a folder
  setup.files.set(".meta", "x");              // a file named like the sidecar suffix is not a sidecar either
  setup.files.set("Data/.meta", "x");
  setup.files.files.rescan();

  assets::ScanSummary const summary = database.scan();
  CHECK(summary.assets == 2);
  CHECK(summary.ignored == 4);
  CHECK(summary.orphanSidecars == 0);
  CHECK(database.info("Data/map.tile.json")->importer == "tile");
  CHECK(database.info("Data/map.json")->importer == "plain");
  CHECK_FALSE(database.info("Data/map.json.bak").has_value());
  CHECK_FALSE(database.info("Data/.json").has_value());
}

TEST_CASE("an_importer_whose_suffixes_cannot_all_work_is_refused_whole") {
  Setup setup;
  assets::AssetDatabase database(setup.config());
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("dot", std::vector<std::string>{"."})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("backslash", std::vector<std::string>{".a\\b"})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("twice", std::vector<std::string>{".x", ".x"})));
  CHECK_FALSE(database.addImporter(std::make_unique<NamedImporter>("half", std::vector<std::string>{".y", "z"})));
  // None of them took anything: the suffixes are free.
  CHECK(database.addImporter(std::make_unique<NamedImporter>("x", std::vector<std::string>{".x"})));
  CHECK(database.addImporter(std::make_unique<NamedImporter>("y", std::vector<std::string>{".y"})));
}

TEST_CASE("a_file_whose_name_leaves_no_room_for_a_sidecar_is_an_asset_without_one") {
  Setup setup;
  std::string const name = std::string(251, 'n') + ".txt"; // 255 bytes, the longest a name can be: `.meta` would not fit
  setup.files.set(name, "long");
  setup.files.files.rescan();
  auto const database = setup.make();
  CHECK(database->scan().assets == 1);
  CHECK(readText(*database, name) == "LONG");
  CHECK(database->info(name)->status == assets::Status::Ready);
}

// ---- what a start takes from the cache's memory

TEST_CASE("a_start_trusts_a_record_only_while_every_part_of_it_matches_what_is_there") {
  Setup setup;
  setup.files.set("a.txt", "INCLUDE dep.dat");
  setup.files.set("dep.dat", "dependency");
  setup.files.files.rescan();
  setup.firstRun();
  REQUIRE(setup.calls == 1);
  REQUIRE(fs::exists(setup.manifest()));

  auto const startsPending = [&] {
    auto const second = setup.make();
    assets::ScanSummary const summary = second->scan();
    CHECK(summary.manifestEntries == 1);
    CHECK(summary.pending == 1);
    CHECK(summary.ready == 0);
    std::optional<assets::AssetInfo> const info = second->info("a.txt");
    REQUIRE(info.has_value());
    CHECK(info->status == assets::Status::Pending);
    CHECK(info->version == 1); // the last good result is still the one to read until the new one is made
    CHECK(info->hasCooked);
  };

  SUBCASE("nothing_changed") {
    auto const second = setup.make();
    assets::ScanSummary const summary = second->scan();
    CHECK(summary.ready == 1);
    CHECK(summary.pending == 0);
    std::optional<assets::AssetInfo> const info = second->info("a.txt");
    REQUIRE(info.has_value());
    CHECK(info->status == assets::Status::Ready);
    CHECK(info->version == 1);
    CHECK(info->hasCooked);
    CHECK(readText(*second, "a.txt") == "INCLUDE DEP.DAT+dependency");
    CHECK(setup.calls == 1);
  }
  SUBCASE("a_layer_other_than_the_file_comes_from_now") {
    tweakManifest(setup, [](assets::Manifest &manifest) { manifest.assets[0].layer = "elsewhere"; });
    startsPending();
  }
  SUBCASE("another_importer_made_it") {
    tweakManifest(setup, [](assets::Manifest &manifest) { manifest.assets[0].importer = "other"; });
    startsPending();
  }
  SUBCASE("a_record_with_no_dependencies_is_not_one_this_program_wrote") {
    tweakManifest(setup, [](assets::Manifest &manifest) { manifest.assets[0].dependencies.clear(); });
    startsPending();
  }
  SUBCASE("a_record_whose_first_dependency_is_not_the_sidecar_is_not_one_this_program_wrote") {
    tweakManifest(setup, [](assets::Manifest &manifest) {
      REQUIRE(manifest.assets[0].dependencies.size() == 2);
      std::swap(manifest.assets[0].dependencies[0], manifest.assets[0].dependencies[1]);
    });
    startsPending();
  }
  SUBCASE("a_dependency_that_is_gone") {
    REQUIRE(setup.files.remove("dep.dat"));
    setup.files.files.rescan();
    startsPending();
  }
  SUBCASE("a_dependency_the_record_remembers_with_another_stamp") {
    tweakManifest(setup, [](assets::Manifest &manifest) { manifest.assets[0].dependencies[1].modified += 1; });
    startsPending();
  }
  SUBCASE("a_sidecar_that_appeared") {
    setup.files.set("a.txt.meta", "{\"suffix\": \"!\"}");
    setup.files.files.rescan();
    startsPending();
    auto const second = setup.make();
    second->scan();
    CHECK(readText(*second, "a.txt") == "INCLUDE DEP.DAT+dependency!");
  }
  SUBCASE("a_dependency_that_was_touched_is_read_again_and_costs_no_import_when_its_bytes_are_the_same") {
    setup.files.set("dep.dat", "dependency"); // the same bytes under a new stamp
    setup.files.files.rescan();
    startsPending();
    auto const second = setup.make();
    second->scan();
    CHECK(readText(*second, "a.txt") == "INCLUDE DEP.DAT+dependency");
    CHECK(setup.calls == 1);
    CHECK(second->stats().unchanged == 1);
  }
  SUBCASE("a_dependency_that_changed_is_imported_again") {
    setup.files.set("dep.dat", "another");
    setup.files.files.rescan();
    startsPending();
    auto const second = setup.make();
    second->scan();
    CHECK(readText(*second, "a.txt") == "INCLUDE DEP.DAT+another");
    CHECK(setup.calls == 2);
  }
}

TEST_CASE("another_importer_for_the_same_files_imports_them_again_though_the_source_is_unchanged") {
  Setup setup;
  setup.files.set("a.txt", "Hello");
  setup.files.files.rescan();
  setup.firstRun();

  assets::AssetDatabase second(setup.config());
  REQUIRE(second.addImporter(std::make_unique<WhisperImporter>()));
  CHECK(second.scan().pending == 1); // the record says "shout" made it
  CHECK(readText(second, "a.txt") == "hello"); // and the cooked file of the other importer is not taken for its own
}

TEST_CASE("a_manifest_that_cannot_be_read_is_reported_and_costs_only_the_imports") {
#if defined(_WIN32)
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  setup.firstRun();
  REQUIRE(fs::exists(setup.manifest()));

  // Open for reading with no sharing: the size can be asked of the file system, the bytes cannot be read.
  HANDLE const held = CreateFileW(setup.manifest().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  REQUIRE(held != INVALID_HANDLE_VALUE);
  {
    auto const database = setup.make();
    assets::ScanSummary const summary = database->scan();
    CHECK(summary.pending == 1);
    CHECK(summary.manifestEntries == 0);
    REQUIRE(summary.problems.size() == 1);
    CHECK(contains(summary.problems[0], "could not be read"));
    CloseHandle(held);
    CHECK(readText(*database, "a.txt") == "ONE");
  }
#else
  MESSAGE("skipped: the manifest is made unreadable by opening it with no sharing, which only Windows does");
#endif
}

// ---- the table of what reads what

TEST_CASE("the_files_an_asset_reads_are_the_ones_its_last_import_read_and_not_its_own_source") {
  Setup setup;
  setup.files.set("a.txt", "INCLUDE x.dat");
  setup.files.set("x.dat", "x");
  setup.files.set("y.dat", "y");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "INCLUDE X.DAT+x");
  CHECK(database->dependentsOf("x.dat") == std::vector<std::string>{"a.txt"});

  edit(setup, *database, "a.txt", "INCLUDE y.dat"); // it reads another file now
  database->waitIdle();
  CHECK(readText(*database, "a.txt") == "INCLUDE Y.DAT+y");
  CHECK(database->dependentsOf("x.dat").empty());
  CHECK(database->dependentsOf("y.dat") == std::vector<std::string>{"a.txt"});
  CHECK(edit(setup, *database, "x.dat", "x again").changed == 0);
  CHECK(edit(setup, *database, "y.dat", "y again").changed == 1);
  database->waitIdle();

  edit(setup, *database, "a.txt", "INCLUDE a.txt"); // reading itself is not an edge: its own change is already its change
  database->waitIdle();
  CHECK(database->dependentsOf("a.txt").empty());
  CHECK(database->dependentsOf("y.dat").empty());
}

TEST_CASE("the_dependents_of_a_file_are_listed_by_path") {
  Setup setup;
  for (int i = 7; i >= 0; --i) {
    setup.files.set("d" + std::to_string(i) + ".txt", "INCLUDE shared.dat");
  }
  setup.files.set("shared.dat", "shared");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->requestAll() == 8);
  database->waitIdle();
  CHECK(database->dependentsOf("shared.dat") ==
        std::vector<std::string>{"d0.txt", "d1.txt", "d2.txt", "d3.txt", "d4.txt", "d5.txt", "d6.txt", "d7.txt"});
}

TEST_CASE("a_report_that_changes_a_file_and_removes_the_asset_that_read_it_has_nothing_left_to_import") {
  Setup setup;
  setup.files.set("a.dat", "one");
  setup.files.set("b.txt", "INCLUDE a.dat");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "b.txt") == "INCLUDE A.DAT+one");

  setup.files.set("a.dat", "two");
  REQUIRE(setup.files.remove("b.txt"));
  assets::ApplySummary const summary = database->apply(setup.files.files.rescan()); // a.dat comes before b.txt
  CHECK(summary.removed == 1);
  CHECK(summary.changed == 0);
  CHECK(summary.queued == 0);
  CHECK_FALSE(database->info("b.txt").has_value());
  CHECK(database->idle());
}

TEST_CASE("asking_for_an_asset_that_is_ready_imports_nothing_and_leaves_it_ready") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE");
  int const calls = setup.calls;
  CHECK(database->request("a.txt"));
  CHECK(database->info("a.txt")->status == assets::Status::Ready);
  CHECK(setup.jobs.runQueued() == 0);
  CHECK(database->idle());
  CHECK(setup.calls == calls);
}

TEST_CASE("an_import_in_flight_for_a_file_that_is_removed_is_dropped_without_an_event") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  REQUIRE(database->request("a.txt"));
  CHECK(erase(setup, *database, "a.txt").removed == 1);
  database->waitIdle(); // the queued job runs now, and finds nothing
  setup.bus.dispatch();
  CHECK(database->stats().stale == 1);
  CHECK(database->stats().imported == 0);
  CHECK(database->stats().failures == 0);
  CHECK(heard.count("a.txt", assets::UpdateKind::Removed) == 1);
  CHECK(heard.count("a.txt", assets::UpdateKind::Failed) == 0);
  CHECK(heard.count("a.txt", assets::UpdateKind::Imported) == 0);
}

// ---- asking for imports, and what comes back

TEST_CASE("asking_again_for_a_ready_asset_imports_nothing_and_for_a_failed_one_tries_again") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.set("f.txt", "FAIL always");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE");
  REQUIRE(setup.calls == 1);

  CHECK(database->request("a.txt"));
  database->waitIdle();
  CHECK(setup.calls == 1);

  CHECK(database->requestAll() == 1); // f.txt, never tried; a.txt is ready
  database->waitIdle();
  CHECK(setup.calls == 2);
  CHECK(database->info("f.txt")->status == assets::Status::Failed);

  CHECK(database->requestAll() == 1); // a failed asset is tried again
  database->waitIdle();
  CHECK(setup.calls == 3);
  CHECK(database->request("f.txt"));
  database->waitIdle();
  CHECK(setup.calls == 4);
  CHECK(database->requestAll() == 1);
  database->waitIdle();
  CHECK(database->stats().failed == 1);
  CHECK(database->stats().failures == 4);
}

TEST_CASE("imports_start_in_the_order_of_the_priority_they_were_asked_with") {
  Setup setup(0); // nothing runs until somebody waits, and then the most urgent first
  setup.files.set("a.txt", "a");
  setup.files.set("b.txt", "b");
  setup.files.set("c.txt", "c");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  CHECK(database->request("a.txt", jobs::Priority::Background));
  CHECK(database->request("b.txt", jobs::Priority::Background));
  CHECK(database->request("c.txt", jobs::Priority::Immediate));
  CHECK(database->stats().importing == 3);
  database->waitIdle();
  CHECK(setup.order == std::vector<std::string>{"c.txt", "a.txt", "b.txt"});
  CHECK(database->stats().importing == 0);
}

TEST_CASE("results_are_installed_in_the_order_they_finished") {
  Setup setup(0);
  setup.files.set("a.txt", "a");
  setup.files.set("b.txt", "b");
  setup.files.set("c.txt", "c");
  setup.files.files.rescan();
  auto const database = setup.make();
  Heard heard(setup.bus);
  database->scan();
  database->request("b.txt");
  database->request("c.txt");
  database->request("a.txt");
  database->waitIdle();
  setup.bus.dispatch();
  REQUIRE(heard.all.size() == 3);
  CHECK(heard.all[0].path == "b.txt");
  CHECK(heard.all[1].path == "c.txt");
  CHECK(heard.all[2].path == "a.txt");
}

TEST_CASE("update_counts_the_results_it_installs_and_not_the_ones_the_file_outran") {
  Setup setup(0);
  setup.files.set("a.txt", "a");
  setup.files.set("b.txt", "b");
  setup.files.set("c.txt", "c");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->request("a.txt");
  database->request("b.txt");
  CHECK(setup.jobs.runQueued() == 2);
  CHECK(database->update() == 2);
  CHECK(database->update() == 0);

  database->request("c.txt");
  CHECK(setup.jobs.runQueued() == 1); // c's result is waiting to be installed ...
  edit(setup, *database, "c.txt", "newer"); // ... and is out of date: c was asked for, so the new text is queued
  CHECK(database->update() == 0);
  CHECK(database->stats().stale == 1);
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(database->update() == 1);
  CHECK(readText(*database, "c.txt") == "NEWER");
}

TEST_CASE("the_manifest_is_written_when_the_last_import_is_done_and_not_before") {
  Setup setup(2);
  setup.files.set("a.txt", "one");
  setup.files.set("slow.gate", "x");
  setup.files.files.rescan();
  Gate gate;
  auto const database = setup.make();
  REQUIRE(database->addImporter(std::make_unique<GateImporter>(gate)));
  database->scan();
  database->request("slow.gate");
  database->request("a.txt");

  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (database->info("a.txt")->status != assets::Status::Ready && std::chrono::steady_clock::now() < deadline) {
    database->update();
    std::this_thread::yield();
  }
  REQUIRE(database->info("a.txt")->status == assets::Status::Ready);
  CHECK_FALSE(database->idle()); // the gate is still holding one
  CHECK_FALSE(fs::exists(setup.manifest()));

  gate.open = true;
  database->waitIdle();
  CHECK(fs::exists(setup.manifest()));
  CHECK(database->info("slow.gate")->status == assets::Status::Ready);
}

TEST_CASE("a_manifest_that_cannot_be_written_is_said_once_and_tried_again_after_the_next_change") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.set("b.txt", "two");
  setup.files.files.rescan();
  std::error_code ignored;
  fs::path const blocker = setup.manifest().concat(".tmp"); // a folder where the temporary file goes
  fs::create_directories(blocker, ignored);
  REQUIRE(fs::is_directory(blocker));

  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto const database = setup.make();
  database->scan();
  database->request("a.txt");
  database->waitIdle();
  CHECK(warningsAbout(sink, "assets", "manifest could not be written") == 1);
  for (int frame = 0; frame < 3; ++frame) {
    database->update();
  }
  CHECK(warningsAbout(sink, "assets", "manifest could not be written") == 1); // not every frame
  CHECK_FALSE(fs::exists(setup.manifest()));

  fs::remove(blocker, ignored);
  database->request("b.txt");
  database->waitIdle();
  CHECK(fs::exists(setup.manifest()));
}

TEST_CASE("saving_the_manifest_writes_the_assets_with_a_result_and_leaves_no_temporary_file_and_nothing_to_save_again") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.set("b.txt", "two");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE"); // b.txt is never imported
  REQUIRE(database->saveManifest().has_value());

  {
    std::ifstream in(setup.manifest(), std::ios::binary);
    std::string const text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::expected<assets::Manifest, std::string> const manifest = assets::parseManifest(text);
    REQUIRE(manifest.has_value());
    REQUIRE(manifest->assets.size() == 1);
    CHECK(manifest->assets[0].path == "a.txt");
  }
  CHECK_FALSE(fs::exists(fs::path(setup.manifest()).concat(".tmp")));

  std::error_code ignored;
  fs::remove(setup.manifest(), ignored);
  database->update(); // what was saved is not saved again
  CHECK_FALSE(fs::exists(setup.manifest()));
}

TEST_CASE("collecting_garbage_writes_the_manifest_first_so_that_the_next_start_trusts_what_was_kept") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "ONE");
  REQUIRE_FALSE(fs::exists(setup.manifest())); // a read installs the result but waits for update() to save
  REQUIRE(database->collectGarbage().has_value());
  CHECK(fs::exists(setup.manifest()));
}

// ---- reading when the cooked file is not enough

TEST_CASE("a_read_that_the_layers_memory_refuses_is_refused_and_does_not_import_again") {
  Setup setup;
  setup.limits["mod"] = 64 * 1024;
  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("big1.txt", "ALLOC 40000");
  mod->setText("big2.txt", "ALLOC 40000");
  REQUIRE(setup.files.files.mount("mod", mod).has_value());
  auto const database = setup.make();
  database->scan();
  database->request("big1.txt");
  database->waitIdle();
  database->request("big2.txt");
  database->waitIdle(); // each import fits when the other's result is not held
  REQUIRE(database->stats().ready == 2);
  int const calls = setup.calls;

  {
    auto const held = database->read("big1.txt");
    REQUIRE(held.has_value());
    auto const refused = database->read("big2.txt"); // 40,000 more bytes do not fit under 64 KiB
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().code == assets::ErrorCode::LimitExceeded);
    CHECK(database->stats().repaired == 0);
    CHECK(setup.calls == calls);
    CHECK(database->info("big2.txt")->status == assets::Status::Ready);
  }
  auto const now = database->read("big2.txt"); // the room is back
  CHECK(now.has_value());
  CHECK(setup.calls == calls);
}

TEST_CASE("a_cooked_file_that_is_gone_while_the_source_no_longer_imports_says_why_the_import_failed") {
  Setup setup;
  setup.files.set("a.txt", "good");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "GOOD");
  fs::path const cooked = assets::CookedCache(setup.cache.at("assets")).objectPath(database->info("a.txt")->outputKey);
  REQUIRE(fs::remove(cooked));
  setup.files.set("a.txt", "FAIL now"); // the file system's index is not told: the asset still looks ready

  auto const bytes = database->read("a.txt");
  REQUIRE_FALSE(bytes.has_value());
  CHECK(bytes.error().code == assets::ErrorCode::ImportFailed);
  CHECK(contains(bytes.error().message, "a.txt:1:1"));
  CHECK(database->stats().repaired == 1);
  CHECK(database->info("a.txt")->status == assets::Status::Failed);
}

TEST_CASE("a_touched_file_whose_cooked_result_is_gone_is_imported_again_and_not_called_unchanged") {
  Setup setup;
  setup.files.set("a.txt", "same");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "SAME");
  fs::path const cooked = assets::CookedCache(setup.cache.at("assets")).objectPath(database->info("a.txt")->outputKey);
  REQUIRE(fs::remove(cooked));

  edit(setup, *database, "a.txt", "same"); // the same bytes under a new stamp
  database->waitIdle();
  CHECK(setup.calls == 2);
  CHECK(database->stats().unchanged == 0);
  CHECK(database->stats().imported == 2);
  CHECK(database->stats().repaired == 0);
  CHECK(fs::exists(cooked));
}

// ---- what an import that does not work out leaves

TEST_CASE("an_import_whose_result_cannot_be_stored_fails_and_says_so") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  REQUIRE(setup.cache.write("assets/objects", "a file where the folder of the cooked files belongs"));
  auto const database = setup.make();
  database->scan();
  auto const bytes = database->read("a.txt");
  REQUIRE_FALSE(bytes.has_value());
  CHECK(bytes.error().code == assets::ErrorCode::Io);
  std::optional<assets::AssetInfo> const info = database->info("a.txt");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK_FALSE(info->hasCooked);
  CHECK(database->stats().failures == 1);
}

TEST_CASE("a_file_that_is_gone_when_its_import_runs_fails_the_import_with_not_found") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->request("a.txt"));

  SUBCASE("the_index_knows") {
    REQUIRE(setup.files.remove("a.txt"));
    setup.files.files.rescan(); // not handed to the database: the asset is still there, its file is not
  }
  SUBCASE("only_the_source_knows") {
    REQUIRE(setup.files.remove("a.txt")); // the index still lists it
  }
  database->waitIdle();
  std::optional<assets::AssetInfo> const info = database->info("a.txt");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK(contains(info->error, "a.txt"));
  auto const bytes = database->read("a.txt");
  REQUIRE_FALSE(bytes.has_value());
  CHECK(bytes.error().code == assets::ErrorCode::NotFound);
  CHECK(contains(bytes.error().message, "a.txt"));
  CHECK(setup.calls == 0);
}

TEST_CASE("a_layer_that_cannot_get_a_memory_category_fails_its_imports_with_a_limit_error") {
  Setup setup;
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  bool full = false;
  for (int i = 0; i < 1000 && !full; ++i) {
    full = !setup.tracker.tryCategory("filler." + std::to_string(i)).has_value();
  }
  REQUIRE(full); // the tracker keeps at most so many categories
  auto const database = setup.make();
  database->scan();
  auto const bytes = database->read("a.txt");
  REQUIRE_FALSE(bytes.has_value());
  CHECK(bytes.error().code == assets::ErrorCode::LimitExceeded);
  CHECK(database->info("a.txt")->status == assets::Status::Failed);
}

// ---- results that are the same, and ones that are not

TEST_CASE("a_file_a_mod_replaces_with_the_same_bytes_costs_no_import_and_is_up_to_date_at_the_next_start") {
  Setup setup;
  setup.files.set("a.txt", "same");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "SAME");

  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("a.txt", "same");
  auto const mounted = setup.files.files.mount("mod", mod);
  REQUIRE(mounted.has_value());
  CHECK(database->apply(*mounted).changed == 1);
  database->waitIdle();
  CHECK(database->info("a.txt")->layer == "mod");
  CHECK(setup.calls == 1);
  CHECK(database->stats().unchanged == 1);
  REQUIRE(database->saveManifest().has_value());

  auto const again = setup.make();
  assets::ScanSummary const summary = again->scan();
  CHECK(summary.ready == 1); // the record says the mod's file, not the base game's
  CHECK(summary.pending == 0);
}

TEST_CASE("a_dependency_that_was_touched_costs_no_import_and_keeps_its_place_in_the_table") {
  Setup setup;
  setup.files.set("a.txt", "INCLUDE dep.dat");
  setup.files.set("dep.dat", "dependency");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "INCLUDE DEP.DAT+dependency");

  CHECK(edit(setup, *database, "dep.dat", "dependency").changed == 1); // the same bytes under a new stamp
  database->waitIdle();
  CHECK(setup.calls == 1);
  CHECK(database->stats().unchanged == 1);
  CHECK(database->dependentsOf("dep.dat") == std::vector<std::string>{"a.txt"});
  REQUIRE(database->saveManifest().has_value());

  auto const again = setup.make();
  CHECK(again->scan().ready == 1); // the new stamp of the dependency was taken in
}

TEST_CASE("a_dependency_that_was_never_there_is_still_not_there_when_the_source_is_touched_and_imports_when_it_appears") {
  Setup setup;
  setup.files.set("a.txt", "OPTIONAL opt.dat");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "OPTIONAL OPT.DAT");
  REQUIRE(setup.calls == 1);

  edit(setup, *database, "a.txt", "OPTIONAL opt.dat"); // touched
  database->waitIdle();
  CHECK(setup.calls == 1);
  CHECK(database->stats().unchanged == 1);

  CHECK(edit(setup, *database, "opt.dat", "here").changed == 1); // it appears
  database->waitIdle();
  CHECK(setup.calls == 2);
  CHECK(readText(*database, "a.txt") == "OPTIONAL OPT.DAT+here");
}

TEST_CASE("a_dependency_that_exists_but_could_not_be_read_is_never_taken_for_unchanged") {
  Setup setup;
  setup.limits["mod"] = 64 * 1024;
  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("a.txt", "OPTIONAL big.dat");
  mod->setText("big.dat", std::string(100'000, 'x')); // over the layer's memory: it is there and it cannot be read
  REQUIRE(setup.files.files.mount("mod", mod).has_value());
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "OPTIONAL BIG.DAT");
  REQUIRE(setup.calls == 1);

  mod->setText("big.dat", std::string(100'000, 'x')); // touched: a new stamp, and still unreadable
  assets::ApplySummary const summary = database->apply(setup.files.files.rescan());
  CHECK(summary.changed == 1);
  database->waitIdle();
  CHECK(setup.calls == 2); // nobody can say the bytes are the same, so the importer runs
  CHECK(database->stats().unchanged == 0);
}

TEST_CASE("what_decides_a_cooked_result_changes_its_name") {
  Setup setup;
  setup.files.set("a.txt", "INCLUDE dep.dat");
  setup.files.set("dep.dat", "dependency");
  setup.files.set("dep2.dat", "dependency"); // the same bytes under another path
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "a.txt") == "INCLUDE DEP.DAT+dependency");
  std::uint64_t const before = database->info("a.txt")->outputKey;
  REQUIRE(before != 0);

  SUBCASE("the_source") {
    edit(setup, *database, "a.txt", "INCLUDE dep2.dat");
    database->waitIdle();
    CHECK(database->info("a.txt")->outputKey != before);
  }
  SUBCASE("a_dependency") {
    edit(setup, *database, "dep.dat", "another");
    database->waitIdle();
    CHECK(database->info("a.txt")->outputKey != before);
  }
  SUBCASE("the_sidecar") {
    edit(setup, *database, "a.txt.meta", "{\"suffix\": \"!\"}");
    database->waitIdle();
    CHECK(database->info("a.txt")->outputKey != before);
  }
  SUBCASE("the_importers_version") {
    auto const second = setup.make(2);
    second->scan();
    REQUIRE(readText(*second, "a.txt") == "INCLUDE DEP.DAT+dependency");
    CHECK(second->info("a.txt")->outputKey != before);
  }
  SUBCASE("the_importer") {
    assets::AssetDatabase second(setup.config());
    REQUIRE(second.addImporter(std::make_unique<WhisperImporter>()));
    second.scan();
    REQUIRE(second.read("a.txt").has_value());
    CHECK(second.info("a.txt")->outputKey != before);
  }
}

TEST_CASE("the_name_of_a_cooked_file_is_a_pinned_hash_of_everything_that_decides_its_content") {
  // Golden values: the cache of an earlier build is found by these names, so a change to how they are made is a change of
  // `cookFormatVersion` and of these numbers, with the reason in the commit.
  Setup setup;
  setup.files.set("Text/a.txt", "alpha");
  setup.files.set("Text/b.txt", "INCLUDE Text/dep.dat");
  setup.files.set("Text/dep.dat", "dep");
  setup.files.set("Text/c.txt", "gamma");
  setup.files.set("Text/c.txt.meta", "{\"suffix\": \"!\"}");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->requestAll();
  database->waitIdle();
  CHECK(database->info("Text/a.txt")->outputKey == 0xfb31b10e54c96d47ull);
  CHECK(database->info("Text/b.txt")->outputKey == 0x90fe74e50a5927caull);
  CHECK(database->info("Text/c.txt")->outputKey == 0x423ade5a31adf8d7ull);
}

// ---- the names of memory categories

TEST_CASE("a_layers_memory_category_keeps_the_characters_a_name_can_hold_and_is_cut_at_the_longest_name") {
  Setup setup;
  setup.files.set("base.txt", "base");
  setup.files.files.rescan();
  std::string const longName(200, 'q');
  auto holds = std::make_shared<vfs::MemorySource>();
  holds->setText("m1.txt", "one");
  auto longer = std::make_shared<vfs::MemorySource>();
  longer->setText("m2.txt", "two");
  REQUIRE(setup.files.files.mount("Mod.v2:x-y_z", holds).has_value());
  REQUIRE(setup.files.files.mount(longName, longer).has_value());
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "m1.txt") == "ONE");
  REQUIRE(readText(*database, "m2.txt") == "TWO");

  CHECK(setup.tracker.find("assets.Mod.v2:x-y_z") != nullptr);
  std::string cut = "assets." + longName;
  cut.resize(memory::Tracker::maxNameBytes);
  CHECK(setup.tracker.find(cut) != nullptr);
}

TEST_CASE("a_layers_limit_is_read_once_when_its_category_is_made") {
  Setup setup;
  setup.limits["mod"] = 64 * 1024;
  auto mod = std::make_shared<vfs::MemorySource>();
  mod->setText("m1.txt", "one");
  mod->setText("m2.txt", "two");
  REQUIRE(setup.files.files.mount("mod", mod).has_value());
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto const database = setup.make();
  database->scan();
  REQUIRE(readText(*database, "m1.txt") == "ONE");
  setup.limits["mod"] = 128 * 1024; // a later change does not ask the tracker for the category again
  REQUIRE(readText(*database, "m2.txt") == "TWO");
  CHECK(warningsAbout(sink, "memory", "") == 0);
  CHECK(setup.tracker.find("assets.mod")->stats().limit == 64 * 1024);
}
