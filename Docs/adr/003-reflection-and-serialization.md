# ADR 003: Describing data, reflection and serialization

Status: everything here is **[P]**, a proposal with measurements behind it, and three questions are for the owner (see
"What the owner has to decide"). Nothing is written yet; the probes below were throwaway programs and are not in the
repository. The plan's tags apply: **[D]** decided by the owner, **[P]** a proposal, **[?]** open. It settles A17 of the
plan (new), and the "reflection and serialization" item of section 6.1.

## Question

How does the engine know what is inside its data (names, types, ranges, versions), so that the editor, the saves, the
mods' files, the hot reload and the scripts all use **one** description of it, as the architecture rules of the plan
(section 4) require? And how is that data written to text and to binary and read back, from files that may be old,
wrong or hostile?

## What the rest of the engine asks of it

1. **The editor** (phase 3): an inspector that shows any component or setting with names, ranges, units and tooltips,
   and undo/redo, which needs "the value at this path, before and after" for any field.
2. **Saves** (A11): versioned; edits only; bulk data (voxel chunks) fast; a save of the same world gives the same bytes
   (ADR 002); data of a mod that is not installed is reported, not a crash.
3. **Mod data** (section 6.9): text files that a person writes by hand, from many layers (`Vfs::layersOf`), patched one
   over another, with error messages that name the file, the line and the field; untrusted, so limits and fuzzing
   (ADR 001, decision 4). A way to validate a mod without running the game.
4. **Hot reload**: a changed file replaces the live data, including when the layout of the type changed.
5. **Scripts** (A6) see the same fields as the editor does.
6. **The asset database's cache** (A10): rebuildable, so it only needs to detect a stale file and rebuild.
7. **Build time.** A clean build is 10 s with headers and a precompiled header (measured on `vibe-coded`); a description
   of data cannot cost seconds per hundred types.
8. **The same bytes everywhere** (ADR 002): little-endian, no padding, no uninitialised bytes, no order that depends
   on a hash table's.

## Ways to describe a type

| Option | What it is | Verdict |
|---|---|---|
| **A. C++26 reflection (P2996)** | The compiler lists members, names, offsets and annotations. | The right end state, **not available on our compiler** (below). |
| **B. Tables of member pointers** | `std::tuple` of `Field<T, M>` per type, walked by templates (`std::apply`). | Works; **costs 47 to 92 ms of compile time per type** (below). Rejected. |
| **C. Flat descriptors from a few macros** | A `constexpr` array of plain structs per type: name, offset, kind, flags, range. | **Proposed**: 0.6 to 2.5 ms per type, and one non-template walker serves every type. |
| **D. A generator or a schema language** | An IDL or a header parser run at build time. | An extra tool on both systems and a build step; not measured. Useful for types that **mods** declare in data, which flat runtime descriptors already allow without it. |
| **E. Aggregate tricks** | Structured bindings for the members, `__PRETTY_FUNCTION__` for the names. | No place for a range, a unit or a rename, so a side table is needed anyway; names by text-scraping a compiler string. Rejected, not measured. |

## Evidence (measured here, 2026-10-16 and 2026-10-17, MSYS2 clang 22.1.8, libstdc++ 16.1, Windows)

**Reflection.** Clang 22.1.8 has none: `-freflection` is an unknown argument, `^^T` does not parse, and there is no
`__cpp_reflection` macro. The same MSYS2 installation has GCC 16.1.0, whose `-freflection` works, with `<meta>`,
`template for`, `offset_of` and annotations (`[[=Range{0, 10}]]`). A probe on it generated, **from reflection, the very
same descriptor array that the macros of option C make** (names, offsets, kinds and the two annotated ranges, for a
struct with a `float`, an `int32_t`, a `double`, a `std::string` and a `std::vector<float>`), checked by a
`static_assert`. So the switch, when our compiler has reflection, changes how the array is made and nothing that reads
it. When clang gets it is not known to me.

**Compile cost** (clang `-std=gnu++26 -c`, best of three, per generated type of eight fields: `float`, `int32_t`,
`double`, `uint32_t`, `bool`, `std::string`, `std::vector<float>`, `int64_t`; the base cost of the file is subtracted;
N = 400 types in one file):

| | `-O0 -g` | `-O2` |
|---|---|---|
| plain structs, no description (base) | 0.4 s for the file | 0.4 s for the file |
| **C**: flat `constexpr` arrays, registry only | **0.6 ms per type** | **2.5 ms per type** |
| **B**: tuple tables, registry only | 47 ms per type | 62 ms per type |
| **B** and a templated writer and reader per type | 58 ms per type | 92 ms per type |

At a few hundred described types, B is 15 to 35 s of compiling in serial, more than the whole clean build now, and a
templated walker is instantiated again in every file that uses it. C is under a second. (A probe with eight-field
types is a model, not the engine's types; the ratio is what matters.)

**A forgotten field becomes a compile error.** With structured binding packs (`auto [... m] = T{}`; clang 22 has them,
`__cpp_structured_bindings 202411L`), `static_assert(std::size(fields) == memberCount<T>())` fails the build when a
member is added to a struct and not to its description (tried). It cannot be used on a type with a base class that has
members: clang refuses the binding (tried), so described types use composition, not inheritance.

**Numbers in text** (`std::to_chars` shortest form and `std::from_chars`, libstdc++ 16.1): 1,999,028 random finite
`double` bit patterns and 1,992,122 `float` ones went to text and back with **0 wrong**; 997,405 random decimal strings
(1 to 24 digits, exponents -300 to 299) read by `from_chars` and by the C library's `strtod` differ in **0**; the
longest text for a `double` is 24 characters. `-0` reads back as the negative zero, `0.1` as `0x3fb999999999999a`, and
`1e400` is **reported as out of range** (not turned into infinity). Both functions are in libstdc++ itself, not the C
library's, which is why the same bits are expected on Linux; that run, and the one with libstdc++ 14 (CI's), has not
been made.

## The proposal

### 1. One description: flat runtime descriptors **[P]**

A **type descriptor** is plain data, in a `constexpr` array next to the struct:

```cpp
struct Light { float intensity{}; glm::vec3 color{}; std::string label; };
ENGINE_TYPE(Light, "engine.Light", /*version*/ 1,
            FIELD(intensity).range(0, 100).unit("lm"),
            FIELD(color).color(),
            FIELD(label).renamedFrom("name"));   // a sketch: the spelling is for the code step
```

- A **field** has a name, an offset, a **kind**, flags (hidden, read only, a colour), an optional range and unit and a
  tooltip key, and `renamedFrom` aliases for old files. A **kind** is a scalar (bool, the sized integers, `float`,
  `double`), a string, an enum (named values), a described struct, a sequence (`std::vector`, `std::array`), an
  optional, a map (a sorted vector of pairs), or a **leaf** with a fixed layout that the engine names itself
  (`vec2`/`vec3`/`vec4`, `dvec3`, `quat`, matrices; glm's types are unions, so they are leaves and not described
  structs). Two more kinds are the handles: an **entity** (remapped when loaded) and an **asset** (saved as the asset
  database's stable id). One more is for bulk data: a **blob** or an array of fixed-size elements, written as one block.
- The **type name is a stable string** (`engine.Light`, `somemod:Furnace`), not the C++ name: renaming a class or
  moving it to another namespace must not break a file. Mod types are namespaced by the mod id (A11).
- A `TypeRegistry` object, made by the application and passed to whoever needs it (no global, as for the resource
  caches), holds the descriptors; each layer has a `registerTypes(TypeRegistry&)` function that the application calls,
  so there is no static-initialisation order to get wrong and a test can build a registry of its own. Because a
  descriptor is data, a type **declared by a mod in a data file** is built at run time and added to the same registry.
- **Rules for a described type:** a plain aggregate with public members and no base class that has members; no raw
  pointers, references, `std::function` or virtual functions (handles instead); the default member initialisers are
  the defaults for a field missing from a file. That is close to what the ECS asks of a component already.
- When the compiler has reflection, `ENGINE_TYPE` is replaced by a function that reads the struct and its annotations;
  nothing that uses a descriptor changes (the probe above).

### 2. One generic walker, two formats **[P]**

The code that reads and writes is **not a template per type**: it is one function, in a `.cpp`, that walks a
descriptor and an object's address. This is what makes option C cheap, and it is also what the inspector, the undo
stack and the script binding walk, so they cost nothing per type either. Not measured yet: the speed of the walker. A
save with a hundred thousand components is the number to take when it is written.

- **Text: JSON with comments and trailing commas (JSONC) [?]**, read by a parser of our own into a `Value` tree
  (null, bool, int64, uint64, double, string, array, object with the keys in file order), and converted to the typed
  object by the walker. Own parser, because the limits of ADR 001 have to be in it (depth, size, node count), numbers
  have to be exact (an integer stays an integer up to 64 bits; a real goes through `from_chars`, and out of range is an
  error), the errors need a path and a line and column (`blocks/stone.json:14:9: $.drops[2].count: expected an integer`,
  up to 20 per file, so that a modder fixes them in one pass), and it is a few hundred lines with no dependency. A
  hand-written file is the case that matters, so comments are allowed. A **JSON Schema** can be written out of the
  descriptors for editors' autocomplete, which is the "validate a mod" tool of section 6.9 for free.
- **Binary** [P]: little-endian; integers as LEB128 varints (zigzag for signed), `float` and `double` as their exact
  bits; a string is a varint length and UTF-8 that is **validated** on read; a sequence is a count and its elements; a
  map is a count and its entries **sorted by key**; an optional is a flag byte; an enum is its integer. The file begins
  with a **schema table**: for every type used, its name, version, and its fields' names and kinds (enums: names and
  values). The values that follow carry no names, so the table costs tens of bytes per type, once per file. Chunks,
  compression and the file's container are the save format's (A11, phase 5), not this record's.
- **Bulk data** (voxel chunks, meshes, textures) does not go through the walker element by element: it is a blob or a
  fixed-size array, written as one block, the way the chunk code will want it.

### 3. The `Value` tree is the common form for everything that is small or foreign **[P]**

Text goes through a `Value` first. So do **migrations** (below), **patching** (the layers of one file path, from
`Vfs::layersOf`, are loaded as `Value`s and folded from the bottom up: objects merge key by key, anything else is
replaced; the patch language proper, such as removing a key, belongs to the data-prototype design **[?]**), **unknown
data** kept from a mod that is not installed, the **editor's undo** (an edit is a path, the old `Value` and the new
one, `getValue(object, path)` and `setValue(object, path, value)` through the descriptor) and the **script
bridge**. A typed reload is the loader of a `ResourceCache<T>`: file, `Value`, typed `T`, replaced in place. Binary data
does not go through a `Value` except when a migration needs it.

### 4. Versioning: match by name, migrate by exception **[P]**

A reader gets the file's schema and the code's descriptor of each type, and matches **by field name** (or by a
`renamedFrom` alias):

- a field in both, with the same kind or a lossless widening (`int32` to `int64`, `float` to `double`, an integer to a
  real that holds it exactly), is read;
- a field only in the code gets its default; a field only in the file is skipped and **counted and reported**;
- a different kind that cannot be converted is an error for that field, named, and the field keeps its default;
- a **semantic** change that matching cannot express (a unit changed, two fields merged) bumps the type's `version`
  and adds a **migration** from the old version: a function over the type's `Value` (so the old layout never has to
  exist as a C++ type), chained one version at a time, with a committed old file as its test.
- A file whose container is newer than the reader, or that needs a newer engine API, is refused with a message, not
  half-read.

Fields can therefore be added, removed, reordered and renamed with no migration, which is most changes.

### 5. Rules for the bytes **[P]** (from ADR 002)

The same value gives the same bytes on every machine and at any thread count: no padding or struct copies, little-endian
only, a map written sorted by key, and an unordered container is sorted before it is written. `float` and `double` are
written as their exact bits, `-0.0` included; **NaN and infinity are refused when writing** (an error, since no
deterministic code produces them and JSON has no form for them) and when reading. Text writes the shortest form that
reads back to the same bits. A golden file of each format is committed, and its bytes are compared on both systems.

### 6. Limits, because every file may be hostile **[P]**

A reader is given a **budget** by its caller: input size, nesting depth (proposal: 64), node count (1,000,000 per
document), string length (1 MiB), and a count in binary data that exceeds what the remaining input could hold is
rejected **before** anything is allocated. Overflow of a budget is an error with a path, never a crash or a long wait. A
mod's files are read with the untrusted budget and the base game's with the trusted one, as the VFS does. These
numbers are proposals, like the VFS's, not measurements. Both parsers are fuzzed (section 6.10).

### 7. Not in this record

The save container, chunking and compression (A11); the voxel chunk encoding; the patch language of mod data; what a
script may see (A6); the asset database's identifiers; a network protocol (there is none).

## What the owner has to decide

1. **The text format for mod data [?]:** JSON with comments (recommended: everyone can read it, editors and validators
   exist, and a schema can be generated from the descriptors), TOML (nicer for settings, awkward for nested data such as
   recipes and generation graphs), or **Lua tables** as in Factorio's data stage (the most power for modders, but it
   makes loading data run code, which ADR 001 is trying to avoid). Judged by reading, not measured.
2. **Data of a mod that is not installed [?]:** a save that has components or blocks of a mod that is missing can
   **keep them as opaque `Value`s and write them back** (enable the mod again and nothing is lost; recommended, for
   mod-namespaced data only), or drop them with a report (simpler, and loses the player's work for good if a mod was
   disabled by mistake).
3. **Stay on clang and use the macro form until it has reflection [P]** (recommended), or move to GCC 16 for its
   reflection now. The MSYS2 installation already has it, so a GCC 16 job could later check that the macro tables equal
   the reflected ones. Not reopening the toolchain unless asked.

## Consequences and costs

- Each described type is written twice, the struct and its table, which is what the member-count guard exists for: a
  forgotten member fails the build. A field whose kind is wrong in the table is not caught that way; the round-trip
  test of each type catches it.
- Described types cannot use inheritance, and glm's types are leaves with a fixed layout; a new math type needs a leaf
  kind.
- A walker over descriptors does a little more work per value than code generated for one type. Not measured; bulk data
  does not take that path.
- The binary format has a schema table in every file, so a save is slightly larger and a file can be read by a tool
  that knows nothing of the code (and a golden file from an old version stays readable).
- When reflection arrives, the macros go away and the annotations take their place; the descriptors, the formats and
  the files do not change.

## Verification plan

Round trips for every described type (typed to text to typed, typed to binary to typed, equal), with the descriptor
checked against the type's size and member count; golden files of both formats committed, read back after a change to
the type (the old files must still load: the test that matching and migration really work); the hash of the bytes of the
same world at 1, 4 and 16 threads; the shortest-form round trip of floats on both systems in CI (the 4 million bit
patterns of the probe, the Linux half of the evidence); fuzzing of both parsers with the budgets on, run under the
sanitizers; mutations of the matching rules (a rename ignored, a widening that loses bits, a missing field not
defaulted); and a measured number for the walker (values per second) before anything depends on its speed.