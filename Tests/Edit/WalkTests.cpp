// What an inspector shows (`Edit/Walk.hpp`, Docs/adr/013-inspector-and-undo.md, section D): one walker over every kind of descriptor, the rows it gives,
// the notes of each field, the window of a long sequence, and the paths that a row hands to an edit.

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Assets/AssetRef.hpp"
#include "ECS/EntityType.hpp"
#include "Edit/Walk.hpp"
#include "Serialization/Access.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace edit;
using namespace fixtures;

namespace {

struct Texture; // a label for AssetRef, never defined

struct Handles {
  ecs::Entity target;
  assets::AssetRef<Texture> texture;
  std::vector<std::uint8_t> bytes;
  std::vector<std::string> names;
};
ENGINE_TYPE(Handles, "edit.test.Handles", 1, ENGINE_FIELD(target), ENGINE_FIELD(texture), ENGINE_FIELD(bytes), ENGINE_FIELD(names))

struct Locked {
  std::int32_t plain = 1;
  Light inner;
  std::int32_t fixed = 2;
};
ENGINE_TYPE(Locked, "edit.test.Locked", 1, ENGINE_FIELD(plain), ENGINE_FIELD(inner).readOnly(), ENGINE_FIELD(fixed).readOnly().range(0, 9).unit("s"))

struct Wide {
  std::int8_t a = -5;
  std::int16_t b = -300;
  std::int64_t c = -5000000000;
  std::uint16_t d = 65000;
  std::uint64_t e = 18000000000000000000ull;
  float f = 0.1f;
  double g = 0.1;
  Signed s = Signed::Low;
  Huge h = Huge::Big;
};
ENGINE_TYPE(Wide, "edit.test.Wide", 1, ENGINE_FIELD(a), ENGINE_FIELD(b), ENGINE_FIELD(c), ENGINE_FIELD(d), ENGINE_FIELD(e), ENGINE_FIELD(f), ENGINE_FIELD(g),
            ENGINE_FIELD(s), ENGINE_FIELD(h))

/** Writes down what a walk gives: label, widget and path of every row, and which groups began and ended. */
class Recorder final : public Visitor {
public:
  std::vector<std::string> events;
  bool openGroups = true;
  std::pair<std::size_t, std::size_t> windowOverride{0, 0};
  bool useWindow = false;

  void leaf(Row const &row) override { events.push_back("leaf " + describe(row)); }
  bool beginGroup(Row const &row) override {
    events.push_back("begin " + describe(row));
    return openGroups;
  }
  void endGroup(Row const &row) override { events.push_back("end " + std::string(row.label)); }
  std::pair<std::size_t, std::size_t> window(Row const &row, std::size_t count) override {
    return useWindow ? windowOverride : Visitor::window(row, count);
  }
  void truncated(Row const &row, std::size_t first, std::size_t last) override {
    events.push_back("truncated " + std::string(row.label) + " " + std::to_string(first) + " " + std::to_string(last));
  }

  static std::string describe(Row const &row) {
    return std::string(row.label) + " " + std::string(widgetName(row.widget)) + " " + serialization::formatPath(*row.path);
  }
};

} // namespace

TEST_CASE("walk: every kind of descriptor gives its widget, with the value or the length, in the order of the struct") {
  Everything everything;
  everything.flag = true;
  everything.i8 = -8;
  everything.u16 = 65535;
  everything.f32 = 0.1f;
  everything.f64 = 0.1;
  everything.text = "a \"quoted\"\nline";
  everything.mode = Mode::Off;
  everything.signedMode = Signed::Low;
  everything.stacks = {Stack{"dirt", 4}, Stack{"stone", 9}};
  everything.triple = {1, 2, 3};
  everything.maybe = Stack{"gold", 2};
  everything.counts = {{"b", 2}, {"a", 1}};
  everything.position = {1.5f, -2.0f, 0.25f};
  std::string const text = dumpRows(everything);
  // The golden text: read it as the inspector's rows.
  CHECK(text ==
        "$ struct test.Everything\n"
        "  flag bool true\n"
        "  i8 integer -8\n"
        "  i16 integer 0\n"
        "  i32 integer 0\n"
        "  i64 integer 0\n"
        "  u8 unsigned 0\n"
        "  u16 unsigned 65535\n"
        "  u32 unsigned 0\n"
        "  u64 unsigned 0\n"
        "  f32 real 0.1\n"
        "  f64 real 0.1\n"
        "  text text \"a \\\"quoted\\\"\\nline\"\n"
        "  mode choice Off\n"
        "  signedMode choice Low\n"
        "  huge choice Small\n"
        "  stack struct test.Stack\n"
        "    item text \"air\"\n"
        "    count unsigned 1\n"
        "  stacks sequence [2]\n"
        "    [0] struct test.Stack\n"
        "      item text \"dirt\"\n"
        "      count unsigned 4\n"
        "    [1] struct test.Stack\n"
        "      item text \"stone\"\n"
        "      count unsigned 9\n"
        "  triple vector [1, 2, 3]\n"
        "  maybe optional some\n"
        "    value struct test.Stack\n"
        "      item text \"gold\"\n"
        "      count unsigned 2\n"
        "  counts map {2}\n"
        "    a integer 1\n"
        "    b integer 2\n"
        "  position vector [1.5, -2, 0.25]\n"
        "  exact vector [0, 0, 0]\n"
        "  rotation vector [0, 0, 0, 1]\n"); // x, y, z, w: the identity
}

TEST_CASE("walk: the notes of a field travel with its row, a colour is a colour and a hidden field is not shown") {
  Light light;
  light.intensity = 50;
  light.label = "lamp";
  std::string const text = dumpRows(light);
  CHECK(text ==
        "$ struct test.Light\n"
        "  intensity real 50 range=[0, 100] unit=lm tip=light.intensity\n"
        "  color color [1, 1, 1]\n"
        "  label text \"lamp\"\n");
  CHECK(text.find("channel") == std::string::npos);
}

TEST_CASE("walk: read-only is inherited by everything under a read-only field, and range and unit stay with their own field") {
  Locked locked;
  std::string const text = dumpRows(locked);
  CHECK(text ==
        "$ struct edit.test.Locked\n"
        "  plain integer 1\n"
        "  inner struct test.Light readonly\n"
        "    intensity real 1 readonly range=[0, 100] unit=lm tip=light.intensity\n"
        "    color color [1, 1, 1] readonly\n"
        "    label text \"\" readonly\n"
        "  fixed integer 2 readonly range=[0, 9] unit=s\n");
}

TEST_CASE("walk: entities, asset paths, blobs and a sequence of strings") {
  Handles handles;
  handles.bytes = {1, 2, 3, 4, 5};
  handles.names = {"one", "two"};
  CHECK(dumpRows(handles) ==
        "$ struct edit.test.Handles\n"
        "  target entity null\n"
        "  texture asset null\n"
        "  bytes blob 5 bytes\n"
        "  names sequence [2]\n"
        "    [0] text \"one\"\n"
        "    [1] text \"two\"\n");
  handles.texture.path = "textures/grass.png";
  handles.target = ecs::Entity{7, 3};
  std::string const text = dumpRows(handles);
  CHECK(text.find("target entity #7.3") != std::string::npos);
  CHECK(text.find("texture asset \"textures/grass.png\"") != std::string::npos);
}

TEST_CASE("walk: integers of every width are read with their sign, and an enum shows its name or its number") {
  Wide wide;
  CHECK(dumpRows(wide) ==
        "$ struct edit.test.Wide\n"
        "  a integer -5\n"
        "  b integer -300\n"
        "  c integer -5000000000\n"
        "  d unsigned 65000\n"
        "  e unsigned 18000000000000000000\n"
        "  f real 0.1\n"
        "  g real 0.1\n"
        "  s choice Low\n"
        "  h choice Big\n");
  wide.s = static_cast<Signed>(-77); // a value the enum does not name
  wide.h = static_cast<Huge>(12345);
  std::string const text = dumpRows(wide);
  CHECK(text.find("s choice ?-77") != std::string::npos);
  CHECK(text.find("h choice ?12345") != std::string::npos);
  CHECK(enumName(serialization::typeOf<Signed>(), &wide.s).empty());
  Signed const known = Signed::High;
  CHECK(enumName(serialization::typeOf<Signed>(), &known) == "High");
}

TEST_CASE("walk: the pieces of a vector are read as numbers of their own type") {
  glm::dvec3 const exact{1.0 / 3.0, -2.5, 1e300};
  auto const &type = serialization::typeOf<glm::dvec3>();
  CHECK(readComponent(type, &exact, 0) == 1.0 / 3.0);
  CHECK(readComponent(type, &exact, 1) == -2.5);
  CHECK(readComponent(type, &exact, 2) == 1e300);
  std::array<std::int32_t, 3> const ints{-1, 2, -3};
  CHECK(readComponent(serialization::typeOf<std::array<std::int32_t, 3>>(), &ints, 2) == -3.0);
  std::array<std::uint8_t, 2> const bytes{200, 7};
  CHECK(readComponent(serialization::typeOf<std::array<std::uint8_t, 2>>(), &bytes, 0) == 200.0);
}

TEST_CASE("walk: an array of more than four numbers, or of things that are not numbers, is a group of rows") {
  std::array<std::int32_t, 5> const five{1, 2, 3, 4, 5};
  CHECK(dumpRows(five) ==
        "$ array [5]\n"
        "  [0] integer 1\n"
        "  [1] integer 2\n"
        "  [2] integer 3\n"
        "  [3] integer 4\n"
        "  [4] integer 5\n");
  std::array<Stack, 2> const stacks{Stack{"a", 1}, Stack{"b", 2}};
  Recorder recorder;
  walk(serialization::typeOf<std::array<Stack, 2>>(), &stacks, recorder);
  REQUIRE(recorder.events.size() > 2);
  CHECK(recorder.events[0] == "begin  array $");
  CHECK(recorder.events[1] == "begin [0] struct $[0]");
  CHECK(recorder.events.back() == "end ");
}

TEST_CASE("walk: every row's path leads to its own place, in the way an edit will name it") {
  Everything everything;
  everything.stacks = {Stack{"dirt", 4}, Stack{"stone", 9}};
  everything.maybe = Stack{"gold", 2};
  everything.counts = {{"a", 1}, {"with space", 2}};
  Room room;
  room.lights.resize(3);
  struct Checker final : Visitor {
    serialization::TypeDesc const *type = nullptr;
    void const *object = nullptr;
    std::size_t rows = 0;
    std::size_t failures = 0;
    void check(Row const &row) {
      ++rows;
      auto value = serialization::getValue(*type, object, *row.path);
      if (!value) {
        ++failures;
        FAIL_CHECK("no place for " << serialization::formatPath(*row.path));
      }
    }
    void leaf(Row const &row) override { check(row); }
    bool beginGroup(Row const &row) override {
      check(row);
      return true;
    }
    void endGroup(Row const &) override {}
  };
  Checker checker;
  checker.type = &serialization::typeOf<Everything>();
  checker.object = &everything;
  walk(*checker.type, &everything, checker);
  CHECK(checker.rows > 30);
  CHECK(checker.failures == 0);
  Checker second;
  second.type = &serialization::typeOf<Room>();
  second.object = &room;
  walk(*second.type, &room, second);
  CHECK(second.rows > 10);
  CHECK(second.failures == 0);
}

TEST_CASE("walk: an optional is looked through, so what it holds has the optional's own path") {
  Everything everything;
  Recorder none;
  walk(serialization::typeOf<Everything>(), &everything, none);
  bool sawMaybe = false;
  for (std::string const &event : none.events) {
    if (event.find("maybe optional $.maybe") != std::string::npos) {
      sawMaybe = true;
    }
    CHECK(event.find("value") == std::string::npos); // nothing is held, so nothing is shown inside
  }
  CHECK(sawMaybe);

  everything.maybe = Stack{"gold", 2};
  Recorder some;
  walk(serialization::typeOf<Everything>(), &everything, some);
  bool inner = false;
  for (std::string const &event : some.events) {
    if (event == "begin value struct $.maybe") {
      inner = true;
    }
  }
  CHECK(inner);
}

TEST_CASE("walk: a group the visitor does not open is not walked into and has no end") {
  Everything everything;
  everything.stacks = {Stack{"dirt", 4}};
  Recorder recorder;
  recorder.openGroups = false;
  walk(serialization::typeOf<Everything>(), &everything, recorder);
  REQUIRE(recorder.events.size() == 1);
  CHECK(recorder.events[0] == "begin  struct $");
}

TEST_CASE("walk: a long sequence is shown a window at a time, and the visitor is told what was left out") {
  Room room;
  room.lights.resize(250);
  Recorder recorder;
  walk(serialization::typeOf<Room>(), &room, recorder);
  std::size_t elements = 0;
  for (std::string const &event : recorder.events) {
    if (event.starts_with("begin [")) {
      ++elements;
    }
  }
  CHECK(elements == defaultWindowRows);
  bool truncated = false;
  for (std::string const &event : recorder.events) {
    truncated = truncated || event == "truncated lights 0 100";
  }
  CHECK(truncated);

  Recorder second;
  second.useWindow = true;
  second.windowOverride = {100, 150};
  walk(serialization::typeOf<Room>(), &room, second);
  bool first = false;
  bool last = false;
  bool before = false;
  bool after = false;
  for (std::string const &event : second.events) {
    first = first || event == "begin [100] struct $.lights[100]";
    last = last || event == "begin [149] struct $.lights[149]";
    before = before || event.find("$.lights[99]") != std::string::npos;
    after = after || event.find("$.lights[150]") != std::string::npos;
  }
  CHECK(first);
  CHECK(last);
  CHECK_FALSE(before);
  CHECK_FALSE(after);

  Recorder wild;
  wild.useWindow = true;
  wild.windowOverride = {240, 9999}; // beyond the end: held to it
  walk(serialization::typeOf<Room>(), &room, wild);
  bool lastOne = false;
  bool pastEnd = false;
  for (std::string const &event : wild.events) {
    lastOne = lastOne || event.find("$.lights[249]") != std::string::npos;
    pastEnd = pastEnd || event.find("$.lights[250]") != std::string::npos;
  }
  CHECK(lastOne);
  CHECK_FALSE(pastEnd);
  Recorder inverted;
  inverted.useWindow = true;
  inverted.windowOverride = {50, 10}; // first after last: nothing, and no crash
  walk(serialization::typeOf<Room>(), &room, inverted);
  for (std::string const &event : inverted.events) {
    CHECK(event.find("$.lights[") == std::string::npos);
  }
}

TEST_CASE("walk: a map is shown in key order a window at a time") {
  Everything everything;
  for (int i = 0; i < 130; ++i) {
    everything.counts[std::format("k{:03}", i)] = i;
  }
  Recorder recorder;
  walk(serialization::typeOf<Everything>(), &everything, recorder);
  std::size_t entries = 0;
  bool firstKey = false;
  bool lastKey = false;
  bool truncated = false;
  for (std::string const &event : recorder.events) {
    if (event.starts_with("leaf k")) {
      ++entries;
    }
    firstKey = firstKey || event == "leaf k000 integer $.counts.k000";
    lastKey = lastKey || event.find("k100") != std::string::npos;
    truncated = truncated || event == "truncated counts 0 100";
  }
  CHECK(entries == 100);
  CHECK(firstKey);
  CHECK_FALSE(lastKey);
  CHECK(truncated);
}

TEST_CASE("walk: a type that contains itself stops at the depth it is given and shows the group it stopped at as a row") {
  Node root;
  Node *at = &root;
  for (int i = 0; i < 10; ++i) {
    at->name = std::to_string(i);
    at->children.resize(1);
    at = &at->children[0];
  }
  WalkOptions options;
  options.maxDepth = 4;
  Recorder recorder;
  walk(serialization::typeOf<Node>(), &root, recorder, options);
  std::size_t begins = 0;
  std::size_t leaves = 0;
  for (std::string const &event : recorder.events) {
    begins += event.starts_with("begin") ? 1 : 0;
    leaves += event.starts_with("leaf") && event.find("struct") != std::string::npos ? 1 : 0;
  }
  // depth 0 the root, 1 its `children`, 2 the first child, 3 its `children`, then depth 4 is the limit: that group is shown but not opened.
  CHECK(begins == 4);
  CHECK(leaves == 1);
  std::string const text = dumpRows(root, options);
  CHECK(text.find("children sequence [1]") != std::string::npos);
  CHECK(std::count(text.begin(), text.end(), '\n') < 12);
}

TEST_CASE("walk: the walk of the same object twice is the same, and it reads and never writes") {
  Everything const everything;
  CHECK(dumpRows(everything) == dumpRows(everything));
}

TEST_CASE("walk: the default value of every kind is something the place of that kind accepts, and leaves it at its defaults") {
  Everything start;
  start.i32 = 5;
  start.text = "x";
  start.mode = Mode::Off;
  start.stacks = {Stack{"a", 3}};
  start.maybe = Stack{"b", 2};
  start.counts = {{"k", 1}};
  start.position = {1, 2, 3};
  start.triple = {7, 8, 9};
  start.flag = true;
  start.f32 = 2.5f;
  start.u64 = 77;
  // Setting a place to its kind's default value works for every field, whatever it held, and what it holds then is the default of the type.
  auto const &type = serialization::typeOf<Everything>();
  for (serialization::FieldDesc const &field : type.structure().fields) {
    Everything object = start;
    serialization::Path const where{serialization::PathStep::name(std::string(field.name))};
    auto const result = serialization::setValue(type, &object, where, defaultValue(field.type()));
    INFO("field ", field.name);
    CHECK(result.applied);
    CHECK(result.report.ok());
  }
  Everything object = start;
  // An element added to a sequence by setting the whole sequence: the old ones and a default one.
  auto const current = serialization::getValue(type, &object, "$.stacks");
  REQUIRE(current.has_value());
  serialization::Value grown = *current;
  grown.asArray()->push_back(defaultValue(serialization::typeOf<Stack>()));
  CHECK(serialization::setValue(type, &object, "$.stacks", grown).applied);
  REQUIRE(object.stacks.size() == 2);
  CHECK(object.stacks[0].item == "a");
  CHECK(object.stacks[1].item == "air"); // the struct's own default
  CHECK(object.stacks[1].count == 1);
  CHECK(defaultValue(serialization::typeOf<Mode>()) == serialization::Value::string("Fast"));
  CHECK(defaultValue(serialization::typeOf<glm::vec3>()) == serialization::parseJson("[0.0, 0.0, 0.0]").value());
  CHECK(defaultValue(serialization::typeOf<std::optional<Stack>>()).isNull());
}

// ---- What the mutation pass found that nothing had looked at ----------------------------------------------------------------------------------

namespace {

struct Shapes {
  std::array<float, 2> pair{1.5f, 2.5f};
  std::array<float, 1> single{4.0f};
  std::array<std::uint32_t, 3> counts{4000000000u, 1u, 2u};
  std::array<std::int32_t, 3> tint{-1, 2, -3};
  std::array<std::string, 2> names{"a", "b"};
  std::int32_t after = 7;
};
ENGINE_TYPE(Shapes, "edit.test.Shapes", 1, ENGINE_FIELD(pair), ENGINE_FIELD(single), ENGINE_FIELD(counts), ENGINE_FIELD(tint).color(), ENGINE_FIELD(names),
            ENGINE_FIELD(after))

struct Notes {
  std::vector<float> gains{0.5f, 0.25f};
  std::vector<std::array<float, 3>> tints{{1.0f, 0.0f, 0.0f}};
  std::optional<std::int32_t> none;
};
ENGINE_TYPE(Notes, "edit.test.Notes", 1, ENGINE_FIELD(gains).range(0, 1).unit("dB").readOnly(), ENGINE_FIELD(tints).color(), ENGINE_FIELD(none))

struct Odd {
  std::string text;
  std::uint32_t big = 4000000000u;
  std::uint8_t byte = 200;
  std::vector<std::int32_t> many;
};
ENGINE_TYPE(Odd, "edit.test.Odd", 1, ENGINE_FIELD(text), ENGINE_FIELD(big), ENGINE_FIELD(byte), ENGINE_FIELD(many))

/** The count of every row that has one, by label. */
class Counts final : public Visitor {
public:
  std::map<std::string, std::size_t> counts;
  void leaf(Row const &row) override { counts[std::string(row.label)] = row.count; }
  bool beginGroup(Row const &row) override {
    counts[std::string(row.label)] = row.count;
    return true;
  }
  void endGroup(Row const &) override {}
};

} // namespace

TEST_CASE("walk: two to four numbers are a vector whatever their type, one is not, and what is not a number is never one") {
  Shapes shapes;
  CHECK(dumpRows(shapes) ==
        "$ struct edit.test.Shapes\n"
        "  pair vector [1.5, 2.5]\n"
        "  single array [1]\n"
        "    [0] real 4\n"
        "  counts vector [4000000000, 1, 2]\n"
        "  tint vector [-1, 2, -3]\n"  // asked to be a colour, and is not a float: three numbers
        "  names array [2]\n"
        "    [0] text \"a\"\n"
        "    [1] text \"b\"\n"
        "  after integer 7\n");
  // The paths of what comes after an array's elements are their own: the elements' steps are taken off again.
  Recorder recorder;
  walk(serialization::typeOf<Shapes>(), &shapes, recorder);
  bool after = false;
  bool second = false;
  for (std::string const &event : recorder.events) {
    after = after || event == "leaf after integer $.after";
    second = second || event == "leaf [1] text $.names[1]";
  }
  CHECK(after);
  CHECK(second);
}

TEST_CASE("walk: the notes of a sequence are the notes of each element, and an optional with nothing in it counts none") {
  Notes notes;
  CHECK(dumpRows(notes) ==
        "$ struct edit.test.Notes\n"
        "  gains sequence [2] readonly range=[0, 1] unit=dB\n"
        "    [0] real 0.5 readonly range=[0, 1] unit=dB\n"
        "    [1] real 0.25 readonly range=[0, 1] unit=dB\n"
        "  tints sequence [1]\n"
        "    [0] color [1, 0, 0]\n"
        "  none optional none\n");
  Counts counts;
  walk(serialization::typeOf<Notes>(), &notes, counts);
  CHECK(counts.counts["none"] == 0);
  CHECK(counts.counts["gains"] == 2);
  notes.none = 3;
  Counts present;
  walk(serialization::typeOf<Notes>(), &notes, present);
  CHECK(present.counts["none"] == 1);
  CHECK(present.counts["value"] == 0); // a leaf has no count
}

TEST_CASE("walk: a struct counts the fields it shows and not the ones it hides") {
  Light light;
  Counts counts;
  walk(serialization::typeOf<Light>(), &light, counts);
  CHECK(counts.counts[""] == 3); // intensity, color and label; `channel` is hidden
}

TEST_CASE("walk: text is shown with its escapes, wide unsigned numbers whole, and a long sequence says how much it left out") {
  Odd odd;
  odd.text = std::string("back\\slash\ttab\x1f");
  CHECK(dumpRows(odd) ==
        "$ struct edit.test.Odd\n"
        "  text text \"back\\\\slash\\ttab\\x1f\"\n"
        "  big unsigned 4000000000\n"
        "  byte unsigned 200\n"
        "  many sequence [0]\n");
  odd.many.assign(103, 1);
  std::string const text = dumpRows(odd);
  CHECK(text.ends_with("    ... 100 of 103 shown ([0, 100))\n")); // indented one level under its own row
  CHECK(std::count(text.begin(), text.end(), '\n') == 5 + 100 + 1);
}

TEST_CASE("walk: a window that starts beyond the end shows nothing and says that everything was left out") {
  Room room;
  room.lights.resize(250);
  Recorder recorder;
  recorder.useWindow = true;
  recorder.windowOverride = {400, 500};
  walk(serialization::typeOf<Room>(), &room, recorder);
  bool truncated = false;
  for (std::string const &event : recorder.events) {
    CHECK(event.find("$.lights[") == std::string::npos);
    truncated = truncated || event == "truncated lights 250 250";
  }
  CHECK(truncated);
}

TEST_CASE("walk: the default value of each kind, written out") {
  using serialization::Value;
  using serialization::typeOf;
  CHECK(defaultValue(typeOf<bool>()) == Value::boolean(false));
  CHECK(defaultValue(typeOf<std::int32_t>()) == Value::integer(0));
  CHECK(defaultValue(typeOf<std::uint16_t>()) == Value::integer(0));
  CHECK(defaultValue(typeOf<double>()) == Value::real(0.0));
  CHECK(defaultValue(typeOf<std::string>()) == Value::string(std::string()));
  CHECK(defaultValue(typeOf<std::vector<std::uint8_t>>()) == Value::bytes({}));
  CHECK(defaultValue(typeOf<std::vector<std::string>>()) == Value::array());
  CHECK(defaultValue(typeOf<Stack>()) == Value::object());
  CHECK(defaultValue(typeOf<std::map<std::string, std::int32_t>>()) == Value::object());
  CHECK(defaultValue(typeOf<ecs::Entity>()).isNull());
  CHECK(defaultValue(typeOf<assets::AssetRef<Texture>>()).isNull());
  CHECK(defaultValue(typeOf<std::array<std::int32_t, 3>>()) == Value::array({Value::integer(0), Value::integer(0), Value::integer(0)}));
}
