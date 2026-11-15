// A working copy that a person edits (`Edit/Document.hpp`, Docs/adr/013-inspector-and-undo.md, sections A to C and E): every change is `setValue` by
// path, a gesture is one entry, undo and redo use the same path, and a change on disk is Unchanged, Replaced, Adopted or a Conflict.

#include <atomic>
#include <cmath>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Edit/Document.hpp"
#include "Math/Random.hpp"
#include "Memory/Category.hpp"
#include "Serialization/Access.hpp"
#include "Serialization/Json.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace edit;
using namespace fixtures;
using serialization::Path;
using serialization::Value;

namespace {

Path path(std::string_view text) {
  auto parsed = serialization::parsePath(text);
  REQUIRE(parsed.has_value());
  return std::move(*parsed);
}

Value written(Everything const &everything) {
  auto value = serialization::toValue(everything);
  REQUIRE(value.has_value());
  return std::move(*value);
}

Value writtenDoc(Document const &document) { return written(document.get<Everything>()); }

std::unique_ptr<Document> makeDoc(Everything value = {}, std::uint64_t baseVersion = 1, DocumentOptions options = {}) {
  return Document::make("test.json", std::move(value), "test.json", baseVersion, options);
}

} // namespace

TEST_CASE("document: a new document is clean, holds its value and can be read back") {
  Everything start;
  start.i32 = 7;
  start.text = "hello";
  auto document = makeDoc(start);
  CHECK(document->name() == "test.json");
  CHECK(document->path() == "test.json");
  CHECK(document->get<Everything>().i32 == 7);
  CHECK(document->get<Everything>().text == "hello");
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->canUndo());
  CHECK_FALSE(document->canRedo());
  CHECK(document->revision() == 0);
  CHECK(document->baseVersion() == 1);
  CHECK_FALSE(document->conflict());
}

TEST_CASE("document: a set writes the place, goes up one revision and is one entry of the history") {
  auto document = makeDoc();
  SetOutcome const outcome = document->set(path("$.i32"), Value::integer(42), "Set count");
  CHECK(outcome.applied);
  CHECK(outcome.changed);
  CHECK(outcome.message.empty());
  CHECK(document->get<Everything>().i32 == 42);
  CHECK(document->revision() == 1);
  CHECK(document->dirty());
  CHECK(document->history().undoCount() == 1);
  CHECK(document->undoLabel() == "Set count");
  Edit const *edit = document->history().nextUndo();
  REQUIRE(edit != nullptr);
  CHECK(edit->before == Value::integer(0));
  CHECK(edit->after == Value::integer(42));
}

TEST_CASE("document: the label of an edit is its path unless it is given") {
  auto document = makeDoc();
  document->set(path("$.stack.count"), Value::integer(3));
  CHECK(document->undoLabel() == "$.stack.count");
}

TEST_CASE("document: undo and redo go through the same setValue and bring the value back exactly") {
  auto document = makeDoc();
  Value const original = writtenDoc(*document);
  document->set(path("$.i32"), Value::integer(1));
  document->set(path("$.text"), Value::string("abc"));
  document->set(path("$.position"), serialization::parseJson("[1.5, 2.5, 3.5]").value());
  Value const final = writtenDoc(*document);
  std::uint64_t const revision = document->revision();

  CHECK(document->undo());
  CHECK(document->undo());
  CHECK(document->undo());
  CHECK(writtenDoc(*document) == original);
  CHECK_FALSE(document->canUndo());
  CHECK(document->canRedo());
  CHECK(document->revision() == revision + 3);
  CHECK_FALSE(document->dirty());

  CHECK(document->redo());
  CHECK(document->redo());
  CHECK(document->redo());
  CHECK(writtenDoc(*document) == final);
  CHECK_FALSE(document->canRedo());
  CHECK(document->dirty());
  int undone = 0;
  while (document->undo()) {
    ++undone;
  }
  CHECK(undone == 3);
}

TEST_CASE("document: undo and redo of nothing do nothing and do not move the revision") {
  auto document = makeDoc();
  CHECK_FALSE(document->undo());
  CHECK_FALSE(document->redo());
  CHECK(document->revision() == 0);
}

TEST_CASE("document: setting what the place already holds is applied, changes nothing and records nothing") {
  Everything start;
  start.i32 = 5;
  auto document = makeDoc(start);
  SetOutcome const outcome = document->set(path("$.i32"), Value::integer(5));
  CHECK(outcome.applied);
  CHECK_FALSE(outcome.changed);
  CHECK(document->revision() == 0);
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->canUndo());
}

TEST_CASE("document: a refused set changes nothing, says why with the path, and the next good one clears the message") {
  auto document = makeDoc();
  Value const before = writtenDoc(*document);
  SetOutcome const wrong = document->set(path("$.i32"), Value::string("not a number"));
  CHECK_FALSE(wrong.applied);
  CHECK_FALSE(wrong.changed);
  CHECK(wrong.message.find("$.i32") != std::string::npos);
  CHECK(document->lastRefusal() == wrong.message);

  SetOutcome const nowhere = document->set(path("$.nothing"), Value::integer(1));
  CHECK_FALSE(nowhere.applied);
  CHECK(nowhere.message.find("nothing") != std::string::npos);

  CHECK(writtenDoc(*document) == before);
  CHECK(document->revision() == 0);
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->canUndo());

  CHECK(document->set(path("$.i32"), Value::integer(2)).applied);
  CHECK(document->lastRefusal().empty());
}

TEST_CASE("document: a set that is half wrong changes nothing at all") {
  auto document = makeDoc();
  Value const before = writtenDoc(*document);
  // `item` is right and `count` is not a number: the struct is not touched, not even the part that was right.
  Value::Object patch;
  patch.add("item", Value::string("stone"));
  patch.add("count", Value::string("many"));
  SetOutcome const outcome = document->set(path("$.stack"), Value::object(std::move(patch)));
  CHECK_FALSE(outcome.applied);
  CHECK(document->get<Everything>().stack.item == "air");
  CHECK(writtenDoc(*document) == before);
  CHECK(document->revision() == 0);
  CHECK_FALSE(document->canUndo());
}

TEST_CASE("document: what is recorded is what the place holds, not the value that was offered") {
  auto document = makeDoc();
  // An integer into a float, and a patch that names one field of a struct: redo must write what the place held afterwards.
  CHECK(document->set(path("$.f32"), Value::integer(3)).changed);
  Edit const *edit = document->history().nextUndo();
  REQUIRE(edit != nullptr);
  CHECK(edit->after.isReal());
  Value::Object patch;
  patch.add("count", Value::integer(9));
  CHECK(document->set(path("$.stack"), Value::object(std::move(patch))).changed);
  edit = document->history().nextUndo();
  REQUIRE(edit != nullptr);
  REQUIRE(edit->after.isObject());
  CHECK(edit->after.asObject()->find("item") != nullptr); // the whole struct
  CHECK(edit->after.asObject()->find("count") != nullptr);
  document->undo();
  CHECK(document->get<Everything>().stack.count == 1);
  document->redo();
  CHECK(document->get<Everything>().stack.count == 9);
  CHECK(document->get<Everything>().stack.item == "air");
}

TEST_CASE("document: a new edit drops what was undone") {
  auto document = makeDoc();
  document->set(path("$.i32"), Value::integer(1));
  document->set(path("$.i32"), Value::integer(2));
  document->undo();
  REQUIRE(document->canRedo());
  document->set(path("$.i32"), Value::integer(9));
  CHECK_FALSE(document->canRedo());
  CHECK_FALSE(document->redo());
  CHECK(document->get<Everything>().i32 == 9);
}

TEST_CASE("document: a gesture is one entry, from where it began to where it ended") {
  auto document = makeDoc();
  document->beginGesture("Drag count");
  CHECK(document->inGesture());
  for (int i = 1; i <= 50; ++i) {
    CHECK(document->set(path("$.i32"), Value::integer(i)).changed);
  }
  CHECK(document->get<Everything>().i32 == 50); // applied at once, so the picture follows the drag
  CHECK(document->revision() == 50);
  CHECK(document->history().undoCount() == 0); // not an entry yet
  CHECK(document->dirty());
  CHECK(document->canUndo());
  CHECK(document->undoLabel() == "Drag count");
  document->endGesture();
  CHECK_FALSE(document->inGesture());
  CHECK(document->history().undoCount() == 1);
  Edit const *edit = document->history().nextUndo();
  REQUIRE(edit != nullptr);
  CHECK(edit->before == Value::integer(0));
  CHECK(edit->after == Value::integer(50));
  CHECK(edit->label == "Drag count");
  CHECK(document->undo());
  CHECK(document->get<Everything>().i32 == 0);
  CHECK_FALSE(document->canUndo());
}

TEST_CASE("document: a gesture that ends where it began records nothing and is not dirty") {
  Everything start;
  start.i32 = 4;
  auto document = makeDoc(start);
  document->beginGesture();
  document->set(path("$.i32"), Value::integer(10));
  document->set(path("$.i32"), Value::integer(4));
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->canUndo());
  document->endGesture();
  CHECK(document->history().undoCount() == 0);
  CHECK_FALSE(document->dirty());
}

TEST_CASE("document: a set of another place ends the gesture's entry and begins the next") {
  auto document = makeDoc();
  document->beginGesture("Edit");
  document->set(path("$.i32"), Value::integer(1));
  document->set(path("$.i32"), Value::integer(2));
  document->set(path("$.u8"), Value::integer(3));
  document->set(path("$.u8"), Value::integer(4));
  document->endGesture();
  CHECK(document->history().undoCount() == 2);
  document->undo();
  CHECK(document->get<Everything>().u8 == 0);
  CHECK(document->get<Everything>().i32 == 2);
  document->undo();
  CHECK(document->get<Everything>().i32 == 0);
}

TEST_CASE("document: undo in the middle of a gesture ends it first, so the drag so far is what is undone") {
  auto document = makeDoc();
  document->set(path("$.u8"), Value::integer(1));
  document->beginGesture();
  document->set(path("$.i32"), Value::integer(5));
  document->set(path("$.i32"), Value::integer(6));
  CHECK(document->undo());
  CHECK_FALSE(document->inGesture());
  CHECK(document->get<Everything>().i32 == 0);
  CHECK(document->get<Everything>().u8 == 1);
  CHECK(document->redo());
  CHECK(document->get<Everything>().i32 == 6);
}

TEST_CASE("document: redo is not offered while a gesture is going on, and a gesture's end drops the redo stack only if it changed something") {
  auto document = makeDoc();
  document->set(path("$.i32"), Value::integer(1));
  document->undo();
  REQUIRE(document->canRedo());
  document->beginGesture();
  CHECK_FALSE(document->canRedo());
  CHECK_FALSE(document->redo());
  document->set(path("$.u8"), Value::integer(7));
  document->set(path("$.u8"), Value::integer(0)); // back where it began
  document->endGesture();
  CHECK(document->canRedo()); // nothing was changed: the stack stands

  document->beginGesture();
  document->set(path("$.u8"), Value::integer(7));
  document->endGesture();
  CHECK_FALSE(document->canRedo());
}

TEST_CASE("document: beginning a gesture ends the one before it") {
  auto document = makeDoc();
  document->beginGesture("one");
  document->set(path("$.i32"), Value::integer(1));
  document->beginGesture("two");
  document->set(path("$.i32"), Value::integer(2));
  document->endGesture();
  CHECK(document->history().undoCount() == 2);
  document->undo();
  CHECK(document->get<Everything>().i32 == 1);
}

TEST_CASE("document: the revision is what a program polls: it moves for a set, an undo, a redo and a replacement, and for nothing else") {
  auto document = makeDoc();
  std::uint64_t revision = document->revision();
  document->set(path("$.i32"), Value::integer(1));
  CHECK(document->revision() == ++revision);
  document->undo();
  CHECK(document->revision() == ++revision);
  document->redo();
  CHECK(document->revision() == ++revision);
  document->beginGesture();
  document->endGesture();
  CHECK(document->revision() == revision);
  (void)document->prepareSave();
  CHECK(document->revision() == revision);
}

TEST_CASE("document: a save is the whole value as JSON that reads back to the same value, and marks the document clean") {
  Everything start;
  start.i32 = 3;
  start.text = "saved text";
  auto document = makeDoc(start);
  document->set(path("$.text"), Value::string("changed"));
  document->set(path("$.counts"), serialization::parseJson("{\"a\": 1, \"b\": 2}").value());
  auto snapshot = document->prepareSave();
  REQUIRE(snapshot.has_value());
  CHECK(snapshot->text.back() == '\n');
  Everything back;
  auto report = serialization::loadJson(snapshot->text, back);
  REQUIRE(report.has_value());
  CHECK(report->ok());
  CHECK(written(back) == writtenDoc(*document));
  CHECK(snapshot->value == writtenDoc(*document));
  CHECK(document->dirty());
  document->markSaved(*snapshot);
  CHECK_FALSE(document->dirty());
  document->set(path("$.i32"), Value::integer(8));
  CHECK(document->dirty());
  document->undo();
  CHECK_FALSE(document->dirty()); // back at the saved state
}

TEST_CASE("document: a save ends the gesture in progress and is of the state after it") {
  auto document = makeDoc();
  document->beginGesture();
  document->set(path("$.i32"), Value::integer(1));
  auto snapshot = document->prepareSave();
  REQUIRE(snapshot.has_value());
  CHECK_FALSE(document->inGesture());
  document->markSaved(*snapshot);
  CHECK_FALSE(document->dirty());
  CHECK(document->history().undoCount() == 1);
}

TEST_CASE("document: a value that cannot be written is not saved") {
  Everything start;
  start.f32 = std::numeric_limits<float>::quiet_NaN();
  auto document = makeDoc(start);
  auto snapshot = document->prepareSave();
  CHECK_FALSE(snapshot.has_value());
  CHECK_FALSE(snapshot.error().empty());
}

TEST_CASE("document: a save made before more edits can be undone back to") {
  auto document = makeDoc();
  document->set(path("$.i32"), Value::integer(1));
  document->markSaved(*document->prepareSave());
  document->set(path("$.i32"), Value::integer(2));
  document->set(path("$.i32"), Value::integer(3));
  CHECK(document->dirty());
  document->undo();
  CHECK(document->dirty());
  document->undo();
  CHECK_FALSE(document->dirty());
  document->undo();
  CHECK(document->dirty()); // before the saved state
  document->redo();
  CHECK_FALSE(document->dirty());
}

TEST_CASE("document: the history is bounded by bytes and the saved state that falls off the end is never clean again") {
  DocumentOptions options;
  options.history.maxBytes = 2000;
  auto document = makeDoc({}, 1, options);
  document->markSaved(*document->prepareSave());
  for (int i = 0; i < 60; ++i) {
    document->set(path("$.text"), Value::string(std::string(100, static_cast<char>('a' + i % 26))));
  }
  CHECK(document->history().bytes() <= options.history.maxBytes);
  CHECK(document->history().dropped() > 0);
  while (document->undo()) {
  }
  CHECK(document->dirty()); // the oldest edits are gone: the saved state cannot be reached
}

TEST_CASE("document: the history's bytes are counted in a category") {
  memory::Category category("test.edit.document");
  {
    DocumentOptions options;
    options.category = &category;
    auto document = makeDoc({}, 1, options);
    document->set(path("$.text"), Value::string(std::string(4000, 'x')));
    CHECK(category.liveBytes() >= 4000);
    CHECK(category.liveBytes() == document->history().bytes());
  }
  CHECK(category.liveBytes() == 0);
}

// ---- A change on disk -------------------------------------------------------------------------------------------------------------------------

TEST_CASE("document sync: the version the copy was made from, or an older one, is unchanged") {
  Everything other;
  other.i32 = 5;
  auto document = makeDoc({}, 4);
  CHECK(document->sync(other, 4) == SyncResult::Unchanged);
  CHECK(document->sync(other, 3) == SyncResult::Unchanged);
  CHECK(document->get<Everything>().i32 == 0);
  CHECK(document->revision() == 0);
}

TEST_CASE("document sync: a clean copy is replaced by a new version, and its history goes") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(7));
  document->markSaved(*document->prepareSave());
  REQUIRE_FALSE(document->dirty());
  REQUIRE(document->canUndo());
  std::uint64_t const revision = document->revision();
  Everything other;
  other.i32 = 5;
  other.text = "from disk";
  CHECK(document->sync(other, 2) == SyncResult::Replaced);
  CHECK(document->get<Everything>().i32 == 5);
  CHECK(document->get<Everything>().text == "from disk");
  CHECK(document->revision() == revision + 1);
  CHECK(document->baseVersion() == 2);
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->canUndo());
  CHECK_FALSE(document->canRedo());
  CHECK_FALSE(document->conflict());
  CHECK(document->sync(other, 2) == SyncResult::Unchanged);
}

TEST_CASE("document sync: the same value from elsewhere is adopted and makes the copy clean, with its history") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(7));
  REQUIRE(document->dirty());
  Everything same;
  same.i32 = 7;
  CHECK(document->sync(same, 2) == SyncResult::Adopted);
  CHECK_FALSE(document->dirty());
  CHECK(document->baseVersion() == 2);
  CHECK(document->canUndo()); // the edits are still there to undo
  CHECK_FALSE(document->conflict());
}

TEST_CASE("document sync: our own save coming back is not a conflict, even after the person went on editing") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(7));
  Everything saved = document->get<Everything>();
  document->markSaved(*document->prepareSave());
  document->set(path("$.i32"), Value::integer(8)); // edited again before the import arrives
  document->set(path("$.u8"), Value::integer(1));
  REQUIRE(document->dirty());
  CHECK(document->sync(saved, 2) == SyncResult::Adopted);
  CHECK_FALSE(document->conflict());
  CHECK(document->get<Everything>().i32 == 8); // the edits stand
  CHECK(document->dirty());                    // they are still unsaved
  CHECK(document->baseVersion() == 2);
  CHECK(document->history().undoCount() == 3);
}

TEST_CASE("document sync: two saves that come back one after the other, or only the later one, are both ours") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(1));
  Everything first = document->get<Everything>();
  document->markSaved(*document->prepareSave());
  document->set(path("$.i32"), Value::integer(2));
  Everything second = document->get<Everything>();
  document->markSaved(*document->prepareSave());
  document->set(path("$.i32"), Value::integer(3));
  CHECK(document->sync(first, 2) == SyncResult::Adopted);
  CHECK(document->sync(second, 3) == SyncResult::Adopted);
  CHECK_FALSE(document->conflict());

  // The import of the first save was skipped (the second was written before it was read): the second alone is ours too.
  auto other = makeDoc({}, 1);
  other->set(path("$.i32"), Value::integer(1));
  other->markSaved(*other->prepareSave());
  other->set(path("$.i32"), Value::integer(2));
  Everything onlySecond = other->get<Everything>();
  other->markSaved(*other->prepareSave());
  other->set(path("$.i32"), Value::integer(3));
  CHECK(other->sync(onlySecond, 5) == SyncResult::Adopted);
}

TEST_CASE("document sync: an edit on disk under unsaved edits is a conflict, and the copy is left as it is") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(7));
  Value const mine = writtenDoc(*document);
  Everything other;
  other.i32 = 5;
  CHECK(document->sync(other, 2) == SyncResult::Conflict);
  CHECK(document->conflict());
  CHECK(document->conflictVersion() == 2);
  CHECK(writtenDoc(*document) == mine);
  CHECK(document->dirty());
  CHECK(document->baseVersion() == 1); // not acknowledged yet
  CHECK(document->sync(other, 2) == SyncResult::Conflict); // asked once, the answer stands every frame
  CHECK(document->revision() == 1);

  // A newer version while the question is open moves the question to it.
  other.i32 = 6;
  CHECK(document->sync(other, 3) == SyncResult::Conflict);
  CHECK(document->conflictVersion() == 3);
}

TEST_CASE("document sync: reload takes the file and clears the history, keep mine acknowledges and asks again for the next change") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(7));
  Everything other;
  other.i32 = 5;
  REQUIRE(document->sync(other, 2) == SyncResult::Conflict);
  document->resolveReload(other, 2);
  CHECK(document->get<Everything>().i32 == 5);
  CHECK_FALSE(document->conflict());
  CHECK_FALSE(document->dirty());
  CHECK_FALSE(document->canUndo());
  CHECK(document->baseVersion() == 2);

  document->set(path("$.i32"), Value::integer(9));
  other.i32 = 6;
  REQUIRE(document->sync(other, 3) == SyncResult::Conflict);
  document->resolveKeepMine();
  CHECK_FALSE(document->conflict());
  CHECK(document->get<Everything>().i32 == 9);
  CHECK(document->dirty());
  CHECK(document->baseVersion() == 3);
  CHECK(document->sync(other, 3) == SyncResult::Unchanged);
  other.i32 = 8;
  CHECK(document->sync(other, 4) == SyncResult::Conflict); // a further change on disk is a new question
}

TEST_CASE("document sync: a conflict goes away when the file comes to hold what the copy holds, or the copy goes back to clean") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(7));
  Everything other;
  other.i32 = 5;
  REQUIRE(document->sync(other, 2) == SyncResult::Conflict);
  Everything same;
  same.i32 = 7;
  CHECK(document->sync(same, 3) == SyncResult::Adopted);
  CHECK_FALSE(document->conflict());

  auto second = makeDoc({}, 1);
  second->set(path("$.i32"), Value::integer(7));
  REQUIRE(second->sync(other, 2) == SyncResult::Conflict);
  second->undo(); // back to what was loaded: nothing unsaved is left to lose
  CHECK(second->sync(other, 2) == SyncResult::Replaced);
  CHECK(second->get<Everything>().i32 == 5);
  CHECK_FALSE(second->conflict());
}

TEST_CASE("document sync: a gesture in progress with changes makes the copy dirty, so a change on disk is a conflict") {
  auto document = makeDoc({}, 1);
  document->beginGesture();
  document->set(path("$.i32"), Value::integer(7));
  Everything other;
  other.i32 = 5;
  CHECK(document->sync(other, 2) == SyncResult::Conflict);
  CHECK(document->get<Everything>().i32 == 7);
}

// ---- What the mutation pass found that nothing had looked at ----------------------------------------------------------------------------------

TEST_CASE("document: a refused set says what the reader said, and says how many more were wrong") {
  auto document = makeDoc();
  SetOutcome const one = document->set(path("$.i32"), Value::string("not a number"));
  REQUIRE_FALSE(one.applied);
  CHECK(one.message.find("was refused") == std::string::npos); // the generic sentence is for a refusal that gave no reason
  CHECK(one.message.find("(and") == std::string::npos);

  Value::Object patch;
  patch.add("item", Value::integer(5)); // not a string
  patch.add("count", Value::string("many"));
  SetOutcome const two = document->set(path("$.stack"), Value::object(std::move(patch)));
  REQUIRE_FALSE(two.applied);
  CHECK(two.message.find("$.stack") != std::string::npos);
  CHECK(two.message.find("(and 1 more)") != std::string::npos);
  CHECK(document->lastRefusal() == two.message);
}

TEST_CASE("document: a gesture without a name of its own takes the name of the set, and one with a name keeps it") {
  auto document = makeDoc();
  document->beginGesture();
  document->set(path("$.i32"), Value::integer(1), "Set count");
  document->set(path("$.i32"), Value::integer(2), "Set count again");
  CHECK(document->undoLabel() == "Set count"); // the first set names the entry, while it is still open
  document->endGesture();
  CHECK(document->undoLabel() == "Set count");

  document->beginGesture("Drag");
  document->set(path("$.i32"), Value::integer(3), "Set count");
  document->endGesture();
  CHECK(document->undoLabel() == "Drag");

  document->beginGesture();
  document->set(path("$.u8"), Value::integer(1)); // no name anywhere: the path
  document->endGesture();
  CHECK(document->undoLabel() == "$.u8");
}

TEST_CASE("document: redo is not named while a gesture is going on, since it is not offered") {
  auto document = makeDoc();
  document->set(path("$.i32"), Value::integer(1), "Set count");
  REQUIRE(document->undo());
  CHECK(document->redoLabel() == "Set count");
  document->beginGesture();
  CHECK(document->redoLabel().empty());
  CHECK_FALSE(document->canRedo());
  document->endGesture();
  CHECK(document->redoLabel() == "Set count");
}

TEST_CASE("document: the text of a save ends with one line end, whatever the value") {
  auto document = makeDoc();
  auto snapshot = document->prepareSave();
  REQUIRE(snapshot.has_value());
  REQUIRE(snapshot->text.size() > 2);
  CHECK(snapshot->text.back() == '\n');
  CHECK(snapshot->text[snapshot->text.size() - 2] != '\n');
}

TEST_CASE("document: a save that finishes after more edits makes clean the state it was made of, not the one the copy is in by then") {
  auto document = makeDoc();
  document->set(path("$.i32"), Value::integer(1));
  auto snapshot = document->prepareSave(); // handed to a job...
  REQUIRE(snapshot.has_value());
  document->set(path("$.i32"), Value::integer(2)); // ...and the person goes on
  document->markSaved(*snapshot);
  CHECK(document->dirty()); // what is in the file is not what is in the window
  document->undo();
  CHECK_FALSE(document->dirty());
  document->redo();
  CHECK(document->dirty());
}

namespace {

/** A document that has made `count` saves, each of another value (1 to count), and the copy of what each held. */
std::unique_ptr<Document> savedTimes(int count, std::vector<Everything> &saves) {
  auto document = makeDoc({}, 1);
  for (int i = 1; i <= count; ++i) {
    document->set(path("$.i32"), Value::integer(i));
    saves.push_back(document->get<Everything>());
    document->markSaved(*document->prepareSave());
  }
  return document;
}

} // namespace

TEST_CASE("document sync: the last eight saves are known to be ours, and a ninth makes the first forgotten") {
  std::vector<Everything> saves;
  auto eight = savedTimes(8, saves);
  CHECK(eight->sync(saves.front(), 2) == SyncResult::Adopted); // eight are remembered, the oldest included
  CHECK(eight->get<Everything>().i32 == 8);

  saves.clear();
  auto nine = savedTimes(9, saves);
  CHECK(nine->sync(saves.back(), 2) == SyncResult::Adopted); // the newest is always remembered
  CHECK(nine->get<Everything>().i32 == 9);

  saves.clear();
  auto forgotten = savedTimes(9, saves);
  CHECK(forgotten->sync(saves.front(), 2) == SyncResult::Replaced); // the first is not ours any more: the copy is clean, so the file wins
  CHECK(forgotten->get<Everything>().i32 == 1);
}

TEST_CASE("document sync: a save that was recognized and the ones before it are forgotten, so the same text later is somebody else's") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(1));
  Everything const first = document->get<Everything>();
  document->markSaved(*document->prepareSave());
  document->set(path("$.i32"), Value::integer(2));
  Everything const second = document->get<Everything>();
  document->markSaved(*document->prepareSave());
  REQUIRE(document->sync(second, 2) == SyncResult::Adopted);
  CHECK(document->sync(first, 3) == SyncResult::Replaced); // the file went back to an old save: not ours coming back
  CHECK(document->get<Everything>().i32 == 1);
}

TEST_CASE("document sync: our own save coming back ends a conflict that somebody else's change had started") {
  auto document = makeDoc({}, 1);
  document->set(path("$.i32"), Value::integer(1));
  Everything const saved = document->get<Everything>();
  document->markSaved(*document->prepareSave());
  document->set(path("$.i32"), Value::integer(2)); // unsaved
  Everything other;
  other.i32 = 9;
  REQUIRE(document->sync(other, 2) == SyncResult::Conflict);
  REQUIRE(document->conflict());
  CHECK(document->sync(saved, 3) == SyncResult::Adopted); // the file now holds our save
  CHECK_FALSE(document->conflict());
  CHECK(document->baseVersion() == 3);
  CHECK(document->get<Everything>().i32 == 2);
}

TEST_CASE("document sync: a save of ours is forgotten when the file is replaced by somebody else's text, or the copy is reloaded") {
  Everything other;
  other.i32 = 5;
  {
    auto document = makeDoc({}, 1);
    document->set(path("$.i32"), Value::integer(1));
    Everything const saved = document->get<Everything>();
    document->markSaved(*document->prepareSave());
    REQUIRE(document->sync(other, 2) == SyncResult::Replaced);
    CHECK(document->sync(saved, 3) == SyncResult::Replaced); // not ours any more: the file went back, and the copy follows it
    CHECK(document->get<Everything>().i32 == 1);
  }
  {
    auto document = makeDoc({}, 1);
    document->set(path("$.i32"), Value::integer(1));
    Everything const saved = document->get<Everything>();
    document->markSaved(*document->prepareSave());
    document->resolveReload(other, 2);
    CHECK(document->get<Everything>().i32 == 5);
    CHECK(document->sync(saved, 3) == SyncResult::Replaced);
    CHECK(document->get<Everything>().i32 == 1);
  }
}

TEST_CASE("document sync: a gesture that came back to where it began does not outlive the replacement of the copy under it") {
  Everything other;
  other.i32 = 9;
  for (bool reload : {false, true}) {
    INFO((reload ? "reload" : "replace"));
    auto document = makeDoc({}, 1);
    document->beginGesture();
    document->set(path("$.i32"), Value::integer(5));
    document->set(path("$.i32"), Value::integer(0)); // back where it began: the gesture holds nothing, so the copy is clean
    REQUIRE_FALSE(document->dirty());
    if (reload) {
      document->resolveReload(other, 2);
    } else {
      REQUIRE(document->sync(other, 2) == SyncResult::Replaced);
    }
    document->set(path("$.i32"), Value::integer(7)); // the same gesture, the same place, another copy
    document->endGesture();
    REQUIRE(document->undo());
    CHECK(document->get<Everything>().i32 == 9); // the entry began from the file's value
  }
}

TEST_CASE("document: a reload goes up one revision, since the program that polls it has to rebuild") {
  auto document = makeDoc({}, 1);
  Everything other;
  other.i32 = 5;
  std::uint64_t const before = document->revision();
  document->resolveReload(other, 2);
  CHECK(document->revision() == before + 1);
}

TEST_CASE("document: an undo or a redo that the value no longer accepts says so, changes nothing and clears the history") {
  for (bool undo : {true, false}) {
    INFO((undo ? "undo" : "redo"));
    auto document = makeDoc({}, 1);
    Value::Array two;
    two.push_back(serialization::parseJson("{\"item\": \"a\", \"count\": 1}").value());
    two.push_back(serialization::parseJson("{\"item\": \"b\", \"count\": 2}").value());
    REQUIRE(document->set(path("$.stacks"), Value::array(std::move(two))).applied);
    REQUIRE(document->set(path("$.stacks[1].count"), Value::integer(9)).applied);
    if (!undo) {
      REQUIRE(document->undo());
    }
    // Something other than the document changes the value under it (it cannot happen through the document): the place of the edit is gone.
    const_cast<Everything &>(document->get<Everything>()).stacks.clear();
    std::uint64_t const revision = document->revision();
    bool const accepted = undo ? document->undo() : document->redo();
    CHECK_FALSE(accepted);
    CHECK(document->revision() == revision);
    CHECK_FALSE(document->lastRefusal().empty());
    CHECK_FALSE(document->canUndo());
    CHECK_FALSE(document->canRedo());
    CHECK(document->history().bytes() == 0);
  }
}

#ifndef NDEBUG
namespace {
std::atomic<int> assertionFailures{0};
void countFailure(assertion::Failure const &) { ++assertionFailures; }
} // namespace

TEST_CASE("document: another thread using it is caught in a build with assertions") {
  auto document = makeDoc();
  assertionFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  std::thread other([&] { document->set(path("$.i32"), Value::integer(1)); });
  other.join();
  CHECK(assertionFailures.load() >= 1);
  document->adoptCurrentThread();
  int const before = assertionFailures.load();
  document->set(path("$.i32"), Value::integer(2));
  CHECK(assertionFailures.load() == before);
}
#endif

// ---- Against a model ----------------------------------------------------------------------------------------------------------------------------

namespace {

struct Choice {
  Path where;
  Value what;
};

/** The place number `which` (0 to 9) and a value for it from a small set, so that a set of the very value the place holds comes up often. */
Choice randomChoice(math::Stream &rng, std::uint32_t which) {
  auto parse = [](char const *text) { return serialization::parseJson(text).value(); };
  switch (which) {
  case 0: return {path("$.flag"), Value::boolean(rng.below(2u) != 0)};
  case 1: return {path("$.i32"), Value::integer(static_cast<std::int64_t>(rng.below(4u)))};
  case 2: return {path("$.u8"), Value::integer(static_cast<std::int64_t>(rng.below(3u)))};
  case 3: return {path("$.f32"), Value::real(static_cast<double>(rng.below(3u)) * 0.5)};
  case 4: return {path("$.text"), Value::string(rng.below(2u) != 0 ? "a" : "b")};
  case 5: return {path("$.mode"), Value::string(rng.below(2u) != 0 ? "Fast" : "Off")};
  case 6: return {path("$.stack"), parse(rng.below(2u) != 0 ? "{\"item\": \"x\", \"count\": 2}" : "{\"count\": 5}")};
  case 7: return {path("$.position"), parse(rng.below(2u) != 0 ? "[1, 2, 3]" : "[0.5, 0, 0]")};
  case 8: return {path("$.counts"), parse(rng.below(2u) != 0 ? "{\"a\": 1}" : "{}")};
  default: return {path("$.maybe"), rng.below(2u) != 0 ? Value() : parse("{\"item\": \"m\"}")};
  }
}

/** What a person's undo history must do, written as plainly as possible: a list of whole states and a position in it. */
struct Model {
  std::vector<Everything> states{Everything{}};
  std::size_t index = 0;
  long saved = 0; // the state that is on disk, or -1 when it can no longer be reached
  Everything current;
  bool inGesture = false;

  bool changedInGesture() const { return written(current) != written(states[index]); }

  void commit() {
    if (written(current) == written(states[index])) {
      return;
    }
    states.resize(index + 1);
    if (saved > static_cast<long>(index)) {
      saved = -1;
    }
    states.push_back(current);
    ++index;
  }
  void set(Choice const &choice) {
    serialization::setValue(serialization::typeOf<Everything>(), &current, choice.where, choice.what);
    if (!inGesture) {
      commit();
    }
  }
  void endGesture() {
    commit();
    inGesture = false;
  }
  bool undo() {
    if (inGesture) {
      endGesture();
    }
    if (index == 0) {
      return false;
    }
    current = states[--index];
    return true;
  }
  bool redo() {
    if (inGesture || index + 1 >= states.size()) {
      return false;
    }
    current = states[++index];
    return true;
  }
  bool canUndo() const { return index > 0 || (inGesture && changedInGesture()); }
  bool canRedo() const { return !inGesture && index + 1 < states.size(); }
  bool dirty() const { return static_cast<long>(index) != saved || (inGesture && changedInGesture()); }
  void save() {
    if (inGesture) {
      endGesture();
    }
    saved = static_cast<long>(index);
  }
};

} // namespace

TEST_CASE("document: any run of sets, gestures, undos, redos and saves behaves as a list of whole states with a position in it") {
  for (std::uint64_t seed = 1; seed <= 40; ++seed) {
    math::Stream rng(seed, 77);
    auto document = makeDoc();
    Model model;
    std::uint32_t gestureWhich = 0;
    for (int step = 0; step < 120; ++step) {
      switch (rng.below(10u)) {
      case 0:
      case 1:
      case 2:
      case 3: {
        // A gesture is about one place: the place it began on.
        Choice const choice = randomChoice(rng, model.inGesture ? gestureWhich : rng.below(10u));
        document->set(choice.where, choice.what);
        model.set(choice);
        break;
      }
      case 4:
        if (!model.inGesture) {
          gestureWhich = rng.below(10u);
          document->beginGesture();
          model.inGesture = true;
        }
        break;
      case 5:
        document->endGesture();
        if (model.inGesture) {
          model.endGesture();
        }
        break;
      case 6:
      case 7:
        CHECK(document->undo() == model.undo());
        break;
      case 8:
        CHECK(document->redo() == model.redo());
        break;
      default:
        if (auto snapshot = document->prepareSave()) {
          document->markSaved(*snapshot);
          model.save();
        }
        break;
      }
      INFO("seed ", seed, " step ", step);
      REQUIRE(writtenDoc(*document) == written(model.current));
      REQUIRE(document->canUndo() == model.canUndo());
      REQUIRE(document->canRedo() == model.canRedo());
      REQUIRE(document->dirty() == model.dirty());
      REQUIRE(document->history().undoCount() == model.index);
      REQUIRE(document->history().redoCount() == model.states.size() - 1 - model.index);
      REQUIRE(document->inGesture() == model.inGesture);
    }
  }
}
