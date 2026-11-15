# ADR 013: Editing data in the engine: documents, an inspector made from reflection, and undo

Status: **proposed 2026-11-15; the four questions for the owner (section "Questions for the owner"), each with a recommendation
first, were taken as answered with the recommendations on 2026-11-15 ("all recommended"); coded, tested and mutation-tested the same
day (section "Result", at the end), not committed, never run in a window.** Everything below is **[P]**: the measurements are in, and
what no test shows (how a drag feels, whether the layout is good) is the owner's run of `Game.exe --scene`.
It is the first piece of phase 3 ("Editor and data model": an inspector from reflection, undo and redo, console, settings,
localization; a generation graph with a live preview). ADR 012 gave the editor what it stands on: an ImGui that is a pass of the
frame graph, engine-owned input with named actions (Ctrl+Z is a binding, not a key code), a viewer whose `widgets` hook is where a
window is drawn, and a scene file that reloads live. This record is the first thing that **changes data from inside the engine**
instead of reading it.

## Question

What does the engine need so that a person can select a piece of data (a scene, later a generation graph, a block's definition, a
component of an entity), **see every field of it with the units, ranges and flags its type declares, change one, see the result in the
running program at once, undo it and redo it, and keep it**, with **no per-type editor code** for any type that serialization can
describe, and **without breaking the live reload that the rest of the engine is built around**?

## What the rest of the engine asks of it

1. **The plan's own promise (section 3, the fourth thing the demo shows; section 6.8).** "Open the in-engine editor and change the generation parameters of an
   alien world; it regenerates in front of you." The editor is a docking one with "scene and world inspector from reflection,
   undo/redo". Phase 3's exit criterion is "change a parameter, see the terrain regenerate without a restart". There is no generator
   in this repository yet, so the stand-in that proves the mechanism is the one typed, live-reloading document that exists: the scene
   file of `Game --scene`.
2. **Everything goes through reflection (plan, section 4).** "Everything the editor, the save system, the mods and the hot reload
   touch goes through reflection and serialization." So an inspector is **one function of a descriptor**, not a window for each type,
   and a mod's type (declared by a mod later) is inspectable the day it can be serialized.
3. **Mods are a pillar.** What a mod defines can be edited with the same inspector, and what the editor saves is data in the layer
   system a mod already uses (the VFS's layers **[D]**): a file replaces the same path of a lower layer, nothing is deleted.
4. **Live reload (ADR 005).** A changed file replaces the resource in place and bumps its `version()`. An editor that edits a copy of the
   same data must say what happens when both change.
5. **One owner thread, no stall in a frame (ADRs 004 to 012).** Editing happens in the viewer's `widgets` hook on the owner thread; an
   edit costs microseconds and never waits for I/O; saving is a write on a background job.
6. **Tests that fail when the code is wrong (CLAUDE.md, "Testing").** The cause of silent bugs in an editor is the history: an undo
   that does not restore what it should, a redo after a new edit, a drag that makes 100 steps. Those are pure and must be tested
   headless, with a property test and a mutation pass, as every layer so far; the drawing is not (it is quicker to look at than to
   assert).

## What exists (read, 2026-11-15)

- **`getValue` and `setValue` by path** (`Core/Include/Serialization/Access.hpp`, ADR 003 "The leftovers", 31 tests and 103 deliberate
  breakages, all caught in the end). The header already says what it is for: "The editor's inspector changes one field at a time, and
  its undo stack keeps *an edit*: a path, the `Value` the place held and the `Value` it holds now." `setValue` returns `SetResult{previous,
  applied, report}`: **it hands back what the place held**, so setting it back is the undo, it is **all or nothing** (on any error the
  old value is read back), warnings leave it applied, a place whose old value cannot be written (a NaN, a live entity with no
  `ReferenceContext`) is refused "so this edit could not be undone", and **a sequence or a map is replaced whole** (to add or remove an
  element, set the container; the old one is what undo keeps).
- **The descriptors say what an inspector needs** (`Type.hpp`): the kind of every type (`Bool`, `Int`, `UInt`, `Float`, `String`, `Enum`
  with its names, `Struct`, `Sequence`, `FixedArray` (a `glm::vec3` is one), `Optional`, `Map`, `Entity`, `Asset`, `Blob`), the
  operations of containers (`SequenceOps`, `OptionalOps`, `MapOps`, `BlobOps`), and for each field `range` ("the range the inspector
  offers; reading does not enforce it"), `unit`, `tooltip` (**a key for the localized text, not the text**), `hidden`, `readOnly` and
  `color`. No inspector reads them yet.
- **A component is found by name** (`ecs::ComponentInfo`: `find`, `add`, `remove` and the descriptor); a pointer to a component "is valid
  until a component of this type is added or removed", so an edit must never keep one.
- **A resource's data is shared and read-only** (`ResourceCache`: "Data is shared and read-only, at a stable address until reloaded or
  freed"; `AssetResources<T>` reloads it in place when the asset's cooked result changes). **So the inspector cannot edit the loaded
  resource in place**: every other user of that `Ref` would see a half-edited value, and the next reload would silently throw the edit
  away.
- **The scene file is typed data that reloads live** (`game.Scene`, `.scene.json`, a `TypedJsonImporter`; `SceneView` decodes it and
  `SceneState::apply` rebuilds the world from it, keeping the last good scene when a build fails). It is written by hand and **carries
  comments** that explain its numbers, and `Value` keeps only the byte offset where a value began ("for messages only"), not where it
  ended: writing a changed document back through `dumpJson` loses every comment, and patching the original text needs spans that do not
  exist.
- **There is no write path in the virtual file system** ("Not there yet: writing (saves and the cooked cache own their writes)"). What
  exists is the write-to-a-temporary-name-then-rename that `saveSettings`, the cooked cache and the profiler's trace use. `vfs::Limits::trusted()`
  is documented as the limits "the base game and the editor's files are to use": **an editor layer was already anticipated.**
- **ImGui is on a frame** (ADR 012): docking is on, the layout is written to a file and read back, `DebugWindows` has three windows
  and `SceneView` has a hand-written one. The UI's capture flags block the game's input queries while a text box has the keyboard (which is
  what Ctrl+Z needs: inside a text box it is the box's own undo).
- **Bindings carry modifiers** (`input::keyBinding(Key, Modifiers)`), so `edit.undo` on Ctrl+Z is data like any other action.
- **The cvars** have their own text-based editing (`set(name, text, layer)` checks type and range; a `Changed` event is announced on the
  bus) and a `Meta` with the same notes: they are a second kind of editable thing, with a mechanism of their own. See "What is not in this
  record".

## The design

### A. A document is a working copy; the resource is never touched

An **`edit::Document`** is a value of a described type (`TypeDesc` + the object), owned by whoever opens it, with a **history** and a
**revision**: a number that goes up every time the value changes, whether by an edit, an undo, a redo or a revert. It is made from a typed
resource (`Document::fromResource(ref)` copies `T` out of the `Ref`, and remembers the resource's `version()` as its base) or from a
default `T` (a new file). Nothing outside it holds a pointer into the copy for longer than a call: a set on a sequence may reallocate it.

The program that owns the document **polls the revision**: `SceneView` keeps the number it last built from and, when the document's is
higher, runs the same `apply(SceneFile)` that a reload runs. **There are no callbacks**, as there are none in the cvars (a change is
announced as an event on the bus, and a cvar has no per-cvar callback), so a listener can neither run in the middle of an edit nor
throw through one. If `apply` fails (`buildWorld` refuses the file), the program keeps the last good derived state and shows the
reason, exactly as it does for a bad file on disk today; **the working copy may hold a state the program refuses, and the inspector
shows that message beside the document**. An editor that refused to let a value be wrong would not let a person pass through a wrong
value on the way to a right one (an axis of length zero between typing `0` and `3`).

A document is **owned by one thread** (`ENGINE_ASSERT`, `adoptCurrentThread()`), the thread of the viewer.

### B. An edit is a path and two values, and there is one way to write

```
struct Edit { Path path; Value before; Value after; std::string label; };
```

Every write to a document, whoever asks (the inspector, undo, redo, the console, later a script), is **`setValue(type, object, path,
after)`**. The `before` is what `setValue` returns as `previous`, so there is no separate read. **Undo is `setValue(path, before)`** and redo is
`setValue(path, after)`: one code path for doing, undoing and redoing, which is the one the tests and the mutation pass work on.

`History` (pure, in `Core`, `edit::History`) keeps two stacks. `push` clears the redo stack. An edit whose `before` equals its `after` (`Value`
equality is identity: `0.0` is not `-0.0`) is not recorded and does not bump the revision. A set that `setValue` refuses leaves the
document and the history as they were, and the refusal's message is what the inspector shows. **The history is bounded by bytes**
(it counts what it holds in a `memory::Category`, `editor.history`, ADR 004, and has a byte limit of its own, a number the coding
proposes): when it is over, the oldest edits are dropped and one line says so;
a dropped edit that was the document's last save point makes the document dirty for good. A document also has a **clean point** (the
position in the history where it was last saved or loaded): `dirty()` is "the position is not the clean point", so undoing back to it
shows the document clean again.

Containers cost what `setValue` costs: an edit that adds an element to a sequence of N structs keeps two copies of N elements as `Value`s.
For the scene file (tens of entries) that is nothing; for a 10,000-element sequence the coding **measures the bytes an edit holds**, and
the answer decides whether `Access.hpp` gets element-wise `insert` and `erase` (a bounded addition: `SequenceOps` has `resize` only, so
an insert in the middle needs a new operation on the sequence).
**Blobs are not edited here** (`getValue` of a 64 MiB blob copies it): they are shown by size, read-only.

### C. The gesture is the unit of undo

ImGui's drag and slider widgets report a change on every frame the mouse moves. If each were an entry, Ctrl+Z would undo one pixel of a
drag. **A gesture groups them**: the inspector calls `history.beginGesture(key)` when an item becomes active (`IsItemActivated`) and
`history.endGesture()` when it stops (`IsItemDeactivated`), and each set in between is applied at once (the program sees the value move) but
**recorded as one entry whose `before` is what the place held when the gesture began and whose `after` is what it held at the end**. A
text box commits on `IsItemDeactivatedAfterEdit`. A gesture that ends where it began records nothing. Time-based merging (two edits within
half a second are one) is not used: it makes the unit of undo depend on how fast a person is, and it cannot be tested without a clock.

### D. The inspector is a walker over (type, object); drawing is one of its visitors

`edit::walk(TypeDesc, object, Visitor&)` (pure, in `Core`, **no ImGui**) goes through a value by its descriptor and tells a visitor what to
show, in order: a *row* with a path, a label (the field's name), a widget kind, the notes (range, unit, tooltip key, flags) and the
value, and the structure around it (open a struct, open a sequence with its length, an optional that is present or not). It decides
**what is shown and how**, once:

| kind | widget | notes it follows |
|---|---|---|
| `Bool` | checkbox | |
| `Int`, `UInt` | drag, clamped to the type's width and to `range` | `unit` as a suffix |
| `Float` (`float`, `double`) | drag, in the type's own precision, clamped to `range` | `unit` as a suffix |
| `String` | text box, committed on deactivation | |
| `Enum` | combo of the enumerator names | |
| `Struct` | a tree node; fields in the struct's order | `hidden` skipped, `readOnly` drawn disabled |
| `FixedArray` of 3 or 4 floats | one row of drags, or a colour picker | `color` |
| `Sequence` | a node with its length; a row for each element, add, remove, move; **drawn through a clipper** (only the visible rows) | |
| `Optional` | a checkbox for "has a value", and the value under it | |
| `Map` | a node; a row for each entry; add by key, remove | |
| `Entity` | its number or `null`, read-only for now | |
| `Asset` | the path as text, with whether the asset database knows it | |
| `Blob` | its size, read-only | |

Two visitors exist: **`editor::ImGuiVisitor`** (in the `Editor` library, below: it draws, and **reports an edit as `(path, new Value)`**
to the document, never writing to memory itself) and a **text visitor** for tests (one line a row, with the path, the widget and the
notes). The walker and its golden text are what is tested; the ImGui drawing is a thin visitor over it. A widget that changes a value
makes the new `Value` with `toValue` of the one field and gives it to `Document::set(path, value)`: **a widget never writes to the object**, so
the history cannot be bypassed.

Labels are the field names as they are (`position`, `angle`): no prettifying is invented here. A tooltip is shown through a
**`Localizer`** interface that returns the key itself when there is no table (the whole of it until phase 3's localization record), so
the seam is there and nothing is stubbed in the types.

### E. Reload and the editor

Each frame the program calls `document.sync(resource)`. The cases:

- **The document is clean and the resource's version is higher than the base:** the copy is replaced, the history is cleared (its
  values are relative to an object that no longer exists), the revision goes up. This is today's hot reload, unchanged.
- **The resource's value equals the working copy** (a save of ours coming back through the asset database, or a person who made the
  same edit in a text editor): not a conflict. The base version is adopted and the document is clean.
- **The document is dirty and the file changed:** a **conflict** (question 2). The document does not change by itself; the inspector shows
  a banner, and the program keeps running on the working copy.

### F. Saving: the editor layer

**Save** writes the working copy as the canonical JSON that `TypedJsonImporter` already makes (`dumpJson`, every field, the struct's order, the
current `$version`) to the same virtual path **in a layer of its own**, `editor`, a folder in the state folder (`<state>/editor/`) mounted
on top of every other layer with `Limits::trusted()` (a small change in `Application`: its memory limit is the base game's, none). The
write is the temporary-name-and-rename one, on a Background job, and then `vfs.rescan()` and the asset database do what they do for any
changed file: the resource reloads, `sync` sees an equal value, the document is clean. **The hand-written source file in `Game/Resources`
is never touched**, so its comments survive; the saved file is data that the player of a game, a mod's author and the editor all know how
to load (it replaces the lower layer's file at the same path). **Revert** is deleting the editor layer's file. **Where the saved file goes
for a developer who wants the change in the repository** is the open half of question 1.

### G. Actions

`edit.undo` (Ctrl+Z), `edit.redo` (Ctrl+Y and Ctrl+Shift+Z) and `edit.save` (Ctrl+S) are registered by the editor with those defaults and are rebindable like
any other action (ADR 012). They act on **the focused document** (question 4). While a text box has the keyboard, the UI's capture flag
blocks them and ImGui's own text undo runs: the coding checks it. The same three are items of an `Edit` menu, with the label of the
edit that would be undone or redone.

### H. Where the code lives (question 3) and the first demonstration

- **`Core/Include/Edit/`, namespace `edit`:** `History`, `Document`, the walker `edit::walk` and its text visitor, the `Localizer`
  interface. No ImGui, no window, no GPU: tests run headless, and a script bridge or the console can use the same documents.
- **`Editor/` (L4), a library of its own over `Render` and `Core`:** `editor::Inspector` (the ImGui visitor, the window, the banners,
  the `Edit` menu, the actions). `Game` links it.
- **`Game --scene`** gets an **Inspector** window for `scenes/demo.scene.json`: select an object, change its `scale`, `tint` or `frame` and see
  the cube change; change a frame's `period` and watch the Earth's orbit change; undo it; save it; reload the file from outside and see
  the conflict banner. That is the exit criterion's mechanism, with the scene standing in for a generation graph.

## What is not in this record

- **A settings page for the cvars**, and cvars in the history. Cvars are edited as text through `set`, which already checks type and range
  and announces a change; the same history can hold their edits through a second kind of target. It is the next small record, after
  this mechanism has been used once.
- **The entity and component inspector.** The walker is the same, and `ComponentInfo` gives it a type and a pointer; but there is no
  world to inspect until phase 5, and **undoing the destruction of an entity is a problem of its own** (the new entity has another
  handle, and every later edit that names the old one has to be forwarded). Component edits and add and remove come then, with that
  design.
- **Text patching of the source file** (keeping comments and layout), which needs a span on `Value` and a writer that changes a part of
  a file. Its own record, if question 1's answer asks for it.
- **A generation graph editor** (nodes, wires, live preview): phase 3's other half, on top of this mechanism, which is what a node's
  parameters are edited with.
- **Localization**: the `Localizer` seam only. **Multi-selection editing, copy and paste of values between documents, search in the
  inspector, a gizmo in the viewport, drag and drop of assets into fields, a diff view of a document against its file.** Each is
  later, and none changes what is here.
- **Undo across documents and across a restart.** Histories live as long as their documents are open.

## Decisions (all [P])

1. A **document** is a working copy of a described value with a revision and a history; a loaded resource is never edited in place. The
   program polls the revision; there are no callbacks.
2. **One way to write:** every change is `setValue` by path, an edit is `{path, before, after}`, undo and redo are `setValue` with the other
   side; widgets only produce `(path, Value)`.
3. **The gesture is the unit of undo**; no-op edits are not recorded; a new edit clears redo; the history is bounded by a byte budget.
4. The inspector is **a walker over (type, object)** with an ImGui visitor and a text visitor; it follows the descriptor's notes and
   lets a document hold a state the program refuses, showing the program's message.
5. Saving, conflicts, the library split and the scope of undo are questions 1 to 4.

## Questions for the owner

**Answered 2026-11-15 by the owner: "all recommended".** So: (1) Save writes the working copy as canonical JSON into an `editor` layer
(`<state>/editor/`) mounted on top with trusted limits, and never touches the hand-written file; copying a change into the repository is
the owner's, and an "export next to the source" button or text patching that keeps comments are later records; (2) a file that changes
on disk under unsaved edits leaves the working copy alone and shows a banner with *Reload* and *Keep mine*; (3) the pure half
(`History`, `Document`, the walker, the `Localizer` interface) is in `Core/Include/Edit/` and the ImGui drawing is in a new `Editor`
library over `Render`; (4) Ctrl+Z, Ctrl+Y and Ctrl+S act on the focused document's own history. As in ADRs 011 and 012 these are the owner's
word on the choices; the design stays **[P]** until the measurements are in. The options are kept below as they were written.

1. **Where does Save write?** (a) **Into an `editor` layer** in the state folder, mounted on top, as canonical JSON, never touching the
   hand-written file (recommended): nothing you wrote is overwritten, the comments in `demo.scene.json` survive, the saved file is
   loaded by the same path as any mod's replacement, and a Revert is deleting a file; the cost is that **a saved change is not in the
   repository** until you copy it (an "Export next to the source" button is a small follow-up, and text patching that keeps comments is a
   record of its own). (b) **Overwrite the source file** in the base game's folder: the change is in your working tree and a diff, and
   **every comment in the file is lost on the first save** (`dumpJson` writes the data, not the text), and a mod's folder must never be
   written, so the rule needs a flag. (c) **No saving in this record** (edit, undo, revert only): the least code and the exit criterion
   is met, and an editor that cannot keep a change is a demo.
2. **When the file changes on disk while the document has unsaved edits, what happens?** (a) **The editor keeps the working copy and
   shows a banner with *Reload* (take the file, drop my edits) and *Keep mine*** (recommended): nothing is lost without a click, and it
   costs one banner and two buttons. (b) **The file wins**: the edits and the history are dropped with a line in the log; the least code
   and it matches "hot reload always wins", and a person who edited the inspector and a text editor at once loses the inspector's work.
   (c) **Merge by path** (apply my edits on top of the new file): the best result and a conflict policy for every path; not for year 1.
3. **Where does the code live?** (a) **The pure half in `Core` (`edit::History`, `Document`, `walk`) and the drawing in a new `Editor`
   library over `Render`** (recommended): the half where silent bugs live is tested and mutation-tested headless like every other layer,
   the console and a script can drive the same documents, and `Core` still links no ImGui (ADR 009); the cost is one more library and a
   CMake target. (b) **Everything in `Render/UI`**: no new target, and a history that needs a GPU library to be linked into a test, and
   the editor's code in the renderer. (c) **Everything in the new `Editor` library**: a clean L4, and the pure half cannot be used by
   `Core`'s console or a script bridge without depending upward.
4. **What does Ctrl+Z undo?** (a) **The focused document's history** (recommended): a reload or a close of one file cannot reach into
   another's, a reload clears only its own history, and it is what a person with two files open expects of a text editor. (b) **One stack
   for the whole editor**, in the order things were done (as some game editors do): one thing to learn, and an undo that can step into
   a document you are not looking at, and a reload that has to remove entries from the middle of it.

## What the coding has to show

- **The walker, pure:** a golden text of the rows for every `Kind` over the shared fixtures (`SerializationFixtures`), with `hidden`,
  `readOnly`, `range`, `unit`, `color`, an optional present and absent, an empty and a long sequence (the clipper's count), a map, a
  blob (size only) and an entity.
- **History, a property test and the specific cases:** random edits of random places of a random document (the tests already make
  random documents): **undo everything and the document equals the first; redo everything and it equals the last** (compared as the
  whole `Value`); a new edit after an undo clears redo; a gesture of 100 steps is one entry with the first `before` and the last
  `after`; a gesture that ends where it began records nothing; a no-op is not recorded and does not bump the revision; a refused set
  changes nothing; the byte budget drops the oldest and keeps the order of the rest; the clean point, dirty after undo past it and clean
  after redo back to it; a dropped clean point leaves the document dirty. A **control** that breaks `setValue`'s all-or-nothing rule must make
  the property test fail.
- **Documents and the asset database:** a document from a `Ref`; an edit bumps the revision; **Save, then the asset database's reload, then
  `sync`: the document is clean and the resource equals it**; the conflict banner's state and both answers; a reload while clean replaces
  the copy and clears the history; a state that the program refuses is kept in the document and the program keeps its last good world.
- **The ImGui half, scripted:** a headless context fed mouse events through the engine's own input (as ADR 012's text-box test does):
  dragging a field makes **one** history entry; a text box commits on deactivation; **Ctrl+Z inside a text box is the box's and does not
  reach the history**; a collapsed node draws no rows of what is inside it; an offscreen **image regression** of the inspector on a fixed
  document, tolerance two levels as the scene's.
- **Budgets, as numbers:** the CPU time of drawing the scene file's inspector (hundreds of rows) and a 100,000-element sequence
  through the clipper; the bytes an edit holds for the scene and for a 10,000-element sequence (the number that decides the element-wise
  edit of section B); the time of an undo.
- **A mutation pass** over `Edit/`, with the survivors listed as in every record. **What no test shows, and the record says so:** how it
  feels to drag a field, whether the layout is good, and the look of a window.

## Consequences and costs

- **`Core` gains `Edit/`** (an estimate: about 900 lines with the visitor and the fixtures); **a new `Editor` library** (about 500 lines);
  `Application` mounts an `editor` layer and treats it as trusted (a small, tested change: the asset database's per-layer memory limit
  is decided by the layer's name today); `Game` gains an Inspector window and the `Edit` menu.
- **The inspector's quality is the descriptors' quality.** A field with no `range` drags with no limits, a vector that is a colour and
  is not marked `color` is three numbers, and a field a person should not touch and is not `readOnly` is editable. The types in
  `Game` and `Core` get their notes in the same piece of work: a cost that is paid once, in the place that knows.
- **A saved file is a second copy of the truth** (question 1, answer a). The asset database is what keeps it honest: the editor layer's
  file is an ordinary layer's file, so the resource is the one a game would load, and "where did this value come from" is answered by
  `layersOf(path)`, which the console can print.
- **Undo is bounded by memory, not by a count**, and a long session drops its oldest edits with a line in the log. A limit on bytes
  is a thing a person can reason about; a count of 100 is not (an edit of a big sequence is not an edit of a bool).
- **The scene, and later the generator, must be rebuildable from a value at any frame.** `SceneState::apply` is already; a generator that
  can regenerate a planet on a changed parameter without a restart is what phase 3's exit criterion needs of it, and what this
  mechanism will show first when it exists.

## Result

Coded, tested and mutation-tested on 2026-11-15 on the owner's "code it", in the order of section H: the pure half, the editor layer, the
drawn half, the scene. Nothing here was run in a window.

**What was written.** `Core/Include/Edit/` and `Core/Src/Edit/` (1,431 lines with the headers): `History` (two stacks bounded by bytes, a
clean state, the oldest edits dropped), `Document` (the working copy, `set`, gestures, `undo` and `redo`, `prepareSave` and `markSaved`,
`sync`, `resolveReload` and `resolveKeepMine`), the walker in `Walk` (`Visitor`, `Widget`, `defaultValue`, `dumpRows`), `LayerFile`
(`editorLayerDirectory`, `layerFilePath`, `saveToLayer`) and `Localizer`. `app::Application` gained `mountEditorLayer()`,
`editorLayerDirectory()` and `rescanFiles()` (the console's `assets rescan`, factored out). `Editor/` (1,387 lines): `editor::Inspector`
(the ImGui visitor) and `editor::Workspace` (the windows, the Edit menu, the banner, the toolbar, the three actions and the save job).
`Game --scene` has an Inspector window for `scenes/demo.scene.json`: `SceneView` keeps the working copy, calls `sync` once a frame, rebuilds
the scene from the document's revision, and its destructor waits for a save that was asked for. The estimate in "Consequences and costs"
(900 and 500 lines) was low by half again; the headers' comments are a third of it.

**Tested.** `Tests/Edit/` 96 cases (`History` 21, `Document` 46, `LayerFile` 8, `Walk` 21), 9 of `Tests/App/ApplicationEditorLayerTests.cpp`,
and **`EditorTests` 54 cases and 613 assertions, a headless ImGui context fed the mouse and the keyboard** (the inspector's own `onItem` says
where each item was drawn, so no test depends on the font or the layout). The 1,751 CTest entries of Debug (no GPU, no golden) and the
1,752 of Release (no GPU) pass from the same configure under `-Werror`; `game_scene_check` is one of them. The 17 new or changed `.cpp`
pass `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers under `-Werror`. `RenderGpuTests` were not run: nothing in `Render`
changed. Of what "What the coding has to show" asked for: the golden text of the walker over every kind, a model-based test of the document (any
run of sets, gestures, undos, redos and saves behaves as a list of whole states with a position in it), the clean point and the dropped
clean point, Save then reload then `sync` (the document is clean and the resource equals it), the conflict and its two answers, a drag
that is one entry, a text box that commits when it is left, Ctrl+Z inside a text box that is the box's, a closed node that draws nothing of
what is inside it, and the budgets below. **Not done:** the offscreen image regression of the inspector (the headless context draws no
pixels; the rectangles stand in for it) and the control that breaks `setValue`'s all-or-nothing rule under the property test (the mutation
pass breaks it instead and the tests see it).

**Measured** (Release, this machine, a headless ImGui context with no renderer, three runs; the numbers are the CPU's, the GPU draws
nothing here):

| what | result |
|---|---|
| an empty window, one UI frame | 1.7 to 2.8 µs |
| the scene file's inspector as it opens (28 rows) | 40 to 57 µs a frame, 40 to 55 over the empty window |
| a page of 100 rows (floats in a sequence of 100 or of 100,000) | 126 to 187 µs a frame, 1.2 to 1.8 µs a row |
| a page of 500 rows | 0.90 to 0.95 ms a frame, 1.8 to 1.9 µs a row |
| one edit of a position in the scene | holds 871 bytes; undo 1.0 to 1.6 µs, redo 0.6 to 0.7 µs |
| adding one element to a sequence of 10,000 floats | the history holds **1,280,451 bytes** (two copies of 10,000 `Value`s); undo 0.82 to 0.90 ms, redo 0.76 to 0.84 ms |
| an edit of one element of that sequence | holds 427 bytes |

**Where the code differs from the record, and what the measurements decided.**

1. **Pages, not a clipper.** A sequence is drawn a page at a time (`InspectorOptions::rowsPerPage`, 100 by default, with Previous and Next, and
   the page that holds a new element shown when one is added). ImGui's `ListClipper` needs the rows to have one height and a known count;
   the walker's rows are nodes, controls and fields. The cost of a frame is the page, whatever the length: 100,000 elements cost what 100
   do, and a page of 500 is five times as much. **[P]**
2. **Element-wise `insert` and `erase` are not added.** Adding to or removing from a sequence is an edit of the whole sequence, as section B
   allowed. At 1.28 MB for a sequence of 10,000 numbers, the default budget of 32 MiB holds 26 such edits, a scene's sequence of tens of
   entries costs 871 bytes, and nothing authored by hand has 10,000 elements and a page of 100 to show it. The operation is for the first
   document that needs it (a generation graph, a big table). **[P]**
3. **Our own save is recognized by value.** The record said "the resource's value equals the working copy". A save comes back through the
   asset database after a person may have edited again, so `Document` keeps the written value of its last eight saves
   (`SaveSnapshot::value`, `maxPendingSaves`) and `sync` says `Adopted` when the file holds one of them (the ones before it are forgotten); only
   a value that is none of them is somebody else's change. `SyncResult` is `Unchanged`, `Replaced`, `Adopted` or `Conflict`, and a conflict is
   asked once for each version of the file.
4. **The shortcuts read the bindings raw.** `ActionMap::pressed` asks the UI's capture flag, which ImGui raises whenever a window has the
   navigation focus, and a clicked inspector always has it: Ctrl+Z would never have worked there. The workspace asks for what really takes the
   keys: a game that has the cursor, a text box (`WantTextInput`) and an item being held (`IsAnyItemActive`). Ctrl+Shift+Z is also Ctrl+Z
   held with another key: redo wins.
5. **The walker gained hooks:** `window` (the page to show, and what a visitor that shows all of it says), `truncated` (how many rows a window
   left out), and a depth limit that gives a group as a leaf. **`defaultValue(type)`** is what a new element or a new optional holds.
   **The script hook is `InspectorOptions::onItem`**, with the items named by path and a suffix (`$.items[1]#remove`, `$.tags#key`,
   `$.model#unknown`); the workspace's are `reload`, `keep-mine`, `toolbar.*`, `menu.*` and `menu.inspect.<n>`.
6. **A save is a job that finishes in a frame's `update()`.** `Workspace::save` makes the snapshot on the owner thread, `saveToLayer` writes it
   on a Background job (`editor save`), and the frame that sees it done marks the document clean **at the state the snapshot was made of**,
   not the one it is in by then, so an edit made while the save ran keeps the document dirty (tested), and rescans the files so that the asset
   database reimports the saved file. `Workspace::focus` also asks ImGui to focus the window, so that the document and the window never
   disagree.
7. **No program passes the history a `memory::Category` yet** (the option and its counting are written and tested); the scene's history is a
   few kilobytes.

**Found by running it, which no reading showed.**
- ImGui raises its keyboard flag over a clicked window, so the action map's own query never fires there (item 4 above).
- **An open menu takes the first click on another window for itself**, and a click on a menu item that is off leaves the menu open. The
  mutation pass found it: a test that clicked the toolbar's Save with the Edit menu still open tested nothing, and the mutant that took the
  button's enabled test out survived until the test closed the menu first.
- The colour picker is drawn with ImGui's `Float` flag, and a test pins that dragging one component leaves the others exactly what they were
  (0.5 stays 0.5, not a byte's rounding of it).
- The window's title (the document's name, a star while it has unsaved edits, and the id after `###` that keeps the window when the title
  changes) is a function, `Workspace::windowTitle`, so that a test can read it; nothing in the headless context shows the drawn title.

**Mutation testing** (operator and line mutants in code only, one build and one run of the oracle for each, 4 to 8 s a mutant).
- **`Core/Src/Edit/` and the Application's editor layer: 287 deliberate breakages, 276 caught and 11 that cannot be told apart.** The first
  pass of 290 caught 215, **11 did not compile** under `-Werror` (an unused variable: rewritten so that the condition keeps it used, then all
  caught) and 64 survived: **50 were gaps in the tests** (the edge of each byte count and of the budget, the label of an undo, the order of the
  pending saves, the text of a refusal, the window of a long sequence, an unsigned number of the full width, the default value of each kind,
  an editor layer that has no limit on the depth of a file or on the size of its assets, an empty path), closed by new cases (the rerun of
  these 61 mutants, the 11 rewritten ones among them, caught all 61), and **2 were dead lines** (`gesture_ = Gesture{}` in `beginGesture`, which
  `endGesture` already does, and `gestureLabel_.clear()` in `endGesture`, which `beginGesture` overwrites): removed from `Document.cpp`, and
  with a third mutant they left the list (290 to 287). **The 11 left**: the empty-undo test in the budget loop (the loop
  stops at zero bytes first), `endGesture` with no gesture open (`closeGesture` does nothing then), the final newline of a save (the writer
  ends its text with one already), the early return of `sync` for a conflict already asked (with no conflict open the remembered version is never above the base, and the first early return has refused such a version),
  the end of the loop over a virtual path's names (a path that ends in `/` is refused before it), the removal of the temporary file after a
  write that fails (it needs a disk that fills), the "N errors" text of a refusal that lists none and the fallback text of a refusal with
  no report (`setValue` always puts an error in the report), the sign of an unsigned byte read back through a signed type, the count in the
  dump's "left out" line when a window starts at zero, and the empty enumeration's default (an enum with no values cannot be described).
- **`Editor/Src/` (`Workspace.cpp`, `Inspector.cpp`): 156 deliberate breakages, 130 caught and 26 that cannot be told apart.** The first pass
  of 153 caught 74 (**12 did not compile** and were rewritten; most of the others were gaps, closed by new cases: a document added twice, the
  shortcuts while an item is held or the game has the cursor, the saves a frame installs by itself, Redo and Save in the menu and the state of
  Save, a document with no path, the page after Reload, focus by a click and the close button, a gesture open when its window goes away, the
  integer range and the speed of a drag, a document that is a number or an optional, a read-only sequence and map, a page count that fills its
  pages exactly, the label of each change, the count of edits a frame makes, what `reset` forgets, the unknown-asset marker and the colour
  picker). **The 26 left:** 5 of `Workspace` (the removal of a document that is not there, `WantTextInput` beside `IsAnyItemActive` which is true
  whenever it is, the busy test of two buttons that `beginSave` repeats, the focus flags for child windows that the inspector does not make) and
  21 of `Inspector`: **display only**, since nothing reports it and no test reads a font (the `%` of a unit, the space before a unit, the format
  of a float and of an unsigned number, the count in a node's text, the entity's "null", the alpha box of a colour, the highlighted entry of a
  combo), **unreachable** (a drag's non-finite guard, a vector of no components, the minimum of an integer type, a reversed range that falls
  to the empty one, an element row whose parent is not the sequence, an absent optional's balanced tree), **the same thing twice** (a checkbox as
  a gesture that opens and closes in one frame, the end of a gesture with none open, an empty asset path as `null` or as `""`, the cleanup of a
  box left without an edit, the page past the last that is clamped next frame, and the two guards against a key that is already in a map, each
  equivalent alone).

**Not shown.** A window: how a drag feels, the layout, the look of the banner and the menu, dragging a window by its title, the F1 gate and
Ctrl+S in the real viewer (the owner's `Game.exe --scene`). The offscreen image regression of the inspector. `RenderGpuTests` (nothing in
`Render` changed). Anything on Linux beyond the syntax check of the 17 files. A mutation pass of `Game/Src/Scene*.cpp`'s editor glue (a
`--scene-check` has 103 more lines for it and is the only test).

**What this changes in the plan.** Phase 3's first piece exists and is measured: a person can open the scene file, change a value, see the world
change in the frame that follows, undo it, save it, and the saved file is what the next run loads. What it does not have is the second
document type; the generation graph's parameters are the first thing that will use it, and the cvars' settings page is the next small record.
