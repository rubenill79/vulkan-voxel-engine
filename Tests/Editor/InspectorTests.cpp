// The inspector drawn on a headless ImGui context that is fed the mouse and the keyboard (Docs/adr/013-inspector-and-undo.md, sections C and D):
// a drag is one entry of the history, a text box commits when it is left, a widget changes the document only through `Document::set`, a long
// sequence is shown a page at a time, and a read-only or hidden field cannot be reached. Where an item is on the screen comes from the
// inspector's own report of it (`InspectorOptions::onItem`), so no test depends on the font or the layout.

#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "EditorHarness.hpp"
#include "Serialization/Access.hpp"

using namespace editortest;
using serialization::Value;

namespace {

serialization::Path parsed(std::string_view text) {
  auto result = serialization::parsePath(text);
  REQUIRE(result.has_value());
  return std::move(*result);
}

Panel withItems(std::size_t count) {
  Panel panel;
  for (std::size_t i = 0; i < count; ++i) {
    panel.items.push_back(Item{std::format("item{}", i), static_cast<std::int32_t>(i)});
  }
  return panel;
}

std::vector<std::string> names(Panel const &panel) {
  std::vector<std::string> result;
  for (Item const &item : panel.items) {
    result.push_back(item.name);
  }
  return result;
}

} // namespace

TEST_CASE("inspector: a drag of a number is one entry of the history, whatever the number of frames it took") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  Rect const scale = screen.item("$.scale");
  std::uint64_t const revisionBefore = document->revision();

  screen.hover(scale.center());
  screen.press();
  screen.frames(2);
  for (int step = 1; step <= 12; ++step) {
    screen.moveTo(ImVec2(scale.center().x + 4.0f * static_cast<float>(step), scale.center().y));
    screen.frame();
  }
  // Still holding the button: the program sees the value move, and the history holds nothing yet (the gesture is open).
  CHECK(document->get<Panel>().scale > 1.5f);
  CHECK(document->inGesture());
  CHECK(document->dirty());
  CHECK(document->history().undoCount() == 0);
  CHECK(document->revision() > revisionBefore);

  screen.release();
  screen.frames(2);
  CHECK_FALSE(document->inGesture());
  REQUIRE(document->history().undoCount() == 1);
  CHECK(document->undoLabel() == "scale");
  float const after = document->get<Panel>().scale;
  CHECK(after > 2.0f);
  CHECK(after < 3.6f);

  // The one entry takes the whole drag back, and redo puts it again.
  CHECK(document->undo());
  CHECK(document->get<Panel>().scale == 1.0f);
  CHECK_FALSE(document->dirty());
  CHECK(document->redo());
  CHECK(document->get<Panel>().scale == after);
}

TEST_CASE("inspector: a number is held to its range, and an integer to its range and its width") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.drag(screen.item("$.scale").center(), ImVec2(8, 0), 40);
  CHECK(document->get<Panel>().scale == 10.0f);
  CHECK(document->history().undoCount() == 1);

  screen.drag(screen.item("$.count").center(), ImVec2(-8, 0), 30);
  CHECK(document->get<Panel>().count == 0);
  screen.drag(screen.item("$.count").center(), ImVec2(8, 0), 40);
  CHECK(document->get<Panel>().count == 100);
  CHECK(document->history().undoCount() == 3);
}

TEST_CASE("inspector: a click on a drag that does not move leaves nothing in the history") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.click(screen.item("$.scale").center());
  screen.click(ImVec2(590, 550)); // away, in case the click made it a text box
  CHECK(document->get<Panel>().scale == 1.0f);
  CHECK(document->history().undoCount() == 0);
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->inGesture());
}

TEST_CASE("inspector: a vector is dragged a component at a time and set as a whole") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.drag(screen.item("$.offset").center(), ImVec2(4, 0), 10);
  glm::vec3 const offset = document->get<Panel>().offset;
  CHECK(offset.x == 0.0f);
  CHECK(offset.y > 0.2f);
  CHECK(offset.z == 0.0f);
  CHECK(document->history().undoCount() == 1);
  CHECK(document->undoLabel() == "offset");
}

TEST_CASE("inspector: a text box holds what is typed until it is left, and then commits it as one entry") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  Rect const title = screen.item("$.title");
  screen.click(title.left(150));
  screen.type("123");
  screen.frames(2);
  CHECK(document->get<Panel>().title == "panel"); // not yet
  CHECK(screen.inspector().textsKept() == 1);
  CHECK(document->history().undoCount() == 0);

  screen.tap(ImGuiKey_Enter);
  CHECK(document->get<Panel>().title == "panel123");
  CHECK(screen.inspector().textsKept() == 0);
  REQUIRE(document->history().undoCount() == 1);
  CHECK(document->undoLabel() == "title");
  CHECK(document->undo());
  CHECK(document->get<Panel>().title == "panel");
}

TEST_CASE("inspector: Escape in a text box gives the text back and records nothing") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.click(screen.item("$.title").left(150));
  screen.type("xyz");
  screen.frames(2);
  screen.tap(ImGuiKey_Escape);
  CHECK(document->get<Panel>().title == "panel");
  CHECK(document->history().undoCount() == 0);
  CHECK(screen.inspector().textsKept() == 0);
}

TEST_CASE("inspector: a checkbox is an entry of its own, and so is a choice from a combo") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  Rect const visible = screen.item("$.visible");
  screen.click(ImVec2(visible.min.x + 6.0f, visible.center().y));
  CHECK_FALSE(document->get<Panel>().visible);
  CHECK(document->history().undoCount() == 1);

  screen.click(screen.item("$.shape").center());
  screen.frames(2);
  screen.click(screen.item("$.shape#Sphere").center());
  CHECK(document->get<Panel>().shape == Shape::Sphere);
  CHECK(document->history().undoCount() == 2);
  CHECK(document->undoLabel() == "shape");
  CHECK(document->undo());
  CHECK(document->get<Panel>().shape == Shape::Cube);
  CHECK(document->undo());
  CHECK(document->get<Panel>().visible);
}

TEST_CASE("inspector: an optional is made with its type's defaults and taken away again, each an entry") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK_FALSE(screen.has("$.extra.name"));
  Rect const has = screen.item("$.extra#has");
  screen.click(ImVec2(has.min.x + 6.0f, has.center().y));
  REQUIRE(document->get<Panel>().extra.has_value());
  CHECK(document->get<Panel>().extra->name == "thing");
  CHECK(document->get<Panel>().extra->count == 1);
  screen.frames(2);
  CHECK(screen.has("$.extra.name")); // what it holds is shown under it

  Rect const again = screen.item("$.extra#has");
  screen.click(ImVec2(again.min.x + 6.0f, again.center().y));
  CHECK_FALSE(document->get<Panel>().extra.has_value());
  CHECK(document->history().undoCount() == 2);
  CHECK(document->undo());
  CHECK(document->get<Panel>().extra.has_value());
  CHECK(document->undo());
  CHECK_FALSE(document->get<Panel>().extra.has_value());
}

TEST_CASE("inspector: elements are added, moved and removed one entry at a time, and undo takes each back") {
  Panel start;
  start.items = {Item{"a", 1}, Item{"b", 2}, Item{"c", 3}};
  auto document = makePanel(start);
  InspectorScreen screen(*document);
  screen.frames(3);

  screen.click(screen.item("$.items[1]#up").center());
  CHECK(names(document->get<Panel>()) == std::vector<std::string>{"b", "a", "c"});
  screen.frames(2);
  screen.click(screen.item("$.items[1]#down").center());
  CHECK(names(document->get<Panel>()) == std::vector<std::string>{"b", "c", "a"});
  screen.frames(2);
  screen.click(screen.item("$.items[0]#remove").center());
  CHECK(names(document->get<Panel>()) == std::vector<std::string>{"c", "a"});
  screen.frames(2);
  screen.click(screen.item("$.items#add").center());
  REQUIRE(document->get<Panel>().items.size() == 3);
  CHECK(document->get<Panel>().items[2].name == "thing"); // a new element is the struct's own default
  CHECK(document->get<Panel>().items[2].count == 1);
  CHECK(document->history().undoCount() == 4);

  CHECK(document->undo());
  CHECK(names(document->get<Panel>()) == std::vector<std::string>{"c", "a"});
  CHECK(document->undo());
  CHECK(document->undo());
  CHECK(document->undo());
  CHECK(names(document->get<Panel>()) == std::vector<std::string>{"a", "b", "c"});
  CHECK_FALSE(document->dirty());
}

TEST_CASE("inspector: the first element has no way up and the last no way down") {
  Panel start;
  start.items = {Item{"a", 1}, Item{"b", 2}};
  auto document = makePanel(start);
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK_FALSE(screen.has("$.items[0]#up"));
  CHECK(screen.has("$.items[0]#down"));
  CHECK(screen.has("$.items[1]#up"));
  CHECK_FALSE(screen.has("$.items[1]#down"));
  CHECK(screen.has("$.items[0]#remove"));
}

TEST_CASE("inspector: a map takes a new entry by its key and loses one by its remove button") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);

  // An empty key adds nothing.
  screen.click(screen.item("$.tags#add").center());
  CHECK(document->get<Panel>().tags.empty());
  CHECK(document->history().undoCount() == 0);

  screen.click(screen.item("$.tags#key").center());
  screen.type("alpha");
  screen.frames(2);
  screen.click(screen.item("$.tags#add").center());
  REQUIRE(document->get<Panel>().tags.size() == 1);
  CHECK(document->get<Panel>().tags.at("alpha") == 0);
  CHECK(document->history().undoCount() == 1);
  screen.frames(2);
  REQUIRE(screen.has("$.tags.alpha"));

  // The same key again is refused by the button being off.
  screen.click(screen.item("$.tags#key").center());
  screen.type("alpha");
  screen.frames(2);
  screen.click(screen.item("$.tags#add").center());
  CHECK(document->get<Panel>().tags.size() == 1);
  CHECK(document->history().undoCount() == 1);

  screen.click(screen.item("$.tags.alpha#remove").center());
  CHECK(document->get<Panel>().tags.empty());
  CHECK(document->history().undoCount() == 2);
  CHECK(document->undo());
  CHECK(document->get<Panel>().tags.size() == 1);
}

TEST_CASE("inspector: a sequence is shown a page at a time, and a page is clamped when the sequence shrinks") {
  auto document = makePanel(withItems(250));
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK(screen.has("$.items[0]"));
  CHECK(screen.has("$.items[99]"));
  CHECK_FALSE(screen.has("$.items[100]"));
  CHECK(screen.inspector().pagesKept() == 0);

  screen.click(screen.item("$.items#next").center());
  screen.frames(2);
  CHECK_FALSE(screen.has("$.items[99]"));
  CHECK(screen.has("$.items[100]"));
  CHECK(screen.has("$.items[199]"));
  CHECK_FALSE(screen.has("$.items[200]"));
  CHECK(screen.inspector().pagesKept() == 1);

  screen.click(screen.item("$.items#next").center());
  screen.frames(2);
  CHECK(screen.has("$.items[249]"));
  CHECK_FALSE(screen.has("$.items[250]"));
  CHECK_FALSE(screen.has("$.items[199]"));

  // The sequence is cut to 120 while the third page is shown: the page that is left is the second.
  serialization::Value::Array elements;
  for (int i = 0; i < 120; ++i) {
    elements.push_back(*serialization::toValue(Item{}));
  }
  CHECK(document->set(parsed("$.items"), Value::array(std::move(elements))).applied);
  screen.frames(2);
  CHECK(screen.has("$.items[100]"));
  CHECK(screen.has("$.items[119]"));
  CHECK_FALSE(screen.has("$.items[99]"));

  screen.click(screen.item("$.items#prev").center());
  screen.frames(2);
  CHECK(screen.has("$.items[0]"));
  CHECK(screen.inspector().pagesKept() == 0);
}

TEST_CASE("inspector: adding to a full page shows the page the new element is on") {
  auto document = makePanel(withItems(100));
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK(screen.has("$.items[99]"));
  CHECK_FALSE(screen.has("$.items#next")); // one page: no pager
  screen.click(screen.item("$.items#add").center());
  CHECK(document->get<Panel>().items.size() == 101);
  screen.frames(3);
  CHECK(screen.has("$.items[100]"));
  CHECK_FALSE(screen.has("$.items[0]"));
}

TEST_CASE("inspector: a closed node draws nothing of what is inside it") {
  std::size_t base = 0;
  {
    auto without = makePanel();
    InspectorScreen first(*without);
    first.frames(3);
    base = first.last().rows;
  }
  auto with = makePanel(withItems(3));
  InspectorScreen second(*with);
  second.frames(3);
  // Three elements are three rows (their nodes are closed): the two fields of each are not drawn.
  CHECK(second.last().rows == base + 3);
  CHECK_FALSE(second.has("$.items[0].name"));
}

TEST_CASE("inspector: a read-only field cannot be edited and a hidden one is not there") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK_FALSE(screen.has("$.secret"));
  REQUIRE(screen.has("$.locked"));
  screen.click(screen.item("$.locked").left(150));
  screen.type("zzz");
  screen.tap(ImGuiKey_Enter);
  CHECK(document->get<Panel>().locked == "fixed");
  CHECK(document->history().undoCount() == 0);
  CHECK(screen.inspector().textsKept() == 0);
}

TEST_CASE("inspector: a tooltip asks the localizer for the field's key, once the pointer rests on it") {
  RecordingLocalizer localizer;
  editor::InspectorOptions options;
  options.localizer = &localizer;
  auto document = makePanel();
  InspectorScreen screen(*document, options);
  screen.frames(3);
  CHECK(localizer.asked.empty());
  screen.moveTo(screen.item("$.scale").center());
  screen.frames(60);
  REQUIRE_FALSE(localizer.asked.empty());
  CHECK(localizer.asked.front() == "panel.scale");
}

TEST_CASE("inspector: an asset is a text box of its path, an empty path is null, and the database is asked whether it knows the path") {
  std::vector<std::string> asked;
  editor::InspectorOptions options;
  options.assetKnown = [&](std::string_view path) {
    asked.emplace_back(path);
    return path == "models/cube.gltf";
  };
  Panel start;
  start.model.path = "models/cube.gltf";
  auto document = makePanel(start);
  InspectorScreen screen(*document, options);
  screen.frames(3);
  REQUIRE_FALSE(asked.empty());
  CHECK(asked.front() == "models/cube.gltf");

  screen.click(screen.item("$.model").left(150));
  for (int i = 0; i < 16; ++i) {
    screen.tap(ImGuiKey_Backspace);
  }
  screen.type("models/ball.gltf");
  screen.tap(ImGuiKey_Enter);
  CHECK(document->get<Panel>().model.path == "models/ball.gltf");
  CHECK(asked.back() == "models/ball.gltf");
  CHECK(document->history().undoCount() == 1);

  // Emptied, it is no asset at all.
  screen.click(screen.item("$.model").left(150));
  for (int i = 0; i < 16; ++i) {
    screen.tap(ImGuiKey_Backspace);
  }
  screen.tap(ImGuiKey_Enter);
  CHECK(document->get<Panel>().model.path.empty());
  CHECK(document->history().undoCount() == 2);
}

TEST_CASE("inspector: a gesture that no item holds any more is ended when the inspector settles") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  document->beginGesture("scale");
  CHECK(document->set(parsed("$.scale"), Value::real(2.0)).applied);
  CHECK(document->inGesture());
  screen.frames(2); // nothing is active in the window
  CHECK_FALSE(document->inGesture());
  CHECK(document->history().undoCount() == 1);
  CHECK(document->get<Panel>().scale == 2.0f);
}

TEST_CASE("inspector: what the document refuses is left as it was and the draw goes on") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  // A path that is not there, set as a widget could if the document changed under it: refused, nothing changes.
  auto outcome = document->set(parsed("$.items[3]"), Value::integer(1));
  CHECK_FALSE(outcome.applied);
  screen.frames(2);
  CHECK(screen.last().rows > 0);
  CHECK_FALSE(document->dirty());
}

TEST_CASE("inspector: after the document is replaced the inspector forgets its pages and half-typed text") {
  auto document = makePanel(withItems(250));
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.click(screen.item("$.items#next").center());
  screen.frames(2);
  CHECK(screen.inspector().pagesKept() == 1);
  screen.inspector().reset();
  CHECK(screen.inspector().pagesKept() == 0);
  CHECK(screen.inspector().textsKept() == 0);
  screen.frames(2);
  CHECK(screen.has("$.items[0]"));
}

// ---- What the mutation pass of the drawn half found that nothing had looked at (ADR 013, "Result") ----------------------------------------------

namespace {

/** Numbers with the notes that decide how far and how fast a drag goes. */
struct Ranges {
  std::int32_t inside = 5;   // [0.5, 10.5]: an integer's range is the integers inside it
  std::int32_t pinned = 5;   // [5, 5]: one value
  std::int32_t wide = 0;     // [0, 1000]: a drag goes by the span
  float loose = 100.0f;      // no range: a drag goes by the size of the number
  std::int8_t small = 0;     // no range: the type's own width
};
ENGINE_TYPE(Ranges, "editortest.Ranges", 1, ENGINE_FIELD(inside).range(0.5, 10.5), ENGINE_FIELD(pinned).range(5, 5), ENGINE_FIELD(wide).range(0, 1000), ENGINE_FIELD(loose),
            ENGINE_FIELD(small))

/** A sequence and a map that no one may change. */
struct Frozen {
  std::vector<Item> items{Item{"a", 1}, Item{"b", 2}};
  std::map<std::string, std::int32_t> tags{{"x", 1}};
};
ENGINE_TYPE(Frozen, "editortest.Frozen", 1, ENGINE_FIELD(items).readOnly(), ENGINE_FIELD(tags).readOnly())

} // namespace

TEST_CASE("inspector: an integer's range is the integers inside it, a range of one value holds, and a drag goes by the span or by the size of the number") {
  auto document = edit::Document::make<Ranges>("ranges", Ranges{}, "ranges.json", 1);
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.drag(screen.item("$.inside").center(), ImVec2(-8, 0), 30);
  CHECK(document->get<Ranges>().inside == 1); // ceil(0.5)
  screen.drag(screen.item("$.inside").center(), ImVec2(8, 0), 30);
  CHECK(document->get<Ranges>().inside == 10); // floor(10.5)

  std::size_t const before = document->history().undoCount();
  screen.drag(screen.item("$.pinned").center(), ImVec2(8, 0), 30);
  screen.drag(screen.item("$.pinned").center(), ImVec2(-8, 0), 30);
  CHECK(document->get<Ranges>().pinned == 5);
  CHECK(document->history().undoCount() == before);

  // Ten pixels, at 5 a pixel for a span of 1000 (the first pixels of a drag are the threshold's).
  screen.drag(screen.item("$.wide").center(), ImVec2(1, 0), 10);
  CHECK(document->get<Ranges>().wide >= 35);
  CHECK(document->get<Ranges>().wide <= 50);

  // And at half a unit a pixel for a number of 100.
  screen.drag(screen.item("$.loose").center(), ImVec2(1, 0), 10);
  CHECK(document->get<Ranges>().loose > 102.0f);
  CHECK(document->get<Ranges>().loose < 105.5f);

  screen.drag(screen.item("$.small").center(), ImVec2(8, 0), 100);
  CHECK(document->get<Ranges>().small == 127);
}

TEST_CASE("inspector: a document that is one number is drawn as a leaf, and its edits are of 'the document'") {
  auto document = edit::Document::make<std::int32_t>("number", 5, "number.json", 1);
  InspectorScreen screen(*document);
  screen.frames(3);
  REQUIRE(screen.has("$"));
  screen.drag(screen.item("$").center(), ImVec2(4, 0), 10);
  CHECK(document->get<std::int32_t>() > 5);
  CHECK(document->history().undoCount() == 1);
  CHECK(document->undoLabel() == "document");
}

TEST_CASE("inspector: a document that is an optional is drawn and switched with nothing left open") {
  auto document = edit::Document::make<std::optional<Item>>("maybe", std::optional<Item>{}, "maybe.json", 1);
  InspectorScreen screen(*document);
  screen.frames(3);
  REQUIRE(screen.has("$#has"));
  CHECK_FALSE(screen.has("$.name"));
  Rect const has = screen.item("$#has");
  screen.click(ImVec2(has.min.x + 6.0f, has.center().y));
  REQUIRE(document->get<std::optional<Item>>().has_value());
  screen.frames(3);
  CHECK(screen.has("$.name"));
  Rect const again = screen.item("$#has");
  screen.click(ImVec2(again.min.x + 6.0f, again.center().y));
  CHECK_FALSE(document->get<std::optional<Item>>().has_value());
  screen.frames(3);
  CHECK_FALSE(screen.has("$.name"));
}

TEST_CASE("inspector: a read-only sequence and a read-only map show their entries and offer no way to change them") {
  auto document = edit::Document::make<Frozen>("frozen", Frozen{}, "frozen.json", 1);
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK(screen.has("$.items[0]"));
  CHECK(screen.has("$.items[1]"));
  CHECK(screen.has("$.tags.x"));
  CHECK_FALSE(screen.has("$.items#add"));
  CHECK_FALSE(screen.has("$.items[0]#remove"));
  CHECK_FALSE(screen.has("$.items[0]#down"));
  CHECK_FALSE(screen.has("$.items[1]#up"));
  CHECK_FALSE(screen.has("$.tags#key"));
  CHECK_FALSE(screen.has("$.tags#add"));
  CHECK_FALSE(screen.has("$.tags.x#remove"));
}

TEST_CASE("inspector: a sequence that fills its pages exactly has no page past the last, and Previous on the first page stays on it") {
  auto document = makePanel(withItems(200));
  InspectorScreen screen(*document);
  screen.frames(3);
  CHECK(screen.has("$.items[0]"));
  CHECK_FALSE(screen.has("$.items[100]"));
  screen.click(screen.item("$.items#prev").center()); // off on the first page
  screen.frames(2);
  CHECK(screen.has("$.items[0]"));
  CHECK(screen.inspector().pagesKept() == 0);

  screen.click(screen.item("$.items#next").center());
  screen.frames(2);
  CHECK(screen.has("$.items[100]"));
  CHECK(screen.has("$.items[199]"));
  screen.click(screen.item("$.items#next").center()); // off on the last
  screen.frames(2);
  CHECK(screen.has("$.items[199]"));
  CHECK_FALSE(screen.has("$.items[0]"));
}

TEST_CASE("inspector: adding to a sequence one short of a page stays on that page") {
  auto document = makePanel(withItems(99));
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.click(screen.item("$.items#add").center());
  CHECK(document->get<Panel>().items.size() == 100);
  screen.frames(3);
  CHECK(screen.has("$.items[99]"));
  CHECK(screen.has("$.items[0]"));
  CHECK(screen.inspector().pagesKept() == 0);
}

TEST_CASE("inspector: removing an element in the middle takes that one, and each change is named for what it did") {
  Panel start;
  start.items = {Item{"a", 1}, Item{"b", 2}, Item{"c", 3}};
  auto document = makePanel(start);
  InspectorScreen screen(*document);
  screen.frames(3);

  screen.click(screen.item("$.items[1]#remove").center());
  CHECK(names(document->get<Panel>()) == std::vector<std::string>{"a", "c"});
  CHECK(document->undoLabel() == "remove items[1]");
  screen.frames(2);
  screen.click(screen.item("$.items#add").center());
  CHECK(document->undoLabel() == "add to items");
  screen.frames(2);
  screen.click(screen.item("$.items[1]#down").center());
  CHECK(document->undoLabel() == "move items[1]");
  screen.frames(2);
  screen.click(screen.item("$.items[1]#up").center());
  CHECK(document->undoLabel() == "move items[1]");

  screen.frames(2);
  screen.click(screen.item("$.tags#key").center());
  screen.type("alpha");
  screen.frames(2);
  screen.click(screen.item("$.tags#add").center());
  CHECK(document->undoLabel() == "add tags.alpha");
  screen.frames(2);
  screen.click(screen.item("$.tags.alpha#remove").center());
  CHECK(document->undoLabel() == "remove tags.alpha");
}

TEST_CASE("inspector: a frame says how many edits it made") {
  Panel start;
  start.items = {Item{"a", 1}};
  auto document = makePanel(start);
  InspectorScreen screen(*document);
  screen.frames(3);
  std::size_t edits = 0;
  auto run = [&](int count) {
    for (int i = 0; i < count; ++i) {
      screen.frame();
      edits += screen.last().edits;
    }
  };
  screen.hover(screen.item("$.items[0]#remove").center());
  screen.press();
  run(2);
  screen.release();
  run(2);
  CHECK(edits == 1);
  CHECK(document->get<Panel>().items.empty());
}

TEST_CASE("inspector: reset forgets the text that was typed and not committed, and the key typed for a new map entry") {
  auto document = makePanel();
  InspectorScreen screen(*document);
  screen.frames(3);
  screen.click(screen.item("$.title").left(150));
  screen.type("zz");
  screen.frames(2);
  REQUIRE(screen.inspector().textsKept() == 1);
  screen.inspector().reset();
  CHECK(screen.inspector().textsKept() == 0);
  screen.click(ImVec2(590, 550));
  screen.frames(2);

  screen.click(screen.item("$.tags#key").center());
  screen.type("k");
  screen.frames(2);
  screen.click(ImVec2(590, 550)); // away from the box: the key stays in the inspector
  screen.frames(2);
  screen.inspector().reset();
  screen.frames(2);
  screen.click(screen.item("$.tags#add").center()); // the box is empty again: nothing to add
  CHECK(document->get<Panel>().tags.empty());
}

TEST_CASE("inspector: an asset path the database does not know is marked, and an empty path is not asked about") {
  std::vector<std::string> asked;
  editor::InspectorOptions options;
  options.assetKnown = [&](std::string_view path) {
    asked.emplace_back(path);
    return path == "known.gltf";
  };
  {
    Panel start;
    start.model.path = "missing.gltf";
    auto document = makePanel(start);
    InspectorScreen screen(*document, options);
    screen.frames(3);
    CHECK(screen.has("$.model#unknown"));
  }
  {
    Panel start;
    start.model.path = "known.gltf";
    auto document = makePanel(start);
    InspectorScreen screen(*document, options);
    screen.frames(3);
    CHECK_FALSE(screen.has("$.model#unknown"));
  }
  asked.clear();
  {
    auto document = makePanel(); // no model at all
    InspectorScreen screen(*document, options);
    screen.frames(3);
    CHECK_FALSE(screen.has("$.model#unknown"));
    CHECK(asked.empty());
  }
}

TEST_CASE("inspector: a colour is dragged a component at a time, set as a whole and kept as one entry") {
  Panel start;
  start.tint = glm::vec3(0.5f, 0.5f, 0.5f);
  auto document = makePanel(start);
  InspectorScreen screen(*document);
  screen.frames(3);
  // The first component's box starts at the left edge of the item.
  screen.drag(screen.item("$.tint").left(10), ImVec2(-2, 0), 15);
  glm::vec3 const tint = document->get<Panel>().tint;
  CHECK(tint.x < 0.49f);
  CHECK(tint.x > 0.3f);
  CHECK(tint.y == 0.5f); // the others are the ones they were, not rounded to a byte
  CHECK(tint.z == 0.5f);
  CHECK(document->history().undoCount() == 1);
  CHECK(document->undoLabel() == "tint");
  CHECK(document->undo());
  CHECK(document->get<Panel>().tint == glm::vec3(0.5f, 0.5f, 0.5f));
}
