# ADR 003: Describing data, reflection and serialization

Status: the proposal below is **[P]**, with measurements behind it. On 2026-10-17 the owner said "code it" and the three
questions at the end were taken as answered with the recommendations (they are **[D]** now, and can be reopened on
request). **Written so far (2026-10-17):** the descriptors and their macros, the `Value` tree, the JSONC parser and
writer, the typed conversion in both directions with versions, aliases and migrations, and the registry
(`Core/Include/Serialization/`; "Implementation" below has what was measured). **The binary format, its schema table and
the blob kind were written on 2026-10-20** (section "The binary format" below; the two questions of that half were taken
as answered with the recommendations when the owner said "code it" on 2026-10-19). **The JSON Schema generator, getting and
setting a value by path (for undo) and keeping the data of a mod that is not installed were written on 2026-10-20** (section
"The leftovers" below). **Not written:** types declared by a mod at run time (the entity and asset kinds were written on
2026-10-19: `Docs/adr/006-world-snapshots.md`). The plan's
tags apply: **[D]** decided by the owner, **[P]** a proposal,
**[?]** open. It settles A17 of the plan, and the "reflection and serialization" item of section 6.1.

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

**A forgotten field becomes a compile error.** With structured binding packs (`auto [... m] = ...`; clang 22 has them,
`__cpp_structured_bindings 202411L`), `static_assert(std::size(fields) == memberCount<T>)` fails the build when a
member is added to a struct and not to its description (tried). It cannot be used on a type with a base class that has
members: clang refuses the binding (tried), so described types use composition, not inheritance. (The first form,
`auto [... m] = T{}` evaluated in a constant expression, does not work for a struct with a `std::map`, which libstdc++
16.1 cannot construct at compile time; the code reads the count off the return type of a function that is declared on a
`T const &` and never called, so nothing is constructed. Tried with a struct holding a string, vector, map, optional,
array and glm vectors and a quaternion.)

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
            ENGINE_FIELD(intensity).range(0, 100).unit("lm"),
            ENGINE_FIELD(color).color(),
            ENGINE_FIELD(label).renamedFrom("name"))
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
stack and the script binding walk, so they cost nothing per type either. Its speed is measured under
"Implementation" below.

- **Text: JSON with comments and trailing commas (JSONC) [D]**, read by a parser of our own into a `Value` tree
  (null, bool, int64, uint64, double, string, array, object with the keys in file order), and converted to the typed
  object by the walker. Own parser, because the limits of ADR 001 have to be in it (depth, size, node count), numbers
  have to be exact (an integer stays an integer up to 64 bits; a real goes through `from_chars`, and out of range is an
  error), the errors need a path and a line and column (`blocks/stone.json:14:9: $.drops[2].count: expected an integer`,
  up to 20 per file, so that a modder fixes them in one pass), and it is a few hundred lines with no dependency. A
  hand-written file is the case that matters, so comments are allowed. A **JSON Schema** can be written out of the
  descriptors for editors' autocomplete, which is the "validate a mod" tool of section 6.9 for free.
- **Binary** [P, written 2026-10-20 with the details settled below; the exact layout is also in `Binary.hpp`]:
  little-endian; integers as LEB128 varints (zigzag for signed), `float` and `double` as their exact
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
bridge**. A typed reload is the loader of a `ResourceCache<T>`: file, `Value`, typed `T`, replaced in place. This section
first said that binary data would not go through a `Value` except when a migration needs it; **as written (2026-10-20) it
always does** (bytes, then a `Value` with the file's own schema, then the typed read), so that text and binary cannot
disagree about an old file, and the price (about half of a binary load) is measured in the next section.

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

## What the owner had to decide

**Answered 2026-10-17:** the owner said "code it" on this record, which was taken as accepting the recommendation on all
three (so they are **[D]** now; any of them can be reopened on request).

1. **The text format for mod data [D, was ?]:** JSON with comments (recommended: everyone can read it, editors and validators
   exist, and a schema can be generated from the descriptors), TOML (nicer for settings, awkward for nested data such as
   recipes and generation graphs), or **Lua tables** as in Factorio's data stage (the most power for modders, but it
   makes loading data run code, which ADR 001 is trying to avoid). Judged by reading, not measured.
2. **Data of a mod that is not installed [D, was ?]:** a save that has components or blocks of a mod that is missing can
   **keep them as opaque `Value`s and write them back** (enable the mod again and nothing is lost; recommended, for
   mod-namespaced data only), or drop them with a report (simpler, and loses the player's work for good if a mod was
   disabled by mistake).
3. **Stay on clang and use the macro form until it has reflection [D, was P]** (recommended), or move to GCC 16 for its
   reflection now. The MSYS2 installation already has it, so a GCC 16 job could later check that the macro tables equal
   the reflected ones. Not reopening the toolchain unless asked.

## Implementation (2026-10-17): what was written, and what it measured

The text half is in `Core/Include/Serialization/` (sources in `Core/Src/Serialization/`, tests in
`Tests/Serialization/`; `CLAUDE.md` has the reference of what each header does). Written: the descriptors and the macros
(`ENGINE_TYPE`, `ENGINE_FIELD`, `ENGINE_ENUM`), the `Value` tree, the JSON-with-comments parser and writer, the typed
conversion in both directions with versions, former names and migrations, and the registry. Not written (as of
2026-10-17; the binary format and the blob kind came on 2026-10-20, see the next section, and the JSON Schema generator,
reading and writing one value by path and the kept data of a mod that is not installed the section after it): types declared by a
mod at run time (the entity and asset
kinds came with ADR 006, whose `ReferenceContext` is how the walker reads and writes them without knowing the ECS or the
asset database). Sections 1 to 6 above stay **[P]** where they describe those parts.

**How the decisions came out in code:**
- The member-count guard reads the count off the return type of a function declared on a `T const &` and never called
  (a structured binding pack in its body). The first form, `auto [... m] = T{}`, is not a constant expression for a struct
  with a `std::map`, which libstdc++ 16.1 cannot construct at compile time; the evidence section's sketch uses the
  first form.
- A read goes *into* an existing object: a field missing from the document keeps its value (so a partial document is a
  patch, and a fresh object has the struct's defaults), while a sequence or map in the document replaces the whole
  container. Numbers are strict (a real never goes into an integer field; an integer goes into a `float` or `double`
  only when held exactly). Problems are collected, not thrown, with the path, the byte offset and the line and column.
- **Floats are written in the shortest text that reads back to the same bits, and the rule needs its check.** The text of
  `std::to_chars(float)` is parsed back as a `double` and narrowed; if that is the same float it is used, else the
  float's own value as a `double`. Every one of the 2^32 floats was tried (20 s on 16 threads): exactly two, `0x15ae43fd`
  and its negative (`7.038531e-26`), have a shortest text that narrows to the neighbouring float (the double lands on the
  tie between two floats, and the tie goes to the even one). A writer without the check would corrupt those two values and
  nothing else, which random testing of millions of floats never finds; `ConvertTests.cpp` pins both.
- A parser of our own, and why: duplicate keys, `\u0000`, lone surrogates, invalid UTF-8 and out-of-range numbers are
  errors with a place, nothing is read as an infinity or a silent zero, and a hostile file costs a bounded amount of time
  and memory (`ParseLimits::untrusted()`: 16 MiB, depth 64, 1,000,000 values, strings of 1 MiB; the parser is recursive,
  so the depth never goes past 256 whatever the limits say). The numbers are proposals, like the virtual file system's.

**Measured (Windows, clang 22.1.8, libstdc++ 16.1):**
- Compile cost: 2.2 ms per described type of 8 fields, at `-O0 -g` and at `-O2` (the probes of the evidence section gave
  0.6 to 2.5 ms; tuple tables of member pointers 47 to 92).
- Walker speed (Release, 20,000 structs of 55 values, 1.1 million values, 21 MB of text): typed to `Value` 90 ns per
  value, `Value` to text 62, text to `Value` 130 (about 145 MB/s), `Value` to typed 41. Text is for settings, mod data and
  small saves; bulk data (chunks) is not to take this path, which is what the binary format is for.
- Float round trip: 500,000 random floats and 500,000 random doubles come back with every bit through the whole typed
  path, as do 500,000 doubles through the text alone; and the exhaustive probe above.

**How it was checked:** 383 tests in `CoreTests` plus the FMA program pass in Debug and in Release from fresh configures
under `-Werror`, and every new file passes `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers
(never linked or run there). 213 deliberate breakages of the code: 211 are caught, and the 2 that are not change
nothing anyone can observe (a signed overflow at 8 bytes that gives the same value, and a float comparison by value
that is the same as by bits for every finite float). **The mutation runs found sixteen gaps in the tests**, all closed:
the `\u` escape tests had been written as the characters themselves (some layer between the author and the file turned
the escapes into text), so they tested raw UTF-8 and never an escape; leading zeros and a lone minus were refused only
by accident, with no test of the reason; the hard depth cap; a string over its limit only at the end; a repeated key
that is the last pair in sorted order; the check for repeated keys being less than quadratic; the indentation in the
inline width; object equality; the node count of nested containers; the messages for a version of 0 or above 2^32 - 1;
the memory budget across containers; the element stride of a fixed array of strings; the offset of an error in a value
a migration made; the path of a map entry that cannot be written; and the float rule above. The tests that need a `\u`
now build the backslash from its character code.

## The binary format (2026-10-20): what was written, and what it measured

**The two questions of this half, taken as answered with the recommendations when the owner said "code it"
(2026-10-19), so they are [D] and can be reopened on request:**

1. **A blob kind [D].** A `std::vector<std::uint8_t>` field is a *blob*: one block of bytes in binary (a varint length and
   the bytes, 6,944 to 10,075 MiB/s measured), `Value::Bytes` in the `Value` tree and **base64 text in JSON** (strict:
   RFC 4648, the length a multiple of 4, padding only at the end, the unused bits of the last character zero, so a blob has
   one spelling). The alternative was a list of numbers, which is what text did before. **The consequence to know:** any
   described field of type `std::vector<std::uint8_t>` is now a blob and reads and writes as a base64 string in JSON, not
   as `[1, 2, 3]`. A list of small integers that is not bytes uses `std::int8_t` or a wider type (one test fixture had to
   change for that reason).
2. **No checksum [D].** The header carries the length of the body, so a cut file is found (and a file with bytes after
   the value too), but a damaged byte in the middle is caught only if it breaks a rule of the format (see "one value, one
   spelling" below). A checksum belongs to the container that holds a document (the save file, A11, and the cooked cache,
   which already has one), not to every document.

**Layout** (`Binary.hpp` has it in full; all little-endian): a 16-byte header (`"EBIN"`, a `u16` format version, now 1; a
`u16` of flags, which must be 0; a `u64` body length), then the body: the **schema**, the **root type** and the **value**.
The schema lists every enum and struct reachable from the root, **sorted by name** (so the bytes do not depend on the
order a program met its types in): an enum is its name and its values (name and zigzag number), a struct its name,
version and fields (name and type). A type is one tag byte (bool, int and uint with a width of 1, 2, 4 or 8, float of 4
or 8, string, enum, struct, sequence, fixed array, optional, map, entity, asset, blob) and, by tag, a width, an index into
the schema or an element type. **The value carries no names and no tags**: integers are varints (zigzag for signed),
floats their bits, a struct its fields in the schema's order, a map its entries in strictly increasing key order, an
entity `0` for null and the document's number plus one otherwise. A file can therefore be read by a tool that knows
nothing of the code, and by a later build whose types have changed: fields are matched by name, as in text.

**One value, one spelling.** The writer makes exactly one byte string for a value, and the reader accepts only that
form, and says where it is wrong (`file: byte N: error: path: message`, with the path inside the value): a varint that
is not the shortest or is wider than 64 bits, a bool other than 0 or 1, a map out of order or with a key twice, types out
of name order or two types with one name, a string that is not UTF-8 or has a NUL in it, a float that is NaN or infinite,
an enum number the schema does not list, an integer too wide for its type, a type tag or width this build does not know,
a count beyond the input, a body length that does not match the file, and any byte after the value. So reading a file
and writing what was read gives the same bytes (a test holds every read document to this, including thousands of
deliberately damaged ones: each is refused or canonical), and a damaged file is much more likely to be refused than to be
read as something else.

**Limits** (`BinaryLimits`; proposals, like the text parser's and the VFS's): `untrusted()` is 16 MiB of input, depth 64,
1,000,000 values (a struct counts as two: itself and its `"$version"`), strings of 1 MiB, 4,096 types and 4,096 members
of one type; `trusted()` lifts size and strings, keeps depth at 256 (the reader is recursive, so no limit goes past it)
and caps values at 2^28 so that a damaged count of empty elements ends in an error and not in a loop of hours. **A
count in the data never allocates by itself** (at most 4,096 slots are reserved ahead; the rest follows what the
input really holds). The writer has a depth limit too (64) and counts levels the way the reader does, so what it writes
the untrusted reader takes, up to a chain of 32 structs that nest in each other.

**Reading goes through `Value`.** `readBinary` decodes bytes into a `Value` with the file's own schema (every value
carries its byte offset, a blob becomes `Value::Bytes`), and `readObject` then does what it does for text: names,
`renamedFrom`, defaults, warnings for unknown fields and the migrations by `$version`. That was chosen over a
direct bytes-to-typed reader for one reason that is worth more than the time: **there is one meaning of an old file**,
not two to keep equal. A document can also be shown as text without the code's types.

**Measured** (Release, this machine, one thread, 20,000 structs of the test program's `Everything` type, 998,686 values;
the best of 3 runs): **size** 3.3 MB, 3.3 bytes a value, **23.2%** of the compact JSON (14.2 MB; pretty-printed 20.0 MB).
**Writing** from the typed object takes 13.4 ms (13.4 ns a value), **11.7 times** as fast as `dumpJson` (157.5 ms).
**Reading** to the typed object takes 110.7 ms (110.8 ns a value) against 166.4 ms for `loadJson`: **1.5 times** as
fast; of that, 62 ms (56%) is the decode into a `Value` and 49 ms (44%) the typed read. The speed of text was measured
before at 130 ns a value to parse and 41 to read typed, so the binary decode (62 ns) is about twice as fast as parsing,
but is not free; a reader that fills the object straight from the bytes would take the 56% off, and is the known follow-up
if a load ever shows up in a profile (not written: it would be a second reader to keep equal to the first). **Bulk
bytes**, a blob of 64 MiB: binary write 6.4 ms (10,075 MiB/s) and read 9.2 ms (6,944 MiB/s), against 110.3 ms and
163.4 ms for base64 in JSON (580 and 392 MiB/s): **17 times** as fast each way, and 25% smaller (base64 adds a third).
Both formats read the same data back (every value compared).

**How it was checked:** 77 new tests (`Tests/Serialization/BinaryTests.cpp`, `BinaryStrictTests.cpp`, `BlobTests.cpp`,
`Tests/Support/BinaryFixtures.hpp`) bring the suite to 956 CTest entries with the FMA program, all passing in Debug and
in Release from fresh configures under `-Werror`, and all 113 `.cpp` files pass `clang -fsyntax-only` for x86_64 Linux
against Ubuntu 24.04's headers. They hold the layout byte by byte against hand-written documents, each rule of "one
value, one spelling" with the text of its error, every limit at its own edge, the writer against the reader at the depth
limit, migrations from a committed old file (pinned by its hex), widening and narrowing against the text path, byte
offsets, the order-independence of the schema, thread equivalence (the same bytes written by jobs on a pool of 4 as on
one thread), random
documents against the text path, damaged documents, random bytes and cut documents. The golden hash
`0x0773dd6156d9b2a8` pins the bytes of a fixed set of values; **its reason** is that a change to the layout must be a
deliberate one with a new format version (it is this code's own output, so it is a tripwire, not a proof).

**Mutation testing:** 235 deliberate breakages of `Binary.cpp`, `Base64.cpp`, `Value.cpp`, `Convert.cpp`, `Json.cpp`,
`Type.hpp` and `Binary.hpp` (the layout, each edge of each comparison, each check turned off, each limit's number):
**232 caught and 3 equivalent**. The first pass caught 224 and left **one real gap** (only the last of the four magic
bytes was ever changed by a test: now every one is), 7 that did not compile under `-Werror` (an unused parameter or field
after the change; rewritten so they compile, and all caught) and 3 that cannot be told apart: the width of the shift in
`putFixed`, which only ever writes the version 1 and zeros, and the masks of the unused bits in base64 decoding, which
are wider than they need to be (the bits below them are zero by construction). One caught mutant is a stack overflow (the
value count unchecked), not a failed `CHECK`: still a catch, but the tests after it did not run in that mutant. **The
tests were written knowing which mutants were likely to survive** (an analysis of the code before the pass), which is why
the pass found one gap and not twenty; it says less than a pass over tests written blind.

**Not written:** a binary snapshot of the world and a binary asset-cache importer (they use this, and come with the
saves, phase 5), packed arrays of numbers (the blob is the form for bulk bytes; a vector of floats is element by element,
which is what the 13 ns a value is), a reader that fills the object straight from the bytes, a checksum (the container's),
compression (the container's), and fuzzing under the sanitizers (the Linux jobs of CI ran the suite on 2026-10-19, green, but no fuzzer). **Shown since
that run:** the pinned golden bytes and hash are the same on Linux as on Windows (the
format has no platform dependence in it: fixed widths, little-endian by explicit shifts, floats by their bits).

## The leftovers (2026-10-20): a value by path, the JSON Schema, and the data of what is not installed

Three things the sections above promised and the first halves left out, written on the owner's "code it" (the list was
offered as one of four candidates after phase 1 closed). No new decision: they are what sections 2 and 3 and question 2
already said, so the tags stay as they were (**[D]** for the kept data, **[P]** for the rest of the shapes below).

### Reading and writing one value by path (`Access.hpp`)

`getValue(type, object, path)` gives the place as a `Value` and `setValue(type, object, path, value)` reads a `Value`
into it and hands back what was there (`SetResult::previous`), so that the editor's undo is another `setValue` with the old
value. The templates `getValue(object, "$.stack.count")` and `setValue(object, path, value)` take the type from the
object. The same two calls are the script bridge's way to a field.

- **A path is the one a problem is reported with** (`Issue::path`): `$`, `.name`, `["any name"]` (inside the quotes `\"`
  and `\\` are the only escapes) and `[3]`. `parsePath` reads the text, with the byte where it went wrong; `formatPath`
  writes a `Path` back the way `appendPathKey` and `appendPathIndex` do. A name over 40 bytes or with a control byte in it
  is shortened or shown as `?` in a message, so such a place is addressed as a `Path` (a vector of `PathStep`), not as text.
  At most 64 steps (the default depth of a read).
- **Only what exists can be addressed.** An entry a map does not have, an element past the end, a field under a former
  name (the error says what it is called now) and a step into a number, a string, a blob, an entity or an asset are errors
  that say which step and why. An optional that holds a value is looked through (`$.maybe.item`), and `$.maybe` is the
  optional itself, so an empty one is set by writing `null`. To add or remove a map entry or an element, set the whole map or
  sequence; the old one is what undo keeps. (`MapOps::find` was added to the descriptors for the map step: a lookup that
  adds nothing.)
- **A set is all or nothing.** The old value is written first, then the new one is read into the place; if the read has any
  error, the old value is read back (with no byte budget, and an `ENGINE_CHECK` that it was read) and nothing changed.
  A place whose old value cannot be written (a NaN, or an entity reference with no `ReferenceContext` to number it) is
  refused: "…so this edit could not be undone". Warnings, such as an unknown key, leave the edit applied, as everywhere else.
  `ReadOptions` are the read's, so migrations, `references` and the limits apply to the new value as to a whole document.
- **Tested** by 31 tests in `Tests/Serialization/AccessTests.cpp` (the forms of the syntax with the byte of each error,
  every kind of step and a table of step errors with their exact messages, former names, long names, NaN, 400 random
  `Everything` objects set and undone to the identical value, rollbacks of a read that fails half-way, entity and asset
  edits through a `ReferenceContext`, a migration through the options' registry, the 64-step limit at its edge, and 1,500
  rounds of a random value set at a random place, 1,457 of which found the place: 143 applied and 1,314 were refused with the
  object untouched), and by
  **103 deliberate breakages, all caught in the end**. The first pass caught 85: nine got through for a reason, **gaps in
  the tests, now closed** (the message for a step into each kind of leaf was checked with `find`, so a trailing `!` passed;
  and a byte shown quoted in a parse error had never been tried at `0x21`), and nine did not compile under `-Werror` (an
  unused parameter after the change) and were rewritten and all caught.

### The JSON Schema (`Schema.hpp`, `ecs::snapshotSchema`)

`jsonSchema(type, SchemaOptions{id, title})` and `jsonSchemaOf<T>()` write a JSON Schema, draft-07, out of the descriptors:
a `Value`, so `writeJson` prints it and a file for an editor to read (`"$schema": "blocks.schema.json"` in VS Code) is one
call. `SchemaBuilder` is the same walk for a document that holds several roots, as the snapshot's schema does
(`ecs::snapshotSchema(components)`: the entities' components by their names, each against its type's schema, a key that
starts with `$` and a name with a colon (`somemod:Furnace`) let through, `"entities"` required). Every struct and enum is a
named entry in `definitions`, sorted by name, so a struct that contains itself is a cycle of `$ref`s and the same
descriptors give the same text.

| Kind | Schema |
|---|---|
| bool, string | `boolean`, `string` |
| `Int`, `UInt` | `integer` with the exact `minimum` and `maximum` of the width (the 64-bit bounds are integers, not rounded reals) |
| float | `number` |
| enum | `$ref` to `{"type": "string", "enum": [names]}` |
| struct | `$ref` to `{"type": "object", "properties": {"$version": integer 1 to the struct's version, the fields}}` |
| sequence, fixed array | `array` with `items`, a fixed array also `minItems` and `maxItems` |
| optional | `anyOf` `null` or the element |
| map | `object` with `additionalProperties` |
| entity | integer from 0, or `null` |
| asset | string or `null` |
| blob | string with `contentEncoding: base64` |

The inspector's notes (`range`, `unit`, `tooltip`, `color`, `hidden`, `renamedFrom`) are annotations (`x-range`, `x-unit`,
`x-tooltip`, `x-color`, `x-hidden`, `x-renamedFrom`) and `readOnly` is the draft's own; the reader enforces none of them, so
neither does the schema. A `$ref` that carries notes is wrapped as `{"allOf": [ref], ...notes}`, because the draft ignores
the siblings of a `$ref`.

**The schema lets through more than the reader, never less** (the comment of `Schema.hpp` lists it): nothing is required,
unknown keys are allowed, a field under a former name is allowed as an unknown key and not checked, a `float` takes any
number, an entity is any whole number from 0, and **an integer field takes `3.0`**, which the reader refuses, because JSON
Schema cannot tell `3.0` from `3` (found by running the schema through a real validator, below).

- **Tested** by 16 tests (15 in `Tests/Serialization/SchemaTests.cpp`, the snapshot's in `Tests/ECS/KeptComponentsTests.cpp`): the text of a schema
  pinned for one struct, the notes and the wrapped reference, definitions sorted and a cycle, one test per kind with the
  exact 64-bit bounds, what the writer makes is valid for 400 random `Everything` objects, the partial documents and unknown
  keys that are valid, a table of invalid documents each refused at the place that is wrong, the extremes of every
  integer width, and a property test over 3,000 random documents: **everything the reader accepts the schema accepts**, and
  of what the reader refuses the schema refuses about 95% (the rest are what the schema deliberately lets through). The validator the tests use (`Tests/Support/SchemaValidator.hpp`)
  knows only the part of the draft that is written, and calls a keyword it does not know a problem, so a new keyword cannot
  go unchecked.
- **Checked against a real validator**, once, by hand: `fastjsonschema` 2.22.2 (a draft-07 validator in Python; the
  `jsonschema` package would not install here, its `rpds-py` dependency needs a Rust toolchain). The 400 documents the writer
  made and 3,000 random ones (681 accepted, 2,719 refused) were judged by it and by the tests' own validator: **all 3,400
  verdicts agree**, and the schemas of `Everything` and of a snapshot compile. This is where the `3.0` difference was found.
  The script is not kept (it needs a package that is not a dependency of the project); the numbers are recorded here.
- **Mutation testing:** **Mutation testing:** 158 deliberate breakages of `Schema.cpp`, `KeptComponents.cpp` and the new parts of `Snapshot.cpp`, in one pass for the three pieces: **157 caught and 1 equivalent** (`bits == 63` for `bits == 64` in the bound of a 64-bit integer: `(1 << 63) - 1` wraps to the same `INT64_MAX`, which is undefined behaviour in the strict sense and comes out the same). The first pass ran 153 (a build of one mutant stalled for 900 s, the rare hang the runner had met once before, and stopped it after it had put the file back): 145 caught, 6 got through and 2 did not compile (rewritten, then caught). Of the six, one is the equivalent one and five were **gaps in the tests, now closed**: a builder used again after `finish` (nothing tried), `prune` checked by counts that the inverted test gives too (one dead and one live entity), entities with a single kept component each (so counting entities passed for counting components), an entity whose live component won that was never checked for holding the kept one as well (`Object::find` returns the first of two equal keys), and a prefix that starts with a digit in the snapshot's schema (its pattern let `1mod:x` through, and `mod:` and `mod:Fur nace`, which are not a mod's names; the pattern is now the set `isModNamespaced` accepts)..

### The data of a mod that is not installed (`KeptComponents.hpp`, question 2)

Answers question 2 as decided: a world played without a mod that put components on its entities **keeps them as opaque
`Value`s and writes them back**, for mod-namespaced data only. The mechanism is in ADR 006 ("Components of a mod that is
not installed"); the pieces that belong to this record are `ecs::isModNamespaced(name)` (a stable name with a colon and
something on both sides: `somemod:Furnace`; the engine's own are `engine.Name`) and the rule that the data is **not
interpreted at all**: it goes in as the `Value` the document had and comes out as the same `Value`, so enabling the mod
again finds it as it was.

## Consequences and costs

- A `std::vector<std::uint8_t>` field is a blob (base64 in JSON), not a list of numbers (see the binary section).
- Each described type is written twice, the struct and its table, which is what the member-count guard exists for: a
  forgotten member fails the build. A field whose kind is wrong in the table is not caught that way; the round-trip
  test of each type catches it.
- Described types cannot use inheritance, and glm's types are leaves with a fixed layout; a new math type needs a leaf
  kind.
- A walker over descriptors does a little more work per value than code generated for one type: 40 to 130 ns per value
  per stage, measured (see "Implementation"). Bulk data does not take that path.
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