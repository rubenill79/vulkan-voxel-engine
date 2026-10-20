# ADR 006: Components by name, references in data, world snapshots and deferred commands

Status: the design below is **[P]**. On 2026-10-19 the owner said "code it" after the proposal and its two questions, which
were taken as answered with the recommendations (so they are **[P]** with the owner's word, and can be reopened on request):
**an entity inside a file is a file-local number, remapped on load**, and **the ECS keeps one sparse set for each component
type, with A5's wording corrected, until a measurement says otherwise**. **Written (2026-10-19):** the component registry, the
`Entity` and `Asset` kinds of the type descriptors, the snapshot of a set of entities to and from a `Value`, `assets::AssetRef<T>`
and `AssetResources<T>::acquire(AssetRef<T>)`, the deferred command buffer, and a fix that lets a struct with no members (a marker
component) be described. **Written on 2026-10-20 (section F):** keeping the components of a mod that is not installed, and a
JSON Schema of a snapshot. **Not written:** the binary format of a snapshot, a snapshot as an asset with an importer, parallel
iteration over views, archetypes, hooks on a component being added or removed. It settles the "entity, asset and blob kinds" gap that ADR 003 left (all but blobs) and the "deferred command buffer"
that the ECS documentation listed as missing.

## Question

How does code that does not know a component's C++ type (the editor's inspector, a save file, a mod's data, a script) read,
write, add and remove components; how does a data file refer to an entity inside it or to an asset outside it; and how does a
system change the components of the entities it is walking?

## What the rest of the engine asks of it

1. **A component has a stable name** (`game.Health`, `somemod:Furnace`) that a file and a mod use; the same name is the same
   component from one run to the next, whatever the C++ type is called (ADR 003).
2. **By-name access** to a component of any registered type, without the type: find it on an entity, add a default one, remove
   it. This is the whole surface the inspector (phase 3), saves (phase 5) and mod data (phase 7) need from the ECS.
3. **Entities refer to entities** (a turret's target, a belt's next belt). The handle in memory is an index and a generation
   that mean nothing in another run, so a file cannot hold it as it is.
4. **Data refers to assets**: a block names its texture, a recipe its icon, by the virtual path, which is what ids are made
   from (ADR 005) and what a mod replaces. Something must be able to list what a document refers to.
5. **A bad file is an error with a place, never a crash and never half a world**: loading is all or nothing, and the error is
   `file:line:column`.
6. **Determinism** (ADR 002): saving the same world twice gives the same text; saving, loading and saving again gives the same
   text, so a snapshot can be hashed and compared.
7. **Changing components while walking a view** (a system that destroys the entities that died, or adds a component to those it
   just found) is the commonest thing a system does, and the ECS forbids it (debug builds assert): there has to be a way to
   record the changes and apply them after the loop.

## The design

### A. Components by name: `ecs::ComponentRegistry`

Made by the application beside the `serialization::TypeRegistry` it is given (no global). `add<T>()` registers a component type:
`T` must be a described struct (`ENGINE_TYPE`), default constructible and nothrow movable (the ECS's own rule), and its stable name
becomes the component's name. It registers `T` with the `TypeRegistry` too (all or nothing: a name used by two types, a bad field,
refuse it and say why on the log channel `serialization`), so reading can find migrations. Adding the same type again is fine.
For each type it keeps a `ComponentInfo`: the name, the descriptor, and four function pointers made when the type was still known
(find on an entity, find const, add a default-made component, remove): the same style as the descriptors' container operations.
`find(name)`, `find<T>()` and `all()` (sorted by name, so nothing depends on the order of registration).

Adding a component by name makes a default one (the struct's default member initialisers) and returns a pointer to it for the
caller to fill, usually by reading a `Value` into it with the descriptor: the one walker does every kind of value.

### B. Two new kinds of descriptor

**`Kind::Entity`**: a handle of 64 bits, `(generation << 32) | index`, the low half all ones being the null handle. `ecs::Entity`
is described by a `Leaf` in `ECS/EntityType.hpp` (a header of its own, so that `Entity.hpp` stays free of the serialization layer),
with a `static_assert` of the layout. In a `Value` a null handle is `null` and any other
is a whole number: the entity's number **in the document**. Making that number (writing) and finding the entity it stands for
(reading) is not the walker's business, so both options structs take a `serialization::ReferenceContext *` (`Reference.hpp`): a
small interface with `writeEntity(handle)`, which returns a number, or nothing (write `null`), or the reason it cannot be
written; `readEntity(number)`, which returns a handle or the reason there is none; and `noteAsset(path)`. With no context, a
non-null entity is an error both ways ("refers to an entity, and there is no document to count them in"). So a described struct
that holds an `Entity` can be written and read on its own only when its fields are null, and in a snapshot it always has a context.

**`Kind::Asset`**: stored as a `std::string` that is the virtual path; in a `Value` the path as a string, and an empty path as
`null`. `assets::AssetRef<T>` (`Assets/AssetRef.hpp`) is the type a component holds: a struct with the one string `path`
(T is a label that says what is expected there, never used, so it may be an incomplete type), described by a `Leaf`. The walker
does not check the path (the VFS's rules and the existence of the file are the VFS's and the database's): it tells the context
(`noteAsset`) so that the snapshot collects them. `AssetResources<T>::acquire(AssetRef<T> const &)` is `acquire(ref.path)`; an
empty reference gives the `Failed` resource of a path with no asset.

### C. The snapshot: `ecs::saveSnapshot` and `ecs::loadSnapshot` (`Snapshot.hpp`)

A snapshot is a `Value` (text goes through `Json.hpp`, as everywhere):

```json
{
  "$version": 1,
  "entities": [
    { "game.Health": {"$version": 1, "hp": 10}, "game.Target": {"$version": 1, "who": 1} },
    { "game.Position": {"$version": 1, "x": 2.5, "y": 0.0} }
  ],
  "assets": ["Textures/stone.png"]
}
```

An entity is an object whose keys are component names, sorted by name, and whose values are the components as the walker writes
them (each with its own `$version`, so each component migrates by itself). **An entity's number in the document is its position
in the array.** `"assets"` is the sorted, unique list of the asset paths any component refers to, there for tools that do not
have the component types (a validator, the asset pipeline) and left out when empty.

*Saving* takes a list of entities (or every live entity, in slot order). An entity in a component's reference that is **not in the
list and alive** is an error (the document would have lost it); one that is **dead** (a stale handle: its target was destroyed)
is written as `null`, since it already refers to nothing. The same entity twice in the list, or a dead or null one, is an error.
Nothing is written for a component type that is not registered: the registry decides what a snapshot holds.

*Loading* is **all or nothing**. It checks the shape, makes one live entity for every entry of `"entities"` (so a reference may
point forward), reads each component into a default one added by name, and, if any error was found, destroys what it made and
returns the report with no entity. A warning (an unknown key, a field that was dropped) leaves it loaded. A component name that
is not registered is an error, or a warning and a skip with `LoadOptions::unknownComponents`. The result is the live entity of
each document number (so the caller finds the root it wants), the asset paths collected while reading, and the report; the
paths of the issues are whole (`$.entities[3]["game.Target"].who`), the offsets are those of the text.

Loading adds to the registry: it never clears it, and entities made by a load have handles of this run (the file's numbers are
discarded). **Round trip:** saving a world, loading it into an empty registry and saving it again gives the same text (the
entities of the second world fill slots 0 to N-1 in document order, and they are saved in slot order).

### D. The deferred command buffer: `ecs::CommandBuffer`

A list of changes recorded while a view is walked and applied after the loop: `destroy(entity)`, `set<T>(entity, component)` (adds
the component, or replaces the one the entity has) and `remove<T>(entity)`. `apply(registry)` runs them in the order they were
recorded and empties the buffer; a command on an entity that is no longer alive is skipped and counted, which is what a system
that records `destroy` for an entity another system also destroyed needs. One buffer for each thread that records; not thread
safe. There is **no `create`**: making an entity is allowed while a view is being walked (the view reads the entity table by
index), so a system makes its entities directly and records the components it gives them.

### E. A struct with no members can be described

A marker component (`Selected`, `Player`) has no fields, and `ENGINE_TYPE` made a zero-length array of them, which C++ does not
have. The macro now puts a placeholder first and takes the fields from the second entry on (`StructDesc::fields` is unchanged).

### F. Components of a mod that is not installed (2026-10-20): `ecs::KeptComponents`

ADR 003's question 2 was decided: a world played without a mod that put components on its entities keeps them, as opaque
`Value`s, and writes them back, so that enabling the mod again loses nothing. The snapshot is where that happens.

- **`LoadOptions::kept`** (a `KeptComponents *`, null by default): a component whose name is a mod's (`isModNamespaced`: a
  prefix, a colon and a name, in the characters of a stable name) and that has no registered type is neither an error nor
  skipped. Its `Value` is added to the table for the entity made for it, with that entity's number in the document
  (`KeptComponent{name, data, number}`), and `LoadResult::kept` counts them. A name without a colon (`test.Nope`) is still an
  unknown component and follows `unknownComponents`: a typo in an engine component's name is a mistake, not a mod. **The table
  is changed only if the whole load succeeds**, as the registry is, and one line on the channel `ecs.snapshot` says what was
  kept and of which mods ("kept 2 component(s) of mods that are not installed (othermod, somemod); a save writes them back"),
  or nothing is said if nothing was kept.
- **`SaveOptions::kept`** (a `KeptComponents const *`) writes them back among the entity's own components, sorted by name, so
  a world with kept data saves to the very `Value` it was read from (tested through the text, with 64-bit integers, the
  smallest integer, the smallest real, nested empty arrays and objects, and escapes). `saveSnapshot` takes `SaveOptions const &`
  as its last parameter in both overloads; the old calls compile unchanged.
- **The table is keyed by the entity's handle**, not by its number or its slot: the data of a destroyed entity is not written,
  and is never given to a new entity that takes the slot (`prune(registry)` forgets the data of dead entities; `forget(entity)`
  one entity's). It is the program's own table beside the registry and not a component, so nothing in the ECS knows about it and
  an entity with no kept data costs one hash lookup when saving.
- **The live component wins.** If an entity has a live component of the same name as a kept one (the mod was enabled after the
  load and the component added) the live one is written, the kept one is dropped, and a warning counts them. Loading the saved
  text with the mod's type registered reads the component as any other (tested: load without, save, load with, the fields are
  there).
- **The limit, stated:** the data is opaque, so the program cannot tell which numbers in it are entities, and a document numbers
  entities by position. If the world is saved with an entity in another position than the one it was read at (an entity before
  it was destroyed), a number inside kept data means another entity now. `saveSnapshot` counts the entities whose kept data has
  moved and warns once; a mod that wants its components to survive being absent should not store entity references in them,
  or should store its own stable ids. Asset paths inside kept data are not in the snapshot's `"assets"` list either.

**`ecs::snapshotSchema(components)`** is the JSON Schema of a snapshot (ADR 003, "The leftovers"): `"entities"` required, each
entity an object whose keys are the registered components (each against its type's schema), a key starting with `$` or a name
with a colon let through unchecked, and anything else refused.

**Tested** by 15 tests (`Tests/ECS/KeptComponentsTests.cpp`: the names, the table, a load that keeps and a save that writes
back, the exact `Value` pass-through, a name that is not a mod's, a failed load keeping nothing, enable the mod again, the
live component against a kept one, destroyed and moved entities, the log lines, and the snapshot's schema against a saved
world and a table of invalid documents) and **158 deliberate breakages** of the schema generator, the kept components and the new parts of `Snapshot.cpp`, in one pass, **157 caught and 1 equivalent** (the account is in ADR 003, "The leftovers"). The kept-component tests had three gaps that the first pass showed, now closed: `prune` was checked only by counts that an inverted test gives too, every entity had one kept component so counting entities passed for counting components, and an entity whose live component won was never checked for holding the kept one as well.

## Decisions

1. **An entity in a file is a number in that file, remapped on load** **[P]** (the owner's word, 2026-10-19). The alternative,
   persistent entity ids, would pin the ECS's id layout into every save file and make a copy-paste of entities between worlds a
   problem of merging ids.
2. **One sparse set for each component type stays, and A5's wording is corrected** **[P]**. The plan said archetypes; the code
   never was. Whether archetypes would be faster for the simulation (A5) is a measurement for when real systems exist (many
   entities, views of three or four types, adding and removing a component per entity per frame); nothing here depends on it,
   since the snapshot and the by-name operations see only the registry's interface.
3. **Loading is all or nothing** **[P]**: a half-loaded world is worse than none, and the all-or-nothing rule is cheap here
   because everything created is one list.
4. **References inside a document go through one small interface, not through the walker's knowledge of the ECS** **[P]**: the
   serialization layer stays below the ECS and the assets, and a second kind of document that has entities in it (a prefab, a
   scene fragment) uses the same two kinds.
5. **A dead entity is `null`, an alive one outside the snapshot is an error** **[P]**.
6. **A command buffer has no `create`, and `set` adds or replaces** **[P]**.
7. **Kept components are a side table keyed by the entity handle, committed with the load, and the live component wins**
   **[P]** (2026-10-20; the owner's decision was only that they are kept: ADR 003, question 2).

## Consequences and costs

- **A component is a described struct**: a plain enum or number cannot be one. The price is the `ENGINE_TYPE` line next to it,
  which the editor and the saves need anyway.
- **Saving visits every registered component type for every entity**, so it costs entities times registered types lookups (a
  sparse-set check each). Fine for a few dozen types; a registry with hundreds of types and a world of millions would want the
  pools' own entity lists (an iteration over the pools of the types that exist), which the registry's interface allows without
  changing the format.
- **The text of a snapshot is for saves of modest size, prefabs and tests**, as JSON is for everything in ADR 003 (145 MB/s to
  read): a world of millions of entities needs the binary format, which is not written.
- **A reference to an entity that was not saved is an error**, so a partial snapshot (the selected entities, as a prefab) fails
  when one of them points outside the selection; a `null` instead is an option for the editor's copy-paste, not made.
- **`AssetRef<T>` is a path**: renaming a file breaks the references to it (ADR 005's consequence, now with a data file that
  holds the name). A tool that finds and rewrites references can use the `"assets"` list.
- **A mod's component that is not installed makes a snapshot fail to load** (or lose the component, with the option) unless the
  load is given a `KeptComponents` table (section F), which keeps it; the limit on entity numbers inside kept data is stated there.
- **The asset database does not act on a snapshot's `"assets"` list**: a snapshot asset that is re-imported when a texture it
  names changes, and the cooked-result dependencies of ADR 005, are for the piece that has a consumer for them.
- **Linux first ran this on 2026-10-19** (the CI's suite passed, the pinned golden hash of the 24 seeded worlds included).

## Verification (2026-10-19)

- **Builds and tests:** Debug and Release build clean under `-Wall -Wextra -Wpedantic -Wshadow` with `-Werror`; 852 CTest
  entries (851 in `CoreTests` and the FMA program), 85 of them new, pass in six Debug and four Release runs with no
  failure. Every `.cpp` of `Core`, `Tests` and `Game` (107 files, the FMA program with its `-mfma -O2`) passes
  `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers.
- **Determinism (requirement 6):** a snapshot is the same text at 0, 1, 4 and 16 workers (the world is built by a `parallelFor`
  whose pieces depend only on the count) and does not depend on the order the components were registered in; a golden hash of
  24 seeded worlds (`11674766355784432399`) is pinned, and is the same in Debug and Release; save, load and save again gives
  the same text, from the compact form and from the pretty one.
- **A bad file (requirement 5):** the errors are tested with their `file:line:col` for an unknown component, an entity that is
  not an object, a reference to an entity the file does not have (the last one valid and the one after it not), a version
  that is newer, zero, a string, a real, a boolean, negative or null, an unknown key (a warning, and the load succeeds), and
  a warning inside a component; a failed load leaves no entity and the next `create()` gets the first slot the load used.
- **Mutation testing:** 109 deliberate breakages in the snapshot, the component registry, the command buffer, the walker's two
  new kinds and `isNullEntity`: **106 caught by a test, 1 refused by the build's own `static_assert`** (a null test that
  looks at the whole handle), **1 that was dead code** and 1 that cannot be told apart. The first pass (106) caught 94; 9 did
  not compile under `-Werror` (an unused parameter or field: rewritten, and all 8 then caught; the ninth is the
  `static_assert`) and 3 survived: a gap in the tests (a handle whose index has the high half all ones is not null; closed
  by a test of the edge values), dead code in the snapshot's version check (`!version->isInteger()`, and a `uint32` cap
  that the "newer than this build" error already covers; both removed, and the test of the version now tries a real, a
  boolean, a negative and a null) and `commands_.clear()` after the buffer was moved out (**it cannot be told apart
  here**: a moved-from `std::vector` is empty on every library, and the call only turns the standard's "unspecified" into
  a certainty). A second round of 15 (the rewrites, the closed gap, the changed version check and 3 new ones) caught all
  15. 32 of the catches are a crash or an abort and not a failed `CHECK` (an out-of-range read the mutant caused): a
  catch, but the tests after the crash did not run in that mutant. One build of a mutant hung for 900 s once (its rerun
  took 5 s) and stopped the runner; the source files were restored and the run resumed from that mutant.
- **Not shown:** anything on Linux beyond the syntax check (nothing of the ECS or the snapshot has been linked or run
  there); a snapshot of a large world (no timing was taken: a world of millions of entities is the binary format's
  business, and the text of a few thousand is what the tests build); that the editor, a save file or a mod uses any of it
  (nothing does yet).
