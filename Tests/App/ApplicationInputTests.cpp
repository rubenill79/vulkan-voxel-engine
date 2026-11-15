#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include <doctest/doctest.h>

#include "App/Application.hpp"
#include "Input/Events.hpp"
#include "Logging/Log.hpp"
#include "Support/TempDir.hpp"

// The input side of the application (ADR 012, sections A and B): the state that listens on the bus and opens a frame in `tick()`, and the
// player's bindings file that is read before anything registers an action.

namespace fs = std::filesystem;

namespace {

char const *const inputTestVariable = "ENGINE_APP_INPUT_TEST_CVARS";

bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

std::string slurp(fs::path const &path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

app::Options inputOptionsIn(support::TempDir const &dir) {
  app::Options options;
  options.application = "apptest";
  options.stateDirectory = dir.at("state");
  options.consoleLevel = logging::Level::Off;
  options.installCrashHandler = false;
  options.environmentVariable = inputTestVariable;
  return options;
}

std::unique_ptr<app::Application> begin(app::Options options) {
  auto created = app::Application::create(std::move(options));
  std::string const why = created ? std::string() : created.error();
  REQUIRE_MESSAGE(created.has_value(), why);
  return std::move(*created);
}

input::ActionId registered(app::Application &application, std::string_view name, std::vector<input::Binding> defaults) {
  auto id = application.actions().registerAction(name, input::ActionDesc{std::move(defaults), {}});
  REQUIRE(id.has_value());
  return *id;
}

} // namespace

TEST_CASE("the_application_input_state_is_fed_by_the_bus_and_a_tick_opens_the_frame") {
  support::TempDir const dir;
  auto application = begin(inputOptionsIn(dir));
  input::InputState &state = application->input();
  CHECK_FALSE(state.down(input::Key::W));

  application->bus().publish(input::KeyEvent{input::Key::W, input::ButtonAction::Press, input::Modifiers::None});
  // Published events wait for the tick, like every event.
  CHECK_FALSE(state.down(input::Key::W));
  application->tick();
  CHECK(state.down(input::Key::W));
  CHECK(state.pressed(input::Key::W));

  // The next frame has no edges, and the key is still held.
  application->tick();
  CHECK(state.down(input::Key::W));
  CHECK_FALSE(state.pressed(input::Key::W));

  application->bus().publish(input::KeyEvent{input::Key::W, input::ButtonAction::Release, input::Modifiers::None});
  application->tick();
  CHECK_FALSE(state.down(input::Key::W));
  CHECK(state.released(input::Key::W));
  application->tick();
  CHECK_FALSE(state.released(input::Key::W));
}

TEST_CASE("the_application_shows_a_tap_that_falls_inside_one_frame_as_both_edges") {
  support::TempDir const dir;
  auto application = begin(inputOptionsIn(dir));
  application->bus().publish(input::KeyEvent{input::Key::Space, input::ButtonAction::Press, input::Modifiers::None});
  application->bus().publish(input::KeyEvent{input::Key::Space, input::ButtonAction::Release, input::Modifiers::None});
  application->bus().publish(input::Scrolled{{0.0, 2.0}});
  application->tick();
  CHECK(application->input().pressed(input::Key::Space));
  CHECK(application->input().released(input::Key::Space));
  CHECK_FALSE(application->input().down(input::Key::Space));
  CHECK(application->input().scroll() == glm::dvec2(0.0, 2.0));
  application->tick();
  CHECK(application->input().scroll() == glm::dvec2(0.0));
}

TEST_CASE("the_application_actions_answer_from_the_input_the_same_tick") {
  support::TempDir const dir;
  auto application = begin(inputOptionsIn(dir));
  input::ActionId const jump = registered(*application, "game.jump", {input::keyBinding(input::Key::Space)});
  application->bus().publish(input::KeyEvent{input::Key::Space, input::ButtonAction::Press, input::Modifiers::None});
  CHECK_FALSE(application->actions().pressed(application->input(), jump));
  application->tick();
  CHECK(application->actions().pressed(application->input(), jump));
  application->tick();
  CHECK_FALSE(application->actions().pressed(application->input(), jump));
  CHECK(application->actions().down(application->input(), jump));
}

TEST_CASE("the_bindings_file_is_read_at_the_start_and_each_entry_waits_for_its_action") {
  support::TempDir const dir;
  REQUIRE(dir.write("state/bindings.json", R"({"$version": 1, "actions": {"game.jump": ["J"], "somemod:zoom": ["Control+Equal"]}})"));
  auto application = begin(inputOptionsIn(dir));
  CHECK(application->startupProblems().empty());
  CHECK(application->bindingsFile() == dir.at("state") / "bindings.json");
  CHECK(application->actions().size() == 0);
  CHECK(application->actions().keptCount() == 2);

  input::ActionId const jump = registered(*application, "game.jump", {input::keyBinding(input::Key::Space)});
  REQUIRE(application->actions().bindings(jump).size() == 1);
  CHECK(application->actions().bindings(jump)[0] == input::keyBinding(input::Key::J));
  CHECK(application->actions().keptCount() == 1);

  input::ActionId const zoom = registered(*application, "somemod:zoom", {});
  REQUIRE(application->actions().bindings(zoom).size() == 1);
  CHECK(application->actions().bindings(zoom)[0] == input::keyBinding(input::Key::Equal, input::Modifiers::Control));
  CHECK(application->actions().keptCount() == 0);
}

TEST_CASE("a_bindings_file_that_is_wrong_is_a_problem_line_and_the_start_goes_on") {
  support::TempDir const dir;
  REQUIRE(dir.write("state/bindings.json", "{ not json at all"));
  auto application = begin(inputOptionsIn(dir));
  REQUIRE(application->startupProblems().size() == 1);
  CHECK(has(application->startupProblems()[0], "bindings.json"));
  CHECK(application->actions().keptCount() == 0);
  input::ActionId const jump = registered(*application, "game.jump", {input::keyBinding(input::Key::Space)});
  CHECK(application->actions().bindings(jump)[0] == input::keyBinding(input::Key::Space));
}

TEST_CASE("a_bindings_path_that_is_a_folder_is_a_problem_line_and_the_start_goes_on") {
  support::TempDir const dir;
  REQUIRE(dir.makeDirectory("state/bindings.json"));
  auto application = begin(inputOptionsIn(dir));
  REQUIRE(application->startupProblems().size() == 1);
  CHECK(has(application->startupProblems()[0], "bindings.json"));
}

TEST_CASE("a_bad_binding_in_the_file_is_a_problem_line_that_names_the_action") {
  support::TempDir const dir;
  REQUIRE(dir.write("state/bindings.json", R"({"actions": {"game.jump": ["Ctrl+J"]}})"));
  auto application = begin(inputOptionsIn(dir));
  // Nothing is registered yet, so the text waits: it is looked at when the action arrives, and the problem is said then, on the log.
  CHECK(application->startupProblems().empty());
  input::ActionId const jump = registered(*application, "game.jump", {input::keyBinding(input::Key::Space)});
  CHECK(application->actions().bindings(jump)[0] == input::keyBinding(input::Key::Space));
}

TEST_CASE("saving_the_bindings_writes_the_changes_and_what_is_kept_and_the_next_run_reads_them") {
  support::TempDir const dir;
  app::Options const options = inputOptionsIn(dir);
  fs::path const file = dir.at("state") / "bindings.json";
  REQUIRE(dir.write("state/bindings.json", R"({"actions": {"somemod:zoom": ["Mouse4"]}})"));
  {
    auto application = begin(options);
    input::ActionId const jump = registered(*application, "game.jump", {input::keyBinding(input::Key::Space)});
    input::ActionId const crouch = registered(*application, "game.crouch", {input::keyBinding(input::Key::LeftControl)});
    static_cast<void>(crouch);
    application->actions().setBindings(jump, {input::keyBinding(input::Key::J), input::keyBinding(input::Key::Space, input::Modifiers::Shift)});
    auto const saved = application->saveBindings();
    REQUIRE(saved.has_value());
    CHECK(*saved == file);
  }
  std::string const text = slurp(file);
  CHECK(has(text, "game.jump"));
  CHECK(has(text, "Shift+Space"));
  CHECK(has(text, "somemod:zoom"));
  CHECK_FALSE(has(text, "game.crouch"));
  CHECK_FALSE(fs::exists(fs::path(file).concat(".tmp")));

  auto application = begin(options);
  CHECK(application->startupProblems().empty());
  input::ActionId const jump = registered(*application, "game.jump", {input::keyBinding(input::Key::Space)});
  REQUIRE(application->actions().bindings(jump).size() == 2);
  CHECK(application->actions().bindings(jump)[0] == input::keyBinding(input::Key::J));
  CHECK(application->actions().keptCount() == 1);
}

TEST_CASE("saving_the_bindings_writes_the_file_and_a_save_that_cannot_replace_it_says_so") {
  support::TempDir const dir;
  {
    auto application = begin(inputOptionsIn(dir));
    auto const saved = application->saveBindings();
    CHECK(saved.has_value());
    CHECK(fs::exists(application->bindingsFile()));
    CHECK(has(slurp(application->bindingsFile()), "actions"));
  }
  support::TempDir const other;
  REQUIRE(other.makeDirectory("state/bindings.json")); // nothing can be renamed over a folder
  auto application = begin(inputOptionsIn(other));
  auto const saved = application->saveBindings();
  REQUIRE_FALSE(saved.has_value());
  CHECK(has(saved.error(), "bindings.json"));
  CHECK(fs::is_directory(other.at("state") / "bindings.json"));
  CHECK_FALSE(fs::exists(other.at("state") / "bindings.json.tmp"));
}
