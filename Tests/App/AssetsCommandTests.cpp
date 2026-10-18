// The `assets` console command over a database made by hand (no application, no files on disk): what each word shows, and the
// numbers it puts in its text. `AssetsIntegrationTests.cpp` has the same command inside a running application.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "App/AssetsCommand.hpp"
#include "Assets/AssetDatabase.hpp"
#include "Assets/Cache.hpp"
#include "Support/AssetFixtures.hpp"
#include "VFS/Source.hpp"

namespace {

namespace fs = std::filesystem;
using support::contains;
using support::Setup;

/** A layer whose listing can be made to fail, the way a folder that went away does. */
class FlakySource final : public vfs::Source {
public:
  vfs::MemorySource inner;
  std::atomic<bool> failing{false};

  std::expected<vfs::Scan, vfs::Error> scan(vfs::Limits const &limits) const override {
    if (failing.load()) {
      return std::unexpected(vfs::Error{vfs::ErrorCode::Io, "the disk went away"});
    }
    return inner.scan(limits);
  }

  using vfs::Source::read;
  std::expected<std::vector<std::byte>, vfs::Error> read(std::string_view path, std::uint64_t maxSize) const override {
    return inner.read(path, maxSize);
  }
};

cvar::CommandResult run(Setup &setup, assets::AssetDatabase &database, std::vector<std::string> const &arguments) {
  return app::assetsCommand(arguments, database, setup.files.files);
}

} // namespace

TEST_CASE("assets_list_shows_the_first_two_hundred_and_says_how_many_are_left") {
  Setup setup;
  for (int i = 0; i < 205; ++i) {
    setup.files.set(std::format("Many/{:03}.txt", i), "text");
  }
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();

  cvar::CommandResult const all = run(setup, *database, {"list"});
  CHECK(all.ok);
  CHECK(std::ranges::count(all.text, '\n') == 200); // a row each, and the last line has no end of its own
  CHECK(contains(all.text, "Many/199.txt"));
  CHECK_FALSE(contains(all.text, "Many/200.txt"));
  CHECK(contains(all.text, "... and 5 more of 205"));
  CHECK(contains(all.text, "-  Many/000.txt")); // nothing cooked yet: a dash, not a size of zero

  cvar::CommandResult const some = run(setup, *database, {"list", "Many/19"});
  CHECK(std::ranges::count(some.text, '\n') == 10);
  CHECK(some.text.ends_with("\n10 assets"));
  CHECK(run(setup, *database, {"list", "Few/"}).text == "no assets");
}

TEST_CASE("assets_list_shows_the_first_line_of_why_an_import_failed") {
  Setup setup;
  setup.files.set("two.txt", "FAILTWO");
  setup.files.set("fine.txt", "fine");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  database->requestAll();
  database->waitIdle();

  cvar::CommandResult const listed = run(setup, *database, {"list"});
  CHECK(contains(listed.text, "two.txt:1:1: error: first"));
  CHECK_FALSE(contains(listed.text, "second"));
  CHECK(contains(listed.text, "ready"));
  CHECK(contains(listed.text, "failed"));
  CHECK(contains(listed.text, "4 B  fine.txt")); // what was cooked has a size
}

TEST_CASE("assets_status_counts_the_assets_and_what_happened_to_them") {
  Setup setup;
  setup.files.set("ok.txt", "fine");
  setup.files.set("bad.txt", "FAIL");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->read("ok.txt").has_value());
  REQUIRE_FALSE(database->read("bad.txt").has_value());
  database->request("bad.txt");
  database->waitIdle(); // a second failure of the same asset
  REQUIRE(fs::remove(assets::CookedCache(setup.cache.at("assets")).objectPath(database->info("ok.txt")->outputKey)));
  REQUIRE(database->read("ok.txt").has_value()); // one repair

  cvar::CommandResult const status = run(setup, *database, {});
  CHECK(status.ok);
  CHECK(contains(status.text, "2 assets: 1 ready, 0 pending, 0 importing, 1 failed\n"));
  CHECK(contains(status.text, "imports: 2 run, 0 found unchanged, 2 failed, 0 dropped as stale, 1 cooked files repaired\n"));
  CHECK(contains(status.text, "cache: " + setup.cache.at("assets").string()));
  CHECK(run(setup, *database, {"wait"}).text == status.text);
}

TEST_CASE("assets_rescan_counts_what_came_and_went_and_says_which_layer_could_not_be_listed") {
  Setup setup;
  setup.files.set("a.txt", "a");
  setup.files.set("b.txt", "b");
  setup.files.set("c.txt", "c");
  setup.files.files.rescan();
  auto flaky = std::make_shared<FlakySource>();
  flaky->inner.setText("flaky.txt", "x");
  REQUIRE(setup.files.files.mount("flaky", flaky).has_value());
  auto const database = setup.make();
  database->scan();

  REQUIRE(setup.files.remove("a.txt"));
  REQUIRE(setup.files.remove("b.txt"));
  setup.files.set("new.txt", "n");
  cvar::CommandResult const changed = run(setup, *database, {"rescan"});
  CHECK(changed.ok);
  CHECK(changed.text == "3 file changes: 1 assets added, 2 removed, 0 changed, 0 queued");

  flaky->failing = true;
  cvar::CommandResult const failed = run(setup, *database, {"rescan"});
  CHECK(failed.ok);
  CHECK(contains(failed.text, "0 file changes"));
  CHECK(contains(failed.text, "error: layer flaky: the disk went away"));
}

TEST_CASE("assets_save_writes_the_manifest") {
  Setup setup;
  setup.files.set("a.txt", "a");
  setup.files.files.rescan();
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->read("a.txt").has_value()); // installed, and waiting for the tick to be saved
  REQUIRE_FALSE(fs::exists(setup.manifest()));

  cvar::CommandResult const saved = run(setup, *database, {"save"});
  CHECK(saved.ok);
  CHECK(contains(saved.text, "saved the manifest in " + setup.cache.at("assets").string()));
  CHECK(fs::exists(setup.manifest()));
}
