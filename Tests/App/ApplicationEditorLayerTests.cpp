#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include "App/Application.hpp"
#include "Assets/Importers.hpp"
#include "Edit/LayerFile.hpp"
#include "Logging/Log.hpp"
#include "Memory/Category.hpp"
#include "Support/TempDir.hpp"

// The editor layer (Docs/adr/013-inspector-and-undo.md, section F): `<state>/editor`, mounted on top, trusted, where a save is written so that the
// original file is never touched, and the rescan that makes a save seen.

namespace fs = std::filesystem;

namespace {

char const *const editorTestVariable = "ENGINE_APP_EDITOR_TEST_CVARS";

std::string slurp(fs::path const &path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

std::string text(std::vector<std::byte> const &bytes) {
  return std::string(reinterpret_cast<char const *>(bytes.data()), bytes.size());
}

app::Options optionsIn(support::TempDir const &dir) {
  app::Options options;
  options.application = "apptest";
  options.stateDirectory = dir.at("state");
  options.baseDirectory = dir.at("base");
  options.consoleLevel = logging::Level::Off;
  options.installCrashHandler = false;
  options.environmentVariable = editorTestVariable;
  return options;
}

std::unique_ptr<app::Application> begin(app::Options options) {
  auto created = app::Application::create(std::move(options));
  std::string const why = created ? std::string() : created.error();
  REQUIRE_MESSAGE(created.has_value(), why);
  return std::move(*created);
}

/** The warnings of the application's channel whose text has `part`, from a run of the sink. */
std::vector<std::string> warningsWith(logging::MemorySink const &sink, std::string_view part) {
  std::vector<std::string> found;
  for (logging::MemorySink::Entry const &entry : sink.entries()) {
    if (entry.channel == "app" && entry.level == logging::Level::Warning && entry.message.find(part) != std::string::npos) {
      found.push_back(entry.message);
    }
  }
  return found;
}

} // namespace

TEST_CASE("the_editor_layer_is_a_folder_of_the_state_directory_made_when_it_is_mounted") {
  support::TempDir const dir;
  dir.makeDirectory("base");
  auto application = begin(optionsIn(dir));
  CHECK(application->editorLayerDirectory() == dir.at("state") / "editor");
  CHECK(application->editorLayerDirectory() == edit::editorLayerDirectory(application->stateDirectory()));
  CHECK_FALSE(fs::exists(application->editorLayerDirectory()));
  auto mounted = application->mountEditorLayer();
  REQUIRE(mounted.has_value());
  CHECK(fs::is_directory(application->editorLayerDirectory()));
  auto const layers = application->files().layers();
  REQUIRE_FALSE(layers.empty());
  CHECK(layers.back() == "editor"); // on top of everything
  CHECK(layers.size() == 2);        // base and editor
}

TEST_CASE("the_editor_layer_cannot_be_mounted_twice") {
  support::TempDir const dir;
  dir.makeDirectory("base");
  auto application = begin(optionsIn(dir));
  REQUIRE(application->mountEditorLayer().has_value());
  auto second = application->mountEditorLayer();
  CHECK_FALSE(second.has_value());
  CHECK(application->files().layers().size() == 2);
}

TEST_CASE("the_editor_layer_sits_above_a_mod_mounted_before_it") {
  support::TempDir const dir;
  dir.write("base/a.json", "{\"from\": \"base\"}");
  dir.write("mod/a.json", "{\"from\": \"mod\"}");
  auto application = begin(optionsIn(dir));
  REQUIRE(application->mountMod("themod", dir.at("mod")).has_value());
  REQUIRE(application->mountEditorLayer().has_value());
  auto const layers = application->files().layers();
  REQUIRE(layers.size() == 3);
  CHECK(layers.back() == "editor");
  REQUIRE(edit::saveToLayer(application->editorLayerDirectory(), "a.json", "{\"from\": \"editor\"}").has_value());
  application->rescanFiles();
  auto bytes = application->files().read("a.json");
  REQUIRE(bytes.has_value());
  CHECK(text(*bytes) == "{\"from\": \"editor\"}");
}

TEST_CASE("a_save_into_the_editor_layer_wins_after_a_rescan_and_leaves_the_original_file_alone") {
  support::TempDir const dir;
  std::string const original = "// hand-written, with a comment\n{\"from\": \"base\"}\n";
  dir.write("base/scenes/demo.scene.json", original);
  auto application = begin(optionsIn(dir));
  REQUIRE(application->mountEditorLayer().has_value());
  {
    auto bytes = application->files().read("scenes/demo.scene.json");
    REQUIRE(bytes.has_value());
    CHECK(text(*bytes) == original);
  }

  auto saved = edit::saveToLayer(application->editorLayerDirectory(), "scenes/demo.scene.json", "{\"from\": \"editor\"}\n");
  REQUIRE(saved.has_value());
  // Not seen until the files are looked at again.
  CHECK(text(*application->files().read("scenes/demo.scene.json")) == original);
  vfs::Report const report = application->rescanFiles();
  REQUIRE(report.changes.size() == 1);
  CHECK(report.changes[0].path == "scenes/demo.scene.json");
  CHECK(text(*application->files().read("scenes/demo.scene.json")) == "{\"from\": \"editor\"}\n");
  auto const info = application->files().stat("scenes/demo.scene.json");
  REQUIRE(info.has_value());
  CHECK(info->layer == "editor");
  CHECK(slurp(dir.at("base/scenes/demo.scene.json")) == original); // the hand-written file, comments and all
}

TEST_CASE("a_new_save_is_a_new_version_of_the_asset_and_the_database_imports_it_when_asked") {
  support::TempDir const dir;
  dir.write("base/data/thing.json", "{\"n\": 1}");
  auto application = begin(optionsIn(dir));
  application->assets().addImporter(std::make_unique<assets::JsonImporter>());
  application->assets().scan();
  REQUIRE(application->mountEditorLayer().has_value());

  auto first = application->assets().read("data/thing.json");
  REQUIRE(first.has_value());
  auto const idBefore = application->assets().list("data/");
  REQUIRE(idBefore.size() == 1);
  std::uint64_t const versionBefore = idBefore[0].version;

  REQUIRE(edit::saveToLayer(application->editorLayerDirectory(), "data/thing.json", "{\"n\": 2}").has_value());
  application->rescanFiles();
  auto second = application->assets().read("data/thing.json");
  REQUIRE(second.has_value());
  CHECK(text(std::vector<std::byte>(second->begin(), second->end())).find('2') != std::string::npos);
  auto const after = application->assets().list("data/");
  REQUIRE(after.size() == 1);
  CHECK(after[0].version > versionBefore);
}

TEST_CASE("the_editor_layer_is_trusted_where_a_mod_of_the_same_files_is_not") {
  support::TempDir const dir;
  dir.makeDirectory("base");
  std::string const big(200, 'x');
  dir.write("mod/big.json", big);
  auto options = optionsIn(dir);
  options.commandLine.cvars = "vfs.mod_max_file_size=10"; // a mod's file over 10 bytes is left out
  auto application = begin(std::move(options));
  auto mod = application->mountMod("themod", dir.at("mod"));
  REQUIRE(mod.has_value());
  CHECK(mod->skipped.size() == 1);
  CHECK_FALSE(application->files().exists("big.json"));

  dir.write("state/editor/big.json", big);
  auto editor = application->mountEditorLayer();
  REQUIRE(editor.has_value());
  CHECK(editor->skipped.empty());
  CHECK(application->files().exists("big.json"));
}

TEST_CASE("rescanning_the_files_with_nothing_changed_reports_nothing") {
  support::TempDir const dir;
  dir.write("base/a.json", "{}");
  auto application = begin(optionsIn(dir));
  REQUIRE(application->mountEditorLayer().has_value());
  vfs::Report const report = application->rescanFiles();
  CHECK(report.changes.empty());
  CHECK(report.errors.empty());
}

TEST_CASE("the_editor_layer_has_no_limit_on_how_deep_a_file_is_where_a_mod_has_one") {
  support::TempDir const dir;
  dir.makeDirectory("base");
  std::string deep;
  for (int i = 0; i < 40; ++i) {
    deep += "d/";
  }
  deep += "f.json";
  dir.write("mod/" + deep, "{}");
  dir.write("state/editor/" + deep, "{}");
  auto application = begin(optionsIn(dir));
  auto mod = application->mountMod("themod", dir.at("mod"));
  REQUIRE(mod.has_value());
  CHECK_FALSE(mod->skipped.empty());
  CHECK_FALSE(application->files().exists(deep)); // deeper than a mod may go
  auto editor = application->mountEditorLayer();
  REQUIRE(editor.has_value());
  CHECK(editor->skipped.empty());
  CHECK(application->files().exists(deep));
}

TEST_CASE("the_editor_layer_holds_assets_over_the_limit_of_a_mods_layer_and_the_database_knows_what_it_held_when_mounted") {
  support::TempDir const dir;
  dir.makeDirectory("base");
  std::string big = "[0";
  while (big.size() < std::size_t{1536} * 1024) {
    big += ",1111111111";
  }
  big += "]";
  dir.write("mod/modbig.json", big);
  dir.write("state/editor/big.json", big); // in the folder before the layer is mounted
  auto options = optionsIn(dir);
  options.commandLine.cvars = "assets.mod_memory_limit=1048576";
  auto application = begin(std::move(options));
  application->assets().addImporter(std::make_unique<assets::JsonImporter>());
  application->assets().scan();
  REQUIRE(application->mountMod("themod", dir.at("mod")).has_value());
  REQUIRE(application->mountEditorLayer().has_value());

  auto const fromEditor = application->assets().read("big.json"); // 1.5 MiB against a mod's limit of 1 MiB
  CHECK(fromEditor.has_value());
  auto const fromMod = application->assets().read("modbig.json");
  REQUIRE_FALSE(fromMod.has_value());
  CHECK(fromMod.error().code == assets::ErrorCode::LimitExceeded);
  memory::Category const *category = application->memory().find("assets.editor");
  REQUIRE(category != nullptr);
  CHECK(category->stats().limit == 0);
}

// A saved file wins over the original, so a stale one hides what the repository's file says now (found 2026-11-19: a scene saved on 15 November hid the
// terrain entry added since, and the log only counted "1 files replaced"). The mount names what it replaces.
TEST_CASE("the_editor_layer_names_the_files_it_replaces_in_a_warning_and_not_the_ones_it_adds_or_leaves_alone") {
  support::TempDir const dir;
  dir.write("base/scenes/demo.scene.json", "{\"from\": \"base\"}");
  dir.write("base/other.json", "{}");
  dir.write("state/editor/scenes/demo.scene.json", "{\"from\": \"editor\"}");
  dir.write("state/editor/only_here.json", "{}");
  auto application = begin(optionsIn(dir));
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto mounted = application->mountEditorLayer();
  REQUIRE(mounted.has_value());
  CHECK(mounted->changes.size() == 2); // one replaced and one new

  std::vector<std::string> const warnings = warningsWith(*sink, "the editor layer replaces");
  REQUIRE(warnings.size() == 1);
  std::string const &message = warnings[0];
  CHECK(message.find("replaces 1 file of the layers below with a copy saved in") != std::string::npos);
  CHECK(message.find(application->editorLayerDirectory().string()) != std::string::npos);
  CHECK(message.find(": scenes/demo.scene.json (move a saved file out of that folder to see the original again)") != std::string::npos);
  CHECK(message.find("other.json") == std::string::npos);     // the original that nothing replaces
  CHECK(message.find("only_here.json") == std::string::npos); // a new file hides nothing
}

TEST_CASE("an_editor_layer_that_replaces_nothing_warns_of_nothing") {
  support::TempDir const dir;
  dir.write("base/a.json", "{}");
  dir.write("state/editor/new.json", "{}");
  auto application = begin(optionsIn(dir));
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  REQUIRE(application->mountEditorLayer().has_value());
  CHECK(warningsWith(*sink, "editor layer").empty());
}

TEST_CASE("an_editor_layer_that_replaces_many_files_names_the_first_eight_in_path_order_and_counts_the_rest") {
  support::TempDir const dir;
  for (int i = 0; i < 11; ++i) {
    std::string const name = std::string("f") + (i < 10 ? "0" : "") + std::to_string(i) + ".json";
    dir.write("base/" + name, "{}");
    dir.write("state/editor/" + name, "{\"saved\": true}");
  }
  auto application = begin(optionsIn(dir));
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  REQUIRE(application->mountEditorLayer().has_value());
  std::vector<std::string> const warnings = warningsWith(*sink, "the editor layer replaces");
  REQUIRE(warnings.size() == 1);
  std::string const &message = warnings[0];
  CHECK(message.find("replaces 11 files of the layers below with copies saved in") != std::string::npos);
  CHECK(message.find(": f00.json, f01.json, f02.json, f03.json, f04.json, f05.json, f06.json, f07.json, and 3 more (") != std::string::npos);
  CHECK(message.find("f08.json") == std::string::npos);
  CHECK(message.find("f10.json") == std::string::npos);
}

TEST_CASE("exactly_eight_replaced_files_are_all_named_with_no_count_after_them") {
  support::TempDir const dir;
  for (int i = 0; i < 8; ++i) {
    std::string const name = "g" + std::to_string(i) + ".json";
    dir.write("base/" + name, "{}");
    dir.write("state/editor/" + name, "{\"saved\": true}");
  }
  auto application = begin(optionsIn(dir));
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  REQUIRE(application->mountEditorLayer().has_value());
  std::vector<std::string> const warnings = warningsWith(*sink, "the editor layer replaces");
  REQUIRE(warnings.size() == 1);
  CHECK(warnings[0].find("replaces 8 files") != std::string::npos);
  CHECK(warnings[0].find(": g0.json, g1.json, g2.json, g3.json, g4.json, g5.json, g6.json, g7.json (move") != std::string::npos);
  CHECK(warnings[0].find("more") == std::string::npos);
}
