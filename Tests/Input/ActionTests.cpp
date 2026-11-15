#include <format>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Input/Actions.hpp"
#include "Logging/Log.hpp"

namespace {

using input::ActionDesc;
using input::ActionId;
using input::ActionMap;
using input::Binding;
using input::ButtonAction;
using input::CursorCaptureChanged;
using input::InputState;
using input::Key;
using input::KeyEvent;
using input::Modifiers;
using input::MouseButton;
using input::MouseButtonEvent;

void press(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Press, Modifiers::None}); }
void release(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Release, Modifiers::None}); }

ActionId add(ActionMap &map, std::string_view name, std::vector<Binding> defaults) {
  auto id = map.registerAction(name, ActionDesc{std::move(defaults), {}});
  REQUIRE(id.has_value());
  return *id;
}

/** The lines the `input` channel wrote while the scope lived. */
struct Lines {
  std::shared_ptr<logging::MemorySink> sink = std::make_shared<logging::MemorySink>(200);
  logging::ScopedSink scope{sink};

  std::string text() const { return sink->text(); }
  bool has(std::string_view part) const { return text().find(part) != std::string::npos; }
};

} // namespace

TEST_CASE("input actions: names are validated") {
  ActionMap map;
  CHECK(input::isValidActionName("camera.move_forward"));
  CHECK(input::isValidActionName("mymod:zoom-in"));
  CHECK(input::isValidActionName("A"));
  // Every kind of character that is allowed, at both ends of its range.
  CHECK(input::isValidActionName("a0"));
  CHECK(input::isValidActionName("a9"));
  CHECK(input::isValidActionName("a0123456789"));
  CHECK(input::isValidActionName("az"));
  CHECK(input::isValidActionName("aAZ_.:-"));
  CHECK_FALSE(input::isValidActionName("a/"));  // the character before '0'
  CHECK_FALSE(input::isValidActionName("a:;"));  // the one after '9' is ':', which is allowed; ';' is not
  CHECK_FALSE(input::isValidActionName("a@"));  // before 'A'
  CHECK_FALSE(input::isValidActionName("a["));  // after 'Z'
  CHECK_FALSE(input::isValidActionName("a`"));  // before 'a'
  CHECK_FALSE(input::isValidActionName("a{"));  // after 'z'
  CHECK_FALSE(input::isValidActionName(""));
  CHECK_FALSE(input::isValidActionName("1abc"));
  CHECK_FALSE(input::isValidActionName(".abc"));
  CHECK_FALSE(input::isValidActionName("has space"));
  CHECK_FALSE(input::isValidActionName("a/b"));
  CHECK_FALSE(input::isValidActionName("caf\xC3\xA9"));
  CHECK(input::isValidActionName(std::string(128, 'a')));
  CHECK_FALSE(input::isValidActionName(std::string(129, 'a')));

  auto bad = map.registerAction("not valid", {});
  REQUIRE_FALSE(bad.has_value());
  CHECK(bad.error().find("not valid") != std::string::npos);
  CHECK(map.size() == 0);
  CHECK_FALSE(map.registerAction(std::string(300, 'x'), {}).has_value());
  CHECK(map.size() == 0);
}

TEST_CASE("input actions: a default that names nothing real is refused, and nothing is made") {
  ActionMap map;
  auto refused = map.registerAction("a.b", ActionDesc{{input::keyBinding(Key::W), input::keyBinding(Key::None)}, {}});
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().find("a.b") != std::string::npos);
  CHECK(map.size() == 0);
  CHECK_FALSE(map.find("a.b").has_value());
}

TEST_CASE("input actions: registering gives an id, a label and the defaults as the bindings") {
  ActionMap map;
  ActionId const forward = add(map, "camera.move_forward", {input::keyBinding(Key::W), input::keyBinding(Key::Up)});
  ActionId const back = add(map, "camera.move_back", {input::keyBinding(Key::S)});
  CHECK(forward.valid());
  CHECK(forward != back);
  CHECK(forward.index == 0);
  CHECK(back.index == 1);
  CHECK(map.size() == 2);
  CHECK(map.name(forward) == "camera.move_forward");
  CHECK(map.label(forward) == "action.camera.move_forward");
  REQUIRE(map.bindings(forward).size() == 2);
  CHECK(map.bindings(forward)[0] == input::keyBinding(Key::W));
  CHECK(map.bindings(forward)[1] == input::keyBinding(Key::Up));
  CHECK(map.defaults(forward).size() == 2);
  CHECK_FALSE(map.isChanged(forward));
  REQUIRE(map.find("camera.move_back").has_value());
  CHECK(*map.find("camera.move_back") == back);
  CHECK_FALSE(map.find("camera.move").has_value());
  CHECK_FALSE(map.find("").has_value());

  auto labelled = map.registerAction("ui.open", ActionDesc{{}, "my.label.key"});
  REQUIRE(labelled.has_value());
  CHECK(map.label(*labelled) == "my.label.key");
  CHECK(map.bindings(*labelled).empty());
}

TEST_CASE("input actions: an id this map did not make asks nothing and changes nothing") {
  ActionMap map;
  ActionId const real = add(map, "a.b", {input::keyBinding(Key::W)});
  ActionId const none;
  ActionId const far{77};
  ActionId const edge{static_cast<std::uint32_t>(map.size())};
  InputState state;
  state.beginFrame();
  press(state, Key::W);
  CHECK_FALSE(none.valid());
  for (ActionId const id : {none, far, edge}) {
    CHECK(map.name(id).empty());
    CHECK(map.label(id).empty());
    CHECK(map.bindings(id).empty());
    CHECK(map.defaults(id).empty());
    CHECK_FALSE(map.isChanged(id));
    CHECK_FALSE(map.pressed(state, id));
    CHECK_FALSE(map.down(state, id));
    CHECK_FALSE(map.released(state, id));
    CHECK_FALSE(map.setBindings(id, {input::keyBinding(Key::A)}));
    map.resetBindings(id);
  }
  CHECK(map.pressed(state, real));
  CHECK(map.axis(state, none, real) == 1.0f);
  CHECK(map.axis(state, real, far) == -1.0f);
}

TEST_CASE("input actions: the same name is the same action, and other defaults are said and ignored") {
  Lines lines;
  ActionMap map;
  ActionId const first = add(map, "a.b", {input::keyBinding(Key::W)});
  ActionId const same = add(map, "a.b", {input::keyBinding(Key::W)});
  CHECK(first == same);
  CHECK(map.size() == 1);
  CHECK_FALSE(lines.has("registered again"));

  ActionId const other = add(map, "a.b", {input::keyBinding(Key::S)});
  CHECK(other == first);
  CHECK(map.size() == 1);
  CHECK(lines.has("registered again"));
  REQUIRE(map.bindings(first).size() == 1);
  CHECK(map.bindings(first)[0] == input::keyBinding(Key::W));
}

TEST_CASE("input actions: pressed, down and released see any of the action's bindings") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W), input::keyBinding(Key::Up)});
  InputState state;
  state.beginFrame();
  CHECK_FALSE(map.pressed(state, forward));
  press(state, Key::Up);
  CHECK(map.pressed(state, forward));
  CHECK(map.down(state, forward));
  CHECK_FALSE(map.released(state, forward));

  state.beginFrame();
  press(state, Key::W);
  CHECK(map.pressed(state, forward));
  CHECK(map.down(state, forward));

  state.beginFrame();
  release(state, Key::Up);
  CHECK(map.released(state, forward));
  CHECK(map.down(state, forward));
  CHECK_FALSE(map.pressed(state, forward));

  state.beginFrame();
  release(state, Key::W);
  CHECK(map.released(state, forward));
  CHECK_FALSE(map.down(state, forward));
}

TEST_CASE("input actions: a mouse binding works through the mouse") {
  ActionMap map;
  ActionId const fire = add(map, "tool.use", {input::mouseBinding(MouseButton::Left), input::keyBinding(Key::F)});
  InputState state;
  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Press, Modifiers::None});
  CHECK(map.pressed(state, fire));
  CHECK(map.down(state, fire));
  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Release, Modifiers::None});
  CHECK(map.released(state, fire));
}

TEST_CASE("input actions: an axis is the positive action held less the negative one") {
  ActionMap map;
  ActionId const back = add(map, "move.back", {input::keyBinding(Key::S)});
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  InputState state;
  state.beginFrame();
  CHECK(map.axis(state, back, forward) == 0.0f);
  press(state, Key::W);
  CHECK(map.axis(state, back, forward) == 1.0f);
  press(state, Key::S);
  CHECK(map.axis(state, back, forward) == 0.0f);
  release(state, Key::W);
  CHECK(map.axis(state, back, forward) == -1.0f);
}

TEST_CASE("input actions: the UI having the keyboard or the mouse silences the game, and a captured cursor does not") {
  ActionMap map;
  ActionId const jump = add(map, "move.jump", {input::keyBinding(Key::Space)});
  ActionId const fire = add(map, "tool.use", {input::mouseBinding(MouseButton::Left)});
  InputState state;
  state.beginFrame();
  press(state, Key::Space);
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Press, Modifiers::None});
  CHECK(map.pressed(state, jump));
  CHECK(map.pressed(state, fire));

  state.setUiCapture(true, false);
  CHECK_FALSE(map.pressed(state, jump));
  CHECK_FALSE(map.down(state, jump));
  CHECK(map.pressed(state, fire));
  state.setUiCapture(false, true);
  CHECK(map.pressed(state, jump));
  CHECK_FALSE(map.pressed(state, fire));
  CHECK_FALSE(map.down(state, fire));

  state.setUiCapture(true, true);
  state.beginFrame();
  release(state, Key::Space);
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Release, Modifiers::None});
  CHECK_FALSE(map.released(state, jump));
  CHECK_FALSE(map.released(state, fire));

  state.apply(CursorCaptureChanged{true});
  CHECK(map.released(state, jump));
  CHECK(map.released(state, fire));
}

TEST_CASE("input actions: rebinding replaces the bindings and a reset puts the defaults back") {
  ActionMap map;
  ActionId const jump = add(map, "move.jump", {input::keyBinding(Key::Space)});
  CHECK(map.setBindings(jump, {input::keyBinding(Key::J), input::keyBinding(Key::None), input::mouseBinding(MouseButton::Count),
                               input::mouseBinding(MouseButton::Button4)}));
  REQUIRE(map.bindings(jump).size() == 2);
  CHECK(map.bindings(jump)[0] == input::keyBinding(Key::J));
  CHECK(map.bindings(jump)[1] == input::mouseBinding(MouseButton::Button4));
  CHECK(map.isChanged(jump));
  CHECK(map.defaults(jump).size() == 1);

  InputState state;
  state.beginFrame();
  press(state, Key::Space);
  CHECK_FALSE(map.pressed(state, jump));
  press(state, Key::J);
  CHECK(map.pressed(state, jump));

  map.resetBindings(jump);
  CHECK_FALSE(map.isChanged(jump));
  CHECK(map.pressed(state, jump));

  // An action with no binding at all is unbound, and is not the same as one at its defaults.
  CHECK(map.setBindings(jump, {}));
  CHECK(map.bindings(jump).empty());
  CHECK(map.isChanged(jump));
  CHECK_FALSE(map.pressed(state, jump));
  map.resetAll();
  CHECK_FALSE(map.isChanged(jump));
}

TEST_CASE("input actions: a binding that two actions share is a conflict, and the same twice in one action is not") {
  ActionMap map;
  ActionId const a = add(map, "a.one", {input::keyBinding(Key::E), input::keyBinding(Key::E), input::keyBinding(Key::Q)});
  ActionId const b = add(map, "a.two", {input::keyBinding(Key::Q), input::keyBinding(Key::E, Modifiers::Shift)});
  ActionId const c = add(map, "a.three", {input::keyBinding(Key::Q)});
  CHECK(map.conflicts().size() == 1);
  std::vector<input::BindingConflict> const conflicts = map.conflicts();
  REQUIRE(conflicts.size() == 1);
  CHECK(conflicts[0].binding == input::keyBinding(Key::Q));
  REQUIRE(conflicts[0].actions.size() == 3);
  CHECK(conflicts[0].actions[0] == a);
  CHECK(conflicts[0].actions[1] == b);
  CHECK(conflicts[0].actions[2] == c);
  map.setBindings(c, {});
  map.setBindings(b, {input::keyBinding(Key::Q, Modifiers::Control)});
  CHECK(map.conflicts().empty());
}

TEST_CASE("input actions: conflicts come sorted by binding") {
  ActionMap map;
  add(map, "a.one", {input::keyBinding(Key::Z), input::keyBinding(Key::A)});
  add(map, "a.two", {input::keyBinding(Key::A), input::keyBinding(Key::Z)});
  std::vector<input::BindingConflict> const conflicts = map.conflicts();
  REQUIRE(conflicts.size() == 2);
  CHECK(conflicts[0].binding == input::keyBinding(Key::A));
  CHECK(conflicts[1].binding == input::keyBinding(Key::Z));
}

TEST_CASE("input bindings file: only what differs from the defaults is written, and it reads back") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  ActionId const jump = add(map, "move.jump", {input::keyBinding(Key::Space)});
  add(map, "move.crouch", {input::keyBinding(Key::LeftControl)});

  auto untouched = map.dumpBindings();
  REQUIRE(untouched.has_value());
  CHECK(untouched->find("move.") == std::string::npos);

  map.setBindings(forward, {input::keyBinding(Key::Up), input::keyBinding(Key::W, Modifiers::Shift)});
  map.setBindings(jump, {});
  auto dumped = map.dumpBindings();
  REQUIRE(dumped.has_value());
  CHECK(dumped->find("move.forward") != std::string::npos);
  CHECK(dumped->find("move.jump") != std::string::npos);
  CHECK(dumped->find("move.crouch") == std::string::npos);
  CHECK(dumped->find("Shift+W") != std::string::npos);

  ActionMap fresh;
  ActionId const forward2 = add(fresh, "move.forward", {input::keyBinding(Key::W)});
  ActionId const jump2 = add(fresh, "move.jump", {input::keyBinding(Key::Space)});
  ActionId const crouch2 = add(fresh, "move.crouch", {input::keyBinding(Key::LeftControl)});
  input::BindingsReport const report = fresh.loadBindings(*dumped, "bindings.json");
  CHECK(report.ok());
  CHECK(report.applied == 2);
  CHECK(report.kept == 0);
  REQUIRE(fresh.bindings(forward2).size() == 2);
  CHECK(fresh.bindings(forward2)[0] == input::keyBinding(Key::Up));
  CHECK(fresh.bindings(forward2)[1] == input::keyBinding(Key::W, Modifiers::Shift));
  CHECK(fresh.bindings(jump2).empty());
  CHECK(fresh.isChanged(jump2));
  CHECK_FALSE(fresh.isChanged(crouch2));

  // And the text it writes is the same text.
  auto again = fresh.dumpBindings();
  REQUIRE(again.has_value());
  CHECK(*again == *dumped);
}

TEST_CASE("input bindings file: the text is pinned") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  ActionId const jump = add(map, "move.jump", {input::keyBinding(Key::Space)});
  map.setBindings(forward, {input::keyBinding(Key::Up), input::keyBinding(Key::S, Modifiers::Control | Modifiers::Shift)});
  map.setBindings(jump, {input::mouseBinding(MouseButton::Button4)});
  auto dumped = map.dumpBindings();
  REQUIRE(dumped.has_value());
  CHECK(*dumped == R"({
  "$version": 1,
  "actions": {
    "move.forward": ["Up", "Control+Shift+S"],
    "move.jump": ["Mouse4"]
  }
}
)");
}

TEST_CASE("input bindings file: a document is the whole layer, what it leaves out goes back to the defaults") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  ActionId const jump = add(map, "move.jump", {input::keyBinding(Key::Space)});
  map.setBindings(jump, {input::keyBinding(Key::J)});
  input::BindingsReport const report = map.loadBindings(R"({"$version": 1, "actions": {"move.forward": ["Up"]}})");
  CHECK(report.ok());
  CHECK(report.applied == 1);
  REQUIRE(map.bindings(forward).size() == 1);
  CHECK(map.bindings(forward)[0] == input::keyBinding(Key::Up));
  REQUIRE(map.bindings(jump).size() == 1);
  CHECK(map.bindings(jump)[0] == input::keyBinding(Key::Space));
  CHECK_FALSE(map.isChanged(jump));

  // An empty document is every default.
  input::BindingsReport const empty = map.loadBindings("{}");
  CHECK(empty.ok());
  CHECK_FALSE(map.isChanged(forward));
}

TEST_CASE("input bindings file: comments and trailing commas are allowed, as in every file of the engine") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  input::BindingsReport const report = map.loadBindings(R"(// the player's keys
{
  "actions": {
    "move.forward": ["Control+Up", ], // arrow
  },
})");
  CHECK(report.ok());
  REQUIRE(map.bindings(forward).size() == 1);
  CHECK(map.bindings(forward)[0] == input::keyBinding(Key::Up, Modifiers::Control));
}

TEST_CASE("input bindings file: an action nobody registered is kept, written back and applied when it is registered") {
  Lines lines;
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  input::BindingsReport const report = map.loadBindings(
      R"({"actions": {"move.forward": ["Up"], "somemod:zoom": ["Control+Equal", "Mouse4"], "othermod:future": ["KeyFromANewerEngine"]}})",
      "bindings.json");
  CHECK(report.ok());
  CHECK(report.applied == 1);
  CHECK(report.kept == 2);
  CHECK(map.keptCount() == 2);
  CHECK(lines.has("2 saved action(s) are not registered"));

  auto dumped = map.dumpBindings();
  REQUIRE(dumped.has_value());
  CHECK(dumped->find("somemod:zoom") != std::string::npos);
  CHECK(dumped->find("Control+Equal") != std::string::npos);
  CHECK(dumped->find("KeyFromANewerEngine") != std::string::npos);
  CHECK(dumped->find("move.forward") != std::string::npos);

  // The mod arrives later.
  ActionId const zoom = add(map, "somemod:zoom", {input::keyBinding(Key::Equal)});
  CHECK(map.keptCount() == 1);
  REQUIRE(map.bindings(zoom).size() == 2);
  CHECK(map.bindings(zoom)[0] == input::keyBinding(Key::Equal, Modifiers::Control));
  CHECK(map.bindings(zoom)[1] == input::mouseBinding(MouseButton::Button4));
  CHECK(map.isChanged(zoom));
  CHECK(map.bindings(forward).size() == 1);
  auto after = map.dumpBindings();
  REQUIRE(after.has_value());
  CHECK(after->find("KeyFromANewerEngine") != std::string::npos);
}

TEST_CASE("input bindings file: saved bindings that cannot be read when the action arrives give the defaults and a line") {
  Lines lines;
  ActionMap map;
  map.loadBindings(R"({"actions": {"somemod:zoom": ["Banana"]}})");
  ActionId const zoom = add(map, "somemod:zoom", {input::keyBinding(Key::Equal)});
  REQUIRE(map.bindings(zoom).size() == 1);
  CHECK(map.bindings(zoom)[0] == input::keyBinding(Key::Equal));
  CHECK(lines.has("somemod:zoom"));
  CHECK(lines.has("Banana"));
  CHECK(map.keptCount() == 0);
}

TEST_CASE("input bindings file: loading again forgets what was kept") {
  ActionMap map;
  map.loadBindings(R"({"actions": {"somemod:zoom": ["Mouse4"]}})");
  CHECK(map.keptCount() == 1);
  map.loadBindings("{}");
  CHECK(map.keptCount() == 0);
}

TEST_CASE("input bindings file: text that is not JSON changes nothing and says where") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  map.setBindings(forward, {input::keyBinding(Key::J)});
  input::BindingsReport const report = map.loadBindings("{\n  \"actions\": {\n    \"move.forward\": [\"Up\"\n  }\n}", "bindings.json");
  CHECK_FALSE(report.ok());
  CHECK_FALSE(report.loaded);
  REQUIRE(report.problems.size() == 1);
  CHECK(report.problems[0].find("bindings.json:") == 0);
  CHECK(report.problems[0].find("error") != std::string::npos);
  REQUIRE(map.bindings(forward).size() == 1);
  CHECK(map.bindings(forward)[0] == input::keyBinding(Key::J));
}

TEST_CASE("input bindings file: a document of the wrong shape changes nothing") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  map.setBindings(forward, {input::keyBinding(Key::J)});
  for (char const *text : {R"({"actions": ["Up"]})", R"({"actions": {"move.forward": "Up"}})", R"({"actions": {"move.forward": [1]}})",
                           R"([])", R"({"$version": 99, "actions": {}})"}) {
    CAPTURE(text);
    input::BindingsReport const report = map.loadBindings(text, "bindings.json");
    CHECK_FALSE(report.ok());
    CHECK_FALSE(report.loaded);
    CHECK_FALSE(report.problems.empty());
    REQUIRE(map.bindings(forward).size() == 1);
    CHECK(map.bindings(forward)[0] == input::keyBinding(Key::J));
  }
}

TEST_CASE("input bindings file: one action with a binding that cannot be read has its defaults, and the others are applied") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  ActionId const jump = add(map, "move.jump", {input::keyBinding(Key::Space)});
  input::BindingsReport const report =
      map.loadBindings(R"({"actions": {"move.forward": ["Up", "Ctrl+W"], "move.jump": ["J"]}})", "bindings.json");
  CHECK_FALSE(report.ok());
  CHECK(report.loaded);
  CHECK(report.applied == 1);
  REQUIRE(report.problems.size() == 1);
  CHECK(report.problems[0].find("bindings.json: error: action \"move.forward\"") == 0);
  CHECK(report.problems[0].find("Ctrl") != std::string::npos);
  CHECK(report.problems[0].find("its defaults are used") != std::string::npos);
  REQUIRE(map.bindings(forward).size() == 1);
  CHECK(map.bindings(forward)[0] == input::keyBinding(Key::W));
  REQUIRE(map.bindings(jump).size() == 1);
  CHECK(map.bindings(jump)[0] == input::keyBinding(Key::J));
}

TEST_CASE("input bindings file: a key that is not known to this version is a warning and the file still loads") {
  ActionMap map;
  ActionId const forward = add(map, "move.forward", {input::keyBinding(Key::W)});
  input::BindingsReport const report = map.loadBindings(R"({"actions": {"move.forward": ["Up"]}, "future": 1})", "bindings.json");
  CHECK(report.loaded);
  CHECK(report.applied == 1);
  REQUIRE(report.problems.size() == 1);
  CHECK(report.problems[0].find("warning") != std::string::npos);
  CHECK_FALSE(report.ok());
  REQUIRE(map.bindings(forward).size() == 1);
  CHECK(map.bindings(forward)[0] == input::keyBinding(Key::Up));
}

TEST_CASE("input bindings file: a long list of problems is cut and the rest counted") {
  ActionMap map;
  add(map, "move.forward", {input::keyBinding(Key::W)});
  std::string text = R"({"actions": {})";
  for (int i = 0; i < 30; ++i) {
    text += std::format(R"(, "unknown{}": 1)", i);
  }
  text += "}";
  input::BindingsReport const report = map.loadBindings(text, "bindings.json");
  CHECK(report.loaded);
  // The serialization layer keeps 20 and counts the rest; the report says how many it did not list.
  CHECK(report.problems.size() == 21);
  CHECK(report.problems.back() == "bindings.json: and 10 more problems");
}

TEST_CASE("input bindings file: a binding that two actions share is said on the log") {
  Lines lines;
  ActionMap map;
  add(map, "a.one", {input::keyBinding(Key::E)});
  add(map, "a.two", {input::keyBinding(Key::Q)});
  map.loadBindings(R"({"actions": {"a.two": ["E"]}})");
  CHECK(lines.has("E is bound to more than one action: a.one, a.two"));
}

TEST_CASE("input bindings file: the names of the actions are in the document in order, so the text does not depend on registration order") {
  ActionMap one;
  ActionMap two;
  ActionId const a1 = add(one, "z.last", {input::keyBinding(Key::Z)});
  ActionId const b1 = add(one, "a.first", {input::keyBinding(Key::A)});
  ActionId const b2 = add(two, "a.first", {input::keyBinding(Key::A)});
  ActionId const a2 = add(two, "z.last", {input::keyBinding(Key::Z)});
  one.setBindings(a1, {input::keyBinding(Key::X)});
  one.setBindings(b1, {input::keyBinding(Key::S)});
  two.setBindings(a2, {input::keyBinding(Key::X)});
  two.setBindings(b2, {input::keyBinding(Key::S)});
  auto const first = one.dumpBindings();
  auto const second = two.dumpBindings();
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(*first == *second);
  CHECK(first->find("a.first") < first->find("z.last"));
}

TEST_CASE("input actions: asking again for the second action's name gives the second action's id") {
  ActionMap map;
  ActionId const first = add(map, "a.first", {input::keyBinding(Key::A)});
  ActionId const second = add(map, "a.second", {input::keyBinding(Key::B)});
  ActionId const third = add(map, "a.third", {input::keyBinding(Key::C)});
  REQUIRE(first.index != second.index);
  auto again = map.registerAction("a.second", ActionDesc{{input::keyBinding(Key::B)}, {}});
  REQUIRE(again.has_value());
  CHECK(again->index == second.index);
  auto thirdAgain = map.registerAction("a.third", ActionDesc{{input::keyBinding(Key::C)}, {}});
  REQUIRE(thirdAgain.has_value());
  CHECK(thirdAgain->index == third.index);
  CHECK(map.size() == 3);
  CHECK(map.find("a.second")->index == second.index);
}

TEST_CASE("input actions: a default with a mouse button that does not exist is refused like a key that does not exist") {
  ActionMap map;
  auto mouse = map.registerAction("a.mouse", ActionDesc{{Binding{Binding::Kind::Mouse, 200, Modifiers::None}}, {}});
  CHECK_FALSE(mouse.has_value());
  auto key = map.registerAction("a.key", ActionDesc{{input::keyBinding(Key::A), Binding{Binding::Kind::Key, 0, Modifiers::None}}, {}});
  CHECK_FALSE(key.has_value());
  CHECK(map.size() == 0);
}

TEST_CASE("input actions: resetting everything puts every action's defaults back and keeps what was kept") {
  ActionMap map;
  ActionId const one = add(map, "a.one", {input::keyBinding(Key::A)});
  ActionId const two = add(map, "a.two", {input::keyBinding(Key::B)});
  map.setBindings(one, {input::keyBinding(Key::X)});
  map.setBindings(two, {});
  REQUIRE(map.isChanged(one));
  REQUIRE(map.isChanged(two));
  map.resetAll();
  CHECK_FALSE(map.isChanged(one));
  CHECK_FALSE(map.isChanged(two));
  REQUIRE(map.bindings(one).size() == 1);
  CHECK(map.bindings(one)[0] == input::keyBinding(Key::A));
  REQUIRE(map.bindings(two).size() == 1);
  CHECK(map.bindings(two)[0] == input::keyBinding(Key::B));
}

TEST_CASE("input bindings file: the one problem that is over the list's limit is counted, and one kept action is said on the log") {
  Lines lines;
  ActionMap map;
  add(map, "move.forward", {input::keyBinding(Key::W)});
  std::string text = R"({"actions": {})";
  for (int i = 0; i < 21; ++i) {
    text += std::format(R"(, "unknown{}": 1)", i);
  }
  text += "}";
  input::BindingsReport const report = map.loadBindings(text, "bindings.json");
  CHECK(report.loaded);
  REQUIRE(report.problems.size() == 21);
  CHECK(report.problems.back() == "bindings.json: and 1 more problems");

  // Exactly 20 are all listed and nothing is said to be missing.
  std::string exact = R"({"actions": {})";
  for (int i = 0; i < 20; ++i) {
    exact += std::format(R"(, "unknown{}": 1)", i);
  }
  exact += "}";
  input::BindingsReport const listed = map.loadBindings(exact, "bindings.json");
  CHECK(listed.problems.size() == 20);

  ActionMap other;
  add(other, "move.forward", {input::keyBinding(Key::W)});
  input::BindingsReport const kept = other.loadBindings(R"({"actions": {"somemod:zoom": ["Equal"]}})", "bindings.json");
  CHECK(kept.kept == 1);
  CHECK(lines.has("1 saved action(s) are not registered"));
}

TEST_CASE("input actions: the keyboard held by the UI silences key actions and not mouse ones, and the other way round, each on its own") {
  ActionMap map;
  ActionId const key = add(map, "a.key", {input::keyBinding(Key::E)});
  ActionId const mouse = add(map, "a.mouse", {input::mouseBinding(MouseButton::Right)});
  InputState state;
  state.beginFrame();
  press(state, Key::E);
  state.apply(MouseButtonEvent{MouseButton::Right, ButtonAction::Press, Modifiers::None});

  state.setUiCapture(false, false);
  CHECK(map.down(state, key));
  CHECK(map.down(state, mouse));
  state.setUiCapture(true, false);
  CHECK_FALSE(map.down(state, key));
  CHECK(map.down(state, mouse));
  state.setUiCapture(false, true);
  CHECK(map.down(state, key));
  CHECK_FALSE(map.down(state, mouse));
}

TEST_CASE("input bindings file: what an action was rebound to is in the file, binding by binding") {
  ActionMap map;
  ActionId const action = add(map, "a.one", {input::keyBinding(Key::A)});
  map.setBindings(action, {input::keyBinding(Key::F2), input::mouseBinding(MouseButton::Middle, Modifiers::Alt)});
  auto dumped = map.dumpBindings();
  REQUIRE(dumped.has_value());
  CHECK(dumped->find(R"("a.one": ["F2", "Alt+MouseMiddle"])") != std::string::npos);
}
