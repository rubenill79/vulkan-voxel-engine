# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

The foundation of an **engine for planetary-scale voxel worlds**: seamless travel from orbit to the ground and from planet
to planet (real planets from real data, plus procedurally generated alien worlds), all of it editable, with an in-engine
editor, live reload of shaders, textures and data, multithreading throughout, and modding as a pillar.
The first game on it is a third-person colony/factory builder; interplanetary travel is a future DLC, so the
architecture has to leave room for it. Year 1 builds the engine and ends in a technical demo; gameplay is not the goal.

**The plan is `Docs/ENGINE_PLAN.md`**: scope, pillars, the architecture's layers, the load-bearing decisions (A1 to A15),
phases and spikes. Read it before proposing structure, and update it in the same piece of work as anything that changes
a decision. Its tags matter: **[D]** is decided by the owner, **[P]** is a proposal that still has to be validated (by a
spike, a measurement or the owner's word), **[?]** is open. Don't treat a [P] as settled, and don't reopen a [D] without
being asked. Decision records go in `Docs/adr/NNN-name.md` before code depends on a decision.

What exists in the repository today is the CMake scaffold (a `Core` static library, a `Game` executable and the
third-party dependencies wired up) and the first pieces of engine code: the entity-component registry (with components found by name, a world that saves
and loads as a snapshot, and a deferred command buffer), the event bus,
the resource cache, the job system, the virtual file system, the math layer (hashing, random numbers, exact
functions, noise), the assertions, the log, the crash handler and the serialization layer (descriptors of data types,
the `Value` tree, JSON with comments, typed conversion with versions and migrations, a binary format), the cvars with their command
console, the profiler (CPU zones recorded per thread, a text summary and a Chrome trace), memory (tracked categories
with limits and budgets, a linear arena and a scratch arena for each thread), the asset database (importers, a cooked
cache, live re-import, and the resource cache reloaded from it), the numeric model of places and time (an integer universe
clock, `double` poses in a tree of frames with Kepler orbits, `double` `sin`/`cos`/`atan2`, camera-relative offsets) and the
headless application
skeleton that starts these pieces in order, with their tests, and the graphics foundation (`Render/`, a library of its own
over `Core`: a Vulkan instance and device with VMA, a frame loop paced by a timeline semaphore with the retirement of
resources, a swapchain, an offscreen target, the window and Slang shaders as assets; ADR 009, **[P]** until the windowed
run has been done) and, on top of it, pictures and glTF models as assets, bindless textures, a mesh pool, pipelines built on jobs and a
scene drawn camera-relative into offscreen images (ADR 010, **[P]**, committed 2026-10-27: no window yet) and, over that, a render
graph (ADR 011, **[P]**, coded 2026-10-27, committed as 2d54d1d: passes that declare what they read and write, the barriers, layouts and attachment
operations derived, transient images pooled for each frame slot, the plan readable as data; the scene and the window's clear are drawn
through it) and, as the first piece of phase 3, documents with undo, a reflection-driven inspector and a first editor window (ADR 013, **[P]**, coded
2026-11-15, committed as d80f4b5: `Core/Include/Edit/` for the pure half and a new `Editor` library for the ImGui half; `Game --scene` has an Inspector window
for its scene file) and, as the second piece of phase 3, **terrain as data**: a generation graph evaluated on the CPU to the same bits as S3's hand-written generator,
a tile of its own samples drawn as a live preview (ADR 014, **[P]**, coded 2026-11-17 and 2026-11-18, committed 2026-11-19: `Core/Include/Gen/`; `Game --scene` draws the tile of a
generator document that a second Inspector window edits) and, as the opening of phase 4 and the first piece of spike S2, **the far terrain of a planet** (ADR 015, **[P]**,
coded 2026-11-24 and 2026-11-25, committed as d467edf: `Core/Include/Planet/`; six quadtrees on a cube's faces, a sample that is the generator's graph at the 3D point of the sphere, a pure
selection of tiles by pixels a cell, tiles made on jobs with skirts for the seams; `Game --scene --scene-file scenes/planet.scene.json` flies from orbit to the ground) and, as the second piece of spike S2, **the voxels' grid on the sphere** (ADR 016, **[P]**, coded
2026-11-26, committed as e423665: `Core/Include/Planet/{Lattice,Voxels,ChunkMesh}.hpp`; a cube-sphere lattice with the tangent mapping, turned so that the home colony sits at a face's centre, chunks of 32 x 32 x 32
blocks `{face, ci, cj, ck}` whose padding is an integer fold across the cube's edges, a block that is a function of its cell under placeholder rules, and a culled mesh) and, as the third piece of S2, **chunks that stream around the camera and hand over to the far tiles** (ADR 017, **[P]**, coded 2026-11-26, committed as 46a0abe: `ChunkStream.hpp`, `ChunkField.hpp` and `HandOver.hpp` in `Core/Include/Planet/`, the two halves of the hand-over in the scene shader; `Game --scene --scene-file scenes/planet.scene.json` draws the voxels under the camera: never run in a window) and, as the fourth piece of S2, **edits** (ADR 018, **[P]**, coded 2026-11-26, committed as a675991: `Edits.hpp`, `EditsFile.hpp`, `EditSummary.hpp` and `EditTools.hpp` in `Core/Include/Planet/`; a sparse overlay of blocks over the procedural base, saved as text or binary, made into chunks by the streaming that follows an edit, and a far-field summary: area means in blocks of 8 x 8 cells spread into the tiles by a tent kernel, a mark in the height ramp's three rows and a sink under the chunks; `Game --scene` has a `planet` console command with `crater`, `tower` and `edits`: never run in a window) and, as the fifth piece of S2, **a mark that survives distance** (ADR 019, **[P]**, coded 2026-11-27, committed right after a675991: `splatSummary` in `Core/Include/Planet/EditSummary.hpp` puts a whole mark on the samples nearest to each block of an edit in every tile coarser than a block, so that a colony is on the ramp from any distance: never run in a window) and, as the first piece after spike S2's five, **an atmosphere** (ADR 020, **[P]**, coded 2026-11-27 and 2026-11-28, committed 2026-11-28: `Core/Include/Atmosphere/` for the model and its reference by direct integration, `Render/Include/Atmosphere/` and `atmosphere.slang` for Hillaire's sky as a full-screen pass over the scene's HDR image and depth, with its tables kept between frames; the planet entry of the scene file has `atmosphere`, `null` for an airless body: never run in a window) and, as the second piece after S2's five, **stars and an exposure that follows the sky** (ADR 021, **[P]**, coded 2026-11-28, committed 2026-11-28: `Core/Include/Stars/` for catalogues (a CSV importer in the shape of the HYG database, a cooked form, a procedural sky for an alien body) and their photometry, `Core/Include/Exposure/` for a model of the light the camera stands in and a `LightMeter` that measures it on a job, `Render/Include/Stars/` and `stars.slang` for an additive pass between the scene and the atmosphere, the scene file's `stars` entry: never run in a window) and, as the third piece after S2's five, **bodies as data** (ADR 022, **[P]**, coded 2026-11-28 and 2026-11-29, committed 2026-11-29: `Core/Include/Universe/{Bodies,BodyPhysics}.hpp`; a system document with the real Sol from published numbers and an invented alien system, and `Game --scene --scene-file scenes/sol.scene.json` (or `aurelia.scene.json`) with a proxy and a place for each body: never run in a window) and, as the fourth piece after S2's five, **secular rates for the orbits and the solar system held to JPL's own ephemeris** (ADR 023, **[P]**, coded 2026-11-29, committed 2026-12-03: `OrbitRates` and `elementsAt` in `Core/Include/Universe/Kepler.hpp`, Standish's Table 1 rates and Meeus's mean Moon in `sol.system.json`, and Horizons' own vectors in `Tests/Support/HorizonsFixtures.hpp` for `Tests/Universe/EphemerisTests.cpp`: from 1950 to 2050 Mercury, Venus and the Earth are within 22 arcseconds, Mars within 59, the giants within Standish's own accuracy and the Moon within 1.53 degrees, where it had been 14.8 degrees out at 2050: never run in a window) and, as the fifth piece after S2's five, **bodies as points of light** (ADR 024, **[P]**, coded 2026-12-03 and 2026-12-04, committed 2026-12-04: `Core/Include/Stars/BodyLight.hpp`, a `photometry` of published formulas in the system document held to JPL Horizons' apparent magnitudes, and `Game --scene` draws every body under 2 pixels across as a point of light through the star pass: never run in a window) and, as the sixth piece after S2's five, **bodies lit as they are** (ADR 025, **[P]**, coded 2026-12-04 and 2026-12-05, committed 2026-12-05: every body lit from its own place with sunlight by its distance, a star's sphere that gives off its own light and proxies with their photometry's albedo: never run in a window) and, as the seventh piece after S2's five, **a sphere that follows its phase curve** (ADR 026, **[P]**, coded and committed 2026-12-05: a body's sphere as bright over its disk as its point at every angle, by one factor from the same formula, and no ambient light on it: never run in a window) and, as the eighth piece after S2's five, **Saturn's rings** (ADR 027, **[P]**, coded and committed 2026-12-05: a body's rings as data in the system document, drawn by a full-screen pass as a slab that scatters light once, with the globe's shadow on them and theirs on what is seen, within a few per cent of the almanac's light with nothing fitted: never run in a window) and, as the ninth piece after S2's five, **eclipses** (ADR 028, **[P]**, coded 2026-12-05 and 2026-12-06, committed 2026-12-06: spheres between the Sun and what is lit take their share of its light, on surfaces, in the air, in the points of light and in the camera's exposure; `Game --scene --scene-file scenes/eclipse.scene.json` starts a minute before a total eclipse at the colony: never run in a window). `Game` is a headless
`main` that makes that application (`--console` reads commands from standard input; `--window` opens a window and clears it). A first spike, S3 (`Spikes/S3/`,
off by default), measured how the job system scales and whether generation and meshing give the same hashes at any
thread count; CI also runs it with the hashes pinned, which meets phase 1's exit criterion (2026-10-20). The headless half
of spike S1 (`Spikes/S1/`, 2026-10-21) measured the numeric model from 1 AU to 1 m. The rest of the engine
is still to be written, phase by phase.

## Branches

- **`development`** — where the engine is built. Its history starts at the root "Initial project scaffold" commit.
- **`vibe-coded`** — the previous project, a voxel factory game (world generator, mesher, GPU-driven culling, ray tracing,
  upscalers, HDR, a factory simulation...). It is the **reference implementation**: its algorithms are ported and its
  measurements are the baseline (section 7 of the plan says what carries over and what is only reference), but its
  structure is not copied, since it assumes a flat float32 world. Read it with `git show vibe-coded:<path>`; its own
  `CLAUDE.md` holds the measurements and the debugging history. Its dependencies differ from this branch's (zstd, the
  upscalers' SDKs, tinyobjloader), so going back to it needs `git submodule update --init --recursive`; a build folder
  belongs to one branch.
- **`tutorial`** — the classic Vulkan tutorial (docs.vulkan.org/tutorial/latest), complete, also on `origin/tutorial`.
  Don't rewrite its history, and don't treat its version of this file as current: it documents a workflow
  (fetch-and-diff chapter attachments, verbatim comment preservation) this project has moved past.
- **`master`** — reset to a root scaffold commit of its own. See the force-push rule below.

## Working with the user on this project

The "Building a Simple Engine" series (docs.vulkan.org/tutorial/latest/Building_a_Simple_Engine/) was the first guide
for this engine, before the plan existed. It does not set the order of the work, and nothing is transcribed from it: a
chapter is still fine to read for a concept, and the tutorial's own example codebase and test assets stay unfetched
unless we get stuck on something specific.

**Decisions already made** (the plan has the reasons and the ones still open):
- Cubic blocks of 1 m, with partial-height shapes for finer steps **[D]**. No voxel LOD: exact voxels near the player and
  the far-terrain model (tiles sampled from the generator) far away **[D]**. Roads, rails, belts and other linear
  infrastructure are free-form spline networks beside the blocks, not forced onto the grid **[D]**.
- No multiplayer. Windows and Linux. Modding is a pillar, a designed and versioned surface.
- Machines and trains in the manner of the Create mod are a wish "to be examined" (spikes S7 and S8), not a commitment.
- **The same numbers everywhere [D]** (2026-10-16): deterministic code (generation, noise, CPU meshing, the simulation,
  hashing, random numbers, anything saved or hashed) gives the same bits on Windows and Linux, at any thread count and
  with any compiler setting. The rules (exact float operations only, none of the C library's math functions, no fused
  multiply-add, fixed-order sums) are in `Docs/adr/002-determinism.md`; don't use `std::pow`, `std::exp`, `glm::pow` or
  `std::` random distributions in that code.
- **Plain headers + `.cpp` files, not C++20 modules.** The previous project was first written as modules and then
  converted back after measuring it on this toolchain (Windows, clang + libstdc++, Ninja): a clean build took 75 s vs 10 s
  with headers + a precompiled header; editing one low-level module rebuilt 17 files (69 s) vs ~6 s for the equivalent
  header edit; every module that touched Vulkan embedded its own ~60 MB copy of Vulkan-Hpp (839 MB of `.pcm` in total,
  since `import std` isn't available with libstdc++); and clangd memory-maps the build's `.pcm` files, which on Windows
  blocks ninja from rewriting them. Don't reintroduce modules without re-measuring.

**How we work** (still true from the classic-tutorial phase, plus the plan's working agreements):
- User says "code it" / "write it" to trigger implementation, "commit it" to trigger a git commit — never write
  application code or commit unprompted. During architecture discussion don't push toward "code it": the user sets the
  pace, and the open questions are surfaced first.
- Prototypes (the spikes) are throwaway and answer one question; their code is not the foundation. Every phase ends with a
  measured, runnable result, and a claim of speed comes with numbers (hashes before and after, as `cpu_check` did).
- Verify with an actual `cmake --build` — often a full clean reconfigure + build, plus running the exe to check for
  validation-layer errors once there is one — before claiming something works. Never assert success without testing it.
- Prefer `git commit --amend` over a new fixup commit when a fix belongs to a piece of work that's still effectively "in
  progress" from the user's perspective.
- Pure CMake/build-tooling/`.clangd` scaffolding not tied to a specific piece of engine work gets folded into the root
  "Initial project scaffold" commit — never left scattered across unrelated commits. The documentation (`CLAUDE.md`,
  `README.md`, the plan) is its own commit on top of the root, by the user's call, so it is not folded in. The surgical
  procedure, used repeatedly and safely: `git branch backup-before-<description>` → isolate the scaffolding diff
  (`git stash push --keep-index -u ...`, or a plain stash of everything else if nothing's staged) → detach HEAD to the
  root commit (the working-tree diff carries forward automatically) → `git commit --amend` → `git rebase --onto
  <new-root> <old-root> <branch>` to replay every later commit → `git stash pop` to restore other WIP → a full clean
  rebuild to verify → `git branch -D` the backup branch once verified.
- End every commit message with the `Co-Authored-By`/`Claude-Session` trailer given in the session's own system reminder.
- **Never force-push `master`** — a hard rule, not a judgment call, even on direct request. When the remote needs updating
  after a history rewrite, tell the user the exact command (`git push origin master --force-with-lease`) and let them run
  it themselves. Any other branch is pushed (forced, when its history was rewritten) only when the user asks for it in
  that moment, with `--force-with-lease` pinned to the commit the remote is expected to be at.
- Don't reach for an interactive clarifying-question tool on open-ended architecture-polish questions — state a plan or
  just make the reasonable call, and wait for direct correction rather than asking upfront. Foundational, hard-to-reverse
  direction calls (like the ones above) are a different matter — worth actually asking about.

**Architectural principles** (apply to whatever structure the engine ends up with):
- Layers depend only on the ones below them in the plan's list (L0 core, L1 services, L2 render, L3 universe and world,
  L4 editor, L5 game); a lower layer never includes a higher one, and the engine knows nothing about factories, belts or
  recipes: those are L5 and mods.
- A resource or method belongs in whichever unit needs only its own state.
- Cross-cutting *per-frame* orchestration (drawing a frame, recording command buffers, transitioning resource state) stays
  in one clearly-designated orchestrator, not scattered across resource-owning units.
- Cross-cutting *setup-time* logic that needs two units' state stays with whichever one's constructor already receives the
  other as a dependency, rather than inventing a third "owner."
- A tiny helper needed identically in two unrelated places gets duplicated rather than extracted into a shared-utility file
  for just two call sites — revisit only if a third call site appears.
- C++ destroys members in reverse declaration order — member declaration order matters for correct teardown whenever RAII
  wrappers depend on each other.
- Engine code states its conditions with `ENGINE_ASSERT` (a programmer's mistake, debug builds) and `ENGINE_CHECK`
  (always on: input from files and mods, state that must not go on), never `<cassert>`, and says what it does through the
  log (`logging::info(channel, ...)`), never `printf` or `std::cout`. Don't call a logging function while holding a lock
  that a sink or an assertion handler could need, and don't let a check fire while one of the log's own locks is held.

## Build

Toolchain is always MSYS2 with clang + Ninja (single-config generator), on both Windows and Linux — there is no
MSVC/Visual-Studio-generator support to worry about. Required MSYS2 (`ucrt64`) packages: `mingw-w64-ucrt-x86_64-clang`,
`-clang-tools-extra` (clangd), `-ninja`, `-gdb` (used by VS Code's `cppdbg` launch configs — see below), `-lldb`; its
`bin` folder (`C:\msys64\ucrt64\bin`) has to be on `PATH`. CMake itself is installed standalone (not an MSYS2 package).

```sh
# Configure (first time / after adding source files or CMake changes to dependencies). The compiler must be given
# explicitly: on this MSYS2 setup the default cc/c++ resolve to GCC, not clang.
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++

# Build
cmake --build build

# Run from build/Game (the build puts the compiled shaders there, in Shaders/slang.spv)
cd build/Game && ./Game.exe   # ./Game on Linux

# Headless by default: ./Game.exe --help lists the options; ./Game.exe --console reads commands (help, status, save, quit...)

# A window: ./Game.exe --window [--frames N] [--stress] clears a window to a moving colour on the frame loop. --stress resizes,
# minimizes and changes the present mode on a schedule, turns the validation layer on whatever `render.validation` says (a Release
# build has it off) and its synchronization checks too (`render.sync_validation`, ADR 011), and exits 1 if the layer is missing or said
# anything (the scripted run of ADR 009: `--window --frames 12000 --stress`). It opens a window, so it is the owner's to run, not an
# automated check. In it the `render graph [text | dot]` console command shows the last frame's plan.

# The tests that need a GPU (and never a window) are off by default: configure with -DENGINE_GPU_TESTS=ON, run `ctest -L gpu`

# Spikes (throwaway programs that each answer one question of the plan) are off by default: configure with
# -DENGINE_BUILD_SPIKES=ON, build, and run build/Spikes/S3/spike_s3 (a Release build, for the timings; the options are
# at the top of Spikes/S3/Main.cpp). CI configures with it ON in the jobs that are not a sanitizer's, for the two CTest
# entries that pin S3's hashes (`ctest -L golden`: 5.7 s and 3.6 s in Release here, 85 s and 33 s in Debug)
```

Release build: `-DCMAKE_BUILD_TYPE=Release`. `RESOURCES_PATH` (see `Game/CMakeLists.txt`) switches automatically based on
the build type, no manual editing needed. A Release build carries debug info (`-g`, a PUBLIC option of `Core`) so that
the stack trace of a failed assertion and a crash report have names in them; see "Assert" under "Folder architecture".

The code written so far (the ECS registry, the event bus, the resource cache, the job system, the virtual file
system, the math layer, the log, the crash handler, the serialization layer, apart from its header `GlmTypes.hpp`,
which describes glm's vectors, the cvars, the profiler, the memory layer, the asset database and the application skeleton) uses none of the third-party libraries
(`Core` links `glm` and the thread library, and `tinygltf` privately, a line that nothing in `Core` uses any more). GLFW, ImGui, stb, tinygltf (its glTF importer), Vulkan, VMA and the Slang compiler are `Render`'s. To check that a dependency is wired up before real code uses it, add a throwaway `.cpp` that uses it, build
it, and take it out again.

Requires the Vulkan SDK installed and discoverable (`VULKAN_SDK` env var), used for `find_package(Vulkan)`, for `slang.h`
(only the header is needed to build `Render`'s shader importer: `slang.dll` or `libslang.so` is loaded by name at run time, from the
SDK's `Bin` folder first, so a machine without the SDK builds and runs everything else, and the Slang tests say `skipped`) and to
locate `slangc` for the build-time shader step of `Game`.

Submodule dependencies must be checked out: `git submodule update --init --recursive`.

Tests: `ctest --test-dir build --output-on-failure` (or run `build/Tests/CoreTests`); "Testing" below says what gets
tested and how. There is no linter configured yet.

## Testing

Test what can go wrong silently and what can't be checked by eye, and nothing else. Tests live in `Tests/`, mirroring the
layers (`Tests/<Layer>/`), and are one executable, `CoreTests`, registered with CTest (plus `FmaTests`, a second build of
the math tests, `RenderTests` and `RenderGpuTests`, the graphics layer's, and `EditorTests`, the editor's: see below).

- **Unit tests** for the contracts of the low-level layers (L0 and L1: containers, ECS, events, jobs, math, serialization,
  VFS). A new low-level piece lands with its tests: the contract, plus the failure modes that stay hidden (stale handles,
  ordering, re-entrancy, double destruction).
- **Golden hashes** for the generator, mesher and simulation: a fixed seed gives a fixed hash, at 1, 4 and 16 threads, on
  both operating systems (`cpu_check`, generalised). Updating a golden value needs a stated reason. The first are spike S3's
  two tests, label `golden` (`ctest -L golden`; see `Spikes/` under "Folder architecture").
- **Round trips and fixtures** for saves and mod data (write then read is equal; committed old files still load), and
  fuzzing of the loaders, once those exist.
- **Image regression and budgets** for rendering, from phase 2: frozen poses compared with a tolerance, zero validation
  errors in a scripted run, performance numbers tracked.
- **Render** (ADR 009 section G): **`RenderTests`** (`Tests/Render/`, 364 cases and about 368,900 assertions; Debug 12.5 s
  and Release 1.2 s) holds what needs no GPU and runs everywhere, CI
  included: the policy functions (which frame to wait for, the slot, present mode, surface format, extent, image count, what to do
  about a framebuffer), the scoring and feature check of devices on made-up candidates, the retirement list (8 threads
  retiring 100,000 things while frames advance), the text and counts of validation messages, the barrier fields, the shader
  binary, the cvars, the slot table, the range allocator, the upload ring, the pipeline keys, the scene's arithmetic (projection,
  view, nodes, frame constants), the render graph's usage table, its barriers (every pair of usages, and a hazard simulator written
  apart from the graph that plays the barriers of random graphs back and must find none, with the control that takes one barrier out and
  must find a hazard), its compile (culling, lifetimes, each refusal with its message), its text as a golden, its `dot` through a small
  parser and its budgets, the cooked texture and model formats with every refusal, the texture and glTF importers on
  hostile input (a truncated or flipped file, a count of 10^9, a path that leaves the folder, JSON 100,000 levels deep) and the
  chain from an edit of a picture or a model to the resource reloaded in place, and, where the SDK's `slang.dll` is found, the
  Slang compiler, the importer and a shader reloaded through the
  asset database; **those say `skipped` and return when there is no compiler** (run `RenderTests -s` and look). **`RenderGpuTests`**
  (`Tests/RenderGpu/`, 190 cases and 102,790 assertions, Release about 60 s, a `gpu::World` that makes a device for no
  surface; the bindless set, uploads, textures, the mesh pool, models, pipelines, the render graph's executor and pools and the scene, with **image regression**: a frozen
  scene drawn offscreen and read back, compared with a tolerance of two levels, the same object at 1 m, 1 km, 1,000 km and 1 AU, a planet's tiles from orbit, across their seams and from 100 m (ADR 015) and a patch of voxel chunks across a cube's edge (ADR 016) and the tile's drop and the chunks' dissolve (ADR 017) and the dug, built and old rows of the marked ramp (ADR 018) and a colony as a mark on the tiles of six levels (ADR 019) and the atmosphere's sky from the ground, the limb from orbit, a surface in the air and the Moon's distance against a CPU integral that has no table, at 1.4 to 2.6% of the peak (ADR 020) and a star's flux against its magnitude, the depth test, the planet's horizon and the air's extinction (ADR 021) and points given for a frame, their clamp to a half float and their limits (ADR 024) and a draw's own light, the scene's limit of 60,000 and the game's sphere against a Lambert sphere and its point (ADR 025) and that sphere lit from the side against a Lambert sphere's phase, with a draw's own factor on the ambient light (ADR 026) and the rings' pass against a ringed globe worked out ray by ray, rings in front of and behind surfaces with both shadows, a ring narrower than a pixel and the order of many (ADR 027) and spheres' shadows on surfaces against the model and the sky under the Moon against the reference (ADR 028)) renders offscreen and never opens a
  window; it is built only with `-DENGINE_GPU_TESTS=ON` and registered under the label `gpu` (`ctest -L gpu`, TIMEOUT 300), CI
  does not set it (no GPU there, no software Vulkan: ADR 009 question 3), a test says `skipped` when no GPU can run the engine,
  and **every test checks that the validation layer said nothing, with its synchronization checks on** (`render.sync_validation`,
  ADR 011: a barrier a pass lacks is a message like any other). On this machine check `nvidia-smi` first, keep
  the runs short, and do not run it while the owner is playing. A single case run with doctest's `-s` crashes in
  `UploadTests.cpp` (a dangling string in a stringified `CHECK`; older than the graph): run without `-s`.
- **Editor** (ADR 013): **`EditorTests`** (`Tests/Editor/`, 56 cases and 668 assertions (the last two, `GeneratorEditTests.cpp`, are ADR 014's), no GPU and no window, so they need no special machine and are built with everything else, one CTest entry for each case; not run on Linux yet, only syntax-checked)
  draws the inspector and the workspace on a **headless ImGui context** (`Tests/Editor/EditorHarness.hpp`: a `Screen` with `frame`, `hover`, `click`,
  `drag`, `press`, `type`, `tap` and `item(name)`, which says where an item was drawn, because the inspector's `InspectorOptions::onItem` (and
  `WorkspaceOptions::onItem`) names each item by its path and a suffix: `$.items[1]#remove`, `$.tags#key`, `$.model#unknown`, `reload`, `keep-mine`,
  `toolbar.save`, `menu.undo`, `menu.inspect.<n>`). No test depends on the font or on the layout; what the context cannot show (the text that is drawn,
  how a drag feels) is not tested. **A click on an item of a menu that is off leaves the menu open, and an open menu takes the first click on another
  window for itself**: a test closes the menu first (the mutation pass showed a toolbar test that had tested nothing for this reason). The pure half
  (`Tests/Edit/`, 96 cases: `History`, `Document` with a model-based run of random sets, gestures, undos, redos and saves, `LayerFile`, the walker's golden
  text) and the Application's editor layer (`Tests/App/ApplicationEditorLayerTests.cpp`, 13 cases) are in `CoreTests`.
- **Not tested:** glue code, editor layout, anything quicker to look at than to assert. No mocks of Vulkan.

How it runs: CTest labels (`unit`, `golden`, `gpu`) once there is more than one kind, where the default run is `unit`
and `golden` and GPU tests are opt-in. Both Debug and Release are run, since asserts on and off behave differently. The
warnings bar is `-Wall -Wextra -Wpedantic -Wshadow` clean, set in CMake for our own targets (not `-Werror` by default;
CI passes `-DENGINE_WARNINGS_AS_ERRORS=ON`). The sanitizers are not available on
the MSYS2 clang install here (the ASan and UBSan runtime libraries are missing, and TSan does not exist for the Windows
target at all), so they run in CI on Linux; here the tests lean on live-instance counters and on comparing against a
plain model. For anything
tricky, break the code on purpose once and see the test fail: a test that cannot fail is worth nothing.

The framework is **doctest** (v2.5.3, a submodule under `Tests/Dependencies/doctest`, adopted 2026-10-16 with the job
system). A test is a `TEST_CASE("name")` block; `CHECK(...)` stays active in Release and does not stop the test,
`REQUIRE(...)` does. Every test case is its own CTest entry (found by asking the built executable, so a new test needs no
CMake re-run) with a 120 s timeout, so a test that hangs or crashes fails alone, and
`build/Tests/CoreTests --test-case="*cache*"` runs a subset. The rules that come with it:
- Test names are unique: CTest runs a test by name, so a duplicate makes every entry of that name run all of them.
- Asserts are thread-safe, so a job may `CHECK`. It never uses `REQUIRE`: that throws, and a throw out of a `noexcept`
  job ends the program.
- A test waits for every job it started before it ends, and uses subcases only from its own thread.
- A test reads what code logs through a `MemorySink` held by a `logging::ScopedSink`, and sees a failed assertion with an
  `assertion::ScopedHandler` (the handler returns, so the code goes on). Channel names in tests are unique (`test.<what>`),
  because channels live as long as the program. The test program silences the console sink once (in
  `Tests/Logging/LogTests.cpp`), so that the warnings and errors tests write on purpose do not fill the output.
- doctest cannot skip a test at run time. A test that needs something this machine may refuse (a symbolic link on
  Windows needs administrator rights) says `MESSAGE("skipped: ...")` and returns, which counts as a pass without
  checking anything. Run `CoreTests -s` and look for those messages before trusting a green run on a new machine. The
  skips on the Windows development machine: the two tests of symbolic links to files (`Tests/Platform/` and
  `Tests/VFS/`); junctions, which Windows allows, are tested. The tests that need a sparse file of 5 GiB skip the same
  way on a file system that cannot make one. A test that cannot even be compiled on one system
  (`#if !defined(_WIN32)`) is worse, since it is not listed at all: the file system test of names Windows cannot hold.
- A test never compares text that carries a figure the operating system reports: the application's `status` has the
  process's resident memory, which moved between two calls and failed a comparison of two `status` texts one run in three
  (found 2026-10-18 by running the whole suite again after a header change; it had been waiting since the memory layer).
  The test leaves that line out of both sides.
- A crash is tested in a child process: `Tests/CrashHelper/` (its own executable, built before `CoreTests`, whose path is
  compiled in as `ENGINE_CRASH_HELPER`) crashes on purpose in each way a program can, and the test reads the report
  folder it leaves (the text, the stack, the dump's streams) through `support::runProcess`, with a 60 s limit. These tests
  run for real on both systems. Under ThreadSanitizer and AddressSanitizer (the Linux sanitizer jobs) they say `skipped`
  and return, since those runtimes take the signals for themselves; the plain Linux jobs run them.
- A test of threads forces their overlap and never relies on the scheduler or on the number of cores: the CI's runners
  have two. A `std::latch` makes every thread hold what it took before any lets go (the memory churn test expected a
  refusal that never came when the threads ran one after another), and a test that must run "long enough" runs for a
  time with a minimum number of rounds, not for a fixed number (the shared mutex test took over 130 s on one processor
  with 20,000 hand-overs). Pin the process with `start /affinity 3` (or `Process.ProcessorAffinity`) to try it here.
- A test that asks the runtime for an impossible amount of memory gives the code an upstream that refuses on purpose
  (`support::CountingResource` with `allowed = 0`): under a sanitizer `operator new` stops the program for a request of
  `SIZE_MAX` instead of throwing. A test of the resident size is skipped under AddressSanitizer, whose quarantine keeps a
  freed block mapped.

**`FmaTests`** (`Tests/Fma/`, x86 only) is the safety net under the rule "no fused multiply-add": the tests of `Tests/Math/`
and (since 2026-10-21) of `Tests/Universe/`, with `Core/Src/Universe/Frames.cpp` compiled in too, and (since 2026-11-17) the evaluator's (`Tests/Gen/Evaluate*.cpp`, with
`Core/Src/Gen/{Ops,Program,Evaluate}.cpp`) and (since 2026-11-25) the planet's (`Tests/Planet/`, with `Core/Src/Planet/`) and (since 2026-11-28) the star sky's (`Tests/Stars/ProceduralTests.cpp`, with `Core/Src/Stars/{Procedural,Catalogue}.cpp`) and (since 2026-11-29) the bodies' (`Tests/Universe/BodiesTests.cpp`, with `Core/Src/Universe/Bodies.cpp`), compiled a second time with
`-mfma -O2` (the optimization is forced in every build type, because clang does not fuse at
`-O0` and a Debug run would prove nothing), which must give the same pinned values and golden hashes as `CoreTests`. It
passes only because `Core` carries `-ffp-contract=off` as a PUBLIC option: take that out and three tests fail (tried).
A test of its own shows the build can fuse (a file compiled with `-ffp-contract=fast` differs from the engine's rule on
about a quarter of random `a*b+c`), so a pass means something. It is one CTest entry (`fma_build_of_the_math_tests`, with
its own `main()`), and it exits with code 77, which CTest shows as skipped, on a CPU without FMA. On ARM a fused
instruction is part of the base architecture, so `CoreTests` already runs with it and this program is not built.

**CI** (`.github/workflows/ci.yml`) runs **only when something is merged into `master`**: a push to it. There is no
pull-request trigger and no manual one, by the owner's call (2026-10-16): the repository is private and the Actions
minutes are limited, and nothing runs on `development`. The jobs:
- **Windows**, Debug and Release: MSYS2 UCRT64 with clang, Ninja and CMake from MSYS2, and the Vulkan headers and loader
  from MSYS2 (the Vulkan SDK is not installed);
- **Linux**, Debug and Release: Ubuntu 24.04, clang 22 from apt.llvm.org with libstdc++ 14, CMake from PyPI (the project
  needs 4.0 and Ubuntu's is older), `libvulkan-dev` and the X11 and Wayland development packages GLFW builds against;
- **Linux under ThreadSanitizer**, and **under AddressSanitizer with UBSan**: Debug, the whole suite, the first error
  stops the run (`-fno-sanitize-recover=all`).

All of them configure with `-DENGINE_WARNINGS_AS_ERRORS=ON` and run `ctest`; the four that are not a sanitizer's also configure
with `-DENGINE_BUILD_SPIKES=ON`, for the two tests that pin the hashes of spike S3 (below). `slangc` is only looked for when there is
a shader to compile, so that no job needs the Vulkan SDK. The two third-party actions are pinned to a commit, not a tag.
**Status: run on GitHub for the first time on 2026-10-19, on a throwaway branch (`ci-trial`, three runs; the third, 39292550197, is green in all six jobs: 956 tests on Windows, 957 on Linux, 4 to 14 minutes a job, about 51 job-minutes a run).** What was checked locally before it: the YAML parses and the triggers are exactly a push
to `master`; the Windows job's configure and build commands, with `-Werror`, are clean in Debug and Release with 956
tests passing (955 of `CoreTests` and the FMA program), and `-Werror` fails the build on a warning (tried on purpose); the code compiles with the ASan and UBSan
flags under `-Werror`; and every `.cpp` of `Core`, `Tests` and `Game` (113 files, the FMA program with the `-mfma -O2` it is built with) passes `clang -fsyntax-only` for
x86_64 Linux against Ubuntu 24.04's own headers (glibc 2.39, libstdc++ 14, from the `.deb` packages, unpacked into a
folder: `--target=x86_64-linux-gnu --sysroot=...`), which found one real Linux-only error in an existing test (an
ambiguous `below(~0ull)`, where `unsigned long long` is not `uint64_t`, fixed). What the first runs found, which no local check could:
the package names (apt.llvm.org's clang 22 and `libclang-rt-22-dev`, the MSYS2 Vulkan packages) installed on the first run
and the sanitizers ran from the second, without a change to them; Linux itself did not compile (`glfw3.h` includes `GL/gl.h` unless `GLFW_INCLUDE_NONE` is defined: set on the `glfw`
target); two tests needed many cores (a 2-vCPU runner; both reproduce here by pinning the process to one or two logical
processors); and on Linux the crash handler had three faults of its own (below, under Crash). What the run shows: **the
pinned golden hashes and bytes (math, snapshots, the binary format) are the same on Linux as on Windows**, the crash
tests run for real on the plain Linux jobs, and the ThreadSanitizer and AddressSanitizer jobs pass. The remarks "beyond
the syntax check" in the entries below were written before this run. To run it again before a merge,
push a throwaway branch with its name added to `branches` in the file, and take the name out again before merging (this
one's commit, `6ba6bea`, is not on `development`). CI on Windows and Linux with a reproducible-hash test is the phase 1 exit criterion of the plan, and it
was **met on 2026-10-20** with spike S3's run as the workload (a stand-in until phase 5's generator and mesher): run
39334109937 on a throwaway branch (`ci-trial-2`; its trigger commit is not on `development` either) was green in all six
jobs, with 958 tests on Windows, 959 on Linux and 957 in the sanitizer jobs, which leave the spikes out. **Linux gave the same
two hashes as Windows**, and the control (the generator allowed to fuse) changed the generation hash there too. The pinned test
takes 7 s on Linux and 14.5 s on Windows in Release, and 197 s and 224 s in Debug, on the runners' two vCPUs with the two
tests side by side; their `TIMEOUT` of 600 s is a property of the tests and overrides `ctest --timeout 120`. One job failed
once for a reason outside the code (the MSYS2 package mirror answered HTTP 429) and passed when rerun.

## Folder architecture

- **`Docs/`**: the plan (`ENGINE_PLAN.md`) and, as they get written, the decision records (`adr/`; so far
  `001-modding-security.md`, proposed, `002-determinism.md`, whose guarantee is decided and whose rules are proposed, and
  `003-reflection-and-serialization.md`, whose three questions were taken as answered with the recommendations when
  the owner said "code it" (2026-10-17) and whose text half and binary half are written (the binary half's two questions, a blob kind and no checksum, were
  taken the same way on 2026-10-19), and `004-memory.md`, whose two questions were
  taken the same way on 2026-10-18 and which is written except for the per-frame generations, and `005-assets.md`, whose
  first two questions (ids from paths, the cooked cache in the state folder) were taken the same way on 2026-10-18 and
  whose third, a run of the CI on a throwaway branch, was done on 2026-10-19 (green after two rounds of fixes), and `006-world-snapshots.md`, whose two questions (an entity
  in a file is a file-local number remapped on load, and the ECS keeps its sparse sets with A5's wording corrected) were
  taken as answered with the recommendations when the owner said "code it" on 2026-10-19), and `007-task-graph-and-budgets.md`,
  whose three questions (a task graph whose edges come from declared reads and writes, a time budget for main-thread work,
  and cancellation by group) were taken as answered with the recommendations when the owner said "code it" on 2026-10-21,
  and which is written), and `008-numeric-model-frames-and-time.md`, whose three questions (an `int64` universe clock,
  deterministic `double` `sin`/`cos`/`atan2` within 1 ULP, a first coding of value types and measurements only) were taken
  as answered with the recommendations when the owner said "code it" on 2026-10-21, and which is written: the headless
  half of spike S1 (a tree of frames with analytic poses, camera-relative offsets as the only place a `float` is made), and
  `009-graphics-foundation.md`, whose three questions (a `Render` library of its own beside `Core`, VMA as a submodule, GPU
  tests opt-in with no software Vulkan in CI) were taken as answered with the recommendations when the owner said "code it" on
  2026-10-21, and which is written (with its "Result": the measurements, 160 of 165 breakages caught, and what is not shown), and
  `010-drawing-a-scene.md`, whose three questions (vertices pulled from addresses, a model's images inside its cooked blob, no GPU texture
  compression) were taken as answered with "all recommended" on 2026-10-21, and which is written with its two "Result" sections, and
  `011-render-graph.md`, **proposed 2026-10-27, its three questions taken as answered with "all recommended" the same day, coded the same day and committed as 2d54d1d, with its "Result"**: passes that declare their reads and writes, barriers, layouts and
  attachment operations derived from them, transient images pooled for each frame slot, a graph that can be read as data; the answers are
  declaration order with no scheduler, transients per slot with no aliasing yet, and synchronization validation as an opt-in oracle; and
  `012-input-ui-and-gpu-timing.md`, **proposed 2026-11-07, its four questions taken as answered with the recommendations on 2026-11-14, coded and tested 2026-11-15 with its "Result", committed as 33580ac and pushed, run in a window once (the owner's `--window --stress` of 2026-11-15) and `--scene` never**: input as engine-owned keys with
  names and named, rebindable actions (events on the bus, GLFW only in `Window`), ImGui drawn by our own renderer as the last pass of the graph
  (bindless texture slots as `ImTextureID`; ImGui's stock Vulkan backend stalls the queue with `vkQueueWaitIdle` on every new glyph), GPU
  timestamps at the boundaries between passes read back without waiting and calibrated to the profiler's clock, a `frame::Viewer` that owns
  the windowed loop, and `Game --scene` as the render half of spike S1; and
  `013-inspector-and-undo.md`, **proposed 2026-11-15, its four questions taken as answered with the recommendations the same day ("all recommended"), coded and tested the same day with its "Result", committed as d80f4b5, never run in a window** (the first piece of phase 3): a
  document is a working copy of a described value (a loaded resource is shared and read-only, so it is never edited in place) with a revision
  and a history; every change is `setValue` by path, an edit is `{path, before, after}` and a gesture is the unit of undo; the inspector is a pure
  walker over (type, object) with an ImGui visitor; the answers are that Save writes into an `editor` layer (so the hand-written file and its
  comments are never touched), that a change on disk under unsaved edits shows a banner with Reload and Keep mine, that the pure half lives in
  `Core/Include/Edit/` and the drawing in a new `Editor` library, and that undo is per document. The code differs from the record in a few places that the
  "Result" lists: a sequence is drawn a page at a time and not through a clipper, adding to or removing from a sequence is an edit of the whole sequence,
  a save is recognized as ours by value (the last eight), and the shortcuts read the raw bindings (ImGui's capture flag is up over any clicked window), and
  `014-generation-graph.md`, **proposed 2026-11-17, its four questions taken as answered with the recommendations the same day ("ADR 014", then "all recommended"), coded and tested 2026-11-17 and 2026-11-18 with its "Result", committed 2026-11-19, never run in a window** (the second piece of phase 3 and its exit criterion): terrain as data, a graph of named
  nodes (`{op, inputs by port name, params by name}`) beside a fixed column-rules structure, a described value so that documents, undo, the inspector, live
  reload and the editor layer of ADR 013 work on it unchanged; compiled once and evaluated on the CPU over batches of sample points (a loop for each node,
  exact operations only, no fused node), held to **S3's pinned generation hash `597a2e4fad553cd3` at 0, 1, 4 and 16 workers** through a new `--generator` option of
  the spike (**met**, and **the speed bar of at most 1.5 times the hand-written generator is met with 1.16 to 1.18**); a preview that is a tile of the generator's own samples, meshed and drawn in `Game --scene`, regenerated on jobs and cancelled by the next edit;
  the pure half in `Core/Include/Gen/`. The questions were the evaluation model, the CPU tile preview, no GPU evaluation in version 1, and a uniform node with an op
  table and no `Variant` kind in serialization. The code differs from the record in a few places that the "Result" lists (the mesh is put in the pool on the owner thread,
  the preview service and the mesher are in `Core` and not in `Game`, the carving field is gathered across columns, the evaluator works 256 points at a time).
  It also paid a debt of ADR 002: the scan of deterministic code for banned calls, run as a test, and
  `015-far-terrain-on-a-sphere.md`, **proposed 2026-11-24, its four questions taken as answered with the recommendations the same day ("all recommended"), coded and tested 2026-11-24 and 2026-11-25 with its "Result", committed as d467edf, never run in a window** (the first piece of spike S2 and the opening of phase 4): a quadtree on each face of a cube with the
  tangent mapping, a sample that is the generator's graph at the 3D point on the sphere (two new ops, `noise.fractal3` and `noise.ridged3`), skirts for the seams, and a pure selection of tiles by pixels a cell,
  with estimates from throwaway scripts (at most about 1,300 tiles from orbit to 2 m at 64 cells and 4 pixels a cell) and the finding that the tile count near the ground is decided by how tight a tile's
  relief bound is. **Result:** a descent from 20,000 km to 2.4 m above the ground selects at most 1,046 leaves (the estimate was 1,342) and a tile costs about 2 ms on one thread; **0 background pixels
  through the seams with skirts and 158 without** (offscreen image tests); the code differs from the record in a few places that the "Result" lists (the relief bound comes from the nearest ancestor that has samples,
  hysteresis in the selection, a tile is one job, tiles have a mesh pool of their own, and the fused control has no case of its own for the new ops), and
  `016-voxels-on-a-sphere.md`, **proposed 2026-11-26, its four questions taken as answered with the recommendations the same day ("commit it and go next"), coded and tested 2026-11-26 with its "Result", committed as e423665, never run in a window** (the second piece of spike S2): the voxels' grid is a cube-sphere lattice with ADR 015's
  tangent mapping, turned by a quaternion that is a field of the body so that the home colony sits at a face's centre (cubes to 1.5% within 1,100 km of home, parallelepipeds far from it, eight corners where three cells
  meet), with one address `{face, i, j, k}` for every block, no seam and neighbours across a cube's edge by an integer fold; chunks of 32 x 32 x 32 whose positions are made from integers relative to the chunk's origin; a block
  is a function of its cell (the planet's graph at the column's direction, `floor`, placeholder rules). The questions were the grid (a lattice turned to home, against local grids on the tangent plane, grids anchored where
  the player builds, and the unturned cube), whether it shares the far tiles' cube, a placeholder rule set for the blocks, and how much of S2 the record is. **Result:** 99.68 to 99.96% of land columns have the voxel's top
  within 0.5 m of the far tile's surface (all within 1 m; it holds nearly by construction), shared chunk corners agree within 4e-6 m, 0 background pixels across a cube's edge, **a chunk is 0.46 to 0.54 ms to generate whatever it
  holds and a surface chunk about 1,000 faces and 145 KB**, and **a column's chunks resample the same surface, so a column cache is the streamer's first need**; a mutation pass of 672 mutants (538 caught the first time, 88
  survivors, 46 of them gaps closed, 34 judged), and
  `017-streaming-chunks-and-the-hand-over.md`, **proposed 2026-11-26, its four questions taken as answered with the recommendations the same day ("commit it and go next"), coded and tested 2026-11-26 with its three "Result" sections, committed as 46a0abe, never run in a window** (the third piece of spike S2): the chunks around a camera are made by jobs whose unit is **a column** (one sampling of the surface for every layer wanted over it), kept by a `ChunkField` (the wanted set from `chunksAround`, made again each 8 m **ordered by column**, evicted by distance with a margin and by a memory budget under least-recently-used, never a wanted chunk) and **handed over to the far tiles by two functions of the distance from the camera**, the same in `Core` and in the scene shader: the tile sinks `drop` metres (2) toward the planet's centre inside `inner` and the chunk dissolves into it by interleaved-gradient-noise `discard` from `inner` to `outer`, no blending and no multisampling; the lattice's turn comes from the scene entry's `voxels.home` (`turnHomeToFaceCentre`) and not from where the camera first was. The questions were the unit of a job, how tiles and chunks meet, how a chunk dissolves with one sample, and how much of the record the view is. **Result:** **a job for each column is 8.1 times as fast as a job for each chunk** (260 ms against 2,115 ms for the 4,352 chunks of a ball of 256 m on one thread, the same 268,165 faces), a chunk-by-chunk order of asking sampled each column 3.7 times (949 samplings for 256 columns) and the column order makes it once; a field settles in 267 ms at 0 workers and 34 ms with 15; flights at 20 and 100 m/s never miss a chunk within 64 m and an `update` is p99 1.5 to 1.7 ms; **in pictures** (offscreen, in two flat colours) **no tile pixel inside the ring, no background pixel through it or where a chunk is missing, and the share of chunk pixels in the ring is the keep probability to within 0.06**; the shader's hand-over: 16 deliberate breakages, 15 caught and 1 equivalent; the streaming code: **277 mutants, 215 caught (18 of them after the survivors' 8 new cases), 26 not compiling and 36 judged**; `--scene-check` flies a 3 s walk at 60 m/s over the ground with the field and no chunk missing within 64 m. Where the code differs from the record: the turn comes from the entry, the field exists only while the camera is within reach of the ground, and `PlanetView`'s glue is in no test, and
  `018-edits-overlay-and-far-summary.md`, **proposed 2026-11-26, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-11-26 with its "Result", committed as a675991, never run in a window** (the fourth piece of spike S2): the plan's A2 overlay (**edits are a sparse overlay of blocks over the procedural base, kept per chunk in sorted immutable lists, snapshotted by copy on write**), edits through the streaming (a job sees the snapshot it was submitted with, a field marks the chunks an edit changes stale and a chunk that arrives with an older revision is discarded), a save as text and binary, and the far summary of section 5.1 (area means in blocks of 8 x 8 cells, a tent kernel, a mark in the ramp's rows, a sink under the chunks). The questions were the overlay's structure, how a job sees the edits, what the far field shows of an edit and how much of S2 the record settles. **Result:** a colony of 792 edits is 1,763 bytes binary, a chunk with edits near it costs 7% more to fill, a field that was told of the edits has exactly the chunks of one made after them, a tile shows a pit of 10 x 10 x 5 down to level 16 and nothing from level 14 up (**what vanishes is the finding**), and the sink keeps the tile under every voxel top of an edited crater (342 of 4,225 samples would be over without it), and
  `019-a-mark-that-survives-distance.md`, **proposed 2026-11-27, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-11-27 with its "Result", committed right after a675991, never run in a window** (the fifth piece of spike S2): ADR 018 measured that a mean shows a pit down to a tile spacing of about 10 cells and nothing from level 14 up, so a colony needs a mark of its own: for a tile coarser than a block (a kernel wider than 8 cells) `markPresence` puts a **whole mark** (+1 built, -1 dug, the larger sum when a sample is reached by both) on each sample of the tile's own grid whose bilinear weight of a block's place is at least a quarter, so a colony is 1 to 4 samples of a whole mark in the tiles it reaches whatever its size, in the mark channel that ADR 018 already carries to the shader (`delta`, `sink` and every tile at a spacing of a block or less are bit for bit ADR 018's). The questions were where the marker goes (the mark channel against a separate layer or a sprite), how a block's place is spread onto samples, what a block that is both built and dug marks, and how much of the record the view is. **Result:** at level 16 the mean gives a mark of 0.454 (the old ramp's row) and the marker 1, and at every level from 16 to 6 the colony is 1 to 5 samples of a whole mark; for any block at 36 places that sit differently against any grid, on three lattices (one turned), at levels 8 to 16, **1,944 of 1,944 tiles have the whole mark** (in 1,894 the smooth kernel alone gives under a half); in pictures the colony is **13 to 102 pixels of its colour at levels 1 to 14 and 0 without the marker**; neighbouring tiles agree on the samples they share, apron included; **a mutation pass of the marker's 61 mutants: 55 caught, 3 not compiling and 3 judged**; and the pass over ADR 018's survivors (above) is folded into this commit: 520 of 617 caught or removed, 45 not compiling and 52 judged, and
  `020-the-atmosphere.md`, **proposed 2026-11-27, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-11-27 and 2026-11-28 with its "Result", committed 2026-11-28, never run in a window** (the first piece after spike S2's five): the plan's "sky and aerial perspective from space to ground, precomputed multiple scattering, per-body composition parameters": **Hillaire's method** (a 256 x 64 transmittance table in Bruneton's parametrisation, a 32 x 32 multiple-scattering table, a ray march per pixel integrated analytically over each step) as **a full-screen pass that reads the scene's HDR image and depth and writes a new HDR image** (no blend state, no new kind of pipeline), the body's numbers a described struct `atmosphere.Atmosphere` (the Earth's by default) in the planet entry of the scene file, the camera's height and vertical made in `double` and the sun's colour at the ground tinted by its height over the horizon. The questions were the method (against Bruneton's 4D table and an analytic sky), where it runs (against the scene shader and a blended sky pass), how an atmosphere is described, and how much of the plan's atmosphere the record settles. **Result:** the shader is held to a reference by direct integration (no table) at seven views, **1.4 to 2.6% of the peak at the worst pixel** (one limb pixel at 1e9 m is 4%, a float direction's limit, so the caller gives no atmosphere past 1e9 m); **the tables are kept** (a measurement found them 0.5 ms of 3.2 ms at 2560 x 1440 for a function of the description alone) and the composite's march is **4 to 16 steps by the path's length** (the error is the same as at 32 for every sky ray), so the pass costs **+0.34 ms at 1280 x 720 and +1.34 ms at 2560 x 1440**; the first picture was 6.4% off by day and the reference found why (the multiple-scattering table's bottom row sat exactly on the ground and skipped its bounce: a metre up, 1.6%); mutation testing: `Atmosphere.cpp` and `Atmosphere.hpp` 218 mutants, 151 caught the first time, 12 not compiling and 55 survivors, of which 39 are caught by four new cases and 16 judged equivalent or out of reach; the render side's 17 hand-written mutants, 16 caught and 1 equivalent; the table cache's 5 deliberate breakages, all caught.
  `021-stars-and-the-night-sky.md`, **proposed 2026-11-28, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-11-28 with its "Result", committed 2026-11-28, never run in a window** (the second piece after spike S2's five): the plan's "stars and the night sky from real catalogues": **a sky is data** (a catalogue of unit directions, magnitudes and colour indices sorted brightest first, from an asset in the shape of the HYG database's CSV through an importer to a cooked binary form of 16 bytes a star, or a described procedural generator that is a deterministic function of its numbers for an alien body; **no real catalogue is committed, the owner's choice [?]**), **brightness is physical** (a star's illuminance is the sun's times 10^(-0.4 (m + 26.74)), spread by a Gaussian of 0.75 pixel normalised so that a star is as bright at any resolution), the stars are **added to the scene's HDR image between the scene pass and the atmosphere composite**, so the composite's extinction is theirs with no code of its own, and **the exposure follows the light of the scene** (the engine's first automatic exposure: a model of the light the camera stands in, the zenith sky or the lit ground against the same at noon, from the atmosphere's reference integrator; applied as pre-exposure of the sun, the ambient term and the air's light, so that a half float holds a star; adapted in the logarithm, 1.5 s when the view brightens and 6 s when it darkens), measured by a `LightMeter` **on a job** because a query costs 4 to 121 ms. The questions were where a sky comes from, how bright a star is and how the night appears, where they are drawn and how much of the plan's stars the record settles. **Result:** a star's light in the picture is its illuminance to 0.4% at any place in a pixel and five magnitudes apart are a factor of a hundred to 2%; **a half float's smallest normal number is 6.1e-5 and a star of the 6.5th magnitude is 5.1e-14 of the sun**, so the exposure is applied to the light and not only to the tone curve (the cap of 8,000 gives such a star 4e-4 of the sun's colour); the exposure by the sun's height is 1 at noon, 67 at the horizon on the ground and **reaches the cap between 4 and 6 degrees under the horizon**; **a light query costs 4 to 121 ms** (a probe, after the first code asked in every frame and the first draft of this record said a microsecond), so `LightMeter` measures on a job at 12 steps (2.3% from 256 steps by day, about 10 ms); the star pass's flux through the air is the reference's times the transmittance to 0.2 to 2.6%; `RenderGpuTests` 172 cases and 102,264 assertions with the validation layer silent; mutation testing: 482 mutants, 384 caught the first time and, after new cases and two removals of dead code, all but 30 judged; the render side's 28 hand-written breakages of the constants (all caught, after one gap was closed) and 24 of the shader (22 caught after three gaps were closed, 2 equivalent); `Exposure`: 86 mutants, 68 caught the first time and, after 4 new cases, all but 6 judged
  `022-bodies-as-data.md`, **proposed 2026-11-28, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-11-28 and 2026-11-29 with its "Result", committed 2026-11-29, never run in a window** (the third piece after spike S2's five and the opening of the plan's body database): **a system is a document** (`universe.System`, an asset with an importer of its own, an Inspector window and live reload: a plane, and bodies with a radius, a gravitational parameter, a Bond albedo, a colour, a luminosity for a star, Keplerian elements in SI and degrees at J2000, the IAU's pole and prime meridian, an atmosphere), **frames are made from it** (the root in the ICRF's axes so ADR 021's stars turn about the real pole, a plane frame the planets' orbit frames hang from, a `<name>.body` spin frame with the IAU's `Rz(alpha0 + 90) Rx(90 - delta0)`), **what follows is computed** (`BodyPhysics.hpp`: gravity, escape speed, a period by Kepler's third law, the star's flux and an equilibrium temperature, a Hill radius), **Sol is real numbers** (`systems/sol.system.json`: JPL's approximate elements, DE431's GM, the IAU's poles, each number's source in the file's header) held to facts nobody put in the file, and **an invented alien system** (`aurelia.system.json`: a K dwarf, a planet with a thicker orange air, a moon); in `Game --scene` the scene's `system` and `startSeconds`, a proxy sphere and a place for each body, `planet.body` (the planet entry takes its frame, radius and air from a body), a "Bodies" list in the Scene window and a `system [list | body <name>]` command. The questions were where the bodies live, how motion and turn are written, what a body says against what is computed, and how much of the plan's body database the record settles. **Result:** a Sun declination of **22.94 degrees**, the Earth at **1.0167 AU** and the Sun **56.2 degrees** over the colony at the start of `sol.scene.json`, all from the elements, the pole and the date; every derived period within 7e-4 of the published one; the Earth's equilibrium temperature **254.0 K** and Jupiter's gravity **25.93 m/s^2** (volumetric radius); the Moon's month by Kepler's third law **0.14% short** (so the file gives it); **Mars**: the IAU 2015 pole puts its axis 23.9 degrees from the orbit's normal where NASA's 25.19 is from the 2009 pole; `--scene-check` 525 checks (62 new: the flight to Jupiter exact to **1.6e-8** of 8.56e11 m); `BodiesTests` 33 cases and 713 assertions, `FmaTests` too; **mutation testing: 259 mutants, 221 caught the first time, 10 not compiling and 28 survivors, of which 4 were dead code (removed), 15 gaps (closed by 4 new cases and extended checks) and 9 judged**
  `023-sol-against-the-ephemeris.md`, **proposed 2026-11-29, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-11-29 with its "Result", committed 2026-12-03, never run in a window** (the fourth piece after spike S2's five): ADR 022 said of Sol's positions "good to about an arcminute near the clock's zero and worse the further the clock goes" and nothing had measured it, so this record reads **JPL's Horizons (DE441) at five dates from 1950 to 2050** (`Tests/Support/HorizonsFixtures.hpp`: the eight planets, the Earth-Moon barycentre and the Moon) and holds the file to it: **the claim was true at the instant the elements are for (3 to 15 arcseconds for the inner planets) and false fifty years away (12 arcminutes for Mercury at 1950, 8.4 and 14.8 degrees for the Moon at 1950 and 2050)**, because the file had no rates. The decision: **linear secular rates in the orbit** (`universe::OrbitRates`, per Julian century of 36,525 days, `elementsAt(elements, time)`, which returns the elements untouched when there are none, so every older orbit and every older golden is bit for bit what it was; with rates it clamps the eccentricity to 0 to 0.99 and the axis above a thousandth of its value, so a clock far outside the fit gives an orbit and not a refusal), applied at each evaluation by a frame that has them (`movingOrbit`: the basis made again), in the file's `universe.OrbitRates` (metres and **degrees** a century, each checked for being finite with the body and the field in the refusal) and in `BodyOrbit::rates`; **Standish's Table 1 rates** for the planets (`argumentOfPeriapsis` is `perihelion - node`) with **the anomalistic period** given (360 degrees over `rate of L - rate of the perihelion`: the Earth's year is 365.2596 days, and Kepler's third law gives the sidereal one, so a derived period with a rate on the periapsis is a **warning**) and **Meeus's mean Moon** with its node's and perigee's rates (taken into the J2000 ecliptic by removing the precession in longitude, 1.3969713 degrees a century) and the anomalistic month 27.554550 days, **no periodic terms**. **Result:** after the change the direction from the Sun is within 11.7 (Mercury), 21.4 (Venus), 6.0 (Earth-Moon barycentre), 58.8 (Mars, at 2050: the fit's edge), 309 (Jupiter), 517 (Saturn), 79.3 (Uranus) and 45.0 (Neptune) arcseconds and the Moon within **1.53 degrees and 1.5% in distance** (the periodic terms that are not there: the evection alone is 1.27); Jupiter and Saturn are Standish's own accuracy (400 and 600 arcseconds, largest near J2000 and 17 and 25 at 1950: the fit's shape, not a drift), Uranus and Neptune are the Sun's wobble about the barycentre in size (77 and 46 arcseconds: an explanation by size, not proved); **the control** (every rate zeroed) is 9 to 70 times over the bars for Mercury, the Earth, Mars and the Moon (304, 589 and 799 arcseconds and 126 degrees), and **Venus and Saturn are left out of it on purpose** (the first draft had them and failed: their elements hardly drift in fifty years, so "twice as good" would be a false claim); a check of ADR 022's (the Earth's pole as a difference of two points at 1.4e11 m) had passed by luck and reads the frame's orientation now; **ADR 022's golden hash of Sol's frames changed on purpose** (`0x893bffcf4990da1e` to `0x8fa332a6deb5867b`) and Aurelia's half and every older golden did not; a frame table of 21 frames costs 3.9 to 4.2 microseconds without the rates and 4.4 to 4.5 with them (Release, idle machine, four alternating pairs: +9 to +14%, 41 to 60 ns for each orbit that has rates); `OrbitRatesTests` 13 cases and 242 assertions, `EphemerisTests` 5 cases and 414 assertions, two `BodiesTests` cases and the refusals in `FramesTests` and `FrameDataTests`, `FmaTests` 520 cases and 17.7 million assertions with the same bits, `--scene-check` 525 checks as before; **mutation testing of the new code: 99 mutants, 94 caught, 1 not compiling and 4 judged**: 81 from the operator harness (`Kepler.hpp`'s `hasRates` and `elementsAt`, `Frames.cpp`'s validation of rates, `movingOrbit` and the branch of `localPose`, the rates' conversion and refusals in `FrameData.cpp` and `Bodies.cpp`: 76 caught, 1 not compiling and 4 survivors, all on ADR 008's default `period` of `OrbitElements`, which the line range reached and every orbit overwrites) and 18 written by hand for what the harness does not generate (a brace initializer, the moved orbit's line, the names in the refusals): **all 18 caught**; no new test was needed, and
  `024-bodies-as-points-of-light.md`, **proposed 2026-12-03, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-12-03 and 2026-12-04 with its "Result", committed 2026-12-04, never run in a window** (the fifth piece after spike S2's five): from the Earth every planet is under half a pixel, so a rasterised proxy flickers or vanishes. **A body's brightness is data** (`universe.Photometry` in the system document: phase segments of the published formulas of Mallama and Hilton's almanac paper, a flux polynomial for Jupiter, ring terms for Saturn, a sub-latitude slope for Uranus; the Moon's formula; a Lambert sphere for a body with none), **a body under 2 pixels across is a point of light** (a hard switch: its proxy, or the planet entry's tiles, is not drawn) drawn by the star pass's new `addPoints`, and the planet under the camera hides what is behind it on the CPU. **Result:** the magnitudes are within 0.004 of Horizons' for most bodies at 26 dates from 1950 to 2050 (Mars 0.087, Neptune before 2000 0.11, the Moon 0.16 near new); **Horizons applies Uranus's phase term only above 3.1 degrees and Neptune's above 1.9**; **the Sun as a point would not fit the HDR image** (1.24e5 at the switch against a half float's 65,504), so a fragment adds at most 60,000; **the switch jumps**, a factor of 0.3 to 2.6 out to Mars and 500 at Neptune, mostly because the lit geometry has the sun's light as at 1 AU everywhere (the follow-up); `RenderGpuTests` gained 4 cases; mutation testing: brightness 107 mutants, 97 caught the first time, 5 not compiling and 5 survivors (one a gap, closed; 4 equivalent or out of reach); the game's point code 77 mutants, 50 caught the first time, 17 more by 11 new checks of numbers done by hand, 10 judged; 19 hand-written breakages of the points' pass, the shader's clamp and the scene's body indices, 18 caught and 1 that the offscreen tests cannot tell apart (every slot's points in the first slot's buffer), and
  `025-bodies-lit-as-they-are.md`, **proposed 2026-12-04, its four questions taken as answered with the recommendations the same day (the standing "commit it and go next"), coded and tested 2026-12-04 and 2026-12-05 with its "Result", committed 2026-12-05, never run in a window** (the sixth piece after spike S2's five): ADR 024's switch jumped because every lit thing had the sunlight of 1 AU, and reading the code found that **the Sun's sphere was lit by the ambient term alone** (a dim brown disk), every body from the camera's sun direction and every proxy by the sun after the camera's air (the Moon at night by the ambient alone). **A body is lit from its own place** (`scene::DrawLight`: a direction to its star, a factor on the sun and ambient, a proxy's own sun colour from before the camera's air; `DrawData` is 176 bytes), **the camera's sunlight `(L / L_sun)(AU / d)^2` divides out of the frame** and the stars and the points are divided by it, **a star's sphere is a source** (an emission; the scene shader writes at most 60,000) and **a proxy reflects 1.5 times the geometric albedo its photometry gives** in the hue of its colour. **Result:** the albedos are within 7% of NASA's fact sheets, a proxy and its point are one light at full phase (4.7e-8 in `double`; in a picture the sphere is 0.997 of a Lambert sphere and its point 1.005 of the sphere); mutation testing: 12 of 12 of the new `BodyLight` functions caught, 31 of the game's (27 caught, 1 not compiling, 3 judged), 4 of the tint and 19 of the shader and `SceneTypes` written by hand, all caught, and
  `026-a-spheres-phase-curve.md`, **proposed 2026-12-05, its four questions taken as answered with the recommendations the same day (the owner's "continue" to the proposal, and the standing "commit it and go next"), coded and tested 2026-12-05 with its "Result", committed 2026-12-05, never run in a window** (the seventh piece after spike S2's five): ADR 025 made a proxy and its point one light at full phase only: away from it the point followed the body's published formula and the proxy stayed a Lambert sphere (3.5 times too bright for the Moon at quarter phase, 4.5 for Mercury, thousands of times too dim for Venus near new), and a proxy also took the camera's ambient fill (49% extra at 135 degrees). **A proxy has one factor on its sun, its body's phase curve** (`stars::phaseFactor`: the globe's light by its own formula over a Lambert sphere's, from the camera's geometry, without rings, at most 100) **and no ambient light**. **Result:** each of Sol's spheres is its point to 8e-15 below the bound; in a picture a sphere lit from 60 to 135 degrees is within 0.8% of that; mutation testing: 13 of 14 operator mutants (1 equivalent) and 21 written by hand, all caught, and
  `027-rings.md`, **proposed 2026-12-05, its four questions taken as answered with the recommendations the same day (the owner's "yes commit and continue" to the proposal, and the standing "commit it and go next"), coded and tested 2026-12-05 with its "Result", committed 2026-12-05, never run in a window** (the eighth piece after spike S2's five): ADR 026 left one exception, Saturn's point counting rings that its sphere did not have. **A body's rings are data** (`universe.RingBand`s in the system document: radii, optical depth, albedo; Saturn's four from NASA's ring fact sheet), **a band is a slab that scatters light once** (with the formula's own opposition surge), **a full-screen pass draws them** (`rings::RingPass`, after the stars and points and before the air: the view ray meets the equator's plane, the bands averaged over the pixel's width, the globe's shadow on the rings and theirs on whatever surface is seen) and **they are lit as the body's proxy is**. **Result:** with nothing fitted, Saturn with its rings is within 3% of the almanac's formula up to 3 degrees from full and 7% at 6; offscreen, a ringed globe is within 0.25% of the light of a reference worked out ray by ray; the pass costs 0.14 ms at 2560 x 1440; mutation testing: 104 of 113 operator mutants caught (2 not compiling, 7 judged) and 37 of 38 shader and pass breakages written by hand (1 judged), after the gaps they found were closed, and
  `028-eclipses.md`, **proposed 2026-12-05, its four questions taken as answered with the recommendations the same day (the owner's "yes continue" to the proposal), coded and tested 2026-12-05 and 2026-12-06 with its "Result", committed 2026-12-06, never run in a window** (the ninth piece after spike S2's five): until then nothing between a star and what it lights took any of its light. **What a sphere takes is the overlap of two flat, uniform disks** (the star's and the sphere's, in angles seen from the point), the frame carries the star and the spheres from the camera, **a mask for each draw** is made on the CPU by a test that never misses, the air multiplies its scattering at every march sample (single and multiple), a point of light keeps the average over its lit disk and **the exposure and the ambient light follow what is visible at the camera** (in air, at least the mean on a circle around it, so that totality is not black). **Result:** offscreen, shadowed surfaces are the CPU model's to 2 levels at every pixel and the sky under the Moon is the reference's to 2.8% at the worst pixel; the engine's own model has the total eclipse of 1 August 2008 over the colony (60.5 s); mutation testing: 215 operator mutants (174 caught in the end, 1 not compiling, 40 judged) and 33 shader breakages by hand (29 caught, 4 judged)
- **`.github/workflows/ci.yml`**: the CI workflow (see "Testing"). It runs only on a push to `master`.
- **`Spikes/`**: throwaway programs, one folder each, that answer one question of the plan (section 8.1); built only with
  `-DENGINE_BUILD_SPIKES=ON`, and deleted once the answer is in the plan (`S3/` is the exception for now: see its last
  sentence). `S3/` is `spike_s3`: a terrain slice
  (`Terrain.cpp`, on `math::noise`) and `vibe-coded`'s real chunk mesher, vendored in `S3/Reference/` (verbatim from
  `1af5ab2`, except `Mesh.hpp`, which has lost its GPU parts), generated and meshed on the `JobSystem`, every result hashed
  with xxHash64 and combined in order. It prints the determinism matrix (every run against the single-thread one), the
  scaling curve, the effect of the piece size and the cost of a piece; `--expect-generation` and `--expect-mesh` fail the
  run on a different hash. It stays after its answer because CTest runs it: `spike_s3_hashes_are_the_pinned_ones_at_every_worker_count`
  (0, 1, 4 and 16 workers; generation hash `597a2e4fad553cd3`, mesh hash `6d720e730fde8f9f`, which changes only with a stated
  reason) and its control, `spike_s3_a_generator_that_may_fuse_gives_other_hashes`, which runs `spike_s3_fused` (the same
  program with `TerrainFused.cpp` as the generator, compiled with `-mfma -O2 -ffp-contract=fast`; x86 only) and passes only
  if the generation hash differs. The same work also runs as a `jobs::TaskGraph` (a node per chunk and a node per column,
  `--no-graph` leaves it out), so the pinned entry holds the hashes through the graph as well (that doubled its Debug time,
  44 s to 85 s here, and its `TIMEOUT` is 900 s; the control runs with `--no-graph`); the empty-node probe has columns for
  it. **`--generator <file>`** (ADR 014) generates from a generation-graph document instead of `Terrain.cpp` (`Spikes/S3/s3.generator.json`), and the CTest entry
  `spike_s3_generator_document_gives_the_pinned_hashes_at_every_worker_count` (label `golden`) holds the same two hashes with it at 0, 1, 4 and 16 workers; the document costs
  **1.16 to 1.18 times the hand-written generator** at 0, 1 and 16 workers (Release, idle machine, twice; the 4-worker rows moved between runs by more than the ratio).
  Delete the folder when a real generator and mesher take that job (phase 5). The result is
  in the plan, section 8.1. `S1/` is `spike_s1`, the headless half of spike S1 (ADR 008): a flight from 1 AU to 1 m
  (camera-relative offsets in pixels at 3840 x 2160, against `double` and `float` positions in the root frame), the round
  trip through the frame tree, the drift of a `double` clock against the integer one, the drift of `position += velocity *
  dt`, and the costs; it uses the tests' double-double reference (`Tests/Support/`, on its include path). `--check` shrinks
  the sizes and asserts the thresholds, and is the CTest entry `spike_s1_numeric_model_holds_from_one_au_to_one_meter`
  (1 s in Debug, TIMEOUT 600); the full report takes 11 s in Release. Its answer is in the plan, section 8.1.
- **`Core/`**: static library with the engine/runtime code (`Core/CMakeLists.txt`). Sources are globbed recursively
  from `Core/Src/` (`CONFIGURE_DEPENDS`, so new files are picked up on reconfigure) and grouped by subsystem, as
  the headers and the tests are: `Core/Src/<Subsystem>/X.cpp` implements `Core/Include/<Subsystem>/X.hpp`, and
  `Tests/<Subsystem>/` tests it. Public headers live in `Core/Include` (the include dir). Links `glm` and
  `Threads::Threads` `PUBLIC`, so anything linking `Core` gets these transitively (`tinygltf` privately, a leftover: the glTF
  importer is `Render`'s since ADR 010 and nothing in `Core` includes its header). Since ADR 009 it links no window, no ImGui, no stb and no Vulkan and carries none of
  Vulkan-Hpp's definitions: those are `Render`'s, so that a lower layer cannot include a graphics header because its target
  cannot see it. How the plan's layers map onto folders and libraries: `Core` (L0 and L1), `Render` (L2) and `Editor` (L4's
  first piece) are three libraries; L3 and the rest of L4 and up are not decided yet.
- **`Render/`** (L2; `Render/CMakeLists.txt`, `Render/Include/<Subsystem>/`, `Render/Src/<Subsystem>/`, `Tests/Render/` and
  `Tests/RenderGpu/`; the reasons and the numbers are in `Docs/adr/009-graphics-foundation.md`): the window and the graphics
  layer, a static library over `Core` that links `Core`, GLFW, ImGui, stb and `Vulkan::Vulkan` `PUBLIC` and VMA privately, and
  carries Vulkan-Hpp's definitions (`VULKAN_HPP_DISPATCH_LOADER_DYNAMIC`, no struct constructors, out-of-date as success: the
  swapchain reads that result all the same). Vulkan 1.3 is required, with dynamic rendering, synchronization2, timeline
  semaphores, buffer device address, descriptor indexing and **`shaderDrawParameters`** (Slang's `SV_VertexID` needs it: the
  validation layer said so); a device that lacks one is refused with the missing feature named. **`rhi::`**:
  `Policy.hpp` (pure: `framesToWaitFor`, `slotOf`, present mode, surface format, extent, image count, what a framebuffer size of
  zero means), `DeviceSelection` (pure: candidates, requirements, a score by kind and local memory, a device named by the cvar
  if it can run the engine), `Instance` (the validation layer when asked and present, its messages written through
  `logging::write` on the channel `vulkan.validation` and counted), `Device` (queues, VMA, with or without a surface; a counting
  `gpu.heapN` `memory::Category` for each memory heap through VMA's device-memory callbacks, which `note` and `unnote` and so
  have no limit and no budget yet; VMA keeps an empty block, so a count is zero when the device goes and not when the last
  resource does), `Retirer` (`Retire.hpp`: a lock-free stack of owners stamped with the frame in progress, freed oldest first
  when the timeline has passed the stamp; `Buffer` and `Image` retire themselves in their destructors, so a mesh dropped by a
  job cannot be freed under a frame that reads it; 36 ns a `retire`), `FrameLoop` (`Frames.hpp`: **one timeline semaphore**,
  1 to 3 frames in flight (the cvar `render.frames_in_flight`, 2 by default), a command pool for each slot, `begin`, `submit`,
  `skip`, which submits an empty batch that still signals the timeline, `waitIdle`), `Swapchain` (a semaphore for each image,
  recreation on out-of-date, a size of zero is a minimize and the frame is skipped), `OffscreenTarget` (clear, draw and read
  back, for tests), `Barriers` (`scopeOf`, the pure `imageBarrier` and `transitionImage` with synchronization2) and
  `RenderCvars` (`render.validation`, `render.gpu`, `render.present_mode`, `render.frames_in_flight`, all restart-only except the
  present mode, defined through **`app::Options::defineCvars`**, which the application calls after the core cvars and before any layer is
  read). **`window::Window`** (GLFW; resized, iconified and close requests are published on the event bus). **`shaders::`**:
  `SlangCompiler` (**`libslang` in the process**, loaded by name at the first compile, 320 ms for the reference scene shader after
  a 116 ms one-off start, against 490 ms for `slangc` as a process; includes are asked of the VFS as `shaders/common.slang`, so
  the asset database's dependencies are exact; a diagnostic is `error[E...]` with ` --> file:line:col` on the next line),
  `SlangImporter` (`.slang` to a `ShaderBinary` cooked in the binary format; a broken edit keeps the last good module and says
  why) and `ShaderBinary` (the SPIR-V and the entry points with their stages, decoded with `shaderDecoder()`; **it holds no
  `VkShaderModule`**: the owner of a pipeline rebuilds it when the resource's `version()` goes up and retires the old pipeline).
  Without `slang.h` the importer is built to say that no compiler is available. **Measured** (Release, RTX 3060 Ti, offscreen):
  an empty frame is 28.6 microseconds at two frames in flight (54.5 at one, 29.1 at three; 92 with the validation layer on).
  **Slots, textures and models as assets (ADR 010, 2026-10-22, **[P]**, committed 2026-10-27).** `rhi::SlotTable`
  (`RHI/SlotTable.hpp`): the CPU side of the bindless set's slots, an index and a generation, `release` parks a slot and
  `reclaim(completedFrame)` hands it out again only after the frame that may still read it has completed, a stale generation is
  refused, one mutex. **`textures::`** (`Render/Include/Textures/`): `TextureBinary` (kind `Image2D` or `Array2D`, format RGBA8 sRGB or
  unorm, filter, size, layers, mips and one blob with every level of every layer, in the binary format; `validate` checks each
  size against the others before anyone allocates; at most 16,384 on a side, 2,048 layers, 256 MiB cooked), `Mips.hpp`
  (`buildLevels`: the chain is made **at import**, a 2 x 2 average in integers for data and in linear light for sRGB, with tables
  made by `math::pow` so they are the same bits everywhere, one chain for each layer so tiles never bleed) and `TextureImporter`
  (`.png .jpg .jpeg .tga .bmp`, sidecar `{"srgb", "mips", "filter"}`) with `TextureArrayImporter` (`.texarray.json`:
  `{"tiles": [...]}`, a dependency on each tile, all one size). **The engine's one `stb_image` is defined in `TextureImporter.cpp`**
  (PNG, JPEG, TGA and BMP only, `STBI_MAX_DIMENSIONS` 16384); `decodeImage(bytes, name, CookShape{layers, mips})` reads the size with
  `stbi_info` and refuses the **whole texture's** cooked size (layers times levels) before it allocates a pixel. **A top-down BMP is handed to stb as a bottom-up one and its rows put back** (2026-12-05, ADR 010's amendment: stb 2.33 and 2.34 refuse every top-down file, and upstream had fixed it on its `dev` branch only). **`models::`**
  (`Render/Include/Models/`): `ModelBinary` (nodes with the parent first, meshes of primitives with 32-byte vertices
  `position, normal, texcoord`, `uint32` indices, bounds, the metallic-roughness subset of materials and its images, decoded and
  mipped like any texture and **embedded in the model's blob**; `validate` is the one place that knows what a consistent model is)
  and `GltfImporter` (`.glb .gltf`, tinygltf version 3: it parses the document and loads buffers but decodes no image and reads no
  accessor, so the importer reads accessors itself with its own bounds checks; it refuses a required extension other than
  `KHR_mesh_quantization`, a sparse accessor, a path that leaves the folder and a node reached twice, leaves out skins, morph
  targets, animations, points and lines with **one warning that counts them**, and makes flat normals where a file has none; a file
  it names is a dependency, and a texture a model names by path is embedded,
  not an `AssetRef`, because the database does not track another asset's cooked result). `Game`'s `main` registers all three.
  **Tested** by 118 new `RenderTests` cases (the pinned golden hashes of two cooked pictures and a cooked model among them) and,
  for the 35 `.glb` of `vibe-coded` as a throwaway check, all cook (20,300 vertices, 379 images, 26.6 MiB, 115 ms in Debug).
  **Mutation testing** (`tmp`-only harness, operator mutants in code only, one build and one whole run of `RenderTests` for each):
  the picture, model-format and slot files 554 mutants (365 caught, 69 did not compile, 120 survived; a second pass and two tests
  left 34 that cannot be told apart, listed in ADR 010), and `GltfImporter.cpp` 1,201 (961 caught, 108 did not compile, 132 left after
  four passes, all of them equivalent or out of reach: 37 that tinygltf's own checks of ranges, strides, counts, component types,
  indices and finite numbers refuse first, 27 that touch memory only, 25 of tinygltf's options and of the warnings it never gives,
  16 choices of branch in the matrix's rotation that give the same quaternion to the last bit of a float, 15 values that are set
  again before they are read, 11 edges that need about 256 MiB of input, 1 edge that no `double` holds). The survivors found gaps
  in the tests (the accessor's own offset, strips and fans, a mirror on every axis of a matrix, a child of the first node in a file
  with no scenes, a model file of exactly the most bytes, the exact text of the refusals of a data URI and of a percent escape) and
  showed that **tinygltf version 3 checks accessor ranges, strides, counts, component types, indices and numbers that are not finite
  before the importer does**, so the importer's own checks of those are defence in depth that no file reaches. `Core` still links tinygltf
  privately (a line ADR 009 left for a loader that was to be in `Core`; nothing in `Core` includes it now, and removing it is a
  scaffold change for the owner's call).
  **Drawing a scene: the GPU half (ADR 010, 2026-10-22, **[P]**, committed 2026-10-27; the numbers and the findings are in the ADR's
  "Result: the GPU half").** **`rhi::BindlessSet`** (`RHI/Bindless.hpp`): one descriptor set for the whole engine, a runtime
  array of sampled images at binding 0 and a table of 64 samplers at binding 1 (four `SamplerKind`s), slot 0 the checkerboard of a
  missing texture and slot 1 the grey of one still loading, a slot let go of through the `Retirer`, 128 bytes of push constants;
  **`RingAllocator`** and **`Uploader`** (`RHI/Ring.hpp`, `Upload.hpp`): a staging ring (`render.staging_mb`) and **a byte budget a
  frame** (`render.upload_budget_mb`, **16 by default, not the ADR's 64**: a 64 MiB copy takes 2.5 ms, 41% of a 164 Hz frame), the
  copies recorded into the frame's own command buffer, so a texture or a mesh shows up a few frames after it was asked for and a
  completion that arrives for a thing already let go is ignored; **`textures::GpuTextures`** and `ImageUpload` (a cooked texture to a
  `VkImage` with its mips and a slot), **`rhi::RangeAllocator`** (a VMA virtual block, no GPU memory of its own), **`MeshPool`** and
  `Mesh` (one big vertex buffer and one index buffer that meshes take ranges of, freed through the `Retirer`), **`models::GpuModels`**
  and `GpuModel` (a cooked model's meshes and textures made resident, replaced in place when the asset reloads, `ready()` only when
  everything it draws is there) and **`rhi::PipelineLibrary`** (`RHI/Pipelines.hpp`: a pipeline is built on a Background job from a
  `GraphicsPipelineDesc` and the shader asset's `version()`, `get` returns null until it is ready, a persistent `VkPipelineCache`
  in the state folder, the old pipeline retired when a shader is reloaded). **`scene::`** (`Scene/SceneTypes.hpp`, `ScenePass.hpp`,
  `Render/Resources/shaders/scene.slang`, the engine's own shaders, in a folder of `Render/`: the GPU tests put the file into their
  virtual file system through `ENGINE_RENDER_RESOURCES_DIR`, and nothing in `Game` mounts that folder yet): the
  **camera-relative** scene (a `Camera` and an object's `Placement` are a frame and a `double` pose; `placeNodes` and `SceneList`
  make, in `double`, each draw's offset from the camera and cast it last, through `universe::FrameTree::relative`, so the shader has no
  world position in it), a **reverse-Z projection with an infinite far plane** (depth cleared to 0 and compared GREATER, `D32Sfloat`,
  the y flip in the matrix), the **scene pass** into an HDR target (`R16G16B16A16Sfloat`: the base colour of a draw times its
  texture times a sun and an ambient term) and the **present pass** (a full-screen triangle with Reinhard's curve and an exposure,
  and the sRGB encoding when the target is not already sRGB), both **added to a render graph** by `scene::addScene` and `addPresent`
  (below: `SceneTargets` and the hand-written transitions are gone); vertices are **pulled by address** from the mesh pool and a draw's data
  and the frame's constants are read through pointers (buffer device address), so the only descriptor set is the bindless one.
  **Measured** (Release, RTX 3060 Ti, idle GPU, a throwaway probe that is not in the repository): a pipeline for the real
  `scene.slang` that nobody has built takes **9.7 to 10.4 ms** at the median (19 to 20 at the worst; the gate was 100) and **0.10 ms**
  from the same cache or **0.08 ms** from a cache blob read back (27 KB); vertices **pulled against fetched** on the real chunk
  mesher's output (1,152 chunks, 1,648,524 vertices, 824,262 triangles): identical pictures (0 of 3,686,400 pixels differ) and
  **1.7418 against 1.7428 ms** at 2560 x 1440, so pulled stands; a copy beside a frame's work on a **transfer-only queue against the
  graphics queue**: the transfer queue made the work finish **10.7% later at 16 MiB and 22.7% later at 64 MiB** (3.57 against 3.95 ms,
  5.44 against 6.68), so the queues did not overlap and **one queue stands**. **Three findings that no reading made:** the front face
  is **counter-clockwise** (the projection's y flip is what makes the picture upright in Vulkan's y-down framebuffer, and glTF's
  faces stay counter-clockwise); Slang's `SV_InstanceID` leaves out the base instance and its `SV_VertexID` the base vertex, so a
  shader that needs them reads `SV_VulkanInstanceID` and `SV_VulkanVertexID` (the first run of the pulled-against-fetched probe
  drew from the wrong place, 2.5% of the pixels different and "34% faster": comparing the two pictures caught it, the timing alone
  would have recorded a win). **Tested** by 41 new `RenderTests` cases and 75 new `RenderGpuTests` cases beyond the importers' (the
  scene's: 11 pure and 17 GPU) and **295 deliberate breakages of the GPU half: 290 caught, 4 that cannot be told apart here and 1
  redundant check removed** (`Bindless` 8 of 8, `Ring` 9 of 9, `Upload` 12 of 13, `GpuTextures` 18 of 19, `RangeAllocator` 12 of 12,
  `MeshPool` 21 of 22, `GpuModels` 32 of 33, `Pipelines` 69 of 70, the scene 109 of 109 across `SceneTypes`, `ScenePass` and
  `scene.slang`; the scene's first pass left two gaps, now closed: the order a frame's turn and an object's turn are composed in, and
  a model that is not ready adding no draws). All 39 new or changed `.cpp` pass `clang -fsyntax-only` for x86_64 Linux against Ubuntu
  24.04's headers under `-Werror`. **Not shown:** a window (nothing renders to a swapchain: the passes draw into offscreen images that
  the tests read back), `Game --scene` (written since: ADR 012, below), array textures on the GPU, the
  metallic-roughness and normal maps, the cost of the real scene shader on a big scene, and anything run on Linux (so the pinned
  `descriptionKey` golden is this machine's own output). **Not there yet:** (input, ImGui on a frame and GPU timestamps for the profiler
  were written afterwards: ADR 012, below), `VK_EXT_memory_budget` and budgets for the heaps, a streaming budget for meshes and
  textures, and anything on Linux beyond the syntax check (against Ubuntu 24.04's Vulkan 1.3.275
  headers, which found a callback type that the SDK's headers hide). **A window: first run 2026-11-15.** The owner's `Game --window
  --frames 12000 --stress` (Release, validation and synchronization validation on) drew 12,000 frames (150 skipped) through 25 swapchains, with resizes,
  minimizes and all three present modes, and did not crash; **it did not exit 0**: 10 messages, all `SYNC-HAZARD-WRITE-AFTER-READ` on the swapchain image's first
  transition against `vkAcquireNextImageKHR` (a plan with no source stage there: ADR 011's amendment), fixed the same day and **not yet run again**; the
  layer stops a message id at 10, so a second hazard of the same id could hide behind it. The run is still the owner's to repeat until it exits 0.
  **The render graph (ADR 011, 2026-10-27, **[P]**, coded and committed as 2d54d1d; the measurements and where the code differs from the record
  are in the ADR's "Result").** The first step was **a real bug that synchronization validation found** in the upload batch (a mesh dropped
  while its copy is queued has its range reused, and `Uploader::record` wrote the stale copy and the next mesh's into that range with
  nothing between them: 12 `SYNC-HAZARD-WRITE-AFTER-WRITE` messages in 2 `MeshPoolTests` cases, a bug that passes on this GPU): **a
  `BufferTarget` has a `CancelToken` that the mesh's `Pending` block sets in `Mesh::retire` before its ranges go to the `Retirer`, and `record`
  drops a copy whose token is set** (`UploadStats::cancelled`). **`render.sync_validation`** (`Instance`, `VK_EXT_layer_settings`
  `validate_sync`, restart, off by default) is on in every GPU test and in `Game --stress`. **`graph::`** (`Render/Include/Graph/`,
  namespace `rhi::graph`): **`Usage.hpp`** is a closed table of 19 usages (`ColorWrite`, `ColorBlend`, `DepthWrite`, `DepthRead`, the sampled,
  storage, transfer, vertex, index, indirect, uniform and address reads, `GeometryRead` (address and index together: a mesh pool idles in
  it), `HostRead`, `Present`), each with its exact stage, access, layout, flag and the kinds of pass that may declare it, and
  **`barrierBetween`**, the one pure function every barrier comes from (read after read in one layout is none; a write after reads is an
  execution dependency only; a first use of an image with no contents has no source stage; **but `Graph::compile` gives the first barrier of an import with no contents, the swapchain's, the stage of its first use as its source**, because the acquire's semaphore is an access that the transition must be ordered after: the owner's first windowed run found the plan without it, as `SYNC-HAZARD-WRITE-AFTER-READ` against `vkAcquireNextImageKHR`, and the amendment at the end of ADR 011 has the story). **`Graph`** (`Graph.hpp`, nothing touches a GPU):
  `createImage`, `importImage`, `importMemory`, `addPass(name, kind, setup)` with `PassBuilder` (`colorOutput`, `depthOutput`, `depthTest`,
  `sampled`, `readImage`, `writeImage`, `readMemory`, `writeMemory`, `keep`; the setup returns the record function) in an order that is the
  reference, **no scheduler**; `compile()` culls, finds lifetimes and the stage of each first use, derives one list of barriers before
  each pass, the load and store operations and the flags of each transient, the transient, peak and **aliasable bytes**, and checks the
  declarations (an `ENGINE_CHECK` that names the pass and the resource); `formatText` and `formatDot` write the `Plan` (plain data).
  **`Execute.hpp`**: `TransientPool` (one pool for each frame slot, images found by description and flags, kept `render.transient_keep_frames`
  rounds (3) after the last ask and then retired, a bindless slot for a transient a shader samples) and `Executor::run` (one
  `vkCmdPipelineBarrier2` before each live pass, the begin and end of a raster pass's dynamic rendering, the imports' final barriers; each
  pass a profiler zone `render.record.<name>` (the CPU's time to record it; was `render.pass.<name>` until ADR 012); a graph with a problem records nothing). **`scene::addScene` and `addPresent`** add the scene's
  passes (`SceneTargets` and every hand-written transition are gone; the upload pass is added only when the uploader has something queued;
  `OffscreenTarget::recordCopyOut` copies out with no transition). **`render graph [text | dot]`** is a console command
  (`GraphCommand.hpp`). `Game --window`'s clear is a graph too (compiled, not run). **Measured** (Release, RTX 3060 Ti, idle GPU):
  compile **4.1 µs for 20 passes and 30 resources and 68.6 µs for 200 and 300** (gate 50 µs; a quadratic peak scan was found by the large
  case and replaced by a sweep); an empty graph adds **0 to 1 µs** to the empty frame (26.4 to 28.8 µs) and a clear through the graph costs
  **3 to 5 µs more than by hand**; the scene frame's barriers are **5 in 3 calls against 5 in 5 by hand and 7 in 4 against 6 in 6 on an
  upload frame** (one entry more there: the pool's out-of-and-back barriers, with the uploader's own on top); the scene through the graph
  gives **0 pixels different** from the hand-written passes on four scenes; **a pool for each slot against one pool and a full barrier
  overlaps better by 1.2 to 4.2%** on a chain of dependent passes (the best case for it: ADR 011 question 2, which the owner settled on 2026-11-07 by keeping it **[D]**, and whose
  number is in the ADR's Result), and the same frames ran 30% apart depending only on where the images landed in memory. **Tested** by
  89 cases of `RenderTests` and 14 of `RenderGpuTests` (a hazard simulator written apart from the graph plays random plans back; a control
  takes one barrier out; every refusal's message; the golden text; a size that changes every seven frames for 200 frames keeps at most two
  sizes) and **645 deliberate breakages of the graph's pure code: 86 did not compile, 529 caught, 25 that cannot be told apart and 5 lines of redundant code removed** and, since 2026-11-17, **the GPU half** (`Execute`, `ScenePass` and the offscreen read-back: **320 deliberate breakages, 283 caught, 32 that cannot be told apart here
  and 5 that are the harness's own artifacts**; the 76 that survived the first run gave 15 new `RenderGpuTests` cases, one redundant line removed (the second reset of a
  pooled image's idle rounds), and a list of the 32 with their reasons: hardware-coherent host memory, restated defaults, values no pixel shows; ADR 011's
  Result). **Not shown:** a window; the bindless textures' first use
  and the uploader's own transitions and buffer barrier are **outside the graph** (the graph does not yet own every barrier of a frame);
  multisampled transients (`rhi::Image::create` makes one sample); aliasing (the report says zero for the scene); a cached plan; GPU
  timestamps (written since: ADR 012, below); anything on Linux beyond the syntax check of the 20 changed or new `.cpp`.
  **Input, the UI, GPU timing, the viewer and a first scene (ADR 012, coded 2026-11-15, **[P]**, committed as 33580ac; its viewer, its UI pass and the debug windows ran in a window once, in the owner's `--window --frames 12000 --stress` of 2026-11-15 (12,000 frames, no crash, and no validation message but the acquire hazard of ADR 011's amendment), and `--scene` never; the
  numbers, the findings and the mutation results are in the ADR's "Result").** **`window::Window`** publishes input events on the bus through
  `GlfwInput.hpp` (a pure translation table; GLFW appears nowhere else) and captures the cursor on request. **`frame::Viewer`**
  (`Render/Include/Frame/`) owns the windowed loop (poll, `Application::tick`, input, the UI's new frame, the program's hooks `beforeFrame`,
  `draw` and `widgets` with a plain `FrameInput`, the UI pass, submit, present, the timestamps' read-back, the frame mark); the same hook runs
  against an `OffscreenTarget` in the tests. **`ui::Context`** (`Render/Include/UI/`) is the one ImGui context (docking on, viewports off, the
  layout file written and read back, input forwarded to `InputState`, a captured cursor handing the keyboard back to the game),
  **`ui::ImGuiRenderer`** draws ImGui's data as the last pass of the graph with `Render/Resources/shaders/ui.slang` (`ImTextureData` served
  through the `Uploader` and the bindless set, so a bigger atlas goes up into the same slot; the vertex buffer grows; the sRGB encoding when the
  target is not sRGB; **no `vkQueueWaitIdle`**, which ImGui's stock backend calls on every new glyph), and **`debug::DebugWindows`**
  (`Render/Include/Debug/`) has Frame (a history of times), Render graph and Console, shown by the action `debug.windows` (F1).
  **`rhi::TimestampPool`** (`RHI/Timestamps.hpp`): a query pool for each frame slot with room for 128 boundaries, a timestamp at each boundary
  between the graph's passes, read back when the slot's frame has completed (never waited for), and a `GpuClock` (valid bits, period, a pair
  calibrated against `profiler::now()` with the device time domain only, bracketed by the profiler's clock on both sides and taken again after a
  second); the arithmetic of ticks (`timestampMask`, `elapsedTicks`, `signedElapsedTicks`) is pure and right across a wrap. The zones are the
  profiler's GPU tracks (`gpu.pass.<name>` beside the CPU's `render.record.<name>`). **`render.gpu_timing`** (live, **off by default**) times the
  GPU; the viewer times it by itself while the cvar is on, the profiler is enabled or the debug windows are visible. **Measured** (Release, RTX 3060 Ti,
  idle GPU, three runs): timestamps on cost **0.45 to 0.67 microseconds on an empty frame (1.7 to 2.5%) and 2.9 to 4.0 on a frame of about 0.5 ms
  (0.59 to 0.81%)**: over the ADR's 1% bar for an empty frame, hence off by default. **Tested** by 36 new `RenderTests` cases and 25 new
  `RenderGpuTests` cases (the UI pass drawn offscreen and read back: a rectangle, y down, alpha, a clip, sRGB, text from the atlas as a bindless
  texture, a bigger font, any engine texture as a widget, no UI adding no pass, the renderer going while the context stays; the timestamps
  per pass, off writing nothing, a frame cut short counted, the GPU frame never longer than the wall clock's), every GPU case with the validation
  layer and its synchronization checks on and zero messages in Debug and Release (129 cases, 100,847 assertions in Release). **Not
  mutation-tested:** `Viewer`, `Context`, `ImGuiRenderer`, `DebugWindows`, `GlfwInput`'s table and `TimestampPool`'s GPU half; the pure arithmetic
  of ticks has 24 mutants (21 caught, 3 equivalent, listed in the ADR). **Not shown:** `--scene` in a window (the camera, a real keyboard and mouse, the cursor capture; `--stress` shows the debug windows, so the UI pass drew and GPU timing, which follows them, was on), the UI pass's own cost, anything on Linux beyond the
  syntax check (38 new or changed `.cpp` pass it; it found that Vulkan-Hpp's `getResults` is a struct in the SDK and a `std::pair` in Ubuntu's
  1.3.275 headers).
- **`Editor/`** (L4; `Editor/CMakeLists.txt`, `Editor/Include/{Inspector,Workspace}/`, `Editor/Src/`, `Tests/Editor/`; ADR 013, coded 2026-11-15, **[P]**, not
  committed, never run in a window): a static library over `Render` and `Core` that draws with ImGui and has no Vulkan of its own; `Game` links it.
  **`editor::Inspector`** is the walker's ImGui visitor: a widget for each kind (a checkbox, a drag or an input for numbers with the range, speed and unit
  of the descriptor, a text box that commits when it is left, an enum combo, a colour picker with ImGui's `Float` flag so that the components that were not
  touched keep their bits, an asset row that says whether the database knows the path, an entity row, optionals with a checkbox, sequences and maps with Add
  and Remove), **drawn a page at a time** (`InspectorOptions::rowsPerPage`, 100: ImGui's clipper needs rows of one height, and the cost of a frame is the
  page, whatever the length). It never changes the value itself: it collects `Command`s while it walks and hands them to the `Document` after the walk
  (`DrawResult{rows, edits}`), a drag is a gesture that ends when the item is let go, and a refusal is shown on the row. `reset()` forgets the pages and
  the texts (a document that was replaced). `InspectorOptions{localizer, assetKnown, rowsPerPage, onItem}`. **`editor::Workspace`** holds the documents
  (`add(document, DocumentHooks)`, entries numbered from 1, a window each with the id `###inspector.<n>` that the title does not change; `windowTitle` is the
  name and a star while there are unsaved edits), the **Edit menu** (`drawMenu`: Undo and Redo named with the edit's label, Save, and an Inspect item for
  each document), the **toolbar**, the **banner** of a conflict with **Reload** and **Keep mine**, and three actions registered on the application's
  `ActionMap`: `edit.undo` (Ctrl+Z), `edit.redo` (Ctrl+Y and Ctrl+Shift+Z, redo wins when both match) and `edit.save` (Ctrl+S) on **the focused document's own
  history** (a click in a window makes its document the focused one). **The shortcuts read the raw bindings, not `ActionMap::pressed`**, because ImGui's
  keyboard-capture flag is up over any window that has been clicked; they do nothing while the game has the cursor, while a text box has the keyboard
  or while an item is held. **Save** is a job (`editor save`, Background): the snapshot is made on the owner thread, `saveToLayer` writes it, and `update()`,
  once a frame, installs the finished saves, marks the document clean at the snapshot's state and rescans the files so that the asset database reimports
  the file (`waitForSaves()` for a program that closes). A gesture that was open when its window was collapsed or hidden is ended. **`Game --scene`**
  has an Inspector window for `scenes/demo.scene.json`: `SceneView` keeps the working copy of the scene file, calls `sync` once a frame, rebuilds the scene
  from the document's revision (a drag changes the world in the frame that follows, a refused scene keeps the last good one) and, in its destructor, waits
  for a save that was asked for; the editor shares the debug windows' switch (F1); `--scene-check` has 103 more lines of checks for it. **Measured**
  (Release, a headless context with no renderer): an empty window is 1.7 to 2.8 microseconds a frame, the scene file's inspector 40 to 57, **a page of 100 rows
  126 to 187 and of 500 rows 0.90 to 0.95 ms (1.2 to 1.9 microseconds a row), whatever the length of the sequence**, an edit of a position holds 871 bytes
  and undoes in about 1 microsecond. **Tested** by `EditorTests` (54 cases and 613 assertions when it was written, 56 and 668 with ADR 014's two; see "Testing") and **156 deliberate breakages of the drawn half,
  130 caught and 26 that cannot be told apart** (5 of the workspace and 21 of the inspector, almost all of them the text that is drawn, which nothing reads;
  the ADR lists them). **Not shown:** a window (how a drag feels, the layout, the look of the banner and the menu, F1 and Ctrl+S in the real viewer: the
  owner's `Game.exe --scene`), an offscreen image of the inspector, anything on Linux beyond the syntax check of the 17 new or changed `.cpp`.
- **ECS** (`Core/Include/ECS/`, `Core/Src/ECS/`, namespace `ecs`): `Entity` (32-bit index + 32-bit generation),
  `EntityAllocator` (slots, free list, aliveness), `ComponentPool<T>` (a sparse set per component type), `Registry`
  (`create`/`destroy`/`isAlive`, `add`/`get`/`tryGet`/`has`/`remove<T>`, `view<Ts...>()`) and `View`. Components are
  plain nothrow-movable structs, at most one of a type per entity, that refer to other entities by handle; behaviour
  lives in systems, which are functions over a view. Not thread-safe. In debug builds adding or removing a component of
  a type a view is walking asserts; the change goes through a **`CommandBuffer`** instead. `Registry::entities()` lists
  the live entities in slot order (`EntityAllocator::liveEntities()`). **ADR 006** (`Docs/adr/006-world-snapshots.md`):
  the ECS keeps **one sparse set per component type** (the plan's A5 said "archetypes" until 2026-10-19, and was corrected
  to the code; whether archetypes would be faster is for a measurement once real systems exist **[P]**).
  - **`ComponentRegistry`** (`ComponentRegistry.hpp`, one made by the application beside the `serialization::TypeRegistry`
    it is given, no global): `add<T>()` registers a described struct (`ENGINE_TYPE`, default constructible; a marker with no
    fields is fine) under its stable name, and registers it with the `TypeRegistry` too (all or nothing, the reason on the
    log channel `serialization`); `find(name)`, `find<T>()` and `all()` (sorted by name, so nothing depends on the order of
    registration) give a `ComponentInfo`: the name, the descriptor and four function pointers made while the type was
    known (find, find const, add, remove). A component that holds an `ecs::Entity` includes `EntityType.hpp`, the `Leaf`
    that describes it (the kind `Entity`); one that names a file holds an `assets::AssetRef<T>` (`Assets/AssetRef.hpp`, the
    kind `Asset`: a virtual path, empty is `null`; `AssetResources<T>::acquire(AssetRef<T> const &)` is `acquire(ref.path)`).
  - **Snapshots** (`Snapshot.hpp`): `saveSnapshot(registry, components[, entities])` makes a `Value`
    `{"$version": 1, "entities": [{"<component name>": {...}, ...}], "assets": [sorted unique paths]}` and
    `loadSnapshot(registry, components, value, LoadOptions)` reads one into the registry and returns a `LoadResult` (the
    live entity of each document number, the asset paths seen, and the report). **An entity's number in a document is its
    position in the array** (decided: a file-local number remapped on load, never the in-memory handle); a handle to a dead
    entity is saved as `null`, one to a live entity outside the list is an error. Loading is **all or nothing**: the entities
    are made first (so a reference may point forward), the components are read by name through the one walker, and on any
    error everything made is destroyed last-first (so the next `create()` gets the first slot the load used) and the result
    has no entity; a warning (an unknown key, a dropped field) leaves it loaded; a component name that is not registered is an
    error, or a warning and a skip with `UnknownComponents::Skip`. Issues have whole paths (`$.entities[3]["game.Target"].who`)
    and the offsets of the text, so `format(issue, file, text)` gives `file:line:col`. `"assets"` is ignored on load, and keys
    starting with `$` are the format's own. The text of a snapshot is the same at 0, 1, 4 and 16 workers and does not depend on
    the order components were registered in (a golden hash of 24 seeded worlds is pinned); saving costs entities times
    registered types lookups. **A mod's components that are not installed are kept** (ADR 003 question 2, ADR 006 section F,
    `KeptComponents.hpp`): `LoadOptions::kept` (a `KeptComponents *`) makes a component with a mod's name
    (`isModNamespaced`: `somemod:Furnace`, a prefix, a colon and a name) and no registered type neither an error nor a skip, but
    an opaque `Value` added to that table for the entity made for it (with its number in the document), and
    `saveSnapshot(registry, components[, entities], SaveOptions{kept})` writes them back among the entity's components, sorted by
    name, so a world with kept data saves to the very `Value` it was read from. A name with no colon is still an unknown
    component (`unknownComponents` decides). The table is changed only if the whole load succeeds, one `info` line on the
    channel `ecs.snapshot` names the mods kept, and it is keyed by the entity handle (a destroyed entity's data is not written
    and a newcomer in its slot never gets it; `prune(registry)`, `forget(entity)`). A live component of the same name wins over
    a kept one (warning). The limit: numbers inside kept data that name entities may go stale if the entities are saved at other
    positions (a warning counts them), and asset paths in kept data are not in `"assets"`. `ecs::snapshotSchema(components)` is
    the JSON Schema (draft-07) of a snapshot: the registered components by name, `$`-keys and colon-names let through.
    Tested by 15 tests (`Tests/ECS/KeptComponentsTests.cpp`); its mutation pass is the schema's, below. Not there yet: a binary format, a snapshot as an asset with an importer, parallel iteration over views,
    hooks on a component being added or removed.
  - **`CommandBuffer`** (`CommandBuffer.hpp`): `destroy(entity)`, `set<T>(entity, component)` (adds, or replaces the one it
    has; one heap allocation each) and `remove<T>(entity)`, recorded while a view is walked and run by `apply(registry)` in the
    order recorded, which empties it and returns `{applied, skipped}`; a command on an entity that is no longer alive is
    skipped, so two systems that destroy the same enemy are fine, and a command for a destroyed entity never hits the
    newcomer in its slot. There is no `create` (making an entity during a view is allowed). One buffer for each thread that
    records; not thread-safe.
  - **Tested** by 85 new tests (`Tests/ECS/ComponentRegistryTests.cpp`, `SnapshotTests.cpp`, `CommandBufferTests.cpp`,
    `Tests/Serialization/ReferenceTests.cpp`, the fixtures in `Tests/Support/EcsFixtures.hpp`, and two for
    `AssetResources::acquire(AssetRef)`): 852 CTest entries in all with the FMA program, six Debug and four Release runs
    with no failure. **109 deliberate breakages: 106 caught by a test, 1 refused by a `static_assert`, 1 that was dead code (removed) and 1 that cannot be told apart.** The first pass (106) caught 94, 9 did not compile (8 an unused
    parameter or field under `-Werror`, rewritten and then all caught; one refused by the `static_assert` in
    `EntityType.hpp`) and 3 survived: **a gap in the tests** (a handle whose index has the high half all ones is not null:
    nothing tried it; closed), **dead code** (`!version->isInteger()` and the `uint32` cap of the version check, which
    `asUInt64()` and the "newer" error already decide: removed, and the checks of the version widened to a real, a
    boolean, a negative and a null) and `commands_.clear()` after the buffer is moved out (a moved-from vector is empty on
    every library, the call only makes the standard's "unspecified" certain: **it cannot be told apart here**). 32 of the
    catches are a crash or abort (a null or an out-of-range read) and not a failed `CHECK`: still a catch, but the tests
    after the crash did not run in that mutant. One build of a mutant hung for 900 s once and never again (its rerun took
    5 s), which stopped the runner: the files were restored and the run resumed from that mutant. **Not shown:** anything
    on Linux beyond the syntax check of all 107 files.
- **Events** (`Core/Include/Events/`, `Core/Src/Events/`, namespace `events`): `EventBus` and `Subscription`. An
  event is any plain movable struct; `subscribe<E>(listener)` returns a move-only `Subscription` (RAII: destroying it
  removes the listener, and it watches the bus weakly, so outliving it is harmless), `publish(event)` only queues, and
  `dispatch()` delivers at one defined point of the frame: events in publish order (across types too), each to its
  listeners in subscription order. An event published from a listener waits for the next `dispatch()`; a listener
  unsubscribed during a dispatch is not called again in it; one subscribed during it hears only later events; calling
  `dispatch()` from a listener asserts. Single-threaded, listeners must not throw. No priorities, filters or ECS hooks
  (component added/removed) yet; publishing from jobs is not wired up (the bus is single-threaded).
- **Input** (`Core/Include/Input/`, `Core/Src/Input/`, namespace `input`; ADR 012, coded 2026-11-15, **[P]**, committed as 33580ac): the engine's own
  keys and actions, with GLFW nowhere in `Core`. `Key` (a stable name for each, `keyName` and `keyFromName`), `MouseButton`, `Modifiers`;
  events on the bus (`KeyEvent`, `MouseButtonEvent`, `CursorMoved`, `Scrolled`, `TextInput`, `FocusChanged`, `CursorCaptureChanged`);
  `InputState` (pure: a press and a release inside one frame are both seen, losing focus releases everything, and the UI's capture flags
  (`wantsKeyboard`, `wantsMouse`) block the game's queries); `ActionMap` with `ActionDesc` and `Binding` (named actions that anyone registers,
  default bindings, rebinding, two actions on one key reported, bindings of actions that are not registered kept and written back) and the
  `bindings.json` document (versioned, in the state folder). `app::Application` owns the `InputState` and the `ActionMap` (`input()`,
  `actions()`), and `tick()` ends the frame's input. `Window` (Render) translates GLFW's events through `GlfwInput.hpp`'s table (a pure
  function) and publishes them. **Tested** by 65 cases in `Tests/Input/` plus 9 in `Tests/App/ApplicationInputTests.cpp` and 6 for the GLFW
  table; **204 deliberate breakages of the input layer: 203 caught, 1 that cannot be told apart here** (`key.lookup_end_check`). Not shown:
  real GLFW events, the cursor capture and text input in a window.
- **Edit** (`Core/Include/Edit/`, `Core/Src/Edit/`, namespace `edit`; ADR 013, coded 2026-11-15, **[P]**, committed as d80f4b5): documents, undo and the walk that an
  inspector is made of, with no ImGui in it. **`Document`** (`Document.hpp`) is a working copy of a described value (`Document::make<T>(name, value, path,
  version)`; a loaded resource is shared and read-only, so it is never edited in place) with a `revision()` that moves for a set, an undo, a redo and a
  replacement (what a program polls to rebuild) and a `History`. Every change is `set(path, Value[, label])` over `serialization::setValue`, which is all or
  nothing: a refused set changes nothing and `lastRefusal()` says why with the reader's path; an edit is `{path, before, after}` with `before` what the place
  held, and setting what it already holds records nothing. `beginGesture` and `endGesture` make a drag one entry (a set of another place, an undo and a
  save end it); `undo`, `redo` and their labels. **Save** is `prepareSave()`, a `SaveSnapshot{text, state, value}` made on the owner thread (canonical JSON
  with one final line end; refused for a value that cannot be written, such as a NaN), and `markSaved(snapshot)`, which makes clean **the state the
  snapshot was made of**, so an edit made while the file was being written keeps the document dirty. **`sync(resource, version)`** is how the file reaches
  the copy: `Unchanged` (the version it was made from or an older one), `Replaced` (a clean copy takes the new one and its history goes), `Adopted` (the
  file holds what the copy holds, or **one of our last eight saves coming back**, so a person who went on editing is not asked about it) or `Conflict`
  (somebody else's change under unsaved edits: the copy is left as it is, asked once for each version); `resolveReload` and `resolveKeepMine` are the two
  answers of the banner. One thread (`ENGINE_ASSERT`). **`History`** (`History.hpp`): two stacks bounded by **bytes** (`HistoryOptions::maxBytes`, 32 MiB),
  counted in an optional `memory::Category` through `note` and `unnote`, a clean state that survives going back to it and is lost for good when a new edit
  drops it or the budget does, the oldest edit dropped first and an edit larger than the whole budget dropped at once. **`Walk.hpp`**: `walk(type, object,
  visitor, options)` is the one traversal (`Visitor`: `leaf`, `beginGroup`, `endGroup`, `window` for the page of a long sequence or map, `truncated`; a
  `Widget` kind for each leaf from the descriptor's range, unit, colour and read-only notes; a depth limit that gives a group as a leaf), `defaultValue(type)`
  (what a new element or a new optional holds) and `dumpRows`, the text form the golden test pins. **`LayerFile.hpp`**: `editorLayerDirectory`,
  `layerFilePath(directory, virtualPath)` (the names joined, so it cannot leave the folder) and `saveToLayer` (a temporary file renamed over the old one).
  **`Localizer.hpp`**: `Localizer` and `IdentityLocalizer`, where an inspector's tooltips come from. **The editor layer** (`app::Application`):
  `mountEditorLayer()` mounts `<state>/editor` on top of everything mounted so far, trusted, with **no limit on the assets' memory** (it is the owner's own
  file) and no mod's limit on depth; the editor saves a document there under the document's own virtual path, so the saved file wins over the base game's
  and a mod's and the hand-written original (comments and all) is never touched, **so a saved copy also hides every later change to the original: the mount says
  so in a warning that names each file it replaces (the first eight, then a count) and the folder to move it out of** (found 2026-11-19, when a scene saved on
  15 November hid the terrain entry added since and the log only counted "1 files replaced"); `editorLayerDirectory()`; `rescanFiles()` (what `assets rescan` does,
  made callable). **Tested** by 96 cases (`Tests/Edit/`) and 13 (`Tests/App/ApplicationEditorLayerTests.cpp`; the last four, of 2026-11-19, are the warning that names what the layer replaces); **287 deliberate breakages of `Core/Src/Edit/` and
  the application's editor layer: 276 caught and 11 that cannot be told apart** (the first pass of 290 caught 215, 11 did not compile, 50 were gaps in the
  tests and 2 were dead lines, removed from `Document.cpp`; the 11 are listed in the ADR). Not there yet: element-wise insert and erase of a sequence (an
  edit of the whole sequence is 1.28 MB for 10,000 floats and 427 bytes for an edit of one element), a history counted in a category by any program,
  a second kind of document, anything on Linux beyond the syntax check.
- **Gen** (`Core/Include/Gen/`, `Core/Src/Gen/`, namespace `gen`; ADR 014, coded 2026-11-17 and 2026-11-18, **[P]**, committed 2026-11-19): terrain as data, with no graphics in it. **`Graph.hpp`**
  is the document, a described value (`ENGINE_TYPE` "gen.Graph"): `Node{name, op, inputs by port name, params by name}` in any order (a name may point forward) and, when the generator makes
  blocks, **`Rules.hpp`**'s `ColumnRules` (the fixed structure beside the graph: which field is the ground, profiles by the surface level with a top, a soil and a cap, a cover that
  covers one column in `oneIn`, the caves and the sea, blocks by name), so documents, undo, the inspector, live reload and the editor layer work on it with no code of their own. **`Ops.hpp`**
  is the op table, **30 ops** (28 until ADR 015's two 3D noises) and the one place that says what each takes, gives, costs and how it runs: the sample point (`position.x/y/z`, `F64`: a coordinate is never a `float`), domain
  arithmetic (`f64.scale/offset/add/mul/to_f32`), noise (`noise.gradient2/gradient3/fractal2/ridged2`, and `fractal3/ridged3` since ADR 015) and field arithmetic on `F32` (`f32.const/add/sub/mul/div/min/max/abs/neg/clamp/mix/
  smoothstep/smootherstep/pow/exp/log`); **no multiply-add op**, so the order of association is the graph's own. **`Program.hpp`**: `compile(graph, outputs, Limits)` gives a `Program`
  (plain data: for each output the steps that make it, every input before its user) or `Diagnostics` that **report every problem** (the first 20 and a count of the rest) in a sentence that
  names the node and the field in the path the file's reader would give (`$.nodes[3] ("rise").inputs.in: ...`); **no graph, however wrong, reaches an `ENGINE_CHECK` or runs for long**
  (limits, proposals: 4,096 nodes, depth 64, a name of 128 bytes, a cost of 100,000 for a sample; `clip` shows a name as 48 bytes at most, never cutting a UTF-8 sequence, with a control
  character as `?`). **`Evaluate.hpp`**: `evaluate(program, entry, Batch, out, arena)` runs a batch of points with **one tight loop for each op**, registers from a scratch arena (nothing from the
  heap), **in tiles of 256 points** (`tilePoints`) so the registers stay in the first cache; **each lane is a pure function of its point and the seed**, so the size of the batch, the order
  of its lanes and its neighbours change no bit. **`Generator.hpp`**: `compileGenerator(document, Palette, Limits)` checks the rules with the graph and resolves block names
  (a name the palette lacks is a refusal that names the place), and `generateColumn(generator, ColumnRequest{originX, originY, width = 16, seed}, sink, arena)` makes columns of blocks: the surface over the
  whole footprint at once, the carving field gathered **across columns up to 4,096 points** (`gatherPoints`) into one evaluation, the rules as plain integer code; **`Math` gained the
  column forms of the 3D gradient** (`hashPlane`, `hashWithHeight`, `Gradient3Plane`, `gradient3At`) with the one-piece `gradient` kept, the same bits. **The document that reproduces S3
  gives the very bytes of S3's hand-written generator** (generation hash `597a2e4fad553cd3` at 0, 1, 4 and 16 workers), through `spike_s3 --generator`. **`Tile.hpp`**: a tile
  (`TileRequest{originX, originY, spacing = 4.0, count = 256, seed}`, at most 2,048 a side) is the surface field **at those points: the terrain itself, not an approximation**, the same function
  `generateColumn` floors into blocks, and the far-terrain model of the plan is this function on a bigger grid; `checkTile` says in a sentence what is wrong with a request (it comes from a scene
  file or an inspector). **`Preview.hpp`**: `TileService` (`TileServiceOptions{rowsPerPiece = 4, priority}`) regenerates tiles on the job system as the document is edited, **the next request cancels the queued
  pieces of the one before** (ADR 007), a request's work is a group of jobs of a few rows, **only the newest result is handed out** (one that finishes after a newer request began is
  dropped and counted, like a stale import), a request no longer wanted is kept until its jobs have finished because a job holds its buffers, and the last piece runs the request's `finish`
  (the product, a mesh, once, from the whole tile and never for a cancelled one). **`TilePreview`** (`TilePreview.hpp`) is the glue between an `edit::Document` of a `GraphFile` and the
  service: `update(document, TileRequest, finish)` once a frame gives `Outcome{Unchanged, Requested, Refused}`, **a document that does not compile keeps the last tile** and `problem()` says why
  in the compiler's words. **`TileMesh.hpp`**: `buildTileMesh` makes the grid mesh of a tile in the engine's 32-byte vertex (position, normal from central differences, a texcoord whose `u` is the
  height's place between the lowest and the highest surface the rules allow, a lookup into a ramp image that is an asset), counter-clockwise from +z, in the tile's own coordinates so the numbers
  stay small wherever the tile is. **In `Game --scene`** (`Game/Src/TerrainView.{hpp,cpp}`): the scene file's `terrain` entry names a generator document
  (`Game/Resources/generators/terrain.generator.json`), kept as a working copy in a second window of the workspace with its own history, compiled into a tile on the jobs on each revision;
  **the mesh is put in the mesh pool on the owner thread** and drawn like an object by `SceneList::addMesh`, camera-relative, in the frame the entry names. **Measured** (Release, 8 cores and
  16 threads; throwaway probes, not in the repository): the speed ratio above; **the time from a request to an installed tile of 256 x 256 samples is 6.2 ms with 0 workers, 3.2 with 1, 1.36
  with 4 and 0.95 with 16** (94.6 ns a sample on one thread, 14.5 ns with 16; 128 x 128: 1.57, 0.82, 0.36, 0.29 ms; 512 x 512: 26, 13.3, 6.3, 3.6), **and the mesh of a 256 x 256 tile is 0.90 ms
  on the finishing job** (65,536 vertices and 390,150 indices, 3.5 MiB). **Tested** by 140 cases in `Tests/Gen/` and 5 for the Math column functions, plus the evaluator under `FmaTests` and a
  control, **`gen_evaluator_that_may_fuse_gives_other_hashes`** (`Tests/GenFusedControl/`: the evaluator built with `-ffp-contract=fast` changes the hash, so a pass means something);
  `BannedCallsTests` **pays ADR 002's debt**: a scan of `Core/Src/Gen/`, `Core/Include/Gen/` and the sources of `Math/` and `Universe/` for the C library's math functions, run as a test;
  the tile's drawing has three `RenderGpuTests` image regressions and two `EditorTests` cases (a drag through the inspector is one edit and an undo brings the first tile back bit for bit; an
  op that does not exist is refused with the compiler's words and keeps the last tile). **Operator mutation testing of the code: 1,129 mutants in `Core/Src/Gen/` and its headers, 957 caught, 93 that
  do not compile and 79 that survive, all judged equivalent or out of reach (defaults that are overwritten, capacities, speed-only caches, comparisons whose two sides give the same value, the
  bounds of a mesh that cannot be otherwise), and 41 of the Math column functions, 39 caught and 1 equivalent**; it found a hollow test (a one-input op fed from the register that is also the
  unset input), loops that run one lane too far (invisible to results: a canary arena in `Tests/Support/CanaryResource.hpp` shows them now), the off-by-one of the piece that makes the
  product, and dead state in the compiler (removed). **Known limitation:** with newest-only results and cancel-on-edit, **a continuous drag installs nothing until it ends if one tile takes
  longer than the time between two edits** (not so at 256 x 256, 1 to 6 ms). **Not shown:** a window (how a drag feels, the look of the ramp and the sea), the GPU cost of the tile, anything on Linux
  beyond the syntax check of the 31 new or changed `.cpp`. Not there yet: a node canvas, sub-graphs, incremental evaluation, a second field as a texture, an op defined by a mod, a `Variant`
  in serialization, the far-terrain tile as this function over a bigger grid (on a sphere: `Planet`, below), caves and block types in the preview.
- **Planet** (`Core/Include/Planet/`, `Core/Src/Planet/`, namespace `planet`; ADR 015, coded 2026-11-24 and 2026-11-25, **[P]**, committed as d467edf; ADR 016's voxels are the last paragraph of this entry): the far terrain of a sphere, with no graphics in it.
  **`Mapping.hpp`**: `TileKey{face, level, i, j}`, the six faces as quadtrees of a cube with the **tangent mapping** (the largest cell 1.414 times the smallest, the plain cube 5.196), a sample's face
  coordinate **an exact ratio of integers** (so tiles that share a sample compute one number), the cube's point made by selecting components and its length summed in one fixed order, so **an edge or
  corner sample is the same bits from every face that holds it**; every face's axes make triangles counter-clockwise from outside; the inverse (`facePointOf`, `keyAt`) is a lookup. **`Planet.hpp`**:
  `Shape` (radius, sea, height range, steepest slope, seed, cells = 64, finest level = 18), `checkShape`, `shownHeight`, `rampPosition`. **`Sampler.hpp`**: a tile's samples, `cells + 3` a side (an apron
  of one), of the graph at `radius * direction` in metres (a height above the reference radius), the same bits at any worker count and in any order of tiles. **`Bounds.hpp`**: the cell size, a tile's
  bounding sphere from its corners and edge middles and a relief range, `widenedRelief` (the samples' range widened by slope times cell) and `skirtDrop` (twice the slope times the cell). **`Mesh.hpp`**:
  `buildTileMesh` makes the engine's 32-byte vertices relative to the tile's centre, normals from the sphere's own geometry through the apron (**a vertex that two tiles share has the same normal in both
  to the bit**), the sea as the tile at the sea level and **a skirt on every tile** (4,485 vertices and 26,112 indices at 64 cells, 260 and 1,536 of them the skirt). **`Select.hpp`**: `selectTiles`, **pure**:
  a tile splits while its cells, seen from the nearest point of its bounding sphere, are wider than the pixel threshold (4), with hysteresis, horizon and frustum culling and a relief bound from the
  tile's own samples, else the nearest ancestor's widened, else the planet's range; **the leaves partition the sphere**; `coverWithReady` draws a ready ancestor where a leaf is missing, so never a hole;
  `wantedTiles` lists what to make (the leaves, four levels of ancestors and the base set of levels 0 and 1), coarsest first and nearest first. **`Stream.hpp`**: `TileStreamer`, a job for each tile (about
  2 ms), at most 32 out, skipped when no longer wanted, the owner thread taking the finished ones; **`Residency.hpp`**: least-recently-used eviction under a budget that never drops a tile used this frame.
  **In `Game --scene`** (`Game/Src/PlanetView.{hpp,cpp}`, `PlanetCheck.cpp`): the scene file's `planet` entry (the generator document and its output, the frame, radius, sea, range, slope, seed, cells,
  finest level, pixels a cell, the memory of the cache, a ramp and a tint; 15 refusals that each name their field) names a generator document (`generators/planet.generator.json`: 25 nodes and 19 octaves
  of the new **`noise.fractal3` and `noise.ridged3`**) that a second Inspector window edits; its tiles are made on the jobs, put in a mesh pool of their own on the owner thread within the upload budget,
  kept in the category `render.tiles` (soft budget, 512 MiB) and drawn camera-relative; `scenes/planet.scene.json` has the places from "Orbit" to "Across the edge" (the last two stand on the ground, for ADR 017's chunks). **Measured** (Release; the
  planet scene check, and a throwaway test for the tile): a descent from 20,000 km to 2.4 m above the ground selects **56 to 1,046 leaves** (the estimate was 1,342) and makes 2,587 tiles in 1.13 s;
  **a tile is 2.0 ms on one thread** (1.7 to 1.8 of samples, 380 ns each, and 0.27 of mesh); the slowest selection took 2.16 ms. **Tested** by 90 cases in `Tests/Planet/` (the mapping, the sampler, the mesh,
  the selection and its bounds, the streamer, the residency, the shape), 8 for the 3D noise (`Tests/Math/Noise3Tests.cpp`), three `RenderGpuTests` image regressions (a planet from orbit with no hole,
  **0 background pixels through the seams with the skirts and 158 without**, and the same picture 3.9e11 m from the origin; three deliberate breakages of the mesh, each caught), `--scene-check` (82
  checks) and `BannedCallsTests`' scan of `Core/Src/Planet/`; `FmaTests` runs them with `-mfma -O2`. **Operator mutation testing of the code, finished 2026-11-26: 882 mutants of `Core/Src/Planet/` and its headers, each run once, 676 caught by the tests as they stood, 74 that do not compile and 132 that survived; the 132 gave the gaps listed in the ADR (the nearest ancestor's relief in `reliefBound`, the horizon's core, the cap's multiple of three, the first-level stand-in, the frustum's plane normals, `checkShape`'s edges, the streamer's room and jobs out) and a rerun of exactly those survivors against the tests written for them killed 62; 70 stay, judged equivalent or out of reach (overwritten initial values, capacities, comparisons whose two sides give the same value, defences nothing reaches, a loop that writes scratch memory only, a race window in the streamer), listed by kind in the ADR: 738 caught, 74 not compiling, 70 judged**. **Verified 2026-11-26:** Release `CoreTests` 1,613 cases and `FmaTests` 314 (with the planet's tests built with `-mfma -O2`), the whole suite 2,010 entries in Release and 2,011 in Debug, `-Werror`, the changed `.cpp` syntax-checked for x86_64 Linux; `RenderGpuTests` 151 cases and 101,429 assertions in Release, validation silent (Debug not rerun). **Not shown:** a window (how the descent looks and
  feels, the seams at the owner's resolution), the GPU cost of the tiles, the churn per second of a fast flight, anything on Linux beyond the syntax check of the new and changed `.cpp`. Not there yet:
  the dissolve, the edits' summary, the atmosphere, geomorphing, a GPU-driven cull of tiles, the body database.
  **Voxels on the sphere** (ADR 016, coded 2026-11-26, **[P]**, committed as e423665; `Lattice.hpp`, `Voxels.hpp`, `ChunkMesh.hpp`, with no graphics in them): **`Lattice`** (`{baseRadius, cells, orientation}`; `makeLattice(radius, turn)` takes the
  multiple of 32 cells nearest `radius pi / 2` (`cellsAcross`: the cell at a face's centre is 1.000 m), `baseRadius = radius - 0.5` so that a layer's centre is at an integer height above the reference radius, and a normalised
  turn), `Cell{face, i, j, k}`, `latticeCoordinate` (the vertex `i`'s face coordinate is `(2 i - N) / N`, **an exact ratio of integers**, so **a vertex on an edge or at a corner is the same bits from every face that holds it**),
  `vertexDirection`, `vertexPosition`, `cellCentre`, `cellAt` (the inverse), **`neighbour(cells, cell, side)`: a step off a face is an integer fold around the edge** (`(c + N) / 2` of the doubled coordinates; checked against
  the geometry for every cell of small planets: the neighbour shares the edge's two vertices bit for bit and has the cell for a neighbour on the side that faces back) and `facing`; a lattice turned by a quaternion is the
  unturned one's direction turned, to the bit (the identity changes none). **Cells are cubes only near home**: within 1,100 km of a face's centre to 1.5% in size and 0.9 degree in angle, and rhombi of 60 and 120 degrees at a
  cube's corner. **`Voxels.hpp`**: `Block` and the numbers in `blocks::` (air 0, stone 1, soil 2, grass 3, sand 4, snow 5, water 6: a format, pinned), `ChunkKey{face, ci, cj, ck}` (32 cells a side), `chunkOf`, `chunkOrigin`,
  `chunksAround(lattice, point, radius)` (the tangent plane sampled every 8 m out to the radius plus 16 m, crossed with the layers the ball spans, sorted and unique, no case for an edge or a corner; **not for a ball that is
  a sizeable part of the planet**), `VoxelWorld{lattice, shape, rules}` and its refusals, `blockAt` (a pure function of the cell: the graph at `radius * direction` of the column's centre as ADR 015's tiles, the surface level
  `floor(h)`, water up to the sea, a top by height (sand within `beach` of the sea, snow and stone by lines, grass), `soilDepth - 1` layers of soil, stone: **placeholder rules**), `paddedColumn` (a chunk's padding of one
  cell is made, not fetched, so a cell's block is the same from any chunk that holds it, across a face's edge too: **at a cube's corner a cell has two lateral neighbours, the mesher reads none that is missing, and a column
  past two edges is the fold in `i` with `j` held inside**), `generateChunk` (`ChunkKind::Empty` for all air or all water, `Solid` when every padded cell is stone, `Mixed` with the 34^3 blocks; a key that is not the lattice's is an
  `ENGINE_CHECK` that returns an empty chunk). **`ChunkMesh.hpp`**: `buildChunkMesh(world, chunk)` makes a face for each solid cell facing a non-solid one and for each water cell facing air, **no merging**, 4 vertices and 6
  indices a face, the engine's 32-byte vertex relative to the chunk's origin (positions `(baseRadius + k) * vertexDirection` in `double`, cast once; **two chunks' shared corner is within 4e-6 m**), counter-clockwise from outside on
  every face and under a turn, `u` from the tiles' height ramp. **Measured** (Release, one thread, the planet scene's ground): a chunk 0.46 to 0.54 ms to generate whatever it holds (1,156 samples of the graph), 0.5 to 0.65 ms
  to mesh, a surface chunk about 1,000 faces and 145 KB; **a ball of 256 m is 5,015 chunks, 319 of them with faces (45 MiB), so the surface band is thin and 87% of a ball's chunks cost a sampling for nothing: a column cache (one
  sampling for every layer of a column) is the streamer's first need**; the voxel's top is within 0.5 m of the far tile's surface for 99.68 to 99.96% of land columns at tile spacings of 0.6 to 4.8 m on four lattices (a face's middle,
  edge, a cube's corner and 25 degrees off; all within 1 m; it holds nearly by construction). **Tested** by `Tests/Planet/{LatticeTests,VoxelTests,VoxelAgreementTests}.cpp` (42 cases: the lattice's exactness, the 24 folds, the
  padding against the neighbour's own cells, the blocks at 0, 1, 4 and 16 workers with goldens, a mesh against a brute-force count of exposed faces, the shared corners, `chunksAround` against dense sampling of the ball on an
  Earth and a planet of 100 m, the agreement), **one `RenderGpuTests` image case** (chunks across a face's middle and a cube's edge: 0 background pixels, 2,928 of 9,216 with the middle chunk left out as the control; **the
  colour comparison with the tile's picture is vacuous, the test's ramp being one colour**), `FmaTests` with `-mfma -O2`, and **a mutation pass of 672 mutants of the six files: 538 caught the first time, 46 that do not compile and 88
  that survived: 12 on code then removed or rewritten, 46 gaps closed by tests written for them (a lattice made for another radius than the Earth's, an inverted `isSolid` that no test with water saw, the mesh's bounds that
  nothing read, the sea's layer at a chunk's first padded layer, duplicates in `chunksAround` on a small planet, the block numbers and the defaults) and 34 judged equivalent or out of reach** (by kind in the ADR). **Verified 2026-11-26:** the whole suite without the GPU label is 2,052 entries green in Release and 2,053 in Debug under `-Werror` (the spike's pinned hashes and `FmaTests` among them; the banned-calls scan of `Core/Src/Planet/` caught a `std::sort` in `chunksAround` the first time and it is a `std::stable_sort` now), `RenderGpuTests` Release 152 cases and 101,513 assertions with the validation layer silent (the voxel case run again after the last source edit, Debug GPU not run), the 7 new or changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window, the GPU cost of the chunks, the streaming of chunks around a moving camera, the dissolve between chunks and tiles, the colours (a ramp with a gradient), the real mesher
  (merging, a block table with data, ambient occlusion), anything on Linux beyond the syntax check of the 7 new or changed `.cpp`. Not there yet: the sparse overlay of edits (the view in `Game --scene` and the streaming are ADR 017's, below; its column jobs are the column cache this record asked for).
  **Chunks around a moving camera and the hand-over to the far tiles** (ADR 017, coded 2026-11-26, **[P]**, committed as 46a0abe; `ChunkStream.hpp`, `ChunkField.hpp`, `HandOver.hpp`, with no graphics in them; the rest in `Render` and `Game`): **`ChunkStreamer`** (`ChunkStream.hpp`) is `TileStreamer`'s contract for **columns** `{face, ci, cj}`: `want(keys)` takes chunk keys most urgent first, groups them by column keeping the first appearance, submits the columns that are not out (`maxInFlight`, 16), cancels a column that is out and no longer listed, and `collect(out, budget)` takes the finished chunks within a budget (the first column always); **a job samples the 34 x 34 surface once** and fills and meshes each wanted layer (`ChunkBuilt{key, kind, surfaces, mesh}`, which is bit for bit what `generateChunk` and `buildChunkMesh` give for the key, at any number of workers), a layer wanted after its column was submitted is made by the next job of that column, and `meshBytes(mesh)` is what a chunk costs. **`ChunkField`** (`ChunkField.hpp`, no GPU) is the owner thread's orchestrator for one body: `update(camera, frame, budget)` makes the wanted set (`chunksAround(lattice, camera, loadRadius)`) again when the camera has moved `reselectDistance` (8 m), **ordered by column nearest first and, inside a column, by distance** (nearest first chunk by chunk sampled each column 3.7 times), takes what finished, asks for the missing ones (`maxRequest`, 512, from a cursor so that a settled field costs nothing), and evicts what is farther than `loadRadius + keepMargin` (64 m, the hysteresis of a camera pacing a border) and, over `budgetBytes`, the least recently used chunks outside the wanted set that are not new this frame (**a wanted chunk is never dropped for the budget; a budget the wanted set passes is `overBudget` and not obeyed**); `built()` and `evicted()` hand each chunk and each key out once, `settled()`, `contains`, `info`, `resident`, `wanted`, `chunkCentre`, `stats()` (`FieldStats`: counters, `overBudget`, `columnsInFlight`) and `waitIdle`; the field keeps no mesh (the view does). **`HandOver`** (`HandOver.hpp`, header-only) is `{inner, outer, drop}` and `t = smoothstep(inner, outer, d)` of the distance from the camera: `tileDrop` is `drop * (1 - t)` metres toward the planet's centre, `chunkKeep` is `1 - t`, `chunkFragmentKept` compares it with interleaved gradient noise, `handOverForLoadRadius(load)` puts `outer` a chunk's diagonal inside the load radius and `inner` at four fifths of it, `checkHandOver` refuses what cannot be a ring. **In `Render`:** `scene::DrawData` is **128 bytes** (176 since ADR 025, whose unused `emission.w` has been a draw's factor on the ambient light since ADR 026) (a `handOver` and a `down` of four floats added), `scene::HandOverMode {None, Tile, Chunk}`, `HandOverDraw` (an argument of `SceneList::addMesh`) and `directionInCameraFrame` (made in `double`, cast last, like the offset); `scene.slang` moves a tile's vertex along `down` by `drop * (1 - t)` and `discard`s a chunk's fragment when the noise is at least `1 - t`, with the distance taken before the tile's drop so that the two halves share one `t`; mode 0 is the old draw. **`turnHomeToFaceCentre(home)`** (`Lattice.hpp`) is the shortest rotation that puts a direction at the middle of face 0. **In `Game --scene`:** the planet entry has **`voxels`** (`home`, `loadRadius` 192, `handOverDrop` 2, `memoryMb`; present by default, `null` for a planet of tiles only; each field refused by its whole path, `$.planet.voxels.loadRadius`), `PlanetView` keeps a `ChunkField` **only while the camera is within reach of the ground** (its height over the ground under it, one sample of the graph, below `loadRadius * (1 + steepestSlope) + 8` m), a chunk pool of its own, the category `render.chunks` and the chunks' meshes put in the pool on the owner thread (at most 96 a frame within the upload budget, the old mesh of a chunk staying on show until the new one's copy has completed), and draws the tiles with mode 1 while any chunk is held and the chunks with mode 2; the places `On the ground` and `Across the edge` (25 m before a cube's edge) and key 0 are in the scene file. **Measured** (Release, the planet scene's ground, 16 threads): the figures of the ADR 017 entry in the list above (a ball of 256 m: 4,352 chunks, 260 ms in column jobs against 2,115 ms a chunk at a time, settling in 267 ms at 0 workers); `--scene-check`: **"On the ground" 1,976 chunks resident, 167 with faces, 23.1 MiB, settled in 25 ms; "Across the edge" 2,600 chunks, 200 with faces, 30.0 MiB, 22 ms; inside the ring the lowered tile lies at least 1.500 m under every voxel top and no top is more than 0.500 m under the surface the tile has** (6,000 random points at each place); **a walk at 60 m/s for 3 s, paced at 60 frames a second: no chunk within 64 m ever missing, 647 evicted by distance, a peak of 29.7 MiB, `update` at most 1.06 ms**. **Tested** by `Tests/Planet/ChunkStreamTests.cpp` (16 cases), `ChunkFieldTests.cpp` (22), `HandOverTests.cpp` (6) and one of `LatticeTests.cpp` (the turn), `Tests/Render/SceneMathTests.cpp` (`directionInCameraFrame`) and **three `RenderGpuTests` pictures** (see the ADR's list), `FmaTests` with `-mfma -O2` and the banned-calls scan of the new files (it found a `std::sort`: `std::stable_sort` now); **a mutation pass of 277 mutants of the streaming code (215 caught, 26 not compiling, 36 judged equivalent or out of reach: the first pass caught 197 and the 54 survivors gave 8 new cases) and 16 deliberate breakages of the shader's hand-over (15 caught, 1 equivalent)**. **Verified 2026-11-26:** the whole suite without the GPU label is 2,097 entries green in Release and 2,099 in Debug under `-Werror` (the spike's pinned hashes, `FmaTests` and `game_scene_check` among them), `RenderGpuTests` Release 155 cases and 101,755 assertions with the validation layer silent (Debug GPU not run), the 16 new or changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how the dissolve and the sunk tiles look at the owner's resolution and how the descent into the voxels feels; `--stress` with chunks), the GPU cost of the chunks and of `discard` in the scene fragment shader, **`PlanetView::updateChunks`, its uploads, replacements and sweep (in `Game`, which no test links)**, the colours (a ramp), anything on Linux beyond the syntax check. Not there yet: caves and covers on a sphere, the real mesher, a field made on a job (a selection is 0.43 ms of the frame that makes it, once in 8 m), a priority that knows the camera's velocity.
  **Edits and the far summary** (ADR 018, coded 2026-11-26, **[P]**, committed as a675991; `Edits.hpp`, `EditsFile.hpp`, `EditSummary.hpp` and `EditTools.hpp`, with no graphics in them): **`EditOverlay`** (`Edits.hpp`) is the sparse overlay of A2 over the procedural base: an edit is a `CellEdit{Cell, Block}` at a cell's one address, kept **per chunk in sorted immutable lists** (`ChunkEdits`, shared pointers, copy on write) with one block for each cell (last write wins; giving back what the base has is kept, since the overlay does not know the base), `set`, `setMany` (all or nothing, each edit through `checkEdit`: a cell of the lattice, a layer inside the limit, a block 0 to 6), `replace`, `clear`, an immutable **`EditSnapshot`** (`revision`, `editCount`, `chunks()`, `at(Cell)`, `forEachInColumn`; a copy of the map of pointers, cached until the next change: 1.5 microseconds at 10 edited chunks and 558 at 10,000) and `EditChange{chunks, columns, cells}`; **`chunksChangedBy(lattice, cell)`** lists every chunk whose padded block holds the cell (one for an inside cell, up to eight at a corner, across a cube's edge by the fold; exact against the mapping for 2.9 million cells, 0 chunks listed that do not hold the cell, 0.13 microsecond a cell). **`fillChunk` and `generateChunk` take an `EditSnapshot const *`** and apply the edits to the padded block (a chunk of air or of rock with an edit in its padding is made `Mixed` first and its kind decided again at the end; **with no snapshot, or none that reaches it, the chunk is bit for bit ADR 016's**; a chunk with edits near it costs 7% more). **`EditsFile.hpp`** is the save, a described struct with `$version` as JSON with comments and as EBIN (chunks sorted by key, cell indices as deltas, blocks as a blob; loaded through `checkEdit`, all or nothing; the same bytes at any thread count): a colony of 792 edits is 10.6 KB of text and **1,763 bytes binary (2.2 an edit)**, a dense chunk of 32,768 edits 65,651 bytes, a lone edit in a chunk of its own 13.6 bytes. **Streaming:** `ChunkStreamer::setEdits(snapshot)` (each column job captures the snapshot it was submitted with and `ChunkBuilt::editRevision` says which), **`ChunkField::edited(snapshot, changedChunks)`** marks the resident chunks that may now differ **stale** (they stay on show and are asked for again; a stale chunk that only the margin keeps is dropped; a chunk that arrives with an older revision than the field was told of is discarded and counted, `staleDiscarded`), and **a field that was told settles on exactly the kinds, faces and bytes of a field made after the edits** (0 of 1,976 chunks differ, in 1 ms against 22 ms). **The far summary** (`EditSummary.hpp`): `BlockSummary{heightDelta, built, dug, deepest}` for each **block of 8 x 8 cell columns** that has an edit (area means over its 64 columns: a pit of 10 x 10 was 10% of a chunk's column and invisible, so the unit is 8), `EditSummaryTable::update(jobs, snapshot, changedColumns)` (one `sampleSurface` for each column, 0.4 to 0.5 ms, on the jobs and waited for, so the same at any worker count) giving an immutable `EditSummary`; **`splatSummary(shape, key, summary)`** spreads the blocks into a tile by an **area-conserving tent kernel in the lattice's coordinates** (width `max(8, the tile's spacing in cells)`, clipped at a cube's edge; a tile no block reaches is bit for bit the tile it was), `applyTileEdits` moves the samples before the range and the mesh are made, the vertices' `v` is `0.5 + mark / 3` (**`height-ramp-marked.png` has three rows**: the dug-out colour above, the old ramp in the middle so that `v = 0.5` samples it to the bit, the built-up colour below; no mips), and the tile has **a `sink`**, its largest rise plus the deepest dig of any block that can reach it, that it goes under the chunks beyond the hand-over's `drop` inside the ring, so that a crater's floor is never hidden by the smoothed tile (`TileBuilt{key, relief, mesh, editRevision, sink}`; **over a crater of radius 8, without the sink 342 of 4,225 samples of the finest tile are over a voxel top, with it none and the least margin is 7.2 m**); `TileStreamer::setSummary(summary, changedColumns)` cancels a queued tile job an edit can reach and drops a finished one at `collect` (`summaryTouchesTile`, a conservative chord test). **What a tile shows** (a pit of 10 x 10 x 5 and a tower of 3 x 3 x 9): a dent of 2.7 m at level 20 (0.6 cell a sample), 2.2 m at level 16, 0.9 m at 15 and **nothing from level 14 up** (a mean is honest, so a small colony vanishes from coarse tiles: a marker, not a mean, shows it from orbit: ADR 019, below); `splatSummary` costs 61 to 418 microseconds a tile. **`EditTools.hpp`**: `craterEdits` (a half sphere of air from each column's ground) and `towerEdits` (stone above each column's ground), pure, each refusal a sentence. **In `Game --scene`** (`PlanetView`): the overlay and the summary table, and `applyEdits`, `replaceEdits` and `clearEdits`, one entry that tells the field, the table, the streamer and the resident tiles (whose old meshes stay on show until the new ones have copied); the console command **`planet crater [radius]`, `planet tower [half-width [height]]` and `planet edits [status | save [file] | load [file] | clear]`** (files in `<state>/edits/`). **Tested** by 49 cases in `Tests/Planet/` (`EditsTests`, `EditsFileTests`, `ChunkEditStreamTests`, `EditSummaryTests`, `EditToolsTests`, `EditCostTests`), one `RenderGpuTests` picture (a tile's marks pick the dug row, the old ramp or the built row; three deliberate breakages of the mapping, each caught), `FmaTests` and 20 more checks of `--scene-check` (368 in all, 374 with ADR 019's); **mutation pass: 617 operator mutants of the four new files and the changed code beside them: 520 caught or removed (448 the first time and 72 after the tests written for the survivors, one of them a dead line removed from `EditOverlay::replace`), 45 not compiling and 52 judged (14 values nothing reads, 15 that change speed only, 2 comparators that cannot tie, 5 exact equalities of doubles and 16 bounds with slack: listed by kind in the ADR)**. **Verified 2026-11-26:** the whole suite without the GPU label is 2,140 entries green in Release and 2,142 in Debug under `-Werror`, the 29 new or changed `.cpp` syntax-checked for x86_64 Linux, `RenderGpuTests` Release 156 cases and 101,793 assertions with the validation layer silent. **Not shown:** a window (the real colours of the dug and built rows, the sink where a chunk is missing, the console's feel), **`PlanetView`'s edit glue and the console command (in `Game`, which no test links)**, anything on Linux beyond the syntax check. Not there yet: undo and the editor's brush, a persistent snapshot for 50,000 edited chunks, a summary table updated on a job (a big load stalls a frame), the real block set.
  **A mark that survives distance** (ADR 019, coded 2026-11-27, **[P]**, committed right after a675991; `markPresence` in `Core/Src/Planet/EditSummary.cpp` and `SplatOptions` in the header, no graphics in them): `splatSummary(shape, key, summary, SplatOptions{marker = true})` keeps ADR 018's smooth kernel (the heights, the `sink` and a mark that fades with the kernel) and, **for a tile whose kernel is wider than a block (`w > 8` cells: a spacing of more than a block)**, `markPresence` takes each block with edits, finds its place on the tile's own grid from the face point (`facePointOf` of the block's centre; the lattice's turn never enters), and marks the samples of the grid's cell that contain it whose **bilinear weight is at least 0.25** (so at least one of the four corners always is) with **+1 when the block sums that reached a sample built at least as much as they dug and -1 otherwise**, replacing the smooth mark there; a sample outside the apron (-1 to `cells + 1`) is skipped and a block on another face puts nothing (the smooth kernel is clipped at a cube's edge the same way); tiles at `w <= 8` are bit for bit ADR 018's, `delta` and `sink` never change, and `v = 0.5 + mark / 3` still picks the dug, old or built row of the marked ramp, so **no shader, mesh or ramp changed**. **Measured** (the colony of ADR 018's table, the test planet): level 16 has a smooth mark of 0.454 and a whole mark of 1 on 5 samples, levels 15 to 6 1 to 4 samples of 1 where a mean gives 0.19 down to 4e-7; **1,944 of 1,944 tiles have the whole mark for a block wholly built or dug at 36 places on three lattices at levels 8 to 16**; a lone tower of 3 x 3, a lone pit of one column and a pit beside a tower each give 1 to 4 samples and never more than a cell's four corners; the exactness test (36 tiles, 376 samples marked, 132 of them in an apron, 12,620 not: **0 wrong against a reference written apart**); neighbouring tiles agree on 2,109 shared samples (and on 61,446 of heights and marks at the colony); **in pictures** (offscreen, flat colours) **13 to 102 pixels of the colony's colour at levels 1 to 14 against 0 without the marker**; `--scene-check` (64 cells): the largest mark over a ring of tiles at levels 4, 8 and 12 is 1.00 against 0.0000, 0.0003 and 0.0677. The marker costs 0 to 40 microseconds more a tile at levels 6 to 16 (about +5%), measured with mutation runs on the machine. **Tested** by 7 cases of `EditSummaryTests` and one `RenderGpuTests` case, `FmaTests` and 6 more checks of `--scene-check` (374 in all); **mutation pass: 61 mutants of `markPresence`, 55 caught, 3 not compiling and 3 judged**. **Verified 2026-11-27:** the whole suite without the GPU label is 2,153 entries in Release and 2,155 in Debug under `-Werror`, **all green except ten `RenderTests` texture cases that decode BMPs and fail only against the `stb` submodule as it is checked out in the working tree (6b5799b, newer than the recorded 9600522, and its `stb_image.h` has the commit "Fix broken BMP height check"): they pass in the older `build/` tree and are not this work's**, `RenderGpuTests` Release 157 cases and 101,854 assertions with the validation layer silent (Debug GPU not run). **Not shown:** a window (a patch of 1.5 to 3 pixels' radius may be too small or too loud and the owner's eyes decide; a marked sample with unmarked neighbours is a diamond, not a disc), the half patch at a cube's edge (a block on another face puts nothing), anything on Linux beyond the syntax check. Not there yet: the marker across a cube's edge, a sprite for the UI, a colour for each kind of edit, a summary that carries what was built and not only that something was.
- **Atmosphere** (`Core/Include/Atmosphere/`, `Core/Src/Atmosphere/`, namespace `atmosphere`; `Render/Include/Atmosphere/`, `Render/Src/Atmosphere/`, `Render/Resources/shaders/atmosphere.slang`; `Game/Src/SceneAtmosphere.{hpp,cpp}`; ADR 020, coded 2026-11-27 and 2026-11-28, **[P]**, committed 2026-11-28): the sky and the aerial perspective of a body, from space to ground. **The model (`Core`, pure, `double`, no graphics):** `AtmosphereDesc` (a described struct `atmosphere.Atmosphere`, version 1: the height of the air, Rayleigh, Mie, ozone and the ground's albedo in the units a table of an atmosphere is written in (per megametre), the Henyey-Greenstein `g`, the sun's angular radius; `earthAtmosphere()` is the default) and `checkAtmosphere`, which refuses what cannot be an atmosphere in one sentence that names the field and its range; the profiles, the two phase functions (normalised), the geometry of a ray in a shell, the mappings of the two tables (Bruneton's parametrisation for the 256 x 64 transmittance table, linear for the 32 x 32 multiple-scattering one) and their inverses, and the **reference integrators with no table** (`transmittanceAlong`, `sunLightAt` with the planet's shadow, `multipleScatteringAt`, `skyReference`: 256 midpoint steps) that every GPU picture is compared with. **The passes (`Render`):** `AtmospherePass::addAtmosphere(graph, hdr, depth, extent, constants, stats)` adds `atmosphere.transmittance` and `atmosphere.multiscatter` (raster passes into two `R16G16B16A16Sfloat` images that **the pass owns and keeps between frames**, each with a bindless slot, imported into the graph, written in the first frame and again only when the description's numbers change, compared bit for bit with the camera's height left out) and `atmosphere.composite`, a full-screen pass that reads `scene.hdr` and `scene.depth` (a `Load`: **sky iff depth is 0**, reverse-Z) and writes **a new transient HDR image**, so the pipeline library and the barrier derivation did not change; it marches **one step for each 2,500 m of path, 4 to 16**, integrates each step analytically, adds the multiple-scattering table's `Psi * sigma_s`, shadows by the planet, and outputs `scene * T + E * L` with the sun's disk (clamped at 60,000, hidden behind the planet), **`E` = pi times the scene's sun colour**; the constants are 192 bytes read by address (`makeAtmosphereConstants`: coefficients per metre, the horizon's cosine made in `double`), the push constants 32; the three pipelines build on jobs and `addAtmosphere` returns the scene's own HDR until they are ready; `ScenePass::addScene` gained an optional output for the depth image. **Floats:** the camera's height and the vertical are made in `double` on the CPU (`makeAtmosphereFrame`, through `FrameTree::relativePose`), the shader uses the forms with no cancellation, and **the caller gives no atmosphere beyond 1e9 m** (`atmosphereMaxDistance`). **In `Game --scene`:** the planet entry has `atmosphere` (**present by default**, `null` for an airless body, each field refused by its whole path with the model's own sentence), `SceneView` adds the pass between the scene and the present passes, the lit geometry's sun colour is `groundSunColor` (the scene's colour times the sun's light at the sea level under the camera, so a sunset reddens the ground: one colour for the scene, **per fragment is the follow-up**) and the Scene window has an `atmosphere off` checkbox and a line with the camera's height over the planet and the sun's elevation. **Measured** (Release, RTX 3060 Ti, idle GPU): the GPU against the reference at **seven views, 1.4 to 2.6% of the peak at the worst pixel** (one limb pixel at 1e9 m 4.05%); **the composite costs +1.34 ms at 2560 x 1440 and +0.34 ms at 1280 x 720** with the tables kept (it was +3.2 ms with the tables made every frame and 32 steps: the tables are 0.5 ms, 16 steps are as good as 32 for every sky ray and 12 are not: 4.1% and 7.8% at 12 and 8); the first picture was **6.4% off by day** because the multiple-scattering table's bottom row sat on the ground (a metre up: 1.6%). **Tested** by `Tests/Atmosphere/AtmosphereTests.cpp` (18 cases: closed forms where one exists, the integrator's convergence, the table's 40 steps against a fine integration, pinned values to 1e-9), `Tests/Render/AtmosphereConstantsTests.cpp` (8 cases, no GPU), **7 `RenderGpuTests` cases** (the views, a body with no air adding no pass, the tables made once and again only on a change with byte-identical pictures, the shader's numbers parsed against the model's) and 45 more checks of `--scene-check`; mutation testing: `Atmosphere.cpp` and `Atmosphere.hpp` 218 mutants, 151 caught the first time, 12 not compiling and 55 survivors, of which 39 are caught by four new cases and 16 judged equivalent or out of reach; the render side's 17 hand-written mutants, 16 caught and 1 equivalent; the table cache's 5 deliberate breakages, all caught. **Verified 2026-11-28:** the whole suite without the GPU label is 2,179 entries in Release and 2,181 in Debug under `-Werror`, **all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as checked out (see ADR 019's verification)**, `RenderGpuTests` Release 164 cases and 102,019 assertions with the validation layer silent (Debug GPU not run), the 11 new or changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how the sunset and the limb look, whether 16 steps band, the checkbox), the sun's light on a surface per fragment, anything on Linux beyond the syntax check. Not there yet: the sky-view table and the aerial-perspective volume, clouds, a body seen from inside another's air, the sun's flare (the stars are ADR 021's, above).
- **Stars** (`Core/Include/Stars/`, `Core/Src/Stars/`, namespace `stars`; `Render/Include/Stars/`, `Render/Src/Stars/`, `Render/Resources/shaders/stars.slang`; `Game/Src/SceneStars.{hpp,cpp}`; ADR 021, coded 2026-11-28, **[P]**, committed 2026-11-28): the night sky. **The model (`Core`, no graphics):** `Star{direction, magnitude, colourIndex}` (a unit direction in the root frame's axes, which are J2000's equatorial axes with +z toward the celestial north pole, a visual magnitude and a B-V), `Catalogue` sorted **brightest first** (`sortCatalogue`, `brighterFirst`: by magnitude and then by the direction's bits, so the same input is the same order everywhere; `countBrighterThan(limit)` is a prefix), `Photometry.hpp` (`irradianceRatio(m)` = 10^(-0.4 (m + 26.74)) of the sun's illuminance and its inverse, `colourOfIndex(bv)`: Ballesteros's temperature, Kim et al.'s chromaticity, linear sRGB at a luminance of 1), `Procedural.hpp` (**`ProceduralSky`**, a described struct with a seed, a count, a magnitude range, a slope and a galactic band, and `generateSky`: a deterministic function of its numbers, the same on every machine at any thread count, pinned by a hash and held by `FmaTests`) and `CatalogueFile.hpp` (**`stars.Catalogue`**, the cooked binary form of 16 bytes a star, three floats and two 16-bit integers; `encodeCatalogue` and `decodeCatalogue` with every refusal before anything is allocated: a direction that is not a unit vector within 1e-4, a count over 4 million, a file out of order; **`StarCsvImporter`**, suffix `.stars.csv`, the HYG database's shape: `ra` in hours, `dec` in degrees, `mag`, `ci` or `bv`, columns in any order, a row with no usable value skipped and counted in one warning, the Sun's row (distance 0) left out). **No real catalogue is committed [?]**: the owner picks one for its licence (HYG is CC BY-SA 4.0, the Yale Bright Star Catalogue is public domain) and the scene's `stars` entry names it. **The pass (`Render`):** `StarPass::addStars` adds `stars.draw` between the scene pass and the atmosphere composite: one instanced draw of two triangles a star (`SV_VertexID` and `SV_InstanceID`), the stars pulled by address from a host-visible buffer the pass owns and writes once, a Gaussian point-spread function of 0.75 pixel normalised so that a star's flux is its illuminance at any resolution, an **additive** pipeline (`GraphicsPipelineDesc::additive`, in the pipeline key only when on, so every older pin is unchanged) with the scene's depth tested `GreaterOrEqual` and not written, so a star shows where the sky is and **the atmosphere composite's extinction is its own, with no code for it here**; `StarTypes.hpp` has `GpuStar` (32 bytes), `StarConstants` (112 bytes, by address) and `makeStarConstants` (the camera's axes in the root's axes, the pixel's solid angle, the planet's horizon as a cosine made in `double`). **In `Game --scene`:** the scene file's **`stars`** entry (present in `planet.scene.json`, absent in the demo; a catalogue path or the procedural numbers, `limitingMagnitude` 6.5, `psfSigma` 0.75, `maxExposure` 8,000; each field refused by its whole path), a place **"Night, 30 km up"** on the far side of the planet, a `stars off` checkbox and a Sky line in the Scene window (the light, the exposure, the stars drawn). **Measured and tested:** a star's flux in the picture is its illuminance to **0.4%** at five places in a pixel (0.996 to 1.0043 of the expected in each channel, the centroid within 0.003 pixel); five magnitudes apart are 0.1005 and 0.0098 of the first's light; the depth test, the planet's horizon (from the ground and from 400 km) and a wide picture are held; **through the air a star's flux is the reference's times the composite's transmittance to 0.2 to 2.6%** (blue at 5 degrees over the horizon is 6% of the star's own); `RenderGpuTests` 172 cases and 102,264 assertions with the validation layer silent (8 of them the stars'); `CoreTests` 67 cases of the stars' and the exposure's, `FmaTests` the procedural sky with `-mfma -O2`, `--scene-check` 463 checks; mutation testing of the Core code: 482 mutants in the first pass: 384 caught, 3 that did not compile and 95 survivors, of which 65 are settled by new cases and removals of dead code and 30 stay, judged (below); the exposure's 86 mutants in the first pass: 68 caught and 18 survivors; the 18 gave 4 new cases (the light model's absolute luminance in its units with and without air and at the height's clamp, a ground that reflects nothing for the model and for the meter, the exact edge of the height a camera may move and the meter's counters) and 6 stay, judged (below); **the render side's hand-written breakages: 28 of the constants (27 caught, 1 gap closed) and 24 of the shader (19 caught, 3 gaps closed by a wide-picture case with stars behind the camera and a check of the peak, 2 equivalent)**. **Not measured:** the GPU time of the pass (it needs `render.gpu_timing` in a window); **not shown:** a window (how many stars, how bright, whether a night at an exposure of 8,000 is too dark or too light, the stars' colours, the twilight as the exposure follows the sun, the `stars off` checkbox), anything on Linux beyond the syntax check. **Points given for a frame** (ADR 024; their sun divided by the camera's sunlight since ADR 025, as the catalogue stars' is): `StarPass::addPoints` draws up to `maxPoints` (1,024) points with the same pipeline and shader, from a buffer of the frame slot that holds the frame's constants and the points (copied when the pass is added; **once for each frame**, refused by a check otherwise), and a fragment of a star or a point adds at most `maxStarRadiance` (60,000: a half float). **Not there yet:** a real catalogue (the owner's call), the Milky Way's glow, twinkle and diffraction spikes, proper motion, refraction at the limb
- **Exposure** (`Core/Include/Exposure/`, `Core/Src/Exposure/`, namespace `exposure`; ADR 021): the engine's first automatic exposure, a **model of the light the camera stands in** and not a measurement of the picture. `lightRatio(LightQuery{air, planetRadius, cameraHeight, up, sun, steps})` is `sceneLuminance / referenceLuminance`: the larger of the zenith sky's luminance (`atmosphere::skyReference` looking up from the camera's height) and the lit ground's (`albedo * E * cos / pi`, `E` through the air and the planet's shadow), over the same with the sun overhead at the ground, so **noon is 1**; `exposureFor(ratio, cap)` is `clamp(1 / ratio, 1, cap)` (8,000 by default); `adaptExposure` follows it in the logarithm, **1.5 s when the view gets brighter (the exposure falls) and 6 s when it gets darker**. `SceneView` applies the exposure as **pre-exposure of the light** (the sun's colour, the ambient term by the ratio and the exposure, and so the air's `E` and the stars' light), because a half float's smallest normal number is 6.1e-5 and a star is 1e-8 of the sun: the player's exposure slider stays over it. **A query costs 4 to 121 ms** (the multiple scattering is an integral of its own at every step of the sky's march and a query makes two: found by a probe, after the first code asked in every frame), so **`LightMeter`** is a frame's one way in: `update(query)` once a frame from the owner thread starts a `Background` job when none is in flight and the query has moved (the air, radius, albedo or steps changed, the height by 20 m plus 2%, the sun's cosine to the vertical by 0.002), and answers with the latest finished ratio (1 until the first); the noon's luminance is measured once for as long as the air, radius, albedo and steps stand; the frame's measurement is 12 steps (2.3% from 256 steps by day, 0.7% in a twilight, about 10 ms) and a reference is 64. `AtmosphereDesc` gained `operator==` for it. Tested by 17 cases in `Tests/Exposure/` (the meter's 8 on a pool with no workers and on pools with one and two) and mutation testing (86 mutants in the first pass: 68 caught and 18 survivors; the 18 gave 4 new cases (the light model's absolute luminance in its units with and without air and at the height's clamp, a ground that reflects nothing for the model and for the meter, the exact edge of the height a camera may move and the meter's counters) and 6 stay, judged (below)).
- **Resources** (`Core/Include/Resources/`, header-only, namespace `resources`): `ResourceCache<T>`, the CPU side of
  loaded assets. One cache per resource type, owned by whichever system needs it (no global manager), built from a
  loader function `AssetId -> std::expected<T, std::string>`, so it needs no files and no GPU. `acquire(id)` returns an
  owning `Ref<T>` (first call loads, later ones share); `Handle<T>` (index + generation) is the non-owning form, safe in
  components. The last release does not free: it bumps the generation, so every handle dies at once, and the data stays
  cached for a cheap re-acquire until `collect()` (which cascades) frees it; whether that beats freeing at once is a
  guess, to be measured with a real loader. A failed load is cached too (`state()` is `Failed`, `error()` says why).
  `reload(id)` replaces the data in place (handles and Refs stay valid, `version()` goes up) and keeps the old data if
  the new load fails; call it at a sync point. A loader may acquire other resources; a dependency cycle fails every load
  on it. Data is shared and read-only, at a stable address until reloaded or freed. Single-threaded; loading on the job
  system is not written yet. Every `Ref` must be gone before its cache (members declared in that order). The asset database feeds it through
  `assets::AssetResources<T>` (see Assets).
- **Jobs** (`Core/Include/Jobs/`, `Core/Src/Jobs/`, namespace `jobs`): `JobSystem`, a fixed set of worker threads over
  shared queues with three priorities (a more urgent queued job always starts first, in submission order within a
  level). Three ways to use it: `submit(job)`, fire and forget (the result comes back through something thread safe,
  with a version stamp so a stale one is ignored); `submit(group, job)` and `wait(group)` with a caller-owned `JobGroup`
  (no allocation); and `parallelFor(count, grain, body)`. The pieces of a `parallelFor` depend only on `count` and
  `grain`, never on the number of workers, so a result built per piece and combined in piece order is bit-identical at
  1, 4 or 16 threads: the golden hashes rest on this. A thread that waits runs queued jobs at least as urgent as the
  least urgent job of its group, so a job can wait for jobs (a nested `parallelFor`) on a pool with one worker or none;
  zero workers is valid and is the reference single-thread run (`runQueued()` runs the jobs nobody waits for). Jobs are
  `noexcept` (a throw ends the program); a job's captures are destroyed before it counts as finished; destroying the
  pool drops the queued jobs (their groups count them as finished) and waits for the running ones. `sampleStats()`
  gives per-worker and per-label numbers for the overlay; every job that runs is also a zone of the profiler, under its
  label. **Measured by spike S3** (Release, 8 cores and 16 threads, 8,712
  chunks generated and meshed): 9.2 times faster with 17 threads, the workers 99% busy, and one `submit` per chunk (46
  microseconds on average) within 4% of `parallelFor` at 8 workers; the one mutex over the queues showed no contention at that size of
  job, so work stealing is not planned. The rule is the grain: a job of about 50 microseconds or more per `submit`, finer
  work as `parallelFor` pieces (a piece costs 13 to 29 ns; a `submit` of an empty job costs 2 to 6 microseconds at 8 or
  more workers); with the profiler on, a job of that size takes the same time (-0.4% to +0.1% from 0 to 16 workers).
  **Task graph, budget and cancellation** (ADR 007, `Docs/adr/007-task-graph-and-budgets.md`, written 2026-10-21, **[P]** with
  the owner's word). **`TaskGraph`** (`TaskGraph.hpp`): jobs with dependencies whose result does not depend on the schedule.
  `add(label, job, priority, {Access::read(key), Access::write(key)})` adds a node after the ones already there, and **the
  order of addition is the reference**: a run gives the result of running the nodes one after another in that order, at any
  number of workers, provided each node touches only what it declared. The edges are inferred from the declarations (a
  `ResourceKey` is a 64-bit number the caller makes; `resourceKey("chunk.blocks")` is xxHash64 of the name, and a clash only
  adds an edge, never removes one): a writer comes after every earlier reader and writer of the key, a reader after the last
  earlier writer, readers of one key run together; `after(later, earlier)` adds an edge that is not about data, and an edge
  always goes forward (`ENGINE_CHECK`), so there is no cycle. `compile()` (done by the first `run`) makes the plan once, the
  predecessors and successors of each node in compressed arrays, and keeps it until a node or an edge is added;
  `run(JobSystem&)` returns a `RunResult{executed, skipped, cancelled}` when every node has finished, the caller helping like
  `wait`, so a pool with no workers is the sequential reference run. The worker that finishes a node's last predecessor
  submits it; one run at a time (`ENGINE_CHECK`). A node is a `noexcept` job with a label and a priority, so a zone of the
  profiler, and the size rule holds for it (about 50 microseconds and up). The graph cannot check that a node touches only
  what it declared: a lie is a race that the golden comparison and ThreadSanitizer have to see (a test has a lying node as
  its control). **`JobGroup::cancel()`** skips the queued jobs of a group: the captures are destroyed, the job counts as
  finished, and it gets no zone and no per-label count (`Stats::skipped` counts them); a job that runs is never interrupted
  (a long one may poll `cancelled()`), and the flag is cleared when `wait` returns. **`TaskGraph::cancel()`** also stops the
  walk: what is queued is dropped when a thread comes to it and nothing more is submitted. **`jobs::Budget`** (`Budget.hpp`,
  header-only, 8 bytes): a deadline on `profiler::now()`, `Budget::microseconds(n)` from now or `unlimited()`, with
  `exhausted()`, `remainingNanoseconds()` and `allowsItem(itemsDone)`, which is always true for the first item, so a budget
  that is spent still makes progress; **never an input to deterministic code** (it decides when a result is applied, not
  what it is). Its first consumer is `AssetDatabase::update(Budget)` (see Assets).
  Not there yet: the frame's own graph (phase 2), a graph that grows while it runs (not planned), a reserve of workers for
  urgent jobs, scheduling ECS systems from the components they read and write.
- **VFS** (`Core/Include/VFS/`, `Core/Src/VFS/`, namespace `vfs`): `Vfs`, the game's files as one tree built from
  layers. A layer is a `Source` under a name: `directorySource(path)` (a folder on disk) or `MemorySource` (for tests
  and generated data). The base game is the first layer and a mod's folder is mounted on top; where both have a path the
  top one wins. **[D]** (2026-10-16) Mods are folders in year 1 (no archive source), and a mod can add files and replace
  the base game's but never delete one. Paths are virtual (`Path.hpp`): names joined by `/`, case-sensitive, nothing
  rewritten, valid only if every system the engine runs on can store them (no `..`, `\`, `:`, trailing dot or space,
  none of Windows' reserved device names, UTF-8 only). What exists is decided by an index made at `mount` and `rescan`,
  and every lookup is an exact match against it, never a question to the operating system, so `Grass.png` is not
  `grass.png` on Windows either (`caseCollisions()` finds a mod that got it wrong); listings and walks are sorted by
  byte, because the order a directory comes in differs between systems. `read`, `stat`, `exists`, `isDirectory`,
  `list`, `walk` and `layersOf(path)` (every layer that has a file, top first: what data patching reads).
  `mount`, `unmount` and `rescan` return a `Report` whose `changes` are seen through all the layers together (an edit
  to a file that a higher layer hides is no change), so loading a mod live and reloading an edited file are one path
  for the caller. Watching is `rescan()`: a scan compared by size and modification stamp (a rewrite of the same size
  inside the clock's tick goes unseen); native notifications could replace it behind the same call. A folder layer is
  confined: a symbolic link or a junction in it is skipped, reported (`Skipped`, reason `Link`) and not followed
  (the folder itself may be a link, and a link back to the folder or above it is skipped, not looped on).
  Only junctions are tested (Windows needs administrator rights to make a symbolic link, and Linux was never built);
  the check is made when the folder is scanned, not when a file is read; and only those two kinds of reparse point
  count as links. A layer that cannot be rescanned keeps its last index.
  A layer is also limited (`Limits`, in `Types.hpp`): `mount(name, source, limits)` takes `Limits::untrusted()` unless
  it is given `Limits::trusted()`, which the base game and the editor's files are to use. A file over `maxFileSize` or
  a path deeper than `maxDepth` is left out and reported (`TooLarge`, `TooDeep`); a layer with more than `maxEntries`
  entries (directories and skipped things count) is refused whole, in a rescan reported in `errors` while it keeps its
  last index; a source stops scanning as soon as it is over, and a file that grew after the scan is refused by `read`
  (`LimitExceeded`) before any memory is set aside for it. The numbers (64 MiB, 100,000, 32) are proposals, not
  measurements. A name over 255 bytes breaks the path rules. The whole security picture is
  `Docs/adr/001-modding-security.md` (proposed).
  Reads can be called from any thread, also while another thread mounts, unmounts or rescans (a shared lock, a
  **`platform::SharedMutex`**, not `std::shared_mutex`: on Windows with this toolchain that one is winpthreads' read-write
  lock, which makes readers queue, so `Vfs::stat` fell from 418,000 a second with one thread to 79,000 with 8; with the
  `SRWLOCK` behind `SharedMutex` it is 3.3 million with one and 13.5 million with 8; the scanning itself runs without the
  lock); those three wait for each other. **`read(path, memory)`** reads into a `std::pmr` resource (a
  memory category, so that its limit refuses the read before the bytes exist: `LimitExceeded`; `Source::read` has the
  same overload, with a default that copies); the asset database charges a layer's imports this way. Not there yet: a say in
  which paths a mod may replace (the mod manager's policy, with the modding security decision record), confinement at read
  time, archive sources, writing (saves and the cooked cache own their writes), asynchronous I/O, native file watchers.
- **Math** (`Core/Include/Math/`, `Core/Src/Math/Hash.cpp`, namespace `math`): the numbers of deterministic code, the same
  bits on every machine (`Docs/adr/002-determinism.md` has the rules and the measurements). Header-only except xxHash64.
  `Integer.hpp`: `floorDiv`, `floorMod` (a negative voxel is in the chunk before zero; `/` and `%` get it wrong) and
  `floorToInt64` (a checked floor: it saturates, and a NaN is 0). `Scalar.hpp`: `min`, `max`, `clamp`, `mix`,
  `smoothstep`, `smootherStep`, glm's formulas (tested bit for bit against glm). `Hash.hpp`: `scramble`, the
  `hash(x, y[, z], seed)` of the first noise code on 64-bit coordinates (the same lattice for any `int32_t` coordinate,
  mixed beyond it so it does not repeat every 2^32 cells), `mix64`, `combine`, `canonicalBits` (`-0.0` and every NaN made
  one value) and `Hasher64`, xxHash64 for golden hashes (integers are fed as little-endian bytes, floats only through
  `addFloat`). `Random.hpp`: counter-based SplitMix64, so `draw(seed, stream, counter)` is a pure function that needs no
  shared state, and `Stream` is a counter on top of it (`next`, `nextFloat`, `nextDouble`, an unbiased `below(bound)`,
  `seek`); write `below(6u)`, since a plain `int` is ambiguous; and the **normal distribution**: `normalDouble(seed,
  stream, index)` and `normalFloat` (pure functions of the place, each made of the draws `2 * index` and `2 * index + 1`),
  `Stream::nextNormalDouble()` and `nextNormalFloat()` (two draws a value, so on a stream that only draws normals the n-th
  call is `normalDouble(seed, stream, n)`) and `toNormalDouble(radiusBits, angleBits)`: Box and Muller's method, the cosine
  half only, `sqrt(-2 ln(1 - u)) * cos(2 pi v)`, with the angle counted in quarter turns so that it needs no reduction;
  never 0/0 (`1 - u` is at least 2^-53) and at most 8.572 in size. `Exact.hpp`: `exp`, `exp2`, `log2`, `log`, `pow` for
  `float`, worked in `double` from exact operations and rounded once, so correctly rounded except an input within 1e-13 of
  a tie (under 0.5001 ULP); `pow` takes finite arguments only. `Trig.hpp`: `sin` and `cos` of **every finite float** and
  `atan2` (the C rules for zeros, infinities and NaN), made the same way: the series work in `double` (sine to x^17,
  cosine to x^16, the arctangent after two halvings with `sqrt`) and round once. An argument above pi/4 is reduced by
  integers, Payne and Hanek's method: the float's 24-bit mantissa times the digits of 2/pi that matter for its exponent
  (a table of 288 bits, a window of 160 in five 32-bit limbs), so 1e30 and the largest float are as exact as 2.0 and a
  float that lies 2^-29.9 of a quarter turn from a multiple of pi/2 still gets its digits (all 1,077,342,245 floats above
  pi/4 were reduced once by a program of its own: the fraction always has a bit set in the first word, which the code
  rests on, and the test pins the nearest floats); `sin(-0.0f)` is `-0.0f`. Cost, Release: `sin` 2.4 ns under pi/4 and
  18 to 19 above it (the C library's: 8.5), `atan2` 14 to 15, `log` 10, a normal number 23 ns. **Tested** by 27 tests
  (`Tests/Math/TrigTests.cpp` and additions to `ExactTests.cpp` and `RandomTests.cpp`; the golden hash includes
  `double` results, because float results hide a fused multiply-add) and 121 deliberate breakages, 115 caught and 6
  equivalent, each shown (ADR 002, verification 8). `Noise.hpp`: `gradient` (2D and 3D), `fractal` and `ridged` (and, since ADR 015, their 3D forms),
  ported from `vibe-coded` with a `double` position, an `int64_t` lattice cell and a `float` fraction, the very bits of the
  old code wherever a `float` could hold the position. `Core` carries `-ffp-contract=off` as a PUBLIC compile option,
  because these headers are compiled by whoever includes them. **`double` functions (ADR 008, 2026-10-21):** `DoubleDouble.hpp`
  (Knuth's `twoSum`, Dekker's `twoProduct` by Veltkamp splitting since there is no fused multiply-add, and a double-double sum,
  product and quotient: about 106 bits from exact operations) and `TrigDouble.hpp`: `math::sin`, `cos`, `sincos` and `atan2`
  of a `double`, **deterministic and within 1 ULP, not correctly rounded** (decided: a `double` has no wider type to work in; the
  worst measured error is 0.76 ULP for `sin` and `cos` and 0.54 for `atan2`, against a double-double reference in the tests).
  The reduction is Payne and Hanek's with 1,280 bits of 2/pi, so 1e300 and the largest double are as exact as 2.0; the kernels
  are `Trig.hpp`'s series (`detail::sinSeries` and `cosSeries`, split out of the `float` code without changing its goldens)
  summed in double-double at the end; the C rules for zeros, infinities and NaN hold (`sin(-0.0)` is `-0.0`). Cost, Release:
  2.0 ns under pi/4 (the C library's 1.8), about 30 ns for a reduced argument (4 to 9), `atan2` 48 to 76 ns (8); a Cody and
  Waite fast path is a measured follow-up only if a profile asks. Not there yet: `tan`, `asin`, `acos`, `double` `exp`, `log`
  and `pow`, the second normal number of each pair of draws (the sine half). **No fixed-point type, by measurement** (ADR 008,
  section "Result"): `position += velocity * dt` over 10^9 steps drifts 0.79 m in a `double`, and the cure is a closed form or a
  step count.
- **Universe** (`Core/Include/Universe/`, `Core/Src/Universe/Frames.cpp`, namespace `universe`; ADR 008, the plan's A1 and A12):
  the numbers of a world that has places and a clock, value types and functions only (no ECS component, no world storage, no
  window). **`Clock.hpp`**: `Time` (a moment) and `Duration` (a length) are an `int64` count of ticks of 2^-20 s (0.95 microsecond,
  278,000 years either side of the start) **[D]**; arithmetic saturates at the ends of the range (the same value everywhere,
  never undefined); `durationFromSeconds` rounds to the nearest tick (a half goes up; NaN is 0) and `toSeconds` rounds once;
  `ofSteps(n, hz)` is floor(n * 2^20 / hz) in 128 bits, so a 60 Hz simulation counts its steps and asks for the time of the
  n-th with no drift (a power of two such as 64 Hz is exact in ticks; 60 is not); `phaseOf(time, period)` is `floorMod(ticks,
  period) / period` taken in integers and held under 1.0 (above 2^53 ticks the quotient could round to 1); `Warp(numerator,
  denominator)` runs time at a rational factor and **carries the remainder** (a million steps at 1/3 end on the tick the whole run
  would have; `set` drops the carry; a result out of range saturates with no carry). **`Pose.hpp`**: `Pose{dvec3 position, dquat
  orientation}`, a child's pose in its parent, with `multiply`, `rotate` (`v + t*w + q x t`, no matrix), `axisAngle`,
  `normalized`, `apply`, `applyInverse`, `compose(outer, inner)` and `inverse`, all from exact operations (the cross product is
  `crossProduct`, to keep glm's name free). **`Kepler.hpp`**: `OrbitElements` (semi-major axis, eccentricity up to 0.99, angles,
  `Duration period`, mean anomaly at the epoch, and since ADR 023 **`OrbitRates rates`**: the change a Julian century of 36,525 days makes to the axis (m), the eccentricity, the inclination, the node and the argument of periapsis (radians), linear from the clock's zero and **zero by default, which gives the elements untouched**; `elementsAt(elements, time)` applies them and clamps the eccentricity to 0 to 0.99 and the axis above a thousandth of its value), `orbitBasis`, `solveKepler` (**a fixed 8 Newton steps** from Danby's start
  `M + 0.85 e sign(sin M)`, never a convergence test: at most 4e-16 rad of error up to e = 0.95 and 7e-16 at 0.99, while 7 steps
  leave 3e-8 at 0.99 and 8 steps leave 2e-3 at 0.999, which is why the eccentricity is limited) and `orbitPosition`.
  **`Frames.hpp`** (`FrameTree`): frames are added parent first (`add` returns `noFrame` and an `ENGINE_CHECK` failure for a bad
  parent, a depth of `maxDepth` (32), an orbit with an eccentricity over 0.99 or a non-positive period, or a spin whose axis is
  not a unit vector); a frame's `Motion` is `Fixed`, `Orbit`, `Spin` (an axis, a period and a phase) or `Free` (the simulation sets
  it with `setFree`); `evaluateLocal(time, locals)` fills a table (131.5 ns a frame, nearly all of it the Kepler solves),
  `evaluateWorld(locals, world)` composes it parents first (4.7 ns a frame), `worldPose(frame, time)` follows one chain,
  and **`transform(locals, point, from, to)` and `relativePose` go up to the common ancestor and down, never through the root**
  (decided by measurement: the root route costs the spacing of a `double` at 1.5e11 m, 3e-5 m, in every point of a planet; by the
  common ancestor it is 7e-13 m at 1 AU); **`relative(locals, frame, local, cameraFrame, cameraLocal)` is the only place a
  `float` is made**: transform into the camera's frame and subtract in `double`, then cast. Every renderer path takes a camera and
  an offset, never a world position. **Measured** (Release, `Spikes/S1/`): 1,000 distances from 1 AU to 1 m at 3840 x 2160 and 60
  degrees, the offsets are off by at most 1.06e-4 pixel (a `float` position in the root frame is off by 2.2e3 pixels at 1 to
  10 m); an hour of 60 Hz steps from 10^11 s puts a `double` of seconds 0.88 s (the Earth 26 km) out and the integer clock
  nothing. **Tested** by `Tests/Universe/` (clock, Kepler, poses, frames; the frame tree's golden hash is the same at 0, 1, 4 and
  16 workers) and `Tests/Math/DoubleDoubleTests.cpp` and `TrigDoubleTests.cpp`, all in Debug and Release under `-Werror`, and
  `FmaTests` also compiles the Universe tests and `Frames.cpp` with `-mfma -O2`. **Mutation testing:** 269 deliberate breakages, 265 caught. The first pass caught 246 and found **10 gaps in the tests**, now closed (a quaternion with all four parts, a first frame that has a parent, a spin axis of length 0.99 and 1.01, an orbit with a tilted fixed orientation, a double-double sum whose high parts cancel, `atan2` near 2^-1000, the division's third term, arguments within 2^-20 of a multiple of pi/2, and the last two terms of the arctangent series); 6 breakages did not compile under `-Werror` and were rewritten. **The 4 left cannot be told apart here** (ADR 008 gives the reasons): 2^27 for Veltkamp's 2^27 + 1 (exact on 2 x 10^8 random pairs either way), the last bit of word 36 of the 2/pi table (never read), the `+ 1` of a negation at the fraction's 190th bit, and the scan bound that needs 96 leading zero bits. 1147 CTest entries, Debug and Release. Not shown: anything on Linux beyond the syntax check of the eight new `.cpp` files and the spike. Not there yet: an ECS
  component for a position (`{frame, local}`, phase 5), the world's storage, a mod's
  bodies as data (the entries below are the start of it), `Free` frames being stepped by a simulation, N-body or non-Keplerian orbits, a hyperbolic orbit (eccentricity
  over 0.99). **Frames as data** (`FrameData.hpp`, `Core/Src/Universe/FrameData.cpp`; ADR 012, 2026-11-15, **[P]**, committed as 33580ac): `FrameEntry` (a
  described struct: name, parent by name, position, a turn as an angle in degrees and an axis, and `Fixed`, `Orbit` or `Spin` with its elements in
  degrees and seconds) and `buildFrames(entries, tree)`, which **checks every field before `FrameTree::add` can reach an `ENGINE_CHECK`** (a name
  used twice, an unknown or later parent, a depth over 32, a number that is not finite, an axis with no direction when the angle is not zero, an
  eccentricity over 0.99, a period that is not positive) and names the frame and the field in each refusal, so no file stops the program. `Game`'s
  scene file is a list of them. 17 tests; 84 deliberate breakages: 82 caught, 2 defences that no file can reach (the text's separator for an
  empty field, and the check that the tree accepts what `buildFrames` let through) and 1 dead default removed. **Bodies as data** (`Bodies.hpp`, `BodyPhysics.hpp`,
  `Core/Src/Universe/Bodies.cpp`; ADR 022, coded 2026-11-28 and 2026-11-29, **[P]**, committed 2026-11-29, pure, with no graphics in it): **`SystemFile`** (a described struct `universe.System`,
  version 1: an `epoch` note, the reference `plane` (the pole's right ascension and declination in the ICRF) and `bodies`, the first of them the root) with **`BodyEntry`** (`name`,
  `parent`, `kind` Star, Planet or Moon, `radius` in metres, `gm` in m^3/s^2, `bondAlbedo`, a `colour`, a star's `luminosity` in watts, an optional `orbit` of Keplerian elements in SI and
  degrees (a `periodSeconds` of 0 is derived by Kepler's third law), an optional `rotation` as the IAU gives it (the pole's right ascension and declination, the prime meridian at J2000, a
  period that is negative for a retrograde body) and an optional `atmosphere` (ADR 020's description)). **`buildSystem(file)`** checks every field before anything can reach an
  `ENGINE_CHECK`, **names the body and the field in each refusal** (`$.bodies[3] ("earth").gm is -1, not a gravitational parameter above zero in m^3/s^2`) and gives a `BuiltSystem{frames,
  bodies, warnings}`: the **frame entries** (the root `<name>` and `<name>.plane` in the ICRF's axes, each body's orbit frame `<name>` and its `<name>.body` spin frame, the pole made by the
  IAU's turn `Rz(alpha0 + 90 deg) Rx(90 deg - delta0)`, a retrograde body about -z), which the scene builds its tree from, and a `BodyInfo` for each body (**derived and never stored in the
  file**: surface gravity, escape speed, an orbital period by Kepler's third law next to the given one, the star's flux and an equilibrium temperature from the flux and the Bond albedo, a Hill
  radius, the distance from the star), with a warning (not a refusal) for a period more than 1% from Kepler's and for a moon whose apoapsis is outside its planet's Hill sphere.
  `formatSystem` and `formatBody` are the text of the `system` console command. **The clock's zero is J2000.0**. `BodyPhysics.hpp` is the closed-form physics, with a cube root by a fixed
  number of Newton steps (deterministic code). `poleOrientation` and `axisAngleOf` are the IAU turn and its inverse. **`sol.system.json`** (the Sun, the eight planets and the Moon: JPL's approximate
  elements (Standish) at J2000 with no rates, DE431's gravitational parameters, the IAU's poles and prime meridians read from NAIF's `pck00011.tpc` on 2026-11-28 without the terms in T, the
  Moon's sidereal month given because Kepler's third law gives 0.14% less, the sources in the file's header) and **`aurelia.system.json`** (a K dwarf, a planet of 1.15 Earth radii with an
  orange sky and a moon: a choice and not a measurement). **In `Game --scene`:** the scene file's **`system`** (a path, an asset with an Inspector window of its own and live reload) and
  **`startSeconds`** (the clock's start, read once when the scene is first built), a proxy sphere (`models/sphere.gltf`, scale = diameter, tinted by the body's colour and the Sun's above 1)
  for every body but the one the planet entry draws tiles of, **a place for each body** after the file's (4 radii out on the star's side), **`planet.body`** (the planet entry takes the
  frame `<body>.body`, the radius and the air from the body; refused with the whole path for an unknown name, a star, a body with no `rotation` and a scene with no `system`; **a transitional
  state: `frame`, `radius` and `atmosphere` stay in the entry and `demo` and `planet.scene.json` use them**), `sun` defaulting to the system's star, a "Bodies" list in the Scene window and the
  console command **`system [list | body <name>]`**. **Measured, tested:** `BodiesTests` 33 cases and 713 assertions (the refusals with their sentences, each range at its edge, the frames against
  a reference written apart, the IAU turn both ways, the physics against closed forms, the table's and a body's text, a golden hash of Sol's frames at 0, 1, 4 and 16 workers
  `0x893bffcf4990da1e`), `FmaTests` with `-mfma -O2`, and `--scene-check` (62 checks, 525 in all: `Game/Src/SystemCheck.cpp`); **mutation pass of 259 mutants of the three files: 221 caught the
  first time, 10 not compiling and 28 survivors (4 dead code removed, 15 gaps closed, 9 judged)**. **Findings:** the Earth's equilibrium temperature is 254.0 K and Jupiter's gravity 25.93 m/s^2 at
  the volumetric radius (24.8 is at the one-bar equatorial radius); the Moon's month by Kepler's third law is 0.14% short; **Mars's IAU 2015 pole puts its axis 23.9 degrees from the orbit's
  normal, where NASA's 25.19 is made from the 2009 pole**; the Sun's declination at 183.67 days is 22.94 degrees and the Earth is 1.0167 AU away, none of it said in the file. **Verified
  2026-11-29:** the whole suite without the GPU label is 2,292 entries in Release and 2,294 in Debug under `-Werror`, all green except the ten `RenderTests` BMP cases that fail against the
  `stb` submodule as checked out (ADR 019's verification), the 7 new or changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how the proxies look, the places, the Bodies list,
  the system's Inspector window), `SceneView`'s and `PlanetView`'s glue beyond `--scene-check`, anything on Linux beyond the syntax check. Not there yet: moons of the giant planets, Pluto and the
  small bodies, the poles' precession, atmospheres but the Earth's and Aurelia's, a second body's tiles in one scene, removing `frame`, `radius` and `atmosphere` from the
  planet entry, a mod's system as a layer.
  **Secular rates and the ephemeris check** (ADR 023, coded 2026-11-29, **[P]**, committed 2026-12-03; `Kepler.hpp`, `Frames.{hpp,cpp}`, `FrameData.{hpp,cpp}`, `Bodies.{hpp,cpp}`, `sol.system.json`; pure, with no graphics in it): an orbit may have **rates** (`OrbitRates`, above), a frame whose orbit has them builds its basis from `elementsAt` at each evaluation (`Node::movingOrbit`; one without keeps the basis it made when it was added, so every older orbit gives the bits it gave), `universe.OrbitRatesData` and `BodyOrbit::rates` carry them in metres and degrees a century (each refused when not finite, with the body and the field), and a derived period on an orbit whose periapsis has a rate is a **warning** (the period of the mean anomaly is then the anomalistic one, which Kepler's third law does not give: give `periodSeconds`). `sol.system.json` has Standish's Table 1 rates (read 2026-11-29) and anomalistic periods and Meeus's mean Moon with its rates and its anomalistic month, no periodic terms; its header says all of it. `Tests/Support/HorizonsFixtures.hpp` is JPL Horizons' DE441 at five dates (the planets, the barycentre and the Moon, 2026-11-29): **a reference the file is held to, not a part of it**. **Measured:** the figures of the ADR 023 entry in the list above; at the instant the elements are for the inner planets are within 15 arcseconds and the Moon 0.73 degrees; **a frame table of 21 frames costs 3.9 to 4.2 microseconds without the rates and 4.4 to 4.5 with them (Release, idle machine, four alternating pairs: +9 to +14%, 41 to 60 ns for each orbit that has rates)**. **Tested** by `Tests/Universe/OrbitRatesTests.cpp` (13 cases), `EphemerisTests.cpp` (5), two cases of `BodiesTests` and the refusals of `FramesTests` and `FrameDataTests`, all in `FmaTests` too; the whole suite without the GPU label is 2,312 entries in Release and 2,314 in Debug under `-Werror`, **all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as checked out (ADR 019's verification)**, `--scene-check` 525 checks, the 9 new or changed `.cpp` syntax-checked for x86_64 Linux; mutation testing: 94 of 99 mutants of the new code caught, 1 not compiling and 4 judged (ADR 008's default period, which every orbit overwrites; the ADR has the list). **Not shown:** a window, anything beyond 1800 to 2050 (the rates are linear and extrapolated; Standish's Table 2 and the giants' extra terms are the follow-up), the Moon's periodic terms (eight of them would take 1.53 degrees to about 0.1), a Chebyshev ephemeris for ten arcseconds, anything on Linux beyond the syntax check.
  **Bodies as points of light** (ADR 024, coded 2026-12-03 and 2026-12-04, **[P]**, committed 2026-12-04; `Bodies.{hpp,cpp}`, `Core/{Include,Src}/Stars/BodyLight`, `StarPass::addPoints`, `Game/Src/SceneBodies.{hpp,cpp}`): **`universe.Photometry`** (an optional field of a body: up to 8 `PhaseSegment`s by increasing phase angle, each `V1(0)`, up to 12 coefficients and an optional flux polynomial in `a / 180`, optional `RingLight` terms; `perDegreeOfSubLatitude`; refused with the body, the segment and the field; a star takes none, rings and the slope need a `rotation`), `BodyInfo` carries it and the body's **pole** in the root's axes; **`stars::bodyIrradianceRatio`** and `bodyMagnitude` (the illuminance at the observer as a fraction of the Sun's at 1 AU: a star `(L/Lsun)(AU/d)^2`, a body with photometry `V1 + 5 log10(r d)` with its ring and latitude terms, beyond the last segment a Lambert sphere's shape from its end, a body without a Lambert sphere of two thirds of its Bond albedo; not deterministic code); `sol.system.json` has the formulas (the Moon's is Allen's form, typed from memory and held to Horizons). **In `Game --scene`:** `viewBodies` makes every body's view from the camera in `double` (offset in the root's axes, apparent pixels, magnitude, whether the planet under the camera hides it: a body whose centre is inside that sphere is the planet), `bodyPoints` the GPU points (white for a star, else the body's colour at a luminance of 1), a body under `bodyPointPixels` (2) has no proxy and, for the planet entry's body, no tiles, and the points are drawn after the stars and before the air; the Scene window's "Bodies" list shows each magnitude. **Measured:** against Horizons' DE441 apparent magnitudes at 26 dates from 1950 to 2050 with the engine's own geometry, Mercury 0.0019, Venus 0.0009, Jupiter 0.0040, Saturn 0.0072, Uranus 0.0028, the Earth from Venus and Mars 0.0018 at most, Mars 0.087 (the rotation and season terms), Neptune 0.111 before 2000 (0.0013 after) and the Moon 0.16 near new (ADR 023's missing periodic terms); from the colony of `sol.scene.json` every planet is a point (the widest 0.20 pixel at 1440p) and the Sun and Moon spheres (11 and 12); **the brightness jumps at the switch** because the proxies and every lit surface have the sun's light as at 1 AU whatever their distance from it (point over proxy: 2.6 Mercury, 2.5 Venus, 0.27 Mars, 0.044 Jupiter, 0.002 Neptune; with a fall-off of the sun's light they would be 0.3 to 1.9), **the follow-up, done by ADR 025 (below)**. **Cost:** `viewBodies` takes 1.5 microseconds a frame for Sol's 10 bodies and 1.7 with `bodyPoints` (Release, one thread; the GPU time of the points pass was not measured). **Tested** by `Tests/Stars/BodyLightTests.cpp` (15 cases: closed forms, the paper's 13 extremes, Horizons with measured bars, a control without the rings and the latitude), 5 new cases of `BodiesTests` (the photometry's refusals and edges, the pole against the body frame), 4 `RenderGpuTests` cases and 35 checks of `--scene-check` (560 in all). **Verified 2026-12-04:** the whole suite without the GPU label is 2,332 entries in Release and 2,334 in Debug under `-Werror`, **all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as checked out (ADR 019's verification)**, `RenderGpuTests` Release 176 cases and 102,391 assertions with the validation layer silent (Debug GPU not run), `--scene-check` 560 checks in both builds, the new and changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how the planets look as points, the switch in flight), anything on Linux beyond the syntax check. Not there yet: a point is at infinity for the depth test (anything drawn hides it, even behind it), the colour from `B-V`, rings as geometry, eclipses, light time, glare.
  **Bodies lit as they are** (ADR 025, coded 2026-12-04 and 2026-12-05, **[P]**, committed 2026-12-05; `Bodies`' light in `Core/{Include,Src}/Stars/BodyLight`, `Render`'s `scene::DrawLight` and `scene.slang`, `Game/Src/SceneBodies.{hpp,cpp}`): **`stars::sunlightAt(luminosity, distance)`**, **`geometricAlbedo(body)`** (its brightness at full phase with its equator edge on over a white disk's, from the photometry; two thirds of the Bond albedo without) and **`lambertReflectance`** (1.5 times it); **`scene::DrawLight{toStar, scale, sunColor, emission}`**, an argument of `SceneList::add` and `addMesh` (the default is the frame's own light, so every older picture is unchanged), `DrawData` 176 bytes and the scene shader's output held to `scene::maxSceneRadiance` (60,000: the HDR image is a half float). **In `Game --scene`:** `BodyView::{toStar, sunlight}`, `sunlightAtCamera` (1 with no system; inside the star counts as on it), `objectLight` and `planetLight` (a proxy: from its own direction, by the sun before the camera's air, times its sunlight over the camera's; the star's sphere: an emission `S (L / L_sun)(AU / R)^2 / f`, clamped; the planet entry's tiles and chunks: the frame's sun from the body's direction times the same factor), the stars' and points' sun divided by the camera's sunlight, and a proxy's tint the hue of the body's colour times its reflectance. **Measured:** the albedos 0.133 (Mercury: NASA's sheet says 0.142, but its own V(1,0) gives 0.133), 0.698, 0.438, 0.121, 0.171, 0.528, 0.489, 0.489 and 0.469 (Neptune: the file's is after 2000), within 7% of NASA's; from the colony of `sol.scene.json` the Sun is 0.9675 of 1 AU's, Neptune has 0.00114 of the camera's sunlight, Mercury 4.87 times it and Jupiter is lit from 131.5 degrees off the camera's sun. **Tested** by 3 cases of `BodyLightTests`, 3 `RenderGpuTests` cases (and the older shader-edit case, whose line moved) and 18 checks of `--scene-check` (578 in all). **Verified 2026-12-05:** the whole suite without the GPU label is 2,335 entries in Release and 2,337 in Debug under `-Werror`, **all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as checked out (ADR 019's verification)**, `RenderGpuTests` Release 179 cases and 102,455 assertions with the validation layer silent (Debug GPU not run), the 9 changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window, `SceneView`'s division of the stars' and points' sun and `PlanetView` passing the light to its tiles (no test links either), anything on Linux beyond the syntax check. Not there yet: a phase curve for the proxy (written since: ADR 026, below), rings as geometry, the planet entry's ground colours, eclipses and shadows.
  **A sphere's phase curve** (ADR 026, coded 2026-12-05, **[P]**, committed 2026-12-05; `Core/{Include,Src}/Stars/BodyLight`, `Render`'s `scene::DrawLight` and `scene.slang`, `Game/Src/SceneBodies.{hpp,cpp}`): **`stars::phaseFactor(body, geometry)`** is the light of the body's **globe** (no rings; Uranus's latitude slope kept) by its formula over a Lambert sphere's of its geometric albedo at the same phase angle, at most **`maxPhaseFactor` (100)**, 0 where the formula gives no light, 1 for a star and a body with no photometry; **`scene::DrawLight::ambient`** (1 unless said) is a draw's factor on the frame's ambient light, in `DrawData::emission.w`. In `Game --scene`: `BodyView::phaseFactor` from the camera's geometry, and `bodyProxyLight` multiplies it into the proxy's own sun and gives it no ambient; the planet entry's ground and every other draw are as they were. **Measured:** each of Sol's bodies' spheres with its factor is its point to 8e-15 below the bound (reached at 171.8 degrees by Venus, 176.1 by the Earth, 178.2 by the Moon and 179.1 by Mercury, never by the others); before it the point over the sphere was 0.22 for Mercury and 0.29 for the Moon at quarter phase and in the thousands for Venus near new, and the ambient term added 49% at 135 degrees; from the colony of `sol.scene.json` Mercury's sphere had been 4.8 times too bright and the Moon's 2.1; every proxy as it is lit there is as bright as its point (the worst 8e-8) but for Saturn, whose point has its rings (1.94 times its globe); offscreen, the game's sphere lit from 60, 90 and 135 degrees is 0.998, 0.996 and 0.992 of its factor times a Lambert sphere's phase. **Tested** by 5 cases of `BodyLightTests`, two grown `RenderGpuTests` cases and 4 new checks of `--scene-check` (582 in all); mutation testing: 13 of 14 operator mutants of the new code of `BodyLight.cpp` (the other cannot be told apart) and 21 written by hand, all caught. **Verified 2026-12-05:** the whole suite without the GPU label is 2,340 entries in Release and 2,342 in Debug under `-Werror`, **all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as checked out (ADR 019's verification; fixed in the commit after: ADR 010's amendment, and then 2,342 and 2,344 entries all green)**, `RenderGpuTests` Release 179 cases and 102,468 assertions with the validation layer silent (Debug GPU not run), the 6 changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how the other worlds look at quarter and crescent), anything on Linux beyond the syntax check. Not there yet: how the light is spread over the disk (a proxy keeps Lambert's), rings as geometry (written since: ADR 027, below), eclipses and shadows, planetshine, a crescent thinner than a pixel at the switch, the planet entry's ground colours.
  **Rings** (ADR 027, coded 2026-12-05, **[P]**, committed 2026-12-05; `universe::RingBand` in `Bodies`, `Core/{Include,Src}/Stars/Rings`, `Render/{Include,Src}/Rings/` and `rings.slang`, `Game/Src/SceneBodies.{hpp,cpp}`): a body may have **`rings`** (up to 16 bands in order outward, each an inner and an outer radius in metres, an optical depth above 0 and at most 100 and an albedo from 0 to 1; the plane is the equator, so a ringed body needs a `rotation`; a star takes none; every refusal names the body, the band and the field), `BodyInfo::rings` carries them and the `system body` text prints them; **Saturn in `sol.system.json` has four** (C, B, the Cassini Division and A, from NASA's Saturnian Rings Fact Sheet, read 2026-12-05; the division's radii are the gap between B and A, and each depth and albedo the middle of the sheet's range). **`stars::ringReflectance(albedo, tau, mu, mu0, litSide)`** is a thin slab's single scattering on both faces (written so that neither two close sines nor a thick band loses digits), `ringTransmission` what comes through, and **`ringSurge(body, geometry)`** the formula's own opposition surge (1.32 at exact opposition with the rings at 27 degrees, 1 within 1% beyond 2.4; 1 for a body with no ring terms). Not deterministic code. **`rings::RingPass`** (`Render`): one full-screen raster pass for each ringed body, in the order given (farthest first), at most 4 (`maxSystems`), after the stars and points and before the air, reading the HDR image and the depth and writing a new HDR image: the view ray meets the equator's plane, the bands are **averaged over the pixel's width in radius** (so a ring narrower than a pixel keeps its light), where the ring is nearer than the surface the pixel is its light plus what comes through, **the body's shadow falls on the rings and theirs on any surface within 100 radii**, a pixel the rings neither cross nor shade is unchanged to the bit, and what is written is held to 60,000. `RingConstants` is 384 bytes read by address, the camera's place and height over the plane made in `double`. **In `Game --scene`:** `bodyRings` makes a `RingFrame` for each ringed body that is not drawn as a point (the planet entry's body too), lit as its proxy is (from its own direction, by the sun before the camera's air times its sunlight over the camera's, in the hue of its colour) times its surge, and `SceneView` adds the pass after the points. **Measured:** with nothing fitted, **Saturn with its rings is 0.995 to 1.028 of the almanac's formula up to 3 degrees from full and 1.030 to 1.068 at 6** (elevations of 5, 15 and 27 degrees), where the globe alone is under half; from Saturn's place in `sol.scene.json` (4.1 radii away, 41 degrees from full) its rings are drawn, and from the colony, where it is a point, none are. **Offscreen**, a ringed globe seen five ways (both faces, a low sun, from below, in a turned frame) is within 0.25% of the light of a reference worked out ray by ray, with at most 0.42% of the even pixels off by more than 0.015 and 2%; a ring a third of a pixel wide keeps 98% of its light with no pixel it mostly crosses dark; three degrees from edge on 99.5%; surfaces in front of and behind a ring, with their shadows, are within the tolerance at every pixel away from an edge (the worst 0.012); a wide lens among the rings has no pixel off, and a narrow ring's shadow slanting across a surface keeps 98.6% of its light. **The pass costs 0.14 ms of GPU time at 2560 x 1440** (RTX 3060 Ti, timestamps, the median of 80 frames of a throwaway probe; the same with Saturn filling the screen and with its rings 100 pixels across, since every pixel that looks toward the ring plane walks the bands). **Tested** by 7 cases of `RingsTests`, 5 of `BodiesTests`, 5 of `RingConstantsTests`, 8 `RenderGpuTests` cases and 12 new checks of `--scene-check` (594 in all); **mutation testing: 113 operator mutants** of `Rings.cpp`, the rings' checks in `Bodies.cpp`, `RingTypes.cpp` and `bodyRings`: 104 caught, 2 not compiling and 7 equivalent (zeros that give zero either way, a comparator without ties, a cap at exactly four); **38 shader and pass breakages by hand: 37 caught** (the one left clamps what the scene pass has already clamped). They found gaps that tests now close: **every GPU case had a globe of radius 1, which hid a depth in metres read as radii**; the check of the camera frame's turn moved only the x axis, which the ecliptic's tilt leaves still; nothing looked along the plane with a wide lens, saw a ring's footprint on a slant, or put a surface in the body's shadow behind a ring; and a `touched` flag in the shader that changed nothing was removed. **Verified 2026-12-05:** the whole suite without the GPU label is 2,359 entries in Release and 2,361 in Debug under `-Werror`, all green, `RenderGpuTests` Release 187 cases and 102,653 assertions with the validation layer silent (Debug GPU not run), `--scene-check` 594 checks in both builds, the 11 new or changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how the rings and their shadows look, the switch to a point), `SceneView`'s adding of the pass (no test links it), anything on Linux beyond the syntax check. Not there yet: Saturn's flattening, the Encke and Keeler gaps and the D and F rings, the other giants' rings, light between the rings and the globe, shadows softened by the sun's disk, a ring in front of a planet entry's air.
  **Eclipses** (ADR 028, coded 2026-12-05 and 2026-12-06, **[P]**, committed 2026-12-06; `Core/{Include,Src}/Stars/Eclipse`, `Render`'s `scene::EclipseSpheres`, `DrawLight::occluders`, `AtmosphereFrame`, `scene.slang` and `atmosphere.slang`, `Game/Src/SceneEclipses.{hpp,cpp}` and `SceneBodies.cpp`): **`stars::coveredFraction(star, sphere, separation)`** is the share of the star's disk behind a sphere's, both flat and uniform, in angles; **`visibleFraction(point, star, spheres)`** the product over the spheres nearer than the star's middle; **`mayEclipse(target, star, sphere)`** a test that never misses; **`litDiskVisible`** the average over a body's lit disk, weighted as Lambert's (256 samples on a spiral); **`surroundingVisible`** the mean of 8 points on a level circle. Not deterministic code. **In `Render`:** the frame's constants carry the star and up to 8 spheres from the camera (256 bytes) and a draw a mask of those that may shadow it (`DrawLight::occluders`, in `DrawData::offset.w`); only the sun's part of a surface's light is multiplied. The atmosphere's constants carry the star and up to 4 (272 bytes), single and multiple scattering are multiplied at every march sample, and a scene with a system draws no sun disk of the composite's (the Sun is a body there); the CPU reference gained `SkyQuery::visible`. **In `Game`:** `sceneShadows` (pure) makes the spheres, the masks of each proxy and object, of the planet's ground and of its air, and the camera's factor (what is visible at the camera, or, in the air, at least the mean on a circle of three e-folding lengths of the Rayleigh scattering around it, 221 km for the Earth's), which multiplies the light the exposure follows and the ambient light; `viewBodies` multiplies each body's light by `litDiskVisible` (the list of the bodies says so too); the Scene window says what share of the disk is to be seen. **`scenes/eclipse.scene.json`** is the solar system a minute before the Moon covers the Sun over the colony on 1 August 2008 (60.5 s of totality, the Sun 24.8 degrees up, from 270,852,501.5 s after J2000: **the engine's own model's**; the real shadow crossed Siberia, since the Moon is within 1.5 degrees of its place, ADR 023). **Measured:** offscreen, surfaces under spheres are the model's to 2 levels at every pixel (the worst 0.012 of the light, the Moon over a ground 8,000 km across, 1 AU from the Sun, in single precision), the sky under the Moon is the reference's to 2.0 to 2.4% in totality, 1.9% in a partial eclipse, 2.4% in an annular one, 2.8% under two spheres and 1.5% for the shadow seen from 2,000 km up; at totality at the colony the camera's factor is 3.9%, and from 1 AU the Earth's point is 0.884 of its formula's light. **Tested** by `Tests/Stars/EclipseTests.cpp` (6 cases), one case of the atmosphere's reference, 2 of the constants' structures, 3 `RenderGpuTests` cases and 52 checks of `--scene-check` (646 in all); **mutation testing: 215 operator mutants** of the new code, 174 caught after the tests written for the survivors, 1 not compiling and 40 judged (listed by kind in the ADR), and **33 breakages of the shaders and the draw's mask by hand: 29 caught and 4 judged** (the small segment's series in both shaders: what it saves is under what a picture shows, by estimate). The gaps they closed: every test body sat at the origin, doctest's `Approx` with its default scale took 0 for a small mean, nothing showed the air an annular eclipse, a second sphere or a sphere behind the star, and nothing held which sphere each body is given. **Verified 2026-12-06:** the whole suite without the GPU label is 2,368 entries in Release and 2,370 in Debug under `-Werror`, all green, `RenderGpuTests` Release 190 cases and 102,790 assertions with the validation layer silent (Debug GPU not run), `--scene-check` 646 checks in both builds, the 14 new or changed `.cpp` syntax-checked for x86_64 Linux. **Not shown:** a window (how totality, the horizon's glow, the exposure and the shadow from space look), the GPU cost of the shadows, `SceneView`'s wiring (no test links it). Not there yet: the red light the Earth's air throws on an eclipsed Moon (it is black), the corona, limb darkening, the shadows of terrain, flattening, planetshine, a ring shadowed by a moon.
- **Assert** (`Core/Include/Assert/Assert.hpp`, `Core/Src/Assert/Assert.cpp`, namespace `assertion`): `ENGINE_ASSERT(cond[,
  message])` is for the programmer's mistakes and exists only without `NDEBUG` (then the condition is not even
  evaluated, as with `assert`); `ENGINE_CHECK(cond[, message])` is always on, for state that must not go on in any build
  and for what came from a file or a mod. The message is evaluated only when the condition fails, so it can be a
  `std::format`. A failure goes to the **handler**: the default writes the expression, the place, the message and a stack
  trace to `stderr` and aborts, and `logging::initialize` puts one in front that writes it to the log first. `ScopedHandler`
  swaps it for a test that wants to see a failure and go on; a handler that returns lets the program carry on past the
  macro, so code that an always-on check guards (an index, a null sink) returns after it, as the log's own checks do. A
  failure inside the handler aborts at once. All of Core uses these macros, not `<cassert>`, and the header depends on
  nothing else of the engine. Stack traces are `std::stacktrace`, which libstdc++ keeps in a library of its own
  (`stdc++exp`; `Core/CMakeLists.txt` finds it by trying to link, and defines `ENGINE_HAS_STACKTRACE`; without it a failure
  says it has no stack). A Release build carries `-g` for the same purpose: measured, an optimized build
  without debug info gives a stack of addresses and noise with no names; with it the stack reads like Debug's. Line tables
  alone (`-g1`, which this started as) are not enough: file and line are right, but a function with internal linkage is
  named after some other symbol (`register_frame_ctor`), which the crash tests caught in Release. It costs size only (the
  crash test program: 7.1 MB with `-g`; `CoreTests` 33.8 MB), and one line in `Core/CMakeLists.txt` changes it. Not tested: that a
  failure inside the handler aborts (it ends the program), and anything on Linux.
- **Logging** (`Core/Include/Logging/Log.hpp`, `Core/Src/Logging/Log.cpp`, namespace `logging`): one global log, because a
  line must be writable from anywhere, a graphics driver's thread and a failing assertion included. A **channel** is a
  named part of the program (`Channel const channel{"vfs"}`; the same name is the same channel from any file) with its own
  level threshold (`trace` to `fatal`, `off`), checked before the line is formatted, so a held-back `trace` costs one
  atomic load and never formats its arguments. `logging::info(channel, "x = {}", x)` and the other levels use
  `std::format`, checked at compile time; **`write(channel, level, text)` takes the text as it is and never reads it as
  a format string**, which is the entry for the Vulkan validation layer's callback (text already made, any thread, braces
  and percent signs intact, the channel `vulkan.validation`). Every line that gets through a threshold is counted per
  channel and level (`Channel::count`, `totalCount`), so a scripted run can end by asking whether there were validation
  errors. A line goes to every **sink**, one at a time and in order under one lock, so a sink needs no locking of its own
  and sees the same order as every other: `ConsoleSink` (standard error), `FileSink` (flushed at once from `Warning` and
  otherwise once a second), `MemorySink` (the last N lines, readable from any thread: the editor's console, a crash
  report, a test). A console and a ring of 512 lines exist from the first use, so nothing needs setting up to log;
  `initialize(Options)` adds this run's file, `<application>-<date>-<time>.log` in `platform::userStateDirectory(app) /
  "logs"` unless a directory is given (a second run in the same second gets `-2`; older files go beyond `keepFiles`; `pruneFiles(directory, application, keep)` does
  that deleting by itself, for a program that learns the number after the log has started),
  reads `ENGINE_LOG` as a level spec (`debug,render=trace,jobs=off`, also `applyLevelSpec`), and installs the assertion
  handler that writes the failure as a `Fatal` line on the channel `assert`, flushes, and aborts; `shutdown()` flushes,
  closes and puts the previous handler back. A line written from inside a sink is dropped and counted (`droppedCount`)
  instead of deadlocking, and a sink must not add or remove sinks. Each line carries the time since the first use, the
  level, the channel, the thread's name (`platform::setCurrentThreadName`, else `thread-N`) and the text. Never an input to
  deterministic code. For the crash handler there are reads that give up instead of waiting for a lock that the crashed
  thread may hold: `tryFlush(wait)`, `currentFile()` and `MemorySink::tryEntries()`. Not there yet: cvars for the levels
  (they are set by `setLevel`, `applyLevelSpec` and the environment for now), log rotation by size, colours on the
  console, a structured (JSON) sink.
- **Crash** (`Core/Include/Crash/Crash.hpp`, `Core/Src/Crash/`, namespace `crash`): what happens when the program dies
  without being asked to. The game's `main` calls `crash::install(Options{application, directory, buildId, keepReports})`
  (`logging::initialize` does not); a crash then leaves a **report folder**, `<application>-<date>-<time>` in
  `<state folder>/crashes` (a name that is taken gets `-02`, `-03`...), with `crash.txt` (the cause, the build id, the
  compiler, the system, the thread, the stack of the thread that crashed with function, file and line, the last 512 lines of
  the log, and a note on whatever went wrong while reporting) and, on Windows, `crash.dmp`, a small minidump
  (`MiniDumpWithThreadInfo`: the stacks, registers and modules of every thread, no heap; about 55 KB, or 2 MB for a stack
  overflow, whose stack is the evidence; `lldb -c crash.dmp program.exe` opens it). **Nothing is sent anywhere** (the
  owner's call, 2026-10-16: no network for the moment), and the newest `keepReports` (10) are kept. A crash is an
  unhandled exception (invalid access, division by zero, illegal instruction, stack overflow), `std::terminate` (the report
  says what was thrown) or `abort`, which is what a failed `ENGINE_CHECK` ends in (the Fatal line in the log has the
  expression; the stack in the report starts at the code that called `abort`, not at the handler's own frames).
  *Windows:* the exception filter and the `SIGABRT` and terminate handlers only claim the crash (one report, whatever
  the number of crashing threads) and hand it to a thread made at `install`, which has a whole stack of its own, so a
  stack overflow can be reported; that thread writes the dump first and then the text, and the crashed thread waits for it
  for 30 s at most; a crash inside the reporting thread ends the process at once, with the dump already on disk. The
  stack is walked by hand from the crashed thread's context (`RtlVirtualUnwind`) because `std::stacktrace` can only walk
  the stack of the thread that asks. *Linux:* `sigaction` with `SA_ONSTACK` and an alternate stack per thread
  (`prepareCurrentThread`, which the job system's workers call); the handler makes the folder and writes a short
  `crash.txt` with only async-signal-safe calls (frames as module and offset), wakes a thread that writes the full report
  over it (through a temporary file renamed on top, so the short one stays if the full one is never finished), waits for
  it for 30 s at most, and raises the signal again with its default action so that the operating system still makes its
  core dump (there is no `crash.dmp`; the core is the dump). A frame is named with the build's debug info
  (`symbolize`): Debug and Release both carry it (`-g`); a frame without a source file, in a system
  library, is `module+offset` and not the nearest symbol, which would be wrong. Best effort: memory that the crash itself
  corrupted can spoil a report, and a crash that happens while the log's lock is held is reported without being written to
  the log (the report says so). Public building blocks, for the tests and for a reporter later: `Report`, `formatReport`,
  `pruneReports`, `symbolize`, `utcStamp`. **The Linux half runs in CI since 2026-10-19** (the 13 crash tests on the plain
  Linux jobs; Debug and Release). The first run found three faults that Windows could not show, all fixed: the reporting
  thread was a global joinable `std::thread`, so a program that installed the handler and returned from `main` aborted at
  exit (it is detached by a holder's destructor now); `SA_RESETHAND` gave the default action to every other thread that
  crashed while the first was in the handler, so four threads crashing together left no report (the flag is gone: the
  handler puts the default action back at its end, once the report is done); and "at least N more frames" was decided on
  the frame count after the handler's own frames were cut, which can never equal the walk's limit (`walkStoppedAtLimit`). Not tested: that `prepareCurrentThread` on Windows (a
  32 KiB stack reserve) is needed (the stack-overflow tests pass without it), the exactness of the first frame (an
  address, not a return address) and a crash while a thread holds the memory sink's own lock.
- **Profiler** (`Core/Include/Profiler/`, `Core/Src/Profiler/`, namespace `profiler`; the CPU half of the plan's profiler
  line): where the time goes, per thread. One global recorder, like the log, **off until `setEnabled(true)`** (the cvar
  `profiler.enabled`); off, a zone costs one relaxed atomic load. `ENGINE_ZONE("name")` (one per source line; the name
  must be a string literal, it has to live as long as the program) times a scope, and `profiler::record(name, beginNs,
  endNs)` adds a zone whose times the caller read from `profiler::now()` (the job system does, so a job's zone costs no
  clock read of its own). A zone decides when it begins: switching the profiler inside a zone leaves that zone whole.
  Each thread writes into a **ring of its own** (`profiler.capacity` zones, 65,536 by default, rounded up to a power of
  two, 24 bytes each: 1.5 MiB for each thread that records, made at its first zone), three relaxed atomics a slot and a
  `head` published with release, so recording takes no lock and does not allocate; a full ring keeps the newest zones
  (a capture of it has one fewer, and `dropped` counts the others). A capture is a seqlock on the zone count: it copies
  the window, looks at `head` again and keeps only the zones the writer cannot have reached, so it never returns a torn
  zone and never stops a writer (a name is followed only after that check). There are at most `maxThreads` (256)
  rings; a thread that ends keeps its ring, so its zones stay for the next capture, until `clear()`, and when the limit
  is reached the ended ring with the lowest number is reused; a thread that finds no ring records nothing, is counted
  in `droppedZones` and warns once on the log channel `profiler`. `markFrame()` records a boundary (the application's
  `tick()` calls it; the last 8,192 are kept) and a frame is the time between two of them. `capture()` returns plain
  data: the names (one for each text), a track for each thread by number (zones by begin, the longer first, equal ones
  outer first) and the frames. `summarize` gives, for each zone name, the count, total, self time (its own, less the
  zones inside it), mean and longest, for each thread the share of the capture it spent in zones, and the frame times
  (mean, minimum, p50 and p99 by nearest rank, maximum); `formatSummary` writes that as text. `writeChromeTrace` and
  `saveChromeTrace` (through a temporary file renamed over the old one) write the **Chrome trace event JSON**, which
  **Perfetto** (`ui.perfetto.dev`) and `chrome://tracing` open: an `X` event for each zone and frame, times in
  microseconds from the earliest begin with the nanoseconds as decimals, a track for each thread and one for the frames.
  The console command is **`profile [status | summary [rows] | dump [file] | clear]`** (`app::profileCommand`, added by
  the application; a dump goes to `<state>/profiles/profile-<date>-<time>.json` unless given a file). Engine zones so
  far: every job (by its label; one for each helper job and one for the caller's share of a `parallelFor`, not one for
  each piece), `events.dispatch`, `vfs.mount` and `vfs.rescan`. **Measured** (Release, this machine, 16 threads on 8
  cores): `steady_clock::now()` costs 24 ns and ticks in steps of 100 ns (Windows' counter), so a zone costs **49 ns**
  when on (two clock reads and a push) and, off, nothing that can be told from an empty loop (0.20 ns); 49 to 56 ns from
  1 to 16 threads at once, so the rings do not contend; a zone shorter than the tick is 0 or 100 ns long. A job of 46
  microseconds takes the same time on or off at 0 to 16 workers (-0.4% to +0.1%); with empty jobs the single queue
  lock's noise (about 6 microseconds a job at 12 or more workers) is larger than any difference. A capture of 1,048,560
  zones in 16 threads takes 28 ms (42 ms, slowest 63 ms, while the 16 threads record), `summarize` 4 ms and the trace
  0.3 s and 94 MB (90 bytes a zone: JSON is big); Python's `json` module reads that file, **it was not opened in
  Perfetto**. Tests: `Tests/Profiler/`, `Tests/App/ProfileCommandTests.cpp` and `Tests/Support/ProfilerSession.hpp`
  (turns the profiler on for a test and puts everything back); one test captures while four threads wrap their rings
  and checks that no zone is torn. 162 deliberate breakages: 158 caught in the end. The first pass caught 139 and found
  eight gaps in the tests (thread numbers that repeat, frame times that were only counted, `clear` not forgetting the
  zones of threads without a ring or the one warning, rings listed in the order they were made, the status line's
  count of lost zones, the stats' count of zones from threads without a ring, the application's name in a dump), now closed; 11 did not compile and were rewritten. **The 4 left
  cannot be told apart here:** the release fence in `push`, the acquire fence and the acquire read of `head` in `copyWindow`
  (x86 and `-O0` make them no-ops: the Linux ThreadSanitizer job of CI is the real check; it ran on 2026-10-19 and
  reported no race, but these four mutants were not tried under it), and the number
  a frame carries (a label that is only shown). **GPU tracks** (ADR 012, 2026-11-15, committed as 33580ac): `profiler::gpuTrack(name)` (at most
  8, `noGpuTrack` after that) and `profiler::recordGpu(track, name, beginNs, endNs)` put zones whose times the GPU measured into a ring of their own
  (the same capacity and the same "a full ring keeps the newest" rule; a zone with no name is left out, one that ends where it began is kept);
  `Capture::gpuTracks` carries them, `summarize` counts them like threads and marks them (`stats.gpu`), and the Chrome trace puts them in a
  process of their own, "GPU" (id 2), from the same origin as the threads. `rhi::TimestampPool` is the writer (Render, below). 13 tests
  (`Tests/Profiler/GpuTrackTests.cpp`); **51 deliberate breakages: 50 caught and 1 equivalent** (`count >= capacity` at the edge of a full ring), 1
  dead field removed. Not there yet: a live view in the editor, a
  cheaper clock (`rdtsc`: the clock is nearly all of the 49 ns and its tick is coarse; a measured follow-up), counters
  and plots (memory, queue lengths), links between a submit and the run of its job, arguments and colours on zones,
  and anything on Linux beyond the syntax check.
- **Memory** (`Core/Include/Memory/`, `Core/Src/Memory/`, namespace `memory`; the reasons and the numbers are in
  `Docs/adr/004-memory.md`): where the memory goes, a cap for what a mod may hold, and cheap temporary memory for jobs.
  **[D]** (2026-10-18, the owner's "code it"): **no replacement of the global `operator new`** (memory is tracked where a
  system chooses a category, and the rest of the process is the gap that the `memory` command's process line shows), and
  **a hard failure only for limited resources, a soft budget for the engine's own**. **`Category`** (`Category.hpp`) is a
  `std::pmr::memory_resource` over another one (the runtime's by default), made with `CategoryOptions{limit, budget,
  upstream}`: `std::pmr::vector<T> v(&category)`. It counts live bytes and blocks, the allocations since the start, the
  refusals and a peak in 32 cache-line-sized shards of relaxed atomics (a thread takes one at its first allocation: a
  counter shared by all threads measured 146 ns an update with 16 threads, more than the `malloc` it counts), read
  freed-before-allocated and clamped at zero so that a torn read never wraps. **A limit is exact**: a category with one
  keeps its live bytes in one atomic and reserves with a compare-and-swap, so they are never over the limit, not for a
  moment; `tryAllocate` returns null (counted in `refused`), `allocate` throws `std::bad_alloc`, a request too large to add
  is refused before any arithmetic, a block goes back to the upstream before it is subtracted and an upstream that refuses
  rolls the reservation back; the peak of a limited category is exact, and **the peak of an unlimited one is only the
  highest that a `stats()` call has seen** (a spike between two readings is missed: stated, not fixed). **A budget is not a
  limit**: `Tracker::checkBudgets()` (the application's `tick()` calls it) warns once on the channel `memory` when a
  category passes its budget and says "back under" when it falls to 90% of it, so a category that hovers does not write a
  line a frame; nothing is refused. `formatBytes` writes sizes (`1.5 KiB`, never `1024.0 KiB`). **`Tracker`**
  (`Tracker.hpp`, one made by the application, no global): categories by name (`[A-Za-z0-9_.:-]`, up to 96 bytes, at most
  256; the same name is the same address for as long as the tracker lives; asking again with other options warns and keeps
  the first), `tryCategory` (an `std::expected`) and `category` (an `ENGINE_CHECK`, which hands back a working fallback if
  a test's handler returns), `find`, `snapshot()` (sorted by name), `liveBytes()`; **destroying a tracker warns, for each
  category that still holds a block, with its name and size** (a leak, or something that outlives the application).
  **`Arena`** (`Arena.hpp`) is a bump allocator over blocks (64 KiB by default, 64-byte aligned, from any upstream, a
  `Category` for one that is counted): `mark()` and `rewind(marker)` give back everything after the mark, `reset()` all of
  it and keeps the blocks (so a round as large as the last asks the upstream for nothing), `release()` returns them, a
  request larger than a block gets its own, `deallocate` does nothing (a `pmr::vector` that grows leaves its old buffers:
  `reserve`). **One thread uses an arena**, never two (a shared bump pointer measured 146 ns an allocation with 16
  threads); `threadScratch()` is a `thread_local` one and `ScratchScope` marks it and rewinds at the end of the scope (the
  job pattern: `memory::ScratchScope scratch; std::pmr::vector<int> work(&scratch.resource()); work.reserve(n);`). With
  assertions, what a rewind gives back is filled with `0xDD`; under AddressSanitizer it is also poisoned (those hooks are
  compiled only there: the sanitizer's runtime is not installed here, and the CI's AddressSanitizer job ran them for the
  first time on 2026-10-19, green). **Measured** (Release, 8 cores and 16 threads, a `malloc` and `free`
  pair is 27 ns with one thread and 52 with 16): an unlimited category adds 3.9 to 7.6 ns; **a limited one costs the same at
  one thread and 700 ns a pair with 16** (the one word is contended: so limits are for rare, large allocations, a mod's
  heap and assets, and not for a hot path); an `Arena` allocation is 4.1 ns with one thread and 7.8 with 16, a
  `ScratchScope` with one allocation 7.8 to 13.6; `checkBudgets()` is 8 ns with no budgets, 0.3 microseconds with 8 and
  2.3 with 64, once a frame. Tracking is meant for blocks of about 1 KiB and up. **Mutation testing:** 139 deliberate
  breakages, 136 caught. The first pass caught 110 and found **18 gaps in the tests** (the request exactly equal to the
  limit, the clamp when a block the category never gave out is freed, the budget's own edge, the character just beside a
  name's range, the numbers in the budget warning, a leaked block of zero bytes, a request that fills a block exactly, the
  padding of an oversize block, an arena's equality, the cursor after `release`, `usedBytes` across blocks, the width of the
  name column, a trailing line end, the order of live and peak and of limit and budget in the table, the process line's
  peak, the status line's number, and the live count of a limited category while a block is being allocated), now closed;
  4 mutants did not compile under `-Werror` and were rewritten. **The 3 left cannot be told apart here:** the order the
  shards' totals are read in and the live floor under the exact peak (both only differ under a race), and the leak check
  that reads blocks and not bytes (it differs only after a block is freed with the wrong size, which is a mistake and
  not something a test here should do on purpose). **`Category::note(bytes)` and `unnote(bytes)`** (2026-10-21, ADR 009) are the
  counting form for memory that someone else allocated (VMA's device memory, through the `gpu.heapN` categories): a category
  with no limit counts a block it did not allocate (`ENGINE_ASSERT(limit == 0)`), 7.3 ns a pair with one thread and 10.6 with 16
  (an `allocate` and `deallocate` of 4 KiB through the same category: 30 and 69 ns); 3 tests and 6 deliberate breakages, all
  caught. Not there yet: per-frame generations (phase 2), the profiler's counters (the live bytes of
  each category as a plot), a check that an arena is used by one thread, and anything on Linux beyond the syntax check.
  Engine code that allocates through a category: the GPU heaps (counting only) and the asset database's layers.
- **Assets** (`Core/Include/Assets/`, `Core/Src/Assets/`, namespace `assets`; the reasons and the numbers are in
  `Docs/adr/005-assets.md`): the files of the virtual file system that an importer takes, each turned into its cooked
  form once and again whenever what it was made from changes. **[D]** (2026-10-18, the owner's "code it"): **an asset's id
  is a hash of its virtual path** (`idOf(path)`: xxHash64 with a seed, never 0; a mod that replaces a file replaces the
  asset under the same id; renaming a file makes a new asset) and **the cooked cache is in the state folder**
  (`<state>/cache/assets`). **`Importer`** (`Importer.hpp`): `name`, `version`, `suffixes` (`.png`, `.block.json`: the longest
  match wins, `.meta` is reserved) and `import(ImportContext&)`, called from any worker thread, keeping no state of its own
  that it changes. **`ImportContext`**: the source's bytes, `settings()` (the **sidecar** `<file>.meta`, a JSON object, which
  is always the first dependency, even when missing, and is never an asset), `readDependency(path)` (a file; remembered with
  its stamp and the xxHash64 of its bytes, so that a change to it, or its appearing, imports again) and `memory()`.
  `RawImporter`, `JsonImporter` (compact output) and `TypedJsonImporter<T>` (canonical compact JSON of a described type, with
  every field, the defaults, the struct's order and the current `$version`) are in `Importers.hpp`. **`CookedCache`**
  (`Cache.hpp`): `<dir>/objects/<2 hex>/<16 hex>.bin`, named by the **output key** (xxHash64 of the format version, path,
  importer name and version, the source's hash and each dependency's path, presence and hash), a 24-byte header (magic,
  payload size, payload hash), written to a temporary name and renamed; `load` checks all three and calls a damaged file
  `Io`, a missing one `NotFound` and a refusal of memory `LimitExceeded`. **The manifest** (`Manifest.hpp`,
  `<dir>/manifest.json`, compact JSON, about 340 bytes an asset) is only a hint: at `scan` an asset whose record matches its
  layer, its source's stamp, the importer's name and version and every dependency's stamp **in the VFS index** is `Ready`
  without any read; the cooked file's existence is found out when it is read (one repair by importing again, then an
  error); a wrong manifest costs imports, never correctness, and the records of a layer that is not mounted this run are
  kept. **`AssetDatabase`**: `addImporter`, `scan()` (makes the table, imports nothing), `apply(report)` (the VFS's changes
  from `rescan`, `mount` or `unmount`: new assets appear, gone ones go, an asset whose source, sidecar or dependency changed
  is pending, and one that something asked for is queued again at `Background` priority), `request`, `requestAll`, `update(jobs::Budget = unlimited)`
  (once a frame: installs the finished imports, starts the manifest write when everything has settled; **with a budget** the
  results the budget has no time for wait in an owner-thread backlog, behind the ones that finished earlier, so they are
  installed in the order they finished, at least one in every call; `stats().awaitingInstall` counts them and the `assets`
  command's status shows an `install:` line while there are any; `waitIdle`, `read` and the destructor ignore the budget;
  the manifest is written only when nothing is in flight or waiting, **and on a Background job** (`"assets manifest"`, a
  zone of the profiler; ADR 007 B, 2026-10-21): `update` copies what the manifest says on the owner thread
  (`snapshotManifest`, outside the budget) and the job sorts it, makes the text and writes the file (`writeManifestFile`,
  the same bytes as before); one write at a time, a change that settles while it runs is written by the next one, and a
  failure is said once, by the `update` that notices it (the manifest is dirty again only by a change);
  `stats().manifestWriting` and a `manifest:` line of the `assets` status show a write in progress; `waitIdle`, the
  destructor and `saveManifest` (still synchronous, on the calling thread) wait for it, and `collectGarbage` saves first as
  before), `waitIdle`, `read(path)`
  (imports at once on the calling thread if it must), `info`, `list`, `dependentsOf`, `stats`, `saveManifest`,
  `collectGarbage`. An import is a job (`"asset import"`, a zone of the profiler) whose outcome returns through a queue and
  is installed by `update()` unless its **generation stamp** is old (the file changed again meanwhile: dropped, counted as
  `stale`); every public method belongs to the owner thread (`ENGINE_ASSERT`; `adoptCurrentThread()`), and destroying the
  database drops queued imports and waits for the running ones (the application resets it before the jobs). **A broken edit
  keeps the last good result**: `read` still returns it, the status is `Failed`, the error (file and line) is in
  `AssetInfo::error` and on the log channel `assets`. A source whose stamp changed but whose bytes did not costs a read and a
  hash and runs no importer ("unchanged"). `assets::Updated{id, path, kind, version}` (`Added`, `Imported`, `Failed`, `Removed`) is
  published on the event bus when an outcome is installed, an asset is removed or a new file appears (`Added`: from `apply`,
  version 0, nothing imported yet) and delivered at `dispatch()`; an asset's `version` counts the
  distinct cooked results it had this run (0 for none; same bytes, same version). **Memory:** each layer has a
  `memory::Category` `assets.<layer>` that is charged for the source's bytes (`Vfs::read(path, memory)`), the dependencies',
  what an importer allocates from `ctx.memory()` and what `read` hands out; the limit is `DatabaseConfig::memoryLimit(layer)`
  asked once when the category is made (the application: none for `base`, the cvar `assets.mod_memory_limit` for the rest);
  an allocation over it is a failed import (`LimitExceeded`), never a crash. **Measured** (Release, 8 cores and 16 threads,
  4 KiB sources): a warm `scan` of an up-to-date cache is 71 ms for 10,000 assets and 395 ms for 50,000 (7 to 9 µs each), the
  manifest is written in 48 ms and 254 ms (3.3 and 16.7 MiB), a `read` of a cooked result is 55 µs, an edit costs the VFS's
  rescan and the database's `apply` is 0.01 ms; **a cold import does not scale with workers** (10,000 assets: 8.6 s with none,
  7.3 s with 7: 1,170 to 1,375 assets a second) because Windows makes about 1,200 to 1,400 new files with different content a
  second whatever the number of threads (a standalone program with raw Win32 calls and no engine code gets the same; 5,500
  with identical content; probably the real-time scanner, not proved), while the same records written into pack files take
  26 to 59 ms for 10,000: a packed cache is the known fix and is not written. Finding it also found that
  `std::shared_mutex` made the VFS slower with more readers (see Platform). **Mutation testing:** 370 deliberate breakages, 358 caught. The first pass (376 runs) caught 242, 95 survived and 36 did not
  compile under `-Werror`; it found **one real inconsistency** (`isSidecar` measured the whole path, so a file named just
  `.meta` in a folder was a sidecar while the importer lookup said it was not: fixed), **dead state that was removed** (the
  stamp kept on each asset, the path in an outcome, the `force` flag of an import, the dependencies of a failed sidecar) and
  about 90 gaps in the tests, now closed (the edge of each comparison, the numbers and order in the console's text, the
  counters, the names the cache lists and the ones it must leave out, a ready asset asked for again, the limit of a mod's
  layer); two more passes ran everything that was not caught. **The 12 left cannot be told apart here:** an id clash and a
  hash of zero (each needs a path with a chosen 64-bit hash), empty sets left in the table of dependents (only memory), a
  result for a removed asset read through an end iterator (undefined behaviour that comes out the same by luck),
  `update()` before `scan()` returning early, a sidecar's existence compared beside its hash, the stamp taken before the
  read and not after (needs a rescan between the two), a failed write of a cooked file (needs a full disk), temporary
  names that repeat (Windows refuses to rename an open file; Linux only), the cache's listing not sorted (NTFS lists in
  name order; Linux only), a folder named like a cooked file listed as one (`file_size` fails on it anyway) and the
  application destroying the database after the jobs (the member order does the same; AddressSanitizer on Linux would see
  it). The ids and keys the tests pin are this code's own output, goldens and not a proof. **The manifest write on a job**
  (2026-10-21, ADR 007 B): 10 new tests (`Tests/Assets/ManifestJobTests.cpp`, on a pool with no workers, where only
  `runQueued()` finishes the job, so "started and not finished" is a state a test can stand in, with no clock; four older tests
  that assumed `update()` wrote the file now say where the job runs) and **31 deliberate breakages, 30 caught and 1
  equivalent** (the early return of `collectManifestWrite` when nothing is writing: what follows is a no-op then). The first
  pass (30 runs) caught 26, one did not compile (an unused parameter, rewritten) and **two were gaps**: nothing tested that a
  failed `saveManifest()` returns its error and leaves the manifest dirty, and the `reset()` of the job's failure was redundant
  (the job wrote an empty failure on success), so the job now stores a failure only and the owner thread clears it. **Measured**
  (Release, `.json` assets, a throwaway program): `update()` with all the installs and the copy of the manifest takes 2.2 ms
  at 3,000 assets and 7.8 ms at 10,000, against 15.5 ms and about 48 ms with the write inside it; the job (sort, text, file)
  takes 10.3 and 33.2 ms (3.4 microseconds an asset) and `saveManifest()` on the calling thread 11.0 and 37.4 ms; with one
  worker, the frames of `update(100 us)` over the whole run, imports included, had p50 0.1 microsecond, p99 2.7 and 3.6, and
  **the longest 0.71 and 2.65 ms** (11.4 ms before, at 3,000), while the write ran 12.1 and 36.5 ms beside them. What is left
  in the frame is the owner thread's copy of what the manifest says (which frame is the longest was not separated).
  **Limits:** the parsed `Value`
  trees of an importer are not counted against a layer's budget, imports in parallel can together pass a layer's limit
  (a refused one is not retried by itself), the manifest is one JSON file rewritten whole (on a job since 2026-10-21, so
  no frame waits for it; the owner thread's copy of what it says is still in the frame, 2.65 ms at the longest frame of
  10,000 assets), and `read` of an asset being imported waits for every import in flight. The run of the CI on a throwaway branch (ADR 005's third question) was done on 2026-10-19: green. Not there yet: dependencies on another asset's
  cooked result (a dependency is a file), a cap on the cache's size (`collectGarbage` is called by hand), imports with
  several outputs, importers for images, models and shaders (phase 2), a packed cache, reading the manifest in the
  background, cancellation of a running import, parsed `Value` trees counted against a layer's budget, anything on Linux.
  **`AssetResources<T>`** (`AssetResources.hpp`, header-only plus a small `.cpp`; ADR 005 section I): the bridge from the asset
  database to a `ResourceCache<T>`, the one place that knows both. Its loader is `AssetDatabase::read` by id plus a `Decoder<T>`
  (a `std::function` from the cooked bytes and the path to `std::expected<T, std::string>`); `typedJsonDecoder<T>(registry)` is
  the one that goes with `TypedJsonImporter<T>` (trusted parse limits, since the cooked cache is the program's own output; a field
  `T` lacks is a warning on the channel `assets.resources`, other problems are lines `file:line:col: error: ...`, the first 20
  and a count of the rest). `acquire(path)` never returns null: a missing asset, a failed import and bytes that do not decode
  are `Failed` `Ref`s with the reason, and the first `acquire` of an unimported asset imports it at once on the calling thread.
  It listens to `assets::Updated` at `dispatch()`: `Added` loads a resource that was cached for a path with no asset,
  `Imported` calls `cache.reload(id)` (in place, `version()` up; skipped when the load that made the resource already saw that
  result; a new result that does not decode keeps the old data and warns once), `Failed` does nothing (the database and the
  cache both keep the last good data) and `Removed` warns once and leaves the data until `collect()`. A mod layer that replaces a
  base file reloads under the same id. **Not covered:** a resource built from another resource does not reload when the second
  changes (the database tracks files). **Tested** headless (20 tests: the whole chain from an edit in a memory file system
  through `rescan`, `apply`, the import and `dispatch`, a broken edit, removal and return, a layer on top, two types over one
  database, the decoder's limits and messages, a migration through the registry; one more for `Added`) and **42 deliberate
  breakages, 41 caught**: the first pass of 45 showed two lines of redundant code (an early return that `ResourceCache::reload`
  makes unnecessary, and a trim of the version table that saves 16 bytes an asset), removed. **The 1 left cannot be told
  apart here:** `Added` skipping a result it has seen (it differs only after a `Removed` that was never delivered). Not there
  yet: a decoder on the job system (a slow one stalls the frame), resource-to-resource dependencies, anything on Linux beyond
  the syntax check.
- **Platform** (`Core/Include/Platform/`, `Core/Src/Platform/`, namespace `platform`): the operating system calls the
  engine needs, one file per concern. So far `Thread.hpp`: `setCurrentThreadName` (which also remembers the name per
  thread, up to 31 bytes, for `currentThreadName`: the log reads it on every line) and `lowerCurrentThreadPriority`, with
  a Windows and a Linux branch (the Linux one has run in CI since 2026-10-19); `Directories.hpp`:
  `userStateDirectory(application)`, where logs and crash reports go (`%LOCALAPPDATA%\<app>`; `$XDG_STATE_HOME/<app>` or
  `~/.local/state/<app>`; the temporary folder if the system gives nothing; never created by asking); and `FileSystem.hpp`:
  `listDirectory`, one directory with each entry's kind (file, folder, link), size and modification stamp, stopping
  after `maxEntries + 1` entries so that a folder of millions is not read to the end. It is native
  on Windows because libstdc++ there takes a junction for a plain folder and walks into it (found with a probe; it
  cannot make symbolic links at all), so recognising links needs the reparse tag. `listDirectoryPortable` is the same
  with `std::filesystem` alone, what runs elsewhere, compiled everywhere so a test holds the two against each other;
  and `ProcessMemory.hpp`: `processMemory()`, what the operating system says the process holds (working set, its peak,
  private bytes; Windows through `K32GetProcessMemoryInfo`, which needs no extra library; Linux from `/proc/self/statm` and
  `VmHWM`, which has run in CI since 2026-10-19), 0.28 microseconds a call; it is the gap against the tracked categories that shows
  a leak in something not tracked; and `SharedMutex.hpp`: `SharedMutex`, a reader-writer lock used like
  `std::shared_mutex` (`std::shared_lock`, `std::unique_lock`; not recursive, released by the thread that took it): the
  slim reader-writer lock on Windows and `std::shared_mutex` elsewhere (run in CI on Linux), because winpthreads'
  read-write lock made readers queue behind each other (measured: 2 microseconds a shared lock and unlock with one thread,
  and the total rate fell from 0.5 million a second to 0.1 million with 3 and with 8 threads; the `SRWLOCK` does 220 million
  with one and 37 million with 8). Anything that is read by many threads and written rarely takes this lock.
- **Serialization** (`Core/Include/Serialization/`, `Core/Src/Serialization/`, namespace `serialization`; the contract is
  `Docs/adr/003-reflection-and-serialization.md`): how the engine knows what is inside its data, and writes it to text
  and reads it back. **Descriptors** (`Type.hpp`): `typeOf<T>()` is a `constexpr TypeDesc` (kinds Bool, Int, UInt, Float,
  String, Enum, Struct, Sequence, FixedArray, Optional, Map, Blob; Entity and Asset below) for the built-in types, `std::string`, `std::vector`,
  `std::array`, `std::optional`, `std::map<std::string, T>`, enums described with `ENGINE_ENUM(Type, "name",
  ENGINE_ENUMERATOR(A), ...)`, and structs described with `ENGINE_TYPE(Type, "stable.name", version, ENGINE_FIELD(a),
  ENGINE_FIELD(b).range(0, 1).unit("m").tooltip(key).color().hidden().readOnly().renamedFrom("old"))` written right
  after the struct in its namespace (found by ADL). A described struct is an aggregate with public members and no base
  class that has members; a member left out of the list fails the build (the count is read off a structured binding
  pack on the return type of a function that is never called, since `T{}` cannot be made at compile time when a member
  is a `std::map`); no characters, `long double` or `std::vector<bool>`. Descriptors reach each other through function
  pointers, so a struct may contain itself; one non-template walker reads and writes any of them, which is why a type
  costs 2.2 ms of compiling (measured, 8 fields). `Leaf<T>` gives a type a layout of its own; `GlmTypes.hpp` does it for
  glm's vectors (`[x, y, z]`) and quaternions (`[x, y, z, w]`). **`Value`** (`Value.hpp`): the common form (Null, Bool,
  Int, UInt only above `int64_t`'s range, Real always finite, String, Bytes, Array, Object with its keys in order, `Object::reserve`); equality
  is identity (`0.0` differs from `-0.0`); a value read from text knows its byte offset. **JSON** (`Json.hpp`):
  `parseJson(text, ParseLimits)` reads JSON with comments, trailing commas and a byte order mark; numbers are strict
  (an integer keeps its 64 bits, a number out of the range of a `double` is an error, never an infinity or a zero); a
  key twice in an object, invalid UTF-8, a lone surrogate, `\u0000` and a raw control character in a string are errors;
  `ParseLimits::untrusted()` (16 MiB, depth 64, 1,000,000 values, strings of 1 MiB) is the default and `trusted()` only
  keeps the depth (256, which no limit can raise: the parser is recursive); `writeJson` gives the shortest text that
  reads back to the same bits, a real always with a `.0` or an exponent, arrays of scalars on one line while they fit in
  100 columns. **Typed conversion** (`Convert.hpp`): `fromValue<T>` / `readObject` read *into* an object (a field
  missing from the document keeps its value, so a partial document is a patch and a fresh object gets the struct's
  defaults; a sequence or map in the document replaces the whole container), `toValue<T>` / `writeObject` make a
  `Value`, `loadJson<T>` and `dumpJson<T>` do both steps. The rules are strict: an integer must fit the field's width,
  goes into a `float` or `double` only when held exactly (up to 2^24, 2^53), a real never goes into an integer field, an
  enum is its value's name, a fixed array needs exactly its length, a float too large for `float` is an error. A float
  is written as the shortest text of its own digits when that reads back as the same `float`, else as the exact double;
  NaN and infinity are errors when writing. Problems are collected, not thrown: a `ReadReport` keeps the first 20
  `Issue`s (path like `$.drops[2].count`, byte offset, `format(issue, file, text)` gives `file:14:9: error: path:
  message`) and counts the rest; an unknown key is a warning (keys starting with `$` are the format's own), a field
  found under a former name (`renamedFrom`, up to three) is read, and the current name wins if both are there. Versions:
  a struct is written with `"$version"`; a higher one on reading is an error, a lower one is migrated by the
  `TypeRegistry`'s functions over the `Value`, one version at a time, each struct by its own version; a missing one is
  taken as current. The read also has a memory budget (`ReadOptions::maxBytes`, 256 MiB for containers) and a depth
  limit (64). **`TypeRegistry`** (`Registry.hpp`, one made by the application, no global): `add<T>()` registers a type
  and every struct and enum reachable from it, all or nothing, refusing a name used by two types, a name outside
  `[A-Za-z][A-Za-z0-9_.:-]{0,127}`, a field name starting with `$` or used twice (a former name included), a field
  outside the struct and version 0, with the reason on the log channel `serialization`; `find`, `all` (sorted by
  name), `addMigration(type, fromVersion, fn)`. Reads are for any thread once adding is over. Not there yet: types declared by
  a mod at run time. **The kinds `Entity`
  and `Asset`** (ADR 006) are written: an `Entity` is 8 bytes and `null` or the number of an entity *in the document*; an
  `Asset` is laid out as a `std::string`, a virtual path (empty is `null`). The walker does not know the ECS or the asset
  database: `ReadOptions::references` and `WriteOptions::references` carry a `ReferenceContext` (`Reference.hpp`) with
  `writeEntity(handle)` (a number, nothing for `null`, or the reason it cannot be written), `readEntity(number)` and
  `noteAsset(path)`; without one only the null entity can be written or read and a path is plain text. `isNullEntity(bits)`
  tests that the low 32 bits are all ones. `ENGINE_TYPE` also accepts a struct with no members (a marker component).
  Measured (Release, 20,000 structs of 55 values, 1.1 million values, 21 MB of text): typed to `Value` 90 ns per value,
  `Value` to text 62, text to `Value` 130 (145 MB/s), `Value` to typed 41: text for settings and mod data, not for bulk
  data.
  **Binary and blobs** (`Binary.hpp`, `Binary.cpp`, `Base64.hpp`, `Base64.cpp`; ADR 003, section "The binary format"):
  `toBinary<T>(object[, BinaryWriteOptions])` and `writeBinary(type, object)` give a `std::expected<std::vector<std::uint8_t>,
  Issue>`; `readBinary(bytes[, BinaryLimits])` decodes a document with its own schema into a `BinaryDocument{value,
  rootType}`; `loadBinary<T>` and `loadBinaryObject` read it into an object (`readObject` over that `Value`, so names,
  `renamedFrom`, defaults, warnings and migrations are the text path's); `formatBinary(issue, file)` writes `file: byte N:
  error: path: message`. The layout is in `Binary.hpp`: a 16-byte header (`EBIN`, format version 1, flags 0, the length of
  the body), a schema of the reachable enums and structs sorted by name, and a value with no names or tags (varints, zigzag
  for signed, floats by their bits, a map in key order, an entity as 0 or its number plus one). **One value, one
  spelling**: the reader accepts only the form the writer makes (shortest varints, sorted and unique names and keys,
  UTF-8 without a NUL, no NaN or infinity, only enum numbers the schema lists, no byte after the value), so reading then
  writing gives the same bytes and a damaged file is mostly refused. `BinaryLimits::untrusted()` is 16 MiB, depth 64,
  1,000,000 values (a struct counts as two: itself and its `$version`), strings of 1 MiB, 4,096 types and 4,096 members
  **[P]**; `trusted()` has no size limit, depth 256 (the reader is recursive) and 2^28 values; a count in the data never
  allocates by itself. **The Blob kind [D]** (2026-10-19): a `std::vector<std::uint8_t>` field is a blob, a length and
  the bytes in binary, `Value::Bytes` in the tree and strict base64 in JSON (`encodeBase64`, `decodeBase64`: RFC 4648,
  padding only at the end, the unused bits zero). **Any described `std::vector<std::uint8_t>` field is a blob, not a list
  of numbers**: a list of small integers uses `std::int8_t` or wider. **No checksum [D]**: that is the container's job.
  **Measured** (Release, 20,000 structs, 998,686 values): 3.3 bytes a value, 23.2% of the compact JSON; writing 11.7 times
  as fast as text (13.4 ns a value); reading to the typed object 1.5 times (110.8 ns a value, 56% of it the decode into a
  `Value`: a reader that skips the `Value` is the known follow-up, not written); a 64 MiB blob 17 times as fast each way
  (6.4 ms to write, 9.2 ms to read). **Tested** by 77 tests (`Tests/Serialization/BinaryTests.cpp`,
  `BinaryStrictTests.cpp`, `BlobTests.cpp`; layout byte by byte, each rule of the one spelling with its message, each
  limit at its edge, a pinned golden hash, migrations from a committed old file, thread equivalence, damaged and random
  documents) and **235 deliberate breakages: 232 caught, 3 equivalent** (the first pass caught 224 and found one gap, only
  the last magic byte being tried; 7 did not compile and were rewritten; the 3 left are the shift in `putFixed`, which
  only writes the version 1 and zeros, and two base64 masks that are wider than needed). Not there yet: a binary world
  snapshot, a binary asset importer, packed arrays of numbers, compression, fuzzing under the sanitizers. The pinned golden bytes and hash gave
  the same result on Linux in CI (2026-10-19).
  **A value by path** (`Access.hpp`, ADR 003 "The leftovers"; the editor's undo and the script bridge): `getValue(type, object,
  path)` gives the place as a `Value` and `setValue(type, object, path, value)` reads a `Value` into it and returns a
  `SetResult{previous, applied, report}`, so that undoing an edit is another `setValue` with `previous`; the templates
  `getValue(object, "$.a.b")` and `setValue(object, path, value)` take the type from the object. A path is the text a problem is
  reported with: `$`, `.name`, `["any name"]` (`\"` and `\\` the only escapes), `[3]`; `parsePath` gives a `Path` (a vector of
  `PathStep`, at most 64) with the byte of each syntax error, `formatPath` writes one back (a name over 40 bytes or with a
  control byte can only be a `Path`). An optional is looked through unless it is the last step (`$.maybe` is the optional,
  `null` when empty); only what exists is addressed (a missing map entry, an element past the end, a field under a former
  name and a step into a leaf are errors that say which step), so to add or remove an entry set the whole map or sequence.
  **A set is all or nothing**: the old value is written first, the new one is read into the place with the options' limits,
  migrations and `references`, and on any error the old value is read back with no byte budget; a place whose old value cannot
  be written (a NaN, a live entity with no `ReferenceContext`) is refused, "so this edit could not be undone". Warnings leave it
  applied. `MapOps::find` (a lookup that adds nothing) came with it. Tested by 31 tests (`Tests/Serialization/AccessTests.cpp`) and 103 deliberate breakages, all caught in the end (the first pass caught 85; nine were gaps in the tests, now closed, and nine did not compile under `-Werror` and were rewritten).
  **The JSON Schema** (`Schema.hpp`): `jsonSchema(type, SchemaOptions{id, title})` and `jsonSchemaOf<T>()` write a draft-07
  schema as a `Value` (so `writeJson` prints it); `SchemaBuilder` is the same walk for a document with several roots (the
  snapshot's). Every struct and enum is a named entry of `definitions` (sorted, so a cycle is a `$ref` cycle), integers carry
  the exact bounds of their width, an optional is `anyOf` null or the element, an entity is an integer from 0 or `null`, an asset
  a string or `null`, a blob a base64 string, and the inspector's notes are annotations (`x-range`, `x-unit`, `x-tooltip`,
  `x-color`, `x-hidden`, `x-renamedFrom`; `readOnly` is the draft's), wrapped in an `allOf` when the field is a `$ref`. **It lets
  through more than the reader, never less**: nothing is required, unknown keys and former names pass, a `float` takes any
  number, and an integer field takes `3.0`, which the reader refuses (JSON Schema cannot tell it from `3`). Judged in the tests
  by `Tests/Support/SchemaValidator.hpp`, a validator of the subset it writes (an unknown keyword is a problem), and once by
  hand against `fastjsonschema` 2.22.2: 3,400 documents, the same verdicts on all. Tested by 15 tests (`Tests/Serialization/SchemaTests.cpp`) and, with the kept components, 158 deliberate breakages of `Schema.cpp`, `KeptComponents.cpp` and the new `Snapshot.cpp` code: 157 caught and 1 equivalent (`bits == 63` for 64 in the bound of a 64-bit integer, which wraps to the same value); the first pass found five gaps in the tests (a builder used again after `finish`, `prune` checked only by counts, entities with one kept component each, a kept component written beside the live one, a digit-led prefix in the snapshot's schema), now closed.
- **Cvars and console** (`Core/Include/Cvar/`, `Core/Src/Cvar/`, namespace `cvar`): the engine's settings, one
  `cvar::Registry` made by the application (no global) that holds named, typed values. `registry.define<T>("area.name",
  default, Meta("help text").withUnit("m").withRange(0, 10).restartOnly().asReadOnly().asHidden().unsaved())` returns a
  `Cvar<T>` handle (`T` is anything `serialization::typeOf` describes, enums included); `handle.get()` is a lock-free
  atomic read for arithmetic and enum types, and a copy under a small mutex for strings and vectors, so any thread may
  read. A name is two or more dot-separated lower case segments (letters, digits, `_`; at most 96 bytes). Everything else
  (`define`, `set`, `reset`, loading, the console) belongs to the **owner thread**, the one that made the registry
  (`ENGINE_ASSERT`; `adoptCurrentThread()` hands it over): that is a deviation from "any thread may set a cvar", chosen
  so that a change and the event that announces it stay in one order. A value lives in four **layers**, lowest first:
  `Default` (the code), `Base`, `User` (what `set` writes) and `Override` (the command line and the environment); the
  effective value is that of the highest layer that has one, and `reset(name, layer)` removes a layer's value. Text is
  read through the serialization descriptors (a bool is `true`/`false`/`1`/`0`, an enum its name, a string unquoted or in
  JSON quotes), so what a `set` accepts is what a file accepts, and the value is checked against the type and the range
  (integer bounds under 2^53) before anything changes (the message writes its numbers with `formatNumber`: `100000`,
  where `std::format` of a `double` gives `1e+05`); a value given before its cvar is defined waits and is applied by
  `define`. A **restart** cvar changes `wanted` but not `active` once `finishStartup()` has been called (`Info` shows
  both and `pendingRestart`). A change is announced as `cvar::Changed{name, pendingRestart}` on the `events::EventBus`
  the registry was given (at that bus's `dispatch()`; no bus, no event); there are no per-cvar callbacks. **Files:** a
  flat JSON-with-comments object, `{"$version": 1, "log.level": "debug"}`; `loadDocument(layer, text, LoadOptions{file,
  onlyPrefix, limits, maxEntries})` replaces that layer (the file is the layer; a name missing from it is removed, an
  unknown name waits, and `onlyPrefix` is what a mod's file will use to touch only its own names), `dumpLayer(layer)`
  writes only the values that differ from the layers below and leaves out `saved = false` cvars, and keeps the names it
  does not know, so a setting of a mod that is not installed survives. `applyAssignments("a=b;c=d")` is the command
  line's form and `applyEnvironment()` reads the variable `ENGINE_CVARS` (the log's own `ENGINE_LOG` stays the log's:
it sets the default of `log.level`); a problem is a
  line in a `Report`, never an exception. There is no file or directory handling here (the caller reads and writes the
  text, through the VFS or not). **Console** (`Console.hpp`): `execute(line)` returns `CommandResult{ok, text}`; words
  are split on spaces, tabs and line ends, an argument with spaces is in double quotes (`\"` and `\\` are the only
  escapes), a word that starts with `//` begins a comment, a line is at most 8192 bytes and commands nest at most 16
  deep. Built in: `help [name]`, `list [-a] [prefix]` (`-a` shows hidden), `get`, `set`, `reset`, `toggle`, and a bare
  cvar name shows it (`log.level`) or sets it (`log.level debug`); `addCommand(name, usage, help, handler)` adds the
  program's own. **`CoreCvars`** (`CoreCvars.hpp`) defines the first eleven, the pattern for the rest: `log.level` (live:
  applied at the next `dispatch()` through `logging::setDefaultLevel`, and the log's level names are its enum names),
  `log.keep_files` and `crash.keep_reports` (restart, 1 to 1000), `jobs.workers` (restart, 0 to 256, 0 meaning
  `JobSystem::recommendedWorkerCount()`) and `vfs.mod_max_file_size` (1 to 2^50), `vfs.mod_max_entries` (1 to 10^9),
  `vfs.mod_max_depth` (1 to 255), the limits a mod's folder is mounted with, read when it is mounted (`modLimits()`;
  the defaults are `vfs::Limits::untrusted()`), `profiler.enabled` (live, off), `profiler.capacity` (restart, 256 to
  2^24 zones a thread, 65,536; `profilerConfig()`) and `assets.mod_memory_limit` (1 MiB to 2^50, 1 GiB by default: the
  memory a mod's layer may hold in assets, read when the layer's first asset is imported) and `assets.install_budget_us`
  (live, 0 to 10^7, 0 meaning no limit and the default: the microseconds a frame's `AssetDatabase::update` may spend
  installing finished imports; `assetInstallBudget()` makes the `jobs::Budget`, and `Application::tick()` passes it).
  Each live cvar moves only what it controls when the bus dispatches. `app::Application` (next) builds the registry, loads the files and passes
  the values on to the log, the crash handler, the job system and the mods' mounts. Not there yet:
  the editor's console window and settings page, cvars declared by mods, a per-system command set, cvars that a thread
  other than the owner may write, and a binary form.
- **App** (`Core/Include/App/`, `Core/Src/App/`, namespace `app`): the engine's low-level pieces started in the right
  order and held together; headless, it knows no window and no graphics. `parseCommandLine(arguments)` reads `--cvar
  name=value` (repeatable, joined with `;` into the text `applyAssignments` reads), `--mod <folder>` (repeatable),
  `--state <folder>`, `--console`, `--help` and `-h`, each as `--name value` or `--name=value`; a value cannot start with
  `--`; the first bad argument comes back as one sentence (`std::expected`). `Application::create(Options)` starts, in
  this order: the **state folder** (`--state`, then `Options::stateDirectory`, then `platform::userStateDirectory`) and
  the **log** (a file per run in `<state>/logs`; `ENGINE_LOG` is read here, so it becomes the default of `log.level`; the
  number of files to keep is not known yet, so none is deleted until below); the **crash handler** (`<state>/crashes`,
  optional); the **base game's folder** mounted as the layer `base`, trusted (the only fatal failure: `create` returns it
  and leaves nothing installed); the **core cvars**, with the layers read lowest first (`config/cvars.json` from the base
  layer, the user's `<state>/settings.json`, the `ENGINE_CVARS` variable, then the command line), where a wrong file or
  value is a line in `startupProblems()` and on the log and never stops the start; `finishStartup`, so the restart cvars
  are read once (`log.keep_files` prunes the logs through `logging::pruneFiles`, `crash.keep_reports` installs the crash
  handler again with its number, `jobs.workers` sizes the `JobSystem`, `profiler.capacity` sizes the profiler's rings); the
  **asset database** (`assets()`, over the files and the job system, its cache in `<state>/cache/assets`, a mod's layer
  limited by `assets.mod_memory_limit`; it has no importers and has not scanned: the program adds them and calls `scan()`);
  and the **mods** of `--mod`, each mounted under its
  folder's name with `CoreCvars::modLimits()` (and, after the program's `scan`, applied to the database). The destructor undoes it in the reverse order and puts the log's default
  level and the profiler's switch back as it found them. One at a time: the log, the crash handler and the assertion handler belong to the process, so a second
  `create` is refused and says why. The thread that made it owns the cvars and the bus (`tick()` marks a frame for the profiler, looks at the memory budgets (`memory().checkBudgets()`), installs the finished imports (`assets().update()`), then does `bus.dispatch()`, where the `assets::Updated` events are delivered).
  It also owns the **memory tracker** (`memory()`, a `memory::Tracker`, the first member so that it is destroyed last):
  nothing allocates through a category yet, so it is empty until a system asks for one.
  `saveSettings()` writes the user layer, only what the user set (neither the base game's values nor this run's command
  line), to `settings.json` through a temporary file renamed over it. `runConsole(in, out)` reads lines, runs them on the
  cvar console plus `status`, `save`, `quit`, `profile` (the profiler's command, writing to `<state>/profiles`) and
  `memory [status]` (the process's memory as the system reports it, and the table of tracked categories: live, peak,
  blocks, limit and budget, with "over budget" and the count of refusals; `app::memoryCommand`) and `assets [status |
  list [prefix] | import [path] | wait | rescan | save | gc]` (the asset database: counts, the first 200 assets with
  status, version, size and the first line of an error, imports, a rescan that applies the changes, the manifest, the cache's
  garbage; `app::assetsCommand`), writes the result (an error as `error: ...`) and ticks after each line so
  that a change is in effect before the next; a line over the console's limit is refused without being kept whole.
  `mountMod(name, folder)` mounts one later, with the limits as they are then. `Game`'s `main` makes one and, with
  `--console`, runs the console on standard input. **`Options::defineCvars`** (2026-10-21, ADR 009) is a function the
  application calls right after the core's cvars are defined and before any layer is read, so that a program's own cvars (the
  `render.*` ones) take their values from `config/cvars.json`, the settings file, the environment and the command line; a restart
  cvar defined after `create` would not (tested). `Game --window` is `Game/Src/main.cpp`'s loop over `Render/` (below), not
  the application's. Not there yet: a main loop owned by the application, a name for the application
  (it is `engine` until the owner picks one), reloading the settings file while running, a build id from the build, mods'
  own cvar files.
- **`Tests/`**: one executable, `CoreTests`, built from every `.cpp` under `Tests/` (except `Tests/Dependencies/`, `Tests/Fma/` and `Tests/CrashHelper/`, which have a `main()` of their own, and `Tests/Render/`,
  `Tests/RenderGpu/` and `Tests/Editor/`, which are `Render`'s and the editor's: `RenderTests`, `RenderGpuTests` under `-DENGINE_GPU_TESTS=ON` and `EditorTests`) and registered with CTest as one entry per `TEST_CASE` (doctest). It
  mirrors the layers (`Tests/<Layer>/`, so far `Tests/ECS/`, `Tests/Events/`, `Tests/Resources/`, `Tests/Jobs/`,
  `Tests/VFS/`, `Tests/Platform/`, `Tests/Math/`, `Tests/Assert/`, `Tests/Logging/`, `Tests/Crash/`,
  `Tests/Serialization/`, `Tests/Cvar/`, `Tests/Profiler/`, `Tests/Memory/`, `Tests/Assets/`, `Tests/App/`, `Tests/Universe/`, `Tests/Gen/`, `Tests/Planet/`, `Tests/Atmosphere/`, `Tests/Stars/` and `Tests/Exposure/`; helpers the
  tests share, like a temporary folder that removes links before it removes itself, are in `Tests/Support/`, included
  as `"Support/TempDir.hpp"`, with `TempDir.cpp` for the Windows calls; it can also make a sparse file of 5 GiB, which
  takes no room; `Support/Process.hpp` runs a program and says how it ended; `Support/RandomValue.hpp` makes random
  documents, `Support/SerializationFixtures.hpp` has the described types the serialization tests share and
  `Support/CountingResource.hpp` is a `pmr` resource that counts, and can be made to refuse, for the memory tests, and
  `Support/MemoryFiles.hpp` is a file system with one trusted layer in memory, `base`, whose files a test changes with `set`
  and shows with `rescan()`, for the asset tests, and `Support/AssetFixtures.hpp` has the test importers (a shouting one
  that counts its calls, one that waits at a gate) and `Setup`, a database's whole surroundings, for the same, and
  `Support/EcsFixtures.hpp` has the described components (`Position`, `Health`, `Target`, `Chain`, `Sprite`, the marker
  `Selected`, `Label`) and a `World` that registers them all, for the ECS and reference tests, and `Support/BinaryFixtures.hpp` has the byte
  builders (`Raw`, `documentOf`, `simple`, `oneStruct`) and the described types the binary tests share, and
  `Support/SchemaValidator.hpp` is the tests' own validator for the part of JSON Schema that the generator writes, and
  `Support/DoubleDoubleReference.hpp` (a double-double arithmetic written apart from the engine's, with `sqrt`),
  `Support/PoseReference.hpp` (poses and routes through the frame tree in that arithmetic: `toRoot`, `fromRoot`, `distance`)
  and `Support/TrigVectors.hpp` (pinned arguments and values of the `double` trig functions) are the reference of the
  numeric model's tests and of spike S1) and `Support/GenFixtures.hpp` (the generation graph's documents, palettes and golden hashes) and `Support/CanaryResource.hpp` (a `pmr` resource
  that puts a byte pattern after each block it hands out, so that a write one lane past the end shows) are the generation graph's tests'. `Tests/GenFusedControl/` is a program of
  its own, like `Tests/Fma/`: the evaluator and its sources built with `-ffp-contract=fast`, run by the CTest entry `gen_evaluator_that_may_fuse_gives_other_hashes` (x86 only; exit 77 is skipped).
  `Tests/CrashHelper/` is not part of
  `CoreTests`: it is a program of its own that crashes on purpose, in thirteen ways, and the tests of `Tests/Crash/` start
  it as a child process and read the report it leaves (a test cannot crash itself). `Tests/Dependencies/doctest` is a git submodule,
  wired up in `Tests/Dependencies.cmake` the way Core's are in `Core/Dependencies.cmake` (`doctest_with_main` supplies
  `main`): only the tests link it, which is why it is not with the others in `Core/Dependencies/`. See "Testing" above
  for what is tested and how.
- **`Game/`**: the executable (`Game/CMakeLists.txt`), links `Core`, `Render` and `Editor`. Sources globbed from `Game/Src/*.cpp` (a `main` that makes an `app::Application`, registers `JsonImporter` for `.json`, `assets::TypedJsonImporter<universe::SystemFile>` for `.system.json` and `shaders::SlangImporter` for `.slang` and scans the assets; headless unless asked). `--window` opens a
  window and runs the frame loop (a Window, an Instance with the validation the cvar asks for, a Device over the surface, a
  Swapchain and a FrameLoop; each frame polls, ticks the application, acquires, clears to a colour that moves through a render graph of one raster
  pass over the imported swapchain image (the submit waits on the acquire at the stage the plan says first touches it) and presents, and
  logs the graph's text on the first frame; a minimized window skips frames and waits for events; the `render graph [text | dot]` command
  is added to the console here); `--frames N` stops after N frames; `--stress` resizes the window every 500
  frames, minimizes it every 2,000 and restores it a few dozen skipped frames later, and changes `render.present_mode` through the
  console every 3,000; at the end it logs the frames drawn and skipped, the milliseconds of CPU for a frame, the swapchains made and the
  validation messages, and **exits 1 if the validation layer said anything**; `--stress` forces the layer and its synchronization checks on (Release has `render.validation` off) and
  exits 1 at once if it cannot be loaded. These options are Game's own and are taken out before
  `app::parseCommandLine` sees the rest. Never run by the assistant: it opens a window (the owner's call, from the build's `Game`
  folder: `Game.exe --window --frames 12000 --stress`). **`--scene`** (ADR 012, coded 2026-11-15, committed as 33580ac, never run in a window) opens
  the window on `frame::Viewer` and flies a camera through `Game/Resources/scenes/demo.scene.json`: the Sun, the Earth on its Kepler orbit with its
  body turning and a surface frame, the Moon, cubes of 1, 3 and 10 m and a 4 km ground, as data (`universe::FrameEntry`) that reloads live and
  keeps the last good scene when an edit is wrong; WASD and the mouse steer, the wheel scales a speed that follows the distance to the nearest
  surface, the camera is handed from frame to frame as it flies (hysteresis 1.25), `time.*` actions run and warp the clock, and an ImGui "Scene"
  window lists the places (the star, 1 AU, the planet, the moon's beacon, the ground, the terrain); **a `terrain` entry in the scene file (ADR 014; **`SceneTerrain`'s defaults are the demo's own tile**, held to the demo's file by a check, so ticking `terrain` in the Inspector gives that tile and not a refusal) names a generator document whose tile, 192 x 192 samples
  from the demo's origin, is generated on the jobs, meshed and drawn like an object with a height ramp, and a second Inspector window edits the generator (its own history, its problems shown in the
  compiler's words, the last tile kept)**; the `engine` layer of the file system is `Render/Resources`
  (copied to `EngineResources` in a Release build). `--debug-ui` shows the debug windows from the start. **`--scene-check`** is the same logic with
  no window and no GPU (220 checks, 43 of them the terrain's, and 154 more for the planet scene, 82 of them before ADR 017's chunks, 20 of them ADR 018's edits at "On the ground" and 6 of them ADR 019's, from far out, and 45 more (419 in all) for ADR 020's atmosphere: its refusals, the camera's height and vertical at the five places, none past 1e9 m, none for a body without air, the sun's colour by its height, and 62 more (525 in all) for ADR 022's system scenes and 35 more (560 in all) for ADR 024's points and 18 more (578 in all) for ADR 025's light and 4 more (582 in all) for ADR 026's phase factor and 12 more (594 in all) for ADR 027's rings and 52 more (646 in all) for ADR 028's eclipses (`SystemCheck.cpp`: the sphere model, each scene's bodies, proxies, places, light, clock and air, the Sun's elevation at the ground, a flight to Jupiter, the refusals of `system` and `planet.body`) and 44 more (463 before them) for ADR 021's stars: the entry's refusals and its place in the Inspector, the camera's turn and the planet's horizon at the places, the exposure by place and the light meter's answers, bit for bit `skyLight`'s: the frame tree and the models through the importers, every refusal, the steering and speed law, the handover,
  the clock, a flight from 1 AU to the Moon's beacon, the generator document and its tile); it is the CTest entry `game_scene_check` (registered in the root `CMakeLists.txt`, because an
  `add_test` made before `enable_testing()` is dropped silently). Sources: `Game/Src/Scene{Data,State,View,Check}.cpp`, `Game/Src/TerrainView.{hpp,cpp}`, `Game/Src/PlanetView.{hpp,cpp}`, `Game/Src/PlanetCheck.cpp`, `Game/Src/SystemCheck.cpp`, `Game/Src/SceneBodies.{hpp,cpp}` (ADR 024) and `Game/Src/SceneEclipses.{hpp,cpp}` (ADR 028). The owner's run:
  `Game.exe --scene`; the planet's (ADR 015) is `Game.exe --scene --scene-file scenes/planet.scene.json`, the real solar system's (ADR 022) `scenes/sol.scene.json`, the alien one's `scenes/aurelia.scene.json` and an eclipse's (ADR 028) `scenes/eclipse.scene.json` (the scene file is a virtual path inside `Game/Resources/`, `demo` is the default, there is no in-app switcher, and a Ctrl+S copy in `%LOCALAPPDATA%\engine\editor\` hides the repository's edits). Owns
  `Game/Resources/` (assets, shaders, `models/cube.gltf`, `models/sphere.gltf` (the bodies' proxy), `models/checker.png`, `scenes/`, `systems/` (ADR 022's `*.system.json`), `generators/`, `textures/`). The Slang shader (`Game/Resources/Shaders/shader.slang`) gets compiled to SPIR-V at
  build time via `slangc` (found via `VULKAN_SDK`), output to `<build-dir>/Game/Shaders/slang.spv`. That step is
  guarded with `if(EXISTS ...)` (its input doesn't exist yet, so today it is skipped); the asset pipeline of the plan
  (A10) replaces it. There is no step for textures or models: nothing is copied yet.
- **`Core/Dependencies/`**: git submodules, wired up in `Core/Dependencies.cmake`:

  | Library | Folder | Version | Used for |
  |---|---|---|---|
  | glfw | `glfw` | 3.5.1 | windowing, input |
  | glm | `glm` | 1.0.3 | math |
  | Dear ImGui, docking branch | `imgui-docking/imgui` | v1.93.1-docking | editor and debug UI |
  | stb (`nothings/stb`) | `stb/stb` | tip of master (no tagged releases) | only `stb_image.h` is used |
  | tinygltf (`syoyo/tinygltf`) | `tinygltf/tinygltf` | v3.0.1 | glTF model loading |
  | Vulkan Memory Allocator (`GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator`) | `vma` | v3.5.0 | GPU memory (`Render/` only; header-only, implemented in one file, `Render/Src/RHI/VmaImplementation.cpp`) |

  They live under `Core/` (not the repo root) because they were `Core`'s first; the targets are global, and `Render/` links
  the graphics ones (GLFW, ImGui, stb, VMA) and, privately, tinygltf (the glTF importer), while `Core` links `glm` (and still `tinygltf`
  privately, a leftover that nothing uses). `imgui-docking/CMakeLists.txt`,
  `stb/CMakeLists.txt` and `tinygltf/CMakeLists.txt` are all hand-written by us — imgui-docking's because upstream ships
  none at all, the latter two because upstream's own build (stb: none exists; tinygltf: tests, a fuzzer and examples)
  isn't what we want. imgui-docking's builds core ImGui + the GLFW/Vulkan backends; stb's is just an `INTERFACE` include
  path (nothing to compile — the one `.cpp` that needs the actual `stb_image` function bodies defines
  `STB_IMAGE_IMPLEMENTATION` itself, see below); tinygltf's builds its one source file, `tiny_gltf_v3.c`, as a static
  library (with `TINYGLTF3_ENABLE_FS` on and its own stb_image support off: an image comes out as encoded bytes and the
  engine decodes it with its one stb_image).

  tinygltf version 3 is a C11 library with a plain C API (`tg3_*` functions in `tiny_gltf_v3.h`), not the header-only C++
  `tinygltf::TinyGLTF` of version 2 (the tag v2.9.7), which is what `vibe-coded`'s loader is written against: porting that
  loader means rewriting it for the C API.

## CMake wiring notes

- `find_package(Vulkan REQUIRED)` is called once, in the root `CMakeLists.txt`, before `add_subdirectory(Core)`. The
  resulting `Vulkan::Vulkan` target is therefore visible in every subdirectory added afterwards (`Core`,
  `Core/Dependencies/imgui-docking`, `Render`, ...) without repeating the call — don't re-add it there.
- `Core/CMakeLists.txt` does `include(Dependencies.cmake)` before defining the `Core` target, so the
  `glfw`/`glm`/`imgui`/`stb`/`tinygltf`/`VulkanMemoryAllocator` targets exist by the time `Core` and `Render` link against them. Build order is root → `Core`
  (→ its own dependencies) → `Render` → `Game`. `Render/CMakeLists.txt` finds `slang.h` (under `$VULKAN_SDK/Include/slang`) and defines
  `ENGINE_HAS_SLANG` for itself when it is there, asks VMA for Vulkan 1.3 only (`VMA_VULKAN_VERSION=1003000`: the oldest headers
  the engine builds with are Ubuntu 24.04's) and compiles VMA's one implementation file without our warning flags.
- Single-config generator (Ninja) is assumed throughout; there's no `$<CONFIG>`-subdirectory handling for multi-config
  generators (Visual Studio / Ninja Multi-Config) since they aren't used.
- `EngineWarnings` (root `CMakeLists.txt`) is an `INTERFACE` target carrying `-Wall -Wextra -Wpedantic -Wshadow` for
  C++. `Core`, `Render`, `Game`, `CoreTests` and `RenderTests` link it `PRIVATE`, so it applies to compiling our code and is not passed on to
  what links `Core`. The dependencies are added with `add_subdirectory(... SYSTEM)` in `Core/Dependencies.cmake`, so
  their headers are system includes and are not held to it (today none of the five warns under these flags). A new
  target of ours links `EngineWarnings` too. No `-Werror` unless `-DENGINE_WARNINGS_AS_ERRORS=ON`, which CI passes.
- `#define STB_IMAGE_IMPLEMENTATION` (which pulls in `stb_image.h`'s actual function bodies, not just declarations) lives in
  the one `.cpp` that calls into stb_image (the texture loader, `Render/Src/Textures/TextureImporter.cpp`, with only PNG, JPEG, TGA and
  BMP compiled in; the glTF importer decodes its pictures through that file's `decodeImage`). Only one TU in the
  whole program may define it, so don't add it anywhere else. tinygltf needs no such define: version 3 is built as a
  library of its own, and `TINYGLTF3_ENABLE_STB_IMAGE` stays off in it so that it never carries a second stb_image.

## VS Code

`.vscode/launch.json` needs the **CMake Tools** and **C/C++** extensions (uses
`${command:cmake.launchTargetPath}`/`${command:cmake.launchTargetDirectory}`, resolved to whatever target/kit is currently
selected in CMake Tools). It has two `cppdbg` entries, "Debug Game" and "Run Game", which are structurally identical —
`cppdbg` has no per-configuration way to skip attaching `gdb`. To actually run without a debugger: select "Run Game" and
press **Ctrl+F5** ("Run Without Debugging"), not F5 (F5 always attaches `gdb`, regardless of which entry is selected).
There's deliberately no `tasks.json` — kept minimal on purpose.

A `.clangd` config at the repo root forces C++ parsing (`-xc++`) and the right standard (`-std=gnu++26`) for any file
clangd can't match to a `compile_commands.json` entry on its own. Headers never get their own entry (only `.cpp` files
do), and clangd's default heuristic for guessing a header's flags — find a same-named `.cpp` — fails here since sources
live in a separate `Src/` tree from `Include/`. Without this, headers get misparsed as C (`class` reads as an unknown
identifier).
