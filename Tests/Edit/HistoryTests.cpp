// What a document remembers (`Edit/History.hpp`, Docs/adr/013-inspector-and-undo.md, section B): the two stacks, the clean point and the budget.

#include <string>

#include <doctest/doctest.h>
#include "Edit/History.hpp"
#include "Memory/Category.hpp"

using namespace edit;
using serialization::Path;
using serialization::PathStep;
using serialization::Value;

namespace {

Edit change(std::int64_t before, std::int64_t after, std::string label = "change") {
  Edit edit;
  edit.path = Path{PathStep::name("x")};
  edit.before = Value::integer(before);
  edit.after = Value::integer(after);
  edit.label = std::move(label);
  return edit;
}

} // namespace

TEST_CASE("history: a new history has nothing to undo or redo and is clean") {
  History history;
  CHECK_FALSE(history.canUndo());
  CHECK_FALSE(history.canRedo());
  CHECK(history.nextUndo() == nullptr);
  CHECK(history.nextRedo() == nullptr);
  CHECK_FALSE(history.dirty());
  CHECK(history.bytes() == 0);
}

TEST_CASE("history: an edit goes to the undo stack, moves to redo when taken back and returns when applied again") {
  History history;
  REQUIRE(history.push(change(1, 2, "first")));
  REQUIRE(history.push(change(2, 3, "second")));
  CHECK(history.undoCount() == 2);
  REQUIRE(history.nextUndo() != nullptr);
  CHECK(history.nextUndo()->label == "second");

  history.movedBack();
  CHECK(history.undoCount() == 1);
  CHECK(history.redoCount() == 1);
  CHECK(history.nextUndo()->label == "first");
  CHECK(history.nextRedo()->label == "second");

  history.movedBack();
  CHECK_FALSE(history.canUndo());
  CHECK(history.nextRedo()->label == "first"); // the one taken back last is the next to redo

  history.movedForward();
  CHECK(history.nextUndo()->label == "first");
  CHECK(history.nextRedo()->label == "second");
}

TEST_CASE("history: a new edit drops what was undone") {
  History history;
  history.push(change(1, 2));
  history.push(change(2, 3));
  history.movedBack();
  REQUIRE(history.canRedo());
  history.push(change(2, 9));
  CHECK_FALSE(history.canRedo());
  CHECK(history.undoCount() == 2);
}

TEST_CASE("history: an edit that changes nothing is not recorded") {
  History history;
  CHECK_FALSE(history.push(change(5, 5)));
  CHECK_FALSE(history.canUndo());
  CHECK_FALSE(history.dirty());
  CHECK(history.bytes() == 0);
}

TEST_CASE("history: every edit gets a state of its own") {
  History history;
  history.push(change(1, 2));
  std::uint64_t const first = history.state();
  history.push(change(2, 3));
  std::uint64_t const second = history.state();
  CHECK(first != second);
  history.movedBack();
  CHECK(history.state() == first);
  history.movedForward();
  CHECK(history.state() == second);
  history.movedBack();
  history.movedBack();
  CHECK(history.state() != first);
  CHECK(history.state() != second);
}

TEST_CASE("history: undoing back to the clean state shows the document clean again") {
  History history;
  history.push(change(1, 2));
  history.markClean(history.state());
  CHECK_FALSE(history.dirty());
  history.push(change(2, 3));
  CHECK(history.dirty());
  history.movedBack();
  CHECK_FALSE(history.dirty());
  history.movedForward();
  CHECK(history.dirty());
}

TEST_CASE("history: the clean state can be the one before every edit, and a redo past it is dirty") {
  History history;
  history.markClean(history.state()); // loaded
  history.push(change(1, 2));
  CHECK(history.dirty());
  history.movedBack();
  CHECK_FALSE(history.dirty());
}

TEST_CASE("history: a clean state that a new edit made unreachable is never clean again") {
  History history;
  history.push(change(1, 2));
  history.push(change(2, 3));
  history.markClean(history.state()); // saved after two edits
  history.movedBack();
  history.push(change(2, 9)); // the saved state is in the dropped redo stack
  CHECK(history.dirty());
  history.movedBack();
  CHECK(history.dirty()); // one edit back is not the saved state either
  history.movedBack();
  CHECK(history.dirty()); // nor is the very start
}

TEST_CASE("history: clearing makes a new state, so what was clean is not clean any more") {
  History history;
  history.push(change(1, 2));
  history.markClean(history.state());
  history.clear();
  CHECK_FALSE(history.canUndo());
  CHECK_FALSE(history.canRedo());
  CHECK(history.bytes() == 0);
  CHECK(history.dirty());
  history.markClean(history.state());
  CHECK_FALSE(history.dirty());
}

TEST_CASE("history: the bytes held are counted and go back to zero") {
  History history;
  Edit edit = change(1, 2);
  edit.before = Value::string(std::string(1000, 'a'));
  edit.after = Value::string(std::string(2000, 'b'));
  std::size_t const expected = approximateBytes(edit);
  CHECK(expected > 3000);
  history.push(std::move(edit));
  CHECK(history.bytes() == expected);
  history.movedBack(); // the redo stack holds it too
  CHECK(history.bytes() == expected);
  history.push(change(1, 2)); // dropping the redo stack gives its bytes back
  CHECK(history.bytes() == approximateBytes(change(1, 2)));
  history.clear();
  CHECK(history.bytes() == 0);
}

TEST_CASE("history: the oldest edits go first when the bytes pass the budget") {
  std::size_t const one = approximateBytes(change(1, 2, "e0"));
  HistoryOptions options;
  options.maxBytes = one * 3 + one / 2; // room for three, not four
  History history(options);
  for (int i = 0; i < 6; ++i) {
    history.push(change(i, i + 1, "e" + std::to_string(i)));
  }
  CHECK(history.undoCount() == 3);
  CHECK(history.bytes() <= options.maxBytes);
  CHECK(history.dropped() == 3);
  CHECK(history.nextUndo()->label == "e5");
  history.movedBack();
  history.movedBack();
  CHECK(history.nextUndo()->label == "e3"); // e0 to e2 are gone
  history.movedBack();
  CHECK_FALSE(history.canUndo());
}

TEST_CASE("history: a state older than the oldest edit held is not the clean one once edits have been dropped") {
  std::size_t const one = approximateBytes(change(1, 2));
  HistoryOptions options;
  options.maxBytes = one * 2 + one / 2;
  History history(options);
  history.markClean(history.state()); // the start is clean
  for (int i = 0; i < 4; ++i) {
    history.push(change(i, i + 1));
  }
  while (history.canUndo()) {
    history.movedBack();
  }
  CHECK(history.dirty()); // two edits are not undoable any more: the start cannot be reached
}

TEST_CASE("history: an edit larger than the whole budget is dropped at once and leaves the document dirty") {
  HistoryOptions options;
  options.maxBytes = 100;
  History history(options);
  Edit big = change(1, 2);
  big.after = Value::string(std::string(10000, 'x'));
  CHECK(history.push(std::move(big)));
  CHECK_FALSE(history.canUndo());
  CHECK(history.bytes() == 0);
  CHECK(history.dropped() == 1);
  CHECK(history.dirty());
}

TEST_CASE("history: the bytes held are counted in a memory category and given back") {
  memory::Category category("test.edit.history");
  {
    History history(HistoryOptions{}, &category);
    history.push(change(1, 2));
    history.push(change(2, 3));
    CHECK(category.liveBytes() == history.bytes());
    CHECK(category.liveBytes() > 0);
    history.movedBack();
    CHECK(category.liveBytes() == history.bytes());
    history.push(change(2, 9));
    CHECK(category.liveBytes() == history.bytes());
    history.clear();
    CHECK(category.liveBytes() == 0);
    history.push(change(1, 2));
    CHECK(category.liveBytes() > 0);
  }
  CHECK(category.liveBytes() == 0); // the destructor gives back what is left
}

TEST_CASE("history: the size of a value counts its text, its nodes and its members") {
  CHECK(approximateBytes(Value::integer(1)) == sizeof(Value));
  CHECK(approximateBytes(Value::string(std::string(500, 'a'))) == sizeof(Value) + 500);
  Value::Array array;
  array.push_back(Value::integer(1));
  array.push_back(Value::string("abc"));
  CHECK(approximateBytes(Value::array(array)) == sizeof(Value) + sizeof(Value) + sizeof(Value) + 3);
  Value::Object object;
  object.add("key", Value::integer(1));
  CHECK(approximateBytes(Value::object(object)) == sizeof(Value) + sizeof(std::string) + 3 + sizeof(Value));
  CHECK(approximateBytes(Value::bytes(Value::Bytes(64))) == sizeof(Value) + 64);
}

TEST_CASE("history: the size of an edit counts its two values, its label, its path and the edit itself") {
  Edit const plain = change(1, 2, "");
  std::size_t const base = sizeof(Edit) + 2 * sizeof(Value) + sizeof(PathStep) + 1; // the path is $.x: one step, a key of one byte
  CHECK(approximateBytes(plain) == base);
  Edit labelled = plain;
  labelled.label = std::string(100, 'l');
  CHECK(approximateBytes(labelled) == base + 100);
  Edit longer = plain;
  longer.path.push_back(PathStep::name("abcdefgh"));
  CHECK(approximateBytes(longer) == base + sizeof(PathStep) + 8);
  Edit indexed = plain;
  indexed.path.push_back(PathStep::at(3));
  CHECK(approximateBytes(indexed) == base + sizeof(PathStep));
  Edit array = plain;
  array.after = Value::array(Value::Array(5, Value::integer(1)));
  CHECK(approximateBytes(array.after) == sizeof(Value) + 5 * sizeof(Value));
  CHECK(approximateBytes(array) == sizeof(Edit) + sizeof(Value) + approximateBytes(array.after) + sizeof(PathStep) + 1);
}

TEST_CASE("history: what goes over the budget is the oldest edit, whatever the size of the ones after it") {
  Edit big = change(1, 2, "big");
  big.after = Value::string(std::string(400, 'x'));
  std::size_t const bigBytes = approximateBytes(big);
  std::size_t const small = approximateBytes(change(1, 2, "s1"));
  REQUIRE(bigBytes > small * 2);
  HistoryOptions options;
  options.maxBytes = bigBytes + small * 2 - 1; // the three together are one byte too many
  History history(options);
  history.push(std::move(big));
  history.push(change(2, 3, "s1"));
  CHECK(history.dropped() == 0);
  history.push(change(3, 4, "s2"));
  CHECK(history.dropped() == 1);
  CHECK(history.undoCount() == 2);
  CHECK(history.bytes() == small * 2); // what is held is what is left, to the byte
  CHECK(history.nextUndo()->label == "s2");
  history.movedBack();
  CHECK(history.nextUndo()->label == "s1");
  history.movedBack();
  CHECK_FALSE(history.canUndo());
  CHECK(history.dirty()); // the big one is gone: the start cannot be reached
}

TEST_CASE("history: the budget is a limit that bytes may reach and not pass") {
  std::size_t const one = approximateBytes(change(1, 2));
  HistoryOptions options;
  options.maxBytes = one * 2;
  History history(options);
  history.push(change(1, 2));
  history.push(change(2, 3));
  CHECK(history.undoCount() == 2); // exactly the budget: nothing is dropped
  CHECK(history.dropped() == 0);
  CHECK(history.bytes() == one * 2);
  history.push(change(3, 4));
  CHECK(history.undoCount() == 2);
  CHECK(history.dropped() == 1);
}

TEST_CASE("history: clearing forgets what could have been redone, and its bytes") {
  memory::Category category("test.edit.history.clear");
  History history(HistoryOptions{}, &category);
  history.push(change(1, 2));
  history.push(change(2, 3));
  history.movedBack();
  REQUIRE(history.canRedo());
  history.clear();
  CHECK_FALSE(history.canRedo());
  CHECK(history.redoCount() == 0);
  CHECK(history.nextRedo() == nullptr);
  CHECK(history.bytes() == 0);
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("history: the clean state is the one it was given, not the one the history is in now") {
  History history;
  history.push(change(1, 2));
  std::uint64_t const saved = history.state();
  history.push(change(2, 3));
  history.markClean(saved); // a save of the first state that finished after the second edit
  CHECK(history.dirty());
  history.movedBack();
  CHECK_FALSE(history.dirty());
}

TEST_CASE("history: what a new edit drops from the redo stack is given back to the count, to the byte") {
  History history;
  Edit big = change(1, 2, "big");
  big.before = Value::string(std::string(300, 'b'));
  std::size_t const bigBytes = approximateBytes(big);
  std::size_t const small = approximateBytes(change(5, 6, "small"));
  history.push(std::move(big));
  history.movedBack();
  CHECK(history.bytes() == bigBytes);
  history.push(change(5, 6, "small"));
  CHECK(history.bytes() == small);
  CHECK(history.canUndo());
  CHECK_FALSE(history.canRedo());
}
