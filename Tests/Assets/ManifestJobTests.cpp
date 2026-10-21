// The manifest write that `AssetDatabase::update` starts on a job (Docs/adr/007-task-graph-and-budgets.md, B, the follow-up of
// the install budget; Docs/adr/005-assets.md): the owner thread copies what the manifest says and a Background job sorts it,
// makes the text and writes the file. The pool has no workers in these tests, so a queued job runs only when the test calls
// `runQueued()` (or a wait runs it): "the write has started and not finished" is a state the test can stand in, with no clock.

#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "App/AssetsCommand.hpp"
#include "Assets/AssetDatabase.hpp"
#include "Assets/Manifest.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Support/AssetFixtures.hpp"

namespace {

namespace fs = std::filesystem;
using jobs::Priority;
using support::contains;
using support::Setup;
using support::warningsAbout;

std::string bytesOfFile(fs::path const &file) {
  std::ifstream in(file, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

assets::Manifest manifestOf(Setup &setup) {
  std::expected<assets::Manifest, std::string> parsed = assets::parseManifest(bytesOfFile(setup.manifest()));
  REQUIRE(parsed.has_value());
  return *std::move(parsed);
}

std::vector<std::string> pathsOf(assets::Manifest const &manifest) {
  std::vector<std::string> paths;
  for (assets::ManifestAsset const &entry : manifest.assets) {
    paths.push_back(entry.path);
  }
  return paths;
}

fs::path temporaryOf(Setup &setup) { return fs::path(setup.manifest()).concat(".tmp"); }

/** `names` as text files, scanned, all asked for, and imported by `runQueued` (the results wait for `update`). */
std::unique_ptr<assets::AssetDatabase> finishedImports(Setup &setup, std::vector<std::string> const &names) {
  for (std::string const &name : names) {
    setup.files.set(name, "text of " + name);
  }
  setup.files.files.rescan();
  auto database = setup.make();
  database->scan();
  for (std::string const &name : names) {
    REQUIRE(database->request(name));
  }
  REQUIRE(setup.jobs.runQueued() == names.size());
  return database;
}

} // namespace

TEST_CASE("the_update_that_settles_the_imports_starts_the_manifest_write_on_a_job_and_returns_before_the_file_exists") {
  Setup setup(0);
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto const database = finishedImports(setup, {"a.txt", "b.txt", "c.txt"});
  CHECK_FALSE(database->stats().manifestWriting);

  CHECK(database->update() == 3);
  CHECK(database->stats().manifestWriting);
  CHECK_FALSE(fs::exists(setup.manifest())); // nothing but a copy was made on this thread
  CHECK(database->idle()); // the imports are done: only the write is left

  CHECK(setup.jobs.runQueued() == 1); // the job
  CHECK_FALSE(database->stats().manifestWriting); // finished, though update() has not looked yet
  CHECK(fs::exists(setup.manifest()));
  CHECK_FALSE(fs::exists(temporaryOf(setup)));
  CHECK(pathsOf(manifestOf(setup)) == std::vector<std::string>{"a.txt", "b.txt", "c.txt"});

  CHECK(database->update() == 0); // notices that it finished; nothing changed, so nothing more is written
  CHECK(setup.jobs.runQueued() == 0);
  CHECK(warningsAbout(sink, "assets", "") == 0); // a write that worked says nothing
}

TEST_CASE("the_manifest_job_runs_under_its_own_label_at_background_priority") {
  Setup setup(0);
  auto const database = finishedImports(setup, {"a.txt"});
  CHECK(database->update() == 1);

  CHECK(setup.jobs.runQueued(Priority::Normal) == 0); // not as urgent as that
  jobs::JobSystem::Stats const queued = setup.jobs.sampleStats();
  CHECK(queued.queued[static_cast<std::size_t>(Priority::Background)] == 1);

  CHECK(setup.jobs.runQueued() == 1);
  bool found = false;
  for (jobs::JobSystem::Stats::Kind const &kind : setup.jobs.sampleStats().kinds) {
    if (kind.label != nullptr && std::string(kind.label) == "assets manifest") {
      found = true;
      CHECK(kind.finished == 1);
    }
  }
  CHECK(found);
}

TEST_CASE("a_change_that_settles_while_the_write_is_queued_waits_for_it_and_is_written_by_the_next_one") {
  Setup setup(0);
  setup.files.set("c.txt", "text of c.txt"); // an asset from the start, asked for later
  auto const database = finishedImports(setup, {"a.txt", "b.txt"});
  CHECK(database->update() == 2); // the first write is queued, with a and b in it

  REQUIRE(database->request("c.txt"));
  CHECK(setup.jobs.runQueued(Priority::Normal) == 1); // c is imported; the write, a Background job, still waits
  CHECK(database->update() == 1); // c is installed and the manifest is dirty again ...
  CHECK(database->stats().manifestWriting);
  CHECK(setup.jobs.runQueued(Priority::Normal) == 0); // ... and no second write is started beside the first

  CHECK(setup.jobs.runQueued() == 1); // the first write finishes: it knows a and b only
  CHECK(pathsOf(manifestOf(setup)) == std::vector<std::string>{"a.txt", "b.txt"});

  CHECK(database->update() == 0); // notices it, and starts the write that carries c
  CHECK(database->stats().manifestWriting);
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(pathsOf(manifestOf(setup)) == std::vector<std::string>{"a.txt", "b.txt", "c.txt"});

  CHECK(database->update() == 0);
  CHECK(setup.jobs.runQueued() == 0); // and that is the last
}

TEST_CASE("saving_the_manifest_while_a_write_is_queued_waits_for_that_write_and_leaves_nothing_to_write_again") {
  Setup setup(0);
  auto const database = finishedImports(setup, {"a.txt", "b.txt"});
  CHECK(database->update() == 2);
  REQUIRE(database->stats().manifestWriting);
  REQUIRE_FALSE(fs::exists(setup.manifest()));

  REQUIRE(database->saveManifest().has_value()); // the wait runs the queued job on this thread, then it writes its own
  CHECK_FALSE(database->stats().manifestWriting);
  CHECK(setup.jobs.runQueued() == 0);
  CHECK_FALSE(fs::exists(temporaryOf(setup)));
  std::string const afterSave = bytesOfFile(setup.manifest());
  CHECK_FALSE(afterSave.empty());

  CHECK(database->update() == 0);
  CHECK(setup.jobs.runQueued() == 0); // saving cleared the dirty flag: nothing is written again
  CHECK(bytesOfFile(setup.manifest()) == afterSave);
}

TEST_CASE("a_save_that_cannot_write_returns_the_error_and_leaves_the_manifest_dirty_for_the_next_update") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.files.rescan();
  std::error_code ignored;
  fs::path const blocker = temporaryOf(setup); // a folder where the temporary file goes
  fs::create_directories(blocker, ignored);
  REQUIRE(fs::is_directory(blocker));

  auto const database = setup.make();
  database->scan();
  REQUIRE(support::readText(*database, "a.txt") == "ONE"); // installed, and no update() has seen it yet
  std::expected<void, assets::Error> const saved = database->saveManifest();
  REQUIRE_FALSE(saved.has_value());
  CHECK(saved.error().code == assets::ErrorCode::Io);
  CHECK(contains(saved.error().message, "cannot write"));
  CHECK_FALSE(database->stats().manifestWriting);

  fs::remove(blocker, ignored);
  CHECK(database->update() == 0); // the manifest is still dirty, so this starts the write
  CHECK(database->stats().manifestWriting);
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(fs::exists(setup.manifest()));
}

TEST_CASE("waiting_for_the_database_waits_for_the_write_it_started_so_the_file_is_there_when_it_returns") {
  Setup setup(0);
  auto const database = finishedImports(setup, {"a.txt"});
  CHECK(database->update() == 1);
  REQUIRE_FALSE(fs::exists(setup.manifest()));

  database->waitIdle();
  CHECK(fs::exists(setup.manifest()));
  CHECK_FALSE(database->stats().manifestWriting);
  CHECK(setup.jobs.runQueued() == 0);
}

TEST_CASE("destroying_the_database_while_a_write_is_queued_finishes_the_write_and_leaves_no_temporary_file") {
  Setup setup(0);
  {
    auto const database = finishedImports(setup, {"a.txt", "b.txt"});
    CHECK(database->update() == 2);
    REQUIRE(database->stats().manifestWriting);
    REQUIRE_FALSE(fs::exists(setup.manifest()));
  } // the destructor waits for the job, which here means it runs it
  CHECK(fs::exists(setup.manifest()));
  CHECK_FALSE(fs::exists(temporaryOf(setup)));
  CHECK(pathsOf(manifestOf(setup)) == std::vector<std::string>{"a.txt", "b.txt"});
  CHECK(setup.jobs.runQueued() == 0);
}

TEST_CASE("a_manifest_job_that_fails_is_reported_by_the_update_that_notices_and_not_again_until_the_next_change") {
  Setup setup(0);
  setup.files.set("a.txt", "one");
  setup.files.set("b.txt", "two");
  setup.files.files.rescan();
  std::error_code ignored;
  fs::path const blocker = temporaryOf(setup); // a folder where the temporary file goes
  fs::create_directories(blocker, ignored);
  REQUIRE(fs::is_directory(blocker));

  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto const database = setup.make();
  database->scan();
  REQUIRE(database->request("a.txt"));
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(database->update() == 1);
  CHECK(setup.jobs.runQueued() == 1); // the job fails on a worker (here: this thread) and says nothing
  CHECK(warningsAbout(sink, "assets", "manifest could not be written") == 0);

  CHECK(database->update() == 0); // the owner thread finds the failure and says it
  CHECK(warningsAbout(sink, "assets", "manifest could not be written") == 1);
  for (int frame = 0; frame < 3; ++frame) {
    CHECK(database->update() == 0);
  }
  CHECK(setup.jobs.runQueued() == 0); // not tried again every frame
  CHECK(warningsAbout(sink, "assets", "manifest could not be written") == 1);
  CHECK_FALSE(fs::exists(setup.manifest()));

  fs::remove(blocker, ignored);
  REQUIRE(database->request("b.txt"));
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(database->update() == 1); // the next change tries again
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(database->update() == 0);
  CHECK(fs::exists(setup.manifest()));
  CHECK(warningsAbout(sink, "assets", "manifest could not be written") == 1);
}

TEST_CASE("the_manifest_file_is_sorted_by_path_though_the_assets_of_this_run_come_before_the_entries_kept_from_the_last") {
  Setup setup(0);
  setup.files.set("m.txt", "first run");
  setup.files.files.rescan();
  {
    auto const first = setup.make();
    first->scan();
    first->requestAll();
    first->waitIdle();
  }
  REQUIRE(pathsOf(manifestOf(setup)) == std::vector<std::string>{"m.txt"});
  // An entry for a file that is not there this run is kept as it was, and sorts before the one that is.
  support::tweakManifest(setup, [](assets::Manifest &manifest) {
    assets::ManifestAsset gone = manifest.assets[0];
    gone.path = "0-not-here.txt";
    manifest.assets.push_back(gone);
  });

  setup.files.set("z.txt", "second run");
  setup.files.files.rescan();
  auto const second = setup.make();
  second->scan();
  REQUIRE(second->request("z.txt"));
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(second->update() == 1);
  CHECK(setup.jobs.runQueued() == 1);
  CHECK(pathsOf(manifestOf(setup)) == std::vector<std::string>{"0-not-here.txt", "m.txt", "z.txt"});
}

TEST_CASE("the_console_says_that_a_background_job_is_writing_the_manifest_only_while_it_is") {
  Setup setup(0);
  auto const database = finishedImports(setup, {"a.txt"});
  std::vector<std::string> const status{"status"};
  CHECK_FALSE(contains(app::assetsCommand(status, *database, setup.files.files).text, "manifest:"));

  CHECK(database->update() == 1);
  CHECK(contains(app::assetsCommand(status, *database, setup.files.files).text, "manifest: being written by a background job"));

  CHECK(setup.jobs.runQueued() == 1);
  CHECK_FALSE(contains(app::assetsCommand(status, *database, setup.files.files).text, "manifest:"));
}
