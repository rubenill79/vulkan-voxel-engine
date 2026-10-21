// What a time budget does to the asset database's `update` (Docs/adr/007-task-graph-and-budgets.md, B): it decides when a
// finished import is installed, never what is installed. The pool has no workers in these tests, so `runQueued()` finishes
// the imports and nothing installs them until the test calls `update`: the backlog is made on purpose, with no clock in it
// (a budget of zero is spent at once, and a budget of ten seconds is not spent by a test).

#include <cstddef>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "App/AssetsCommand.hpp"
#include "Assets/AssetDatabase.hpp"
#include "Jobs/Budget.hpp"
#include "Support/AssetFixtures.hpp"

namespace {

namespace fs = std::filesystem;
using jobs::Budget;
using support::contains;
using support::Heard;
using support::readText;
using support::Setup;

/** `count` text files, scanned, all asked for, and all imported by the pool (the results wait for `update`). */
std::unique_ptr<assets::AssetDatabase> finishedImports(Setup &setup, int count) {
  for (int i = 0; i < count; ++i) {
    setup.files.set(std::format("a{}.txt", i), std::format("text {}", i));
  }
  setup.files.files.rescan();
  auto database = setup.make();
  database->scan();
  REQUIRE(database->requestAll() == static_cast<std::size_t>(count));
  REQUIRE(setup.jobs.runQueued() == static_cast<std::size_t>(count));
  return database;
}

std::vector<std::string> importedPaths(Heard const &heard) {
  std::vector<std::string> paths;
  for (assets::Updated const &event : heard.all) {
    if (event.kind == assets::UpdateKind::Imported) {
      paths.push_back(event.path);
    }
  }
  return paths;
}

} // namespace

TEST_CASE("a_spent_budget_installs_one_result_a_call_in_the_order_they_finished_and_the_rest_wait") {
  Setup setup(0);
  auto const database = finishedImports(setup, 5);
  Heard heard(setup.bus);
  REQUIRE(database->stats().importing == 5);
  CHECK(database->stats().awaitingInstall == 0); // not taken from the queue of results yet

  CHECK(database->update(Budget::nanoseconds(0)) == 1); // the first is always let through
  assets::DatabaseStats stats = database->stats();
  CHECK(stats.awaitingInstall == 4);
  CHECK(stats.importing == 4);
  CHECK(stats.ready == 1);
  CHECK_FALSE(database->idle()); // idle means everything is installed, not only that the workers are done

  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(database->stats().awaitingInstall == 3);
  CHECK(database->stats().ready == 2);

  CHECK(database->update(Budget::unlimited()) == 3);
  stats = database->stats();
  CHECK(stats.awaitingInstall == 0);
  CHECK(stats.importing == 0);
  CHECK(stats.ready == 5);
  CHECK(database->idle());
  CHECK(database->update(Budget::nanoseconds(0)) == 0); // nothing left: a spent budget installs nothing from an empty backlog

  setup.bus.dispatch();
  CHECK(importedPaths(heard) == std::vector<std::string>{"a0.txt", "a1.txt", "a2.txt", "a3.txt", "a4.txt"});
}

TEST_CASE("results_that_finish_while_a_backlog_waits_go_behind_it") {
  Setup setup(0);
  auto const database = finishedImports(setup, 3);
  Heard heard(setup.bus);
  CHECK(database->update(Budget::nanoseconds(0)) == 1); // a0 installed; a1 and a2 wait

  setup.files.set("b0.txt", "later");
  setup.files.set("b1.txt", "later");
  database->apply(setup.files.files.rescan());
  REQUIRE(database->request("b0.txt"));
  REQUIRE(database->request("b1.txt"));
  REQUIRE(setup.jobs.runQueued() == 2);

  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(database->stats().awaitingInstall == 3); // a2, b0, b1 (a1 was just installed)
  CHECK(database->update() == 3);
  CHECK(database->idle());
  setup.bus.dispatch();
  CHECK(importedPaths(heard) == std::vector<std::string>{"a0.txt", "a1.txt", "a2.txt", "b0.txt", "b1.txt"});
}

TEST_CASE("a_stale_result_counts_as_the_item_a_spent_budget_lets_through_so_it_is_dropped_and_nothing_is_installed_that_call") {
  Setup setup(0);
  auto const database = finishedImports(setup, 3);
  setup.files.set("a0.txt", "changed again"); // a0's finished import was made from a file that is gone now
  database->apply(setup.files.files.rescan());

  CHECK(database->update(Budget::nanoseconds(0)) == 0); // the one let through is a0's: dropped, not installed
  CHECK(database->stats().stale == 1);
  CHECK(database->stats().awaitingInstall == 2);
  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(database->stats().awaitingInstall == 1);
}

TEST_CASE("a_generous_budget_installs_everything_at_once_like_no_budget") {
  Setup setup(0);
  auto const database = finishedImports(setup, 6);
  CHECK(database->update(Budget::microseconds(10'000'000)) == 6);
  CHECK(database->stats().awaitingInstall == 0);
  CHECK(database->idle());
}

TEST_CASE("the_manifest_is_written_only_when_every_finished_import_is_installed") {
  Setup setup(0);
  auto const database = finishedImports(setup, 3);
  REQUIRE_FALSE(fs::exists(setup.manifest()));
  // The write is a job, and a pool with no workers keeps it queued: `runQueued() == 0` says that none was started.
  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(setup.jobs.runQueued() == 0); // two results are still waiting
  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(setup.jobs.runQueued() == 0);
  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(database->stats().manifestWriting); // the last one settled it
  CHECK_FALSE(fs::exists(setup.manifest()));
  database->waitIdle();
  CHECK(fs::exists(setup.manifest()));
}

TEST_CASE("waiting_for_the_database_installs_the_whole_backlog_whatever_budget_the_frames_had") {
  Setup setup(0);
  auto const database = finishedImports(setup, 4);
  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  REQUIRE(database->stats().awaitingInstall == 3);
  database->waitIdle();
  CHECK(database->stats().awaitingInstall == 0);
  CHECK(database->stats().ready == 4);
  CHECK(database->idle());
}

TEST_CASE("reading_an_asset_whose_result_waits_for_a_frame_installs_it_and_returns_it") {
  Setup setup(0);
  auto const database = finishedImports(setup, 3);
  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  REQUIRE(database->stats().awaitingInstall == 2);
  CHECK(readText(*database, "a2.txt") == "TEXT 2"); // the importer of the fixtures shouts
  CHECK(database->stats().awaitingInstall == 0);
}

TEST_CASE("a_database_destroyed_with_results_still_waiting_does_not_leak_or_hang") {
  Setup setup(0);
  {
    auto const database = finishedImports(setup, 4);
    CHECK(database->update(Budget::nanoseconds(0)) == 1);
    CHECK(database->stats().awaitingInstall == 3);
  } // the owner thread's backlog goes with it; the tracker's own check would warn about a block left behind
  CHECK(setup.tracker.liveBytes() == 0);
}

TEST_CASE("the_console_says_how_many_finished_imports_wait_for_a_frame_and_says_nothing_when_none_do") {
  Setup setup(0);
  auto const database = finishedImports(setup, 3);
  std::vector<std::string> const status{"status"};

  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  std::string const waiting = app::assetsCommand(status, *database, setup.files.files).text;
  CHECK(contains(waiting, "install: 2 finished imports wait for a later frame"));
  CHECK(contains(waiting, "assets.install_budget_us"));

  CHECK(database->update(Budget::nanoseconds(0)) == 1);
  CHECK(contains(app::assetsCommand(status, *database, setup.files.files).text, "install: 1 finished imports wait for a later frame"));

  database->update();
  std::string const settled = app::assetsCommand(status, *database, setup.files.files).text;
  CHECK_FALSE(contains(settled, "install:"));
}
