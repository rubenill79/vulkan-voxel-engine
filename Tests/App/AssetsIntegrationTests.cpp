#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "App/Application.hpp"
#include "Assets/Importers.hpp"
#include "Logging/Log.hpp"
#include "Memory/Category.hpp"
#include "Support/TempDir.hpp"

namespace fs = std::filesystem;

namespace {

char const *const testVariable = "ENGINE_APP_ASSETS_TEST_CVARS";

void setEnvironment(char const *name, char const *value) {
#ifdef _WIN32
  _putenv_s(name, value);
#else
  setenv(name, value, 1);
#endif
}

/** Makes the variable the application reads empty at the start of a test and at its end. */
struct CleanEnvironment {
  CleanEnvironment() { setEnvironment(testVariable, ""); }
  ~CleanEnvironment() { setEnvironment(testVariable, ""); }
};

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

app::Options optionsIn(support::TempDir const &dir) {
  app::Options options;
  options.application = "assetstest";
  options.stateDirectory = dir.at("state");
  options.baseDirectory = dir.at("game");
  options.consoleLevel = logging::Level::Off;
  options.installCrashHandler = false;
  options.environmentVariable = testVariable;
  return options;
}

std::unique_ptr<app::Application> start(app::Options options) {
  auto created = app::Application::create(std::move(options));
  std::string const why = created ? std::string() : created.error();
  REQUIRE_MESSAGE(created.has_value(), why);
  return std::move(*created);
}

/** The program's part: its importer, and the scan. */
assets::ScanSummary prepare(app::Application &application) {
  REQUIRE(application.assets().addImporter(std::make_unique<assets::JsonImporter>()));
  return application.assets().scan();
}

std::string textOfRead(app::Application &application, std::string_view path) {
  auto const bytes = application.assets().read(path);
  REQUIRE(bytes.has_value());
  return std::string(reinterpret_cast<char const *>(bytes->data()), bytes->size());
}

} // namespace

TEST_CASE("the_application_makes_an_asset_database_that_the_program_fills_and_scans_and_the_tick_saves") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/data/a.json", "{ // a comment\n \"a\": 1 }"));
  REQUIRE(dir.write("game/data/b.json", "[1, 2, 3]"));
  REQUIRE(dir.write("game/notes.txt", "not an asset"));
  auto application = start(optionsIn(dir));

  CHECK(application->assets().cacheDirectory() == dir.at("state") / "cache" / "assets");
  CHECK(application->assets().list().empty()); // the program has not scanned yet
  CHECK(contains(application->status(), "assets: 0 (0 ready"));

  assets::ScanSummary const summary = prepare(*application);
  CHECK(summary.assets == 2);
  CHECK(summary.ignored >= 1);
  CHECK(summary.pending == 2);
  CHECK(contains(application->status(), "assets: 2 (0 ready, 2 pending, 0 importing, 0 failed)"));

  CHECK(textOfRead(*application, "data/a.json") == R"({"a":1})");
  application->tick();
  application->assets().waitIdle(); // the tick starts the write on a job; this waits for it
  CHECK(fs::exists(dir.at("state") / "cache" / "assets" / "manifest.json")); // written when the imports settled
  CHECK(contains(application->status(), "assets: 2 (1 ready, 1 pending"));
}

TEST_CASE("a_second_run_over_the_same_state_folder_finds_the_assets_up_to_date") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/data/a.json", "{\"a\": 1}"));
  REQUIRE(dir.write("game/data/b.json", "{\"b\": 22}"));
  {
    auto first = start(optionsIn(dir));
    prepare(*first);
    CHECK(first->assets().requestAll(jobs::Priority::Normal) == 2);
    first->assets().waitIdle();
    CHECK(first->assets().stats().ready == 2);
  }
  auto second = start(optionsIn(dir));
  assets::ScanSummary const summary = prepare(*second);
  CHECK(summary.manifestEntries == 2);
  CHECK(summary.ready == 2);
  CHECK(summary.pending == 0);
  CHECK(textOfRead(*second, "data/b.json") == R"({"b":22})");
  CHECK(second->assets().stats().imported == 0);
}

TEST_CASE("an_import_finished_in_the_background_is_installed_by_the_tick_and_published_on_the_bus") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/a.json", "{\"a\": 1}"));
  auto application = start(optionsIn(dir));
  prepare(*application);
  std::vector<assets::Updated> heard;
  events::Subscription const subscription =
      application->bus().subscribe<assets::Updated>([&heard](assets::Updated const &event) { heard.push_back(event); });

  REQUIRE(application->assets().request("a.json"));
  application->assets().waitIdle(); // the job runs on a worker; this installs its result, which queues the event
  CHECK(heard.empty());             // an event is delivered at the tick, not before
  application->tick();
  REQUIRE(heard.size() == 1);
  CHECK(heard[0].path == "a.json");
  CHECK(heard[0].kind == assets::UpdateKind::Imported);
  CHECK(heard[0].id == assets::idOf("a.json"));
}

TEST_CASE("a_mod_mounted_after_the_scan_replaces_and_adds_assets_and_its_layer_has_the_limit_of_the_cvar") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/a.json", "{\"from\": \"base\"}"));
  REQUIRE(dir.write("mods/example/a.json", "{\"from\": \"mod\"}"));
  REQUIRE(dir.write("mods/example/small.json", "[1]"));
  std::string big = "[0";
  while (big.size() < std::size_t{1536} * 1024) {
    big += ",1111111111";
  }
  big += "]";
  REQUIRE(dir.write("mods/example/big.json", big));
  app::Options options = optionsIn(dir);
  options.commandLine.cvars = "assets.mod_memory_limit=1048576";
  auto application = start(options);
  prepare(*application);
  CHECK(textOfRead(*application, "a.json") == R"({"from":"base"})");

  auto const mounted = application->mountMod("example", dir.at("mods/example"));
  REQUIRE(mounted.has_value());
  application->assets().waitIdle(); // a.json was asked for, so the replacement is imported in the background
  CHECK(application->assets().info("a.json")->layer == "example");
  CHECK(textOfRead(*application, "a.json") == R"({"from":"mod"})");
  CHECK(textOfRead(*application, "small.json") == "[1]");

  auto const refused = application->assets().read("big.json"); // 1.5 MiB against a limit of 1 MiB
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == assets::ErrorCode::LimitExceeded);
  CHECK(application->assets().info("big.json")->status == assets::Status::Failed);

  memory::Category const *mod = application->memory().find("assets.example");
  REQUIRE(mod != nullptr);
  CHECK(mod->stats().limit == 1048576);
  CHECK(mod->stats().refused >= 1);
  memory::Category const *base = application->memory().find("assets.base");
  REQUIRE(base != nullptr);
  CHECK(base->stats().limit == 0);
}

TEST_CASE("the_cvar_of_the_mod_memory_limit_is_read_when_the_layers_first_asset_is_imported") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/a.json", "{}"));
  REQUIRE(dir.write("mods/example/b.json", "{}"));
  auto application = start(optionsIn(dir));
  prepare(*application);
  REQUIRE(application->mountMod("example", dir.at("mods/example")).has_value());
  CHECK(application->console().execute("assets.mod_memory_limit 2097152").ok);
  CHECK(textOfRead(*application, "b.json") == "{}");
  memory::Category const *mod = application->memory().find("assets.example");
  REQUIRE(mod != nullptr);
  CHECK(mod->stats().limit == 2097152);
  CHECK(application->console().execute("assets.mod_memory_limit 4194304").ok);
  CHECK(mod->stats().limit == 2097152); // a category's limit is fixed when it is made
}

TEST_CASE("the_assets_command_shows_lists_queues_waits_rescans_saves_and_cleans") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/data/a.json", "{\"a\": 1}"));
  REQUIRE(dir.write("game/data/b.json", "{\"b\": 2}"));
  auto application = start(optionsIn(dir));
  prepare(*application);
  cvar::Console &console = application->console();

  cvar::CommandResult const status = console.execute("assets");
  CHECK(status.ok);
  CHECK(contains(status.text, "2 assets: 0 ready, 2 pending, 0 importing, 0 failed"));
  CHECK(contains(status.text, (dir.at("state") / "cache" / "assets").string()));
  CHECK(console.execute("assets status").text == status.text);

  CHECK(console.execute("assets import data/b.json").text == "queued data/b.json");
  cvar::CommandResult const waited = console.execute("assets wait");
  CHECK(waited.ok);
  CHECK(contains(waited.text, "2 assets: 1 ready, 1 pending"));

  cvar::CommandResult const listed = console.execute("assets list");
  CHECK(listed.ok);
  CHECK(contains(listed.text, "pending"));
  CHECK(contains(listed.text, "ready"));
  CHECK(contains(listed.text, "data/a.json"));
  CHECK(contains(listed.text, "2 assets"));
  CHECK(contains(console.execute("assets list data/b").text, "data/b.json"));
  CHECK_FALSE(contains(console.execute("assets list data/b").text, "data/a.json"));
  CHECK(console.execute("assets list nothing/").text == "no assets");

  CHECK(console.execute("assets import").text == "queued 1 imports");
  CHECK(contains(console.execute("assets wait").text, "2 assets: 2 ready"));

  // An edit on disk, seen by a rescan: one change, imported again (both assets were asked for).
  REQUIRE(dir.write("game/data/a.json", "{\"a\": 1000}"));
  cvar::CommandResult const rescanned = console.execute("assets rescan");
  CHECK(rescanned.ok);
  CHECK(contains(rescanned.text, "1 file changes: 0 assets added, 0 removed, 1 changed, 1 queued"));
  console.execute("assets wait");
  CHECK(textOfRead(*application, "data/a.json") == R"({"a":1000})");

  CHECK(contains(console.execute("assets save").text, "saved the manifest"));
  cvar::CommandResult const cleaned = console.execute("assets gc");
  CHECK(cleaned.ok);
  CHECK(contains(cleaned.text, "removed 1 cooked files")); // the first result of a.json
  CHECK(contains(cleaned.text, "kept 2"));
}

TEST_CASE("the_assets_command_refuses_what_it_does_not_know_and_says_how_it_is_written") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  REQUIRE(dir.write("game/a.json", "{}"));
  auto application = start(optionsIn(dir));
  prepare(*application);
  cvar::Console &console = application->console();

  for (std::string_view const line : {"assets bogus", "assets status now", "assets list a b", "assets import a b",
                                      "assets wait now", "assets rescan now", "assets save now", "assets gc now"}) {
    cvar::CommandResult const result = console.execute(line);
    CHECK_MESSAGE(!result.ok, line);
    CHECK_MESSAGE(contains(result.text, "assets [status | list"), line);
  }
  cvar::CommandResult const missing = console.execute("assets import nothing.json");
  CHECK_FALSE(missing.ok);
  CHECK(contains(missing.text, "there is no asset at 'nothing.json'"));
  CHECK(contains(console.execute("help assets").text, "assets"));
}

TEST_CASE("an_application_stopped_with_imports_queued_stops_cleanly") {
  CleanEnvironment const environment;
  support::TempDir const dir;
  for (int i = 0; i < 300; ++i) {
    REQUIRE(dir.write("game/data/" + std::to_string(i) + ".json", "{\"n\": " + std::to_string(i) + "}"));
  }
  {
    app::Options options = optionsIn(dir);
    options.commandLine.cvars = "jobs.workers=1";
    auto application = start(options);
    prepare(*application);
    CHECK(application->assets().requestAll(jobs::Priority::Background) == 300);
  } // destroyed with most of the imports still queued: they are dropped, the running one finishes, nothing hangs
  auto again = start(optionsIn(dir));
  assets::ScanSummary const summary = prepare(*again);
  CHECK(summary.assets == 300);
  CHECK(summary.ready + summary.pending == 300);
}
