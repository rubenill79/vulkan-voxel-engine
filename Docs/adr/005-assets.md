# ADR 005: Assets: the asset database and the cooked cache

Status: the design below is **[P]**, with measurements behind it. On 2026-10-18 the owner said "code it" after the proposal and
its three questions. Two were taken as answered with the recommendations (they are **[D]** now, and can be reopened on
request): **an asset's id is a hash of its virtual path**, and **the cooked cache lives in the state folder**
(`<state>/cache/assets`), not beside the game. The third, whether to run the CI workflow once on a throwaway branch (it
costs Actions minutes, which are limited), **was done on 2026-10-19** (the last section). **Written (2026-10-18):** the database, the
importer interface and three importers, the cooked cache, the manifest, charged reads in the VFS, the application's wiring,
the `assets` console command. **Not written:** importers for images, models and shaders (phase 2, when there is something to
draw), dependencies between assets (a material on its texture), a cap on the cache's size, imports with several outputs, a
packed cache (the measurements below argue for one). It settles the "Asset database" item of section 6.1 of the plan (A10),
and gives decision 4 of ADR 001 (a mod must not be able to exhaust the machine's memory) a second place to hold:
what a mod's assets load is counted against the mod.

## Question

How does the engine turn the files of the virtual file system (the base game's and every mod's, one tree) into what the
systems read, without importing everything at every start, without a system having to know where a file came from, and
with an edit to a file, its settings or something it was made from showing up in the running program, and a broken edit
costing nothing but a message?

## What the rest of the engine asks of it

1. **A stable name for an asset** that a component can hold and a mod can replace: `Textures/grass.png` is the same asset
   whether the base game or a mod provides it, and the same from one run to the next.
2. **Import once.** A source (a PNG, a block definition) is turned into its engine form once, the result is kept between
   runs, and a start where nothing changed does no work proportional to the size of the data beyond looking at the file
   system's own index.
3. **Live reload** (plan pillar): an edit to a source, to its settings or to a file it was made from imports it again in the
   background, and the system that holds the asset is told at one defined point of the frame.
4. **A broken edit is not a crash and not a hole**: the last good result stays in use, and the error says where (file, line).
5. **Mods are layers** (A10, ADR 001): a mod's file replaces the base game's under the same path; the mod's imports count
   against a memory budget of the mod's.
6. **Determinism** (ADR 002): the same source, settings and importer give the same cooked bytes at any thread count, so
   the cache can be shared and a result can be hashed.
7. **Multithreading throughout**: imports run on the job system, and the code that reads the table is one thread's.
8. **Something to look at**: counts, a list with status, a way to force a re-import and to clean the cache, from the console.

## Measurements behind the choices (2026-10-18, MSYS2 clang 22, `-O2`, Ryzen 7 7800X3D, 8 cores and 16 threads, Windows 11 with Defender on)

Throwaway programs (not in the repository), 4 KiB sources, one `RawImporter`, warm file cache.

| What | 1,000 assets | 10,000 | 50,000 |
|---|---|---|---|
| `scan` with nothing cached (walk, build the table) | 1.0 ms | 12.1 ms | 37.5 ms |
| `scan` with a manifest, every asset found up to date | 9.0 ms | 71.3 ms | 394.7 ms |
| manifest written (once, when everything has settled) | 4.8 ms | 48.3 ms | 253.6 ms |
| manifest size | 330 KiB | 3.3 MiB | 16.7 MiB |
| `Vfs::rescan` after one file edited (the VFS's own cost) | 4.5 ms | 44.7 ms | 273.6 ms |
| `apply` of that one change | 0.00 ms | 0.01 ms | 0.01 ms |
| `read` of a cooked result, warm | 54.6 µs | 54.1 µs | 57.5 µs |

A warm start costs **7 to 9 µs an asset** (the manifest's parse and the check of each asset's stamp against the index; no
source is read), the manifest is **about 340 bytes an asset** as JSON, and an edit costs the rescan, not the database.

Cold import, 10,000 assets of 4 KiB, cache empty, everything requested at once:

| workers | 0 | 1 | 3 | 7 | 15 |
|---|---|---|---|---|---|
| time (s) | 8.56 | 8.34 | 8.40 | 7.28 | 7.83 |
| assets a second | 1,168 | 1,199 | 1,190 | 1,375 | 1,278 |

**This does not scale, and the reason was found by measuring, not by the database.** The profiler's own zones showed one
job in this run is 89% the write of its cooked file (`CookedCache::store`, 810 µs at one thread and 4.2 ms each at eight),
so the cost is one new file for each asset. Outside the engine, the same limit shows with no engine code at all (a standalone
program, raw Win32 `CreateFile`/`WriteFile`/`MoveFileEx`, 10,000 files of 4 KiB from 8 threads): **5,500 files a second when
every file has the same content, 1,200 to 1,400 when each is different**, and the same with `std::ofstream` and
`fs::rename`; a plain Python script doing the same work with different content gets 5,100 to 5,600 (it is a long-trusted
program, ours are unsigned and new). The reading of this is that **Windows' real-time protection scans each new file with
new content**, one at a time, and that no thread count helps. It was not proved: the process's CPU time could not be read
here. Writing the same 10,000 different records into **one pack file takes 59 ms (170,000 records a second), and into 8 pack
files 26 ms (380,000 a second)**: over a hundred times quicker than a file each. So a packed cache is the obvious next
step if cold imports of tens of thousands of assets matter, and it is not written (decision 6).

A finding on the way, **fixed in this piece of work**: while the profile showed `Vfs::stat`, a lookup in an in-memory index,
taking 727 µs under 8 threads, `std::shared_mutex` turned out to be the cause. On this toolchain it is built on winpthreads'
read-write lock, which makes readers queue behind each other:

| | 1 thread | 3 | 8 |
|---|---|---|---|
| `std::shared_mutex`, shared lock and unlock, all threads together | 0.5 M a second | 0.1 M | 0.1 M |
| Windows' `SRWLOCK`, the same | 220 M | 69 M | 37 M |
| `Vfs::stat`, before and after the change to `platform::SharedMutex` | 418 k, 3.27 M | 100 k, 7.7 M | 79 k, 13.5 M |
| `Vfs::read` of a 4 KiB file, before (three runs) and after | 14.8 to 22.7 k, 20.9 k | 45.6 to 49.9 k, 58.5 k | 36.7 to 38.6 k, 100.1 k |

Adding readers made the VFS slower, not faster, from the day it was written (the spike S3 had seen "no scaling beyond 4
threads" in the read path and left it uninvestigated). The VFS now takes its lock through `platform::SharedMutex`
(Windows: `SRWLOCK`; elsewhere `std::shared_mutex`), which every reader of the table of assets benefits from.

## The design

### A. Identity: the id of an asset is a hash of its path

`resources::AssetId` (already there, a 64-bit value) is minted by `assets::idOf(path)`: xxHash64 of the virtual path with the
seed `"ASSETID1"` (`0x4153534554494431`), and **never 0** (a hash of 0 becomes 1). The path is the identity: a mod that
replaces `Textures/grass.png` replaces the asset under the same id, which is the layering A10 asks for with no table to keep.
Two paths with one id (a collision, odds near 1 in 2^64 per pair) are **refused**: the second is left out and the scan reports
it. **The cost** is that renaming or moving a file makes a new asset: anything that held the old id must be told, and no
tool here does that. A GUID in a sidecar (the other way, as a game engine's editor does) survives a rename and costs a file
for every asset and a place for a mod to get it wrong; the owner's choice was the path.

### B. Importers and sidecars

An `Importer` (`Importer.hpp`) has a `name`, a `version`, the `suffixes` of the file names it takes (`.png`,
`.block.json`; the longest match wins; each starts with a dot, has no `/` or `\`, and `.meta` is reserved) and
`import(ImportContext&) -> std::expected<Bytes, std::string>`. It runs on a worker thread, for different files at the same
time, and must keep no state it changes. A file no importer takes is not an asset (it stays readable through the VFS).
**The sidecar** `<file>.meta` is a JSON-with-comments object of import settings (`ImportContext::settings()`), read for every
import, **always the first dependency even when it is missing** (so that adding one imports again), and never an asset
itself. An error in it is the asset's import failing, with the file and line. Three importers are there: `RawImporter` (the
bytes as they are), `JsonImporter` (validated, written compactly: comments gone, the shortest text) and
`TypedJsonImporter<T>` (read through the serialization descriptors, so an unknown key is a warning and a wrong type an error
with the path; written back as compact JSON of the typed value, which is canonical: every field present, with its default
where the file left it out, in the struct's order, at the current `$version`, so a loader needs no defaults or migrations).

### C. Dependencies and the output key

What an import read besides the source is a **dependency**: a file path, whether it existed, its stamp (size and modification
time) and the xxHash64 of its bytes (`ImportContext::readDependency`; the stamp is taken before the bytes, so a file
rewritten in between is recorded with the older stamp and the next check finds it). The **output key** names the cooked file:

    xxHash64(seed "COOKKEY1", cookFormatVersion, path, importer name, importer version, hash of the source,
             for each dependency: its path, whether it existed, the hash of its bytes)

so the same inputs are the same key on every machine and any change to an input is another one. A dependency is a **file**,
not an asset: a material that reads `grass.png` depends on those bytes, not on the texture's cooked result (that is the
"not there yet" below). The table of dependents (`dependentsOf(path)`) is what `apply` consults to find what to import again.
The sidecar is not in it: `X.meta` maps to `X` by name, which keeps the table small for the many assets with a missing one.

### D. The cooked cache

`<dir>/objects/<2 hex digits>/<16 hex digits>.bin`, named by the output key. A file is **24 bytes of header** (the magic
`ENGCOOK1`, the payload's size and its xxHash64, little-endian) and the payload. It is written to a temporary name beside it
and renamed, so a reader never sees half a file and a crash leaves a temporary that `removeTemporaries` collects; `store` does
nothing if a file of the right size is there. `load` checks the magic, the size and the hash, and a file that fails is
reported as damaged (`Io`), not trusted: the database removes it and imports again (once). A missing file is `NotFound`, and
a memory category that refuses the buffer is `LimitExceeded`, which is **not** repaired by importing again (the budget, not
the file). `collectGarbage` removes every object no asset's last good result names, after writing the manifest, and refuses
to run while an import is in flight.

### E. The manifest: a hint that makes a warm start cheap

`<dir>/manifest.json`, compact JSON of a record for each asset: layer, source stamp and hash, importer and its version,
every dependency (with stamp and hash), the output key and the cooked size. At `scan`, an asset is **Ready without reading
anything** when its record matches the layer, the source's current stamp in the index, the importer's name and version, and
each dependency's current stamp (a stat in the index, not a read). Whether the cooked file is still there is not checked at
the scan; it is found out when it is read (decision 4). The manifest is **only a hint**: a missing, damaged or other-version
file costs imports, never correctness, and entries for a layer that is not mounted this run are kept and written back, so a
mod that is unmounted for a session does not lose its cache. It is written through a temporary file and a rename, when every
queued import has settled and something changed. **Since 2026-10-21 the write is a Background job** (ADR 007, "The manifest
write on a job"): `update` only copies what the manifest says, and the sorting, the text and the file are the job's; the
bytes are the same.
An import that finds the stamp changed but the bytes (and sidecar, and importer) the same **touches the record and runs no
importer** ("unchanged"); a touched file is not a changed one.

### F. The database

States: `Pending` (known, not imported), `Importing`, `Ready`, `Failed`. `scan` makes the table and imports nothing.
An asset imports when it is asked for: `read(path)` imports at once on the calling thread if it must (or waits for the
imports in flight if it is `Importing`), `request(path)` and `requestAll()` queue jobs. Once asked for, an asset is **wanted**
and `apply(report)` (the VFS's changes from a `rescan`, `mount` or `unmount`) queues it again at `Background` priority
whenever its source, sidecar or a dependency changed; assets nobody asked for only become `Pending`. An import is a job
(`jobs.submit(group, job, priority, "asset import")`, a zone of the profiler under its label) that returns an outcome
through a mutex-protected queue; **`update()`**, once a frame on the owner thread, installs the outcomes, and an outcome whose
**generation stamp** is older than the asset's (the file changed again, or went) is dropped and counted (`stale`). So the
table has no lock: every public method belongs to the thread that made the database (`ENGINE_ASSERT`; `adoptCurrentThread()`
hands it over), and the imports touch only what they own and the VFS's read-locked index.
`assets::Updated{id, path, kind (Added, Imported, Failed, Removed), version}` is published on the event bus when an outcome is
installed, an asset is removed or a file that an importer takes appears where there was no asset (`Added`: from `apply`, never
from `scan`, version 0, nothing imported yet), and delivered at `bus.dispatch()` (the application's `tick()`), the sync point
where `assets::AssetResources<T>` (section I) reloads the resources made from the asset. An asset's **version** is the number of distinct cooked results it has had
this run (0 for none; a re-import that gives the same bytes does not move it, and a touched file gives no event).
**A failed import keeps the last good result**: `read` still returns it, the status is `Failed`, the error (with file and
line) is in `AssetInfo::error` and a warning on the channel `assets`, and an `Updated{Failed}` is published; a `read` of an
asset that never had a result returns the stored error with its original code. Destroying the database sets a flag, drops
queued imports (they count as finished) and waits for the running ones; the application resets it before the job system.

### G. Memory

Each layer has a `memory::Category` named `assets.<layer>` (characters outside `[A-Za-z0-9_.:-]` become `_`, cut to 96 bytes)
that holds what its files make the engine hold: the source's bytes (`Vfs::read(path, memory)`, new in this piece: a read into
a `std::pmr` resource, so a limit refuses it before it is allocated), the dependencies' bytes, what the importer allocates
(`ImportContext::memory()`) and what `read` hands out (`CookedCache::load(key, memory)`). The limit comes from
`DatabaseConfig::memoryLimit(layer)`, asked once, when the category is first made; the application gives the base layer none
and every other layer the cvar `assets.mod_memory_limit` (1 GiB by default, 1 MiB to 2^50). A `std::bad_alloc` from the
category is a failed import (`LimitExceeded`), never a crash.

### H. In the application and on the console

`app::Application` makes the database after the job system and the mounts (the cache folder is `<state>/cache/assets`), exposes
it as `assets()`, calls `apply` for every mod it mounts, `update` and then the bus's `dispatch` in `tick()`, and resets it
before the jobs. `Game`'s `main` registers `JsonImporter` for `.json` and scans. The console command
`assets [status | list [prefix] | import [path] | wait | rescan | save | gc]` shows the counts and the first 200 assets with
their status, version, size and first line of error, imports one or all, waits, rescans the files and applies the changes,
writes the manifest and collects garbage; `status` also appears in the application's own status line.

### I. The consumer: `AssetResources<T>`

`assets::AssetResources<T>` (`AssetResources.hpp`, header-only, with a small `.cpp` for what does not depend on `T`) is the
one place where the resource cache and the database meet; `ResourceCache` stays ignorant of files. It owns a
`ResourceCache<T>` whose loader asks `AssetDatabase::read` for the cooked bytes of an id and hands them to a `Decoder<T>`
(`std::function<std::expected<T, std::string>(std::span<std::byte const>, std::string_view path)>`); `typedJsonDecoder<T>()`
is the decoder that goes with `TypedJsonImporter<T>` (the cooked JSON is the program's own, checked by its hash, so only the
depth is limited; a field `T` no longer has is a warning on the channel `assets.resources`, anything else is an error with
file, line and column). `acquire(path)` is `acquire(idOf(path))`, never null: a path with no asset, an import that failed and
bytes that do not decode are a `Ref` in the `Failed` state with the reason. A first `acquire` of an asset that is not
imported yet imports it at once on the calling thread (`request` ahead of time makes it a background job).

It subscribes to `assets::Updated` and acts at `dispatch()`, on the owner thread, which is the only place the cache may change:

| Event | Effect |
|---|---|
| `Added` | A resource cached for that path is loaded now (a path acquired before its file existed, or a file deleted and made again). |
| `Imported` | `cache.reload(id)`: the data is replaced in place, `Ref::version()` goes up, handles and `Ref`s stay valid. Skipped when the load that made the resource already saw this result (reading an unimported asset imports it and publishes the event too): the version of the database's result that each resource was made from is kept for that. A resource nobody holds is dropped by `reload`, not loaded. If the new bytes do not decode the old data stays, `Ref::error()` says why and the log has one warning. |
| `Failed` | Nothing: the database keeps its last good result and so does the cache. A resource whose first load failed loads when the file is fixed (`Imported`). |
| `Removed` | One warning if a resource was made from it; the data stays while anyone holds it and `collect()` frees it. The remembered version is forgotten, since a file that comes back is a new asset whose versions start again. |

A mod's layer that replaces a base file reloads the resource under the same id, and taking the layer away reloads the base
file's data. Everything belongs to the database's thread (the cache is single-threaded, and so is `AssetDatabase::read`).
**A resource built from another resource does not reload when the second changes**: the database tracks files, not
resources, so a material on its texture needs a mechanism of its own (phase 2).

## Decisions

1. **An asset's id is a hash of its path** **[D]** (2026-10-18, owner's "code it"). Reopen if renames of assets become common
   in the editor; a sidecar GUID can be added later as a second way to name an asset without changing the first.
2. **The cooked cache is in the state folder** **[D]** (2026-10-18). It is a cache: deletable, never committed, shared by
   nothing. A cache shared between machines or built in CI is not decided.
3. **The cache is a cache: the key decides, the manifest only hints** **[P]**. Nothing breaks if the manifest or any object is
   lost, damaged or from another version; only time is spent.
4. **A cooked file is checked when it is read, not at the scan** **[P]**. The scan costs a stat in the index for each
   asset and no I/O; the price is that a deleted cache file is found when something reads it (one repair, then an error).
5. **A dependency is a file, and the sidecar is always the first one** **[P]**. Dependencies between assets wait for
   something that needs them (phase 2's materials).
6. **One cooked file for each asset, for now** **[P]**, although the measurements show Windows' file creation as the limit of
   a cold import (1,200 to 1,400 new files a second). A cold import of a big game is a one-time cost and a warm start does
   not create files; a packed cache (append-only segments, an index in the manifest, garbage collection by rewriting) is the
   fix and is a decision for when someone waits for it.
7. **Failures keep the last good result** **[P]**, in every case an import can fail, a failure in a sidecar included.
8. **The `VFS` takes its lock through `platform::SharedMutex`** **[P]**, a thin wrapper that is `SRWLOCK` on Windows and
   `std::shared_mutex` elsewhere.
9. **Resources follow their asset through one bridge, `AssetResources<T>`, driven by the `Updated` events** **[P]**: no
   polling and no per-resource callback, the cache reloads in place at the dispatch, a resource with no holder is dropped
   instead of loaded, and a resource made from another resource is not followed (section I).

## Consequences and costs

- **Renaming a file is a new asset.** Whoever held the old id (a saved world that names `Blocks/stone.json`) must be changed
  by hand until a tool that finds references exists. A mod that moves a file breaks what refers to the old path.
- **Cold import is as slow as the file system makes new files** (above): 7.3 to 8.6 s for 10,000 small assets here, so it
  grows with the count (not measured beyond 10,000), and it does not depend on the number of threads. Warm starts do not
  pay it.
- **The parsed `Value` trees an importer builds are not counted** against the layer's budget (only the bytes are): a JSON
  document of 16 MiB makes a tree several times larger that `ParseLimits` bounds but the category does not see.
- **Imports that run in parallel can together pass a layer's limit**: each asks the category, each is refused or not, and a
  refused import fails (no retry, no queue). A failed-by-limit asset is imported again by `request` or by a change to its
  file, not by itself.
- **A layer's limit is fixed when its category is made**; the cvar is read then. Changing `assets.mod_memory_limit` later
  affects layers made after.
- **The manifest is one JSON file rewritten whole** when imports settle: 254 ms and 16.7 MiB at 50,000 assets. It was on the
  owner thread's `update`; since 2026-10-21 (ADR 007) it is on a job and the frame keeps only the copy of what it says (at most
  0.27 microseconds an asset, measured at 10,000 assets), so a binary or incremental form now only shortens the job.
- **`read` of an asset being imported waits for every import in flight**, not only its own (`waitIdle`), since the job
  system's wait is for a group. A frame that reads while a big background import runs can stall.
- **The generation stamp makes a result for an old file free to throw away, and costs the work** (a long import of a file that
  changed again is finished and dropped); there is no cancellation of a running import.
- **Hash collisions between ids are refused and reported but the refusal is not tested**: no test can make two paths with one
  64-bit hash through the public API.
- **A resource reloads one frame after the file is applied, and a reload runs the decoder on the owner thread.** A decoder that
  is slow (a mesh, a texture) stalls that frame: heavy decoding needs the loader to hand the work to the job system, which
  `ResourceCache` does not do yet (the cache is single-threaded).
- **`AssetResources<T>::acquire` of an asset that is not imported yet imports it on the calling thread** (the VFS read, the
  importer, the cache write), and `read` waits for every import in flight.
- **Linux first ran this on 2026-10-19** (the CI's suite passed): the Linux half of `platform::SharedMutex` is
  `std::shared_mutex`.

## Verification (2026-10-18)

- **Tests** (148 new, 745 in `CoreTests` in all, 746 with the FMA program): `Tests/Assets/` (`TypesTests`, `CacheTests`,
  `ManifestTests`, `ImporterTests`, `DatabaseTests`, `DatabaseStateTests`), `Tests/VFS/ChargedReadTests.cpp`,
  `Tests/App/AssetsIntegrationTests.cpp` and `AssetsCommandTests.cpp`, `Tests/Platform/SharedMutexTests.cpp` and one in
  `Tests/Cvar/CoreCvarsTests.cpp`; the importers and the `Setup` they share are in `Tests/Support/AssetFixtures.hpp`. The
  ids and the output keys are pinned (self-generated goldens: they pin the hash from now on, they do not prove it against
  anything), a damaged cooked file in every way it can be damaged, a store racing itself, a manifest that round-trips and
  one that is wrong in each field, importer choice by longest suffix, settings, dependencies (missing, appearing, touched
  with equal bytes, changed), the unchanged shortcut, a broken edit keeping the last good result, a stale result dropped,
  removal, a mod's file replacing the base game's, a layer's limit refusing an import, destruction with imports queued at
  one worker, the events delivered at the bus's `dispatch`, and the console flow end to end.
- **Builds**: a fresh configure and a full Debug build, and a Release build, under `-DENGINE_WARNINGS_AS_ERRORS=ON`, no
  warning in either; the whole suite passes in both (746 of 746 by CTest, each test alone in its process), and every `.cpp`
  of `Core`, `Tests` and `Game` passes `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers.
- **Deliberate breakage**: 370 breakages, 358 caught. The first pass (376 runs) caught 242, 95 survived and 36 did not
  compile under `-Werror`. It found one real inconsistency (`isSidecar` measured the whole path, so a file named just
  `.meta` in a folder was a sidecar while the importer lookup said it was not: fixed), dead state that was removed (the
  stamp kept on each asset, the path in an outcome, the `force` flag of an import, the dependencies of a failed sidecar)
  and about 90 gaps in the tests, now closed. **The 12 left cannot be told apart here:** an id clash and a hash of zero
  (each needs a path with a chosen 64-bit hash); empty sets left in the table of dependents (only memory); a result for a
  removed asset read through an end iterator (undefined behaviour that comes out the same by luck); `update()` before
  `scan()` returning early (there is nothing to do then); a sidecar's existence compared beside its hash (a missing file
  hashes to 0 and an existing one does not); the stamp taken before the read and not after (the hazard is a rescan between
  the two, which needs a race); a failed write of a cooked file (needs a full disk); temporary names that repeat (Windows
  refuses to rename a file that is open, so it shows only on Linux); the cache's listing not sorted (NTFS lists in name
  order, so Linux only); a folder named like a cooked file listed as one (`file_size` of a folder fails and skips it
  anyway); and the application destroying the database after the jobs (the member order does the same; a use after free
  shows only under AddressSanitizer on Linux).
- **Not verified**: the cooked cache's behaviour under a Windows scanner that is not Defender; the
  manifest at 50,000 assets inside a frame (measured as a call, not in a running game); a cache on a network folder.
- **The consumer (2026-10-19)**: 21 new tests (`Tests/Assets/AssetResourcesTests.cpp`: 20, and one in `DatabaseTests.cpp` for
  `Added`), 767 in all with the FMA program, passing in Debug and Release under `-Werror` (five full runs in each) with all 100
  `.cpp` files passing the Linux syntax check. 42 deliberate breakages, 41 caught; the first pass (45 runs: 41 caught, 1 did not
  compile, 3 survived) showed two redundant lines, removed. The one left is `Added` skipping a result it has already seen,
  which differs only after a `Removed` that was never delivered. A reload under load and a decoder that takes long are not
  measured.

## The CI run (2026-10-19)

The third question was answered by doing it: the workflow ran on a throwaway branch (`ci-trial`, which has one extra commit
that adds its name to the triggers and must not be merged), three times. The first two failed, for reasons that had nothing to
do with assets (GLFW's header wanting OpenGL's on Linux; two tests that needed many cores; three faults of the Linux crash
handler; two tests under the sanitizers), and the third, run 39292550197, passed all six jobs: Windows Debug and Release
(956 tests), Linux Debug, Release, ThreadSanitizer and AddressSanitizer with UBSan (957), 4 to 14 minutes a job, about 51
job-minutes a run. For this record: **every test of the asset database, the cooked cache and the bridge to the resource
cache passes on Linux**. The 12 mutants listed above as impossible to tell apart on Windows (some differ only on Linux: a
rename over an open file, the order of a directory's listing) were not tried again there, so those tests are still missing;
the run shows only that the tests that exist pass. What the minutes cost is the 51 job-minutes of a run, so a push to
`master` costs about that.
