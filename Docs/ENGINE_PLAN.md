# Engine plan (working title)

Draft 1, 2026-10-15. High-level scope, load-bearing decisions and phases for rebuilding the project as a general engine for
planetary-scale voxel worlds. Nothing here is code: it is what we agree on before writing any. Where it says what exists or how the code behaves, it
means `vibe-coded`, the previous implementation: `development` has only the first pieces of the data layer so far
(the ECS registry, the event bus, the resource cache, the job system, the virtual file system and the math layer, section 8.2).

Status tags used throughout:

- **[D]** decided by the project owner.
- **[P]** proposed: a leaning that still has to be validated (by a spike, a measurement, or the owner's word).
- **[?]** open: needs an answer before it can be planned.

Effort tags on features: **Y1** needed for the year-1 technical demo, **LATER** after the demo, **DLC** the interplanetary
expansion (architecture must allow it; nothing is implemented).

---

## 1. Purpose and scope

### 1.1 What this is [D]

An engine for the next kind of game the owner wants to make: games on **planetary-scale voxel worlds**, where you go from
planet to planet, generated or taken from real data, **with no loading screens and no scene change**, on **editable voxel
worlds**, with realistic systems: the real solar system (and real star systems), plus procedurally generated alien worlds.

The first game on it is a **colony / factory builder in third person**; later the player colonises other worlds of the
solar system. **Interplanetary travel is a future DLC** after release, so every decision below has to leave room for it.

Machines and trains are meant to feel like those of the **Create mod for Minecraft** (the owner's wish, 2026-10-15; to be examined, section 5.2): machines built from
visible moving parts, structures built from blocks that move as one thing, trains on curved tracks. Create is itself a mod,
so what the engine owes is the primitives it stands on (section 5.2); the content is the game layer or a mod.

### 1.2 Year 1 [D]

Year 1 builds the **engine**. Gameplay depth is explicitly not the goal. It ends with a **technical demo** (section 3); if
it gets support, the project goes all in.

### 1.3 Non-goals [D unless noted]

- Multiplayer (no network replication, no determinism-for-the-network requirement).
- Consoles and mobile. Targets are Windows and Linux.
- Gameplay depth, balance, story, content volume.
- The interplanetary game itself (DLC), a whole galaxy, and star systems beyond a handful in year 1 **[P]**.
- Authoring tools for art (modelling, animation, painting): the engine imports glTF/PNG/etc. from the usual tools **[P]**.

---

## 2. Pillars and tie-breakers

When two goals conflict, the lower number wins. **[P]** (the owner's own ranking should replace this one).

1. **Seamless.** No loading screens, no scene changes, from orbit to the ground and from planet to planet.
2. **Editable voxel worlds.** What the player changes is saved and stays changed, at any place on a planet.
3. **Multithreaded and measured.** Every frame and every simulation step is designed for many cores, and every claim of
   speed is measured (`vibe-coded` already worked this way: hashes before and after, benchmark flights).
4. **Live iteration.** Shaders, textures, models, data, generation parameters and (within limits) code change while the game runs.
5. **Moddable.** What a modder can do is a designed surface (an API with a version), not an accident.
6. **Modern graphics.** Newest Vulkan features where they pay, with fallbacks only where they are cheap.
7. **Solid foundations.** Tests, docs and decisions on record, so that year 2 is not spent paying back year 1.

---

## 3. The year-1 technical demo [P]

What it has to show, in about five minutes, on a machine of the reference class (section 3.1):

1. Start in orbit of a real body (data from NASA: ephemerides, elevation maps), atmosphere and stars rendered.
2. **Descend to the ground without any loading** and without visible precision jitter.
3. **Dig and build** on the surface; leave; come back; the edits are there and the save is small.
4. Open the in-engine **editor** and change the generation parameters of an alien world; it regenerates in front of you.
5. **Edit a shader** and a texture in an external editor and see them change live.
6. **Load a mod** (a new block, a building, a UI panel, an automation script) while the game runs.
7. Show the **profiler**: the work spread over the machine's cores, with frame-time budgets met.
8. A third-person character walking on the curved surface, a small factory simulated in a region, a road and a rail laid
   freely (curves, any angle) over the hills with something running on each (one of them a carriage built from blocks),
   ambient audio.

### 3.1 Reference machines [P]

- Low: the RTX 3050 Ti laptop (4 GB VRAM: it already ran out of memory with ray-traced reflections).
- High: the RTX 3060 Ti desktop, 2560x1440.

Budgets to settle in phase 0: frame time at each (60 fps is the floor), no frame longer than X ms during the descent,
memory ceilings for RAM and VRAM, and a time-to-first-frame.

---

## 4. Architecture overview [P]

Layers, each depending only on the ones above it (a lower layer never includes a higher one):

```
 L0  Platform & Core      memory, jobs, log, profiler, cvars, filesystem/VFS, math (double + fixed),
                          reflection & serialization, test harness           (no Vulkan, no window)
 L1  Engine services      asset database + hot reload, ECS, events, input actions, localization,
                          scripting host, audio, physics
 L2  Render               RHI (thin Vulkan layer), render graph, shader pipeline, passes, upscalers, HDR
 L3  Universe & World     reference frames, bodies, orbits, time, terrain streaming, voxel storage,
                          meshing, generation graphs, simulation framework (regions, sim-LOD)
 L4  Editor & tools       dockable editor, inspectors, generator-graph editor, profiler views, console
                          (a separate module: the shipped game can leave it out)
 L5  Game                 the colony/factory game, and the mod API surface it exposes
```

Rules:

- The engine knows nothing about factories, belts or recipes: those are L5 and mods.
- **Everything the editor, the save system, the mods and the hot reload touch goes through reflection and serialization**
  (L0), so the four share one description of the data instead of four.
- Plain headers and `.cpp` files, no C++20 modules (measured: 75 s vs 10 s clean build, see CLAUDE.md). Toolchain stays
  clang + Ninja on Windows and Linux.
- Per-frame orchestration lives in one place (the render graph and the frame scheduler); resources belong to whoever needs
  only their own state (the principles already in CLAUDE.md carry over).

---

## 5. Load-bearing decisions

These cannot be changed cheaply later. Each gets a short decision record (`Docs/adr/NNN-name.md`: question, options,
measurements, decision) before code depends on it. "Settle by" says what turns a leaning into a decision.

| ID | Question | Leaning [P] | Settle by |
|---|---|---|---|
| A1 | **Numeric model.** float32 at 6,371 km from the origin is 0.5 m of resolution; at 1 AU it is ~16 km. | Positions of frames in `double`; everything near the camera relative to its own frame in `float32`; render camera-relative with reverse-Z. Integer (64-bit) coordinates for voxels within a planet's frame. | Spike S1 |
| A2 | **Planet surface representation.** One cube-sphere voxel grid vs. local voxel grids on the tangent plane, under a far field. | **[D]** no voxel LOD (the owner: voxel LODs did not look good). Procedural base *function* + a **sparse overlay of edits**; exact voxel geometry near the player, and for the rest the far-terrain model `vibe-coded` already has (tiles sampled from the generator, the chunks dissolving into them), generalised to a sphere. How the voxels' grid maps onto the sphere is still **[P]**. | Spike S2 |
| A3 | **What a voxel looks like.** Cubic blocks (what `vibe-coded` has: tiles, greedy meshing) vs. smooth (SDF) vs. cubic near and smooth far. | **[D]** cubic blocks (2026-10-15): the generator, the mesher and the block content carry over. Block size **[D]** 1 m (2026-10-15), with partial-height shapes (slabs, ramps) for finer steps; reopened only if spike S7 or S8 shows it is a problem (saves and content depend on it). What must not be grid-bound (roads, rails, belts, buildings) is free-form and sits beside the blocks: see A13. | Owner (block size) |
| A4 | **Threading model.** | Job system with priorities, written 2026-10-16 from `vibe-coded`'s thread pool (section 8.2): shared queues, not work stealing (spike S3, 2026-10-18, found no contention at the size of real jobs: section 8.1; `vibe-coded`'s pool had none either), waits that help, and a `parallelFor` whose pieces never depend on the thread count. S3's rule for the grain: one `submit` for a job of about 50 microseconds or more (a chunk's mesh), finer work as `parallelFor` pieces. Still to come: a task graph per frame, a render thread fed by immutable frame packets, streaming, generation and meshing as background jobs, and no shared mutable state without an owner. | Spike S3, done 2026-10-18 (section 8.1): the leaning holds; the owner's word makes it **[D]** |
| A5 | **Simulation model.** | Data-oriented ECS (one sparse set per component type), fixed-step simulation decoupled from rendering, split into **regions** that can run at full detail, at reduced detail, or be fast-forwarded analytically while nobody looks at them. This is what lets factories on other planets keep producing in the DLC. The storage is the plain sparse-set registry written on 2026-10-16 (`Core/Include/ECS/`, section 8.2); this row said "archetypes" until 2026-10-19, when it was corrected to the code (`Docs/adr/006-world-snapshots.md`, decision 2): archetypes stay an option behind the same API, **[P]** to be decided by a measurement once real systems exist (many entities, views of three or four types, components added and removed every frame). Components are also reachable by name (`ecs::ComponentRegistry`), saved and loaded as snapshots, and changed during a walk through a deferred `ecs::CommandBuffer`. | Prototype in phase 6 |
| A6 | **Scripting and mod language; what "hot code" means.** | Two tiers: engine and game core in C++ (a game-logic module reloadable in development builds), everything a modder touches in a sandboxed script language (Luau or Lua 5.4; WASM as the alternative), reloadable live. Security (no native code from mods, a capability API, budgets, what a mod may touch): `Docs/adr/001-modding-security.md`, **[P]** until the owner answers its three questions. | Spikes S4, S5; the owner (ADR 001) |
| A7 | **Game UI framework** (ImGui stays for editor and debug). | A retained, themable, localizable, controller-navigable UI that mods can extend with documents and scripts (RmlUi is the candidate to evaluate). | Spike S6 |
| A8 | **Render baseline.** | Vulkan 1.3 (1.4 where present), dynamic rendering, synchronization2, timeline semaphores, buffer device address, bindless; ray queries and mesh shaders optional. GPU floor to be decided from the reference machines. | Phase 2 |
| A9 | **Physics and character on a sphere.** | A multithreaded library with double-precision support (Jolt is the candidate); a character controller with a variable "up" (gravity toward the body's centre). | Spike in phase 6 |
| A10 | **Asset pipeline and virtual filesystem.** | Source assets imported into a cooked cache (stable ids, dependency graph, content hashes); a VFS where a mod's files overlay the base game's. **[D]** (the owner, 2026-10-16) mods are folders in year 1, and a mod can add files and replace the base game's but never delete one. **[D]** (the owner, 2026-10-18, "code it" after the proposal) an asset's id is a hash of its virtual path (not a GUID in a sidecar), and the cooked cache lives in the state folder. The VFS and the asset database exist, and the resource cache reloads from it (section 8.2, `Docs/adr/005-assets.md`, **[P]**); importers for images, models and shaders wait for phase 2, and so do dependencies between assets and a packed cache. | Phase 1 |
| A11 | **Save format.** | Versioned, chunked, compressed (zstd), edits as deltas over the procedural base, mod data namespaced, loads with missing mods reported not crashed. | Phase 5 |
| A12 | **Time.** | One universe clock (`double` seconds since an epoch) with a time scale; orbits and rotations are analytic functions of it (Kepler elements, no N-body), so time warp is free and deterministic. | Spike S1 |
| A13 | **Free-form roads, rails and other linear infrastructure.** Any angle, real curves, slopes, bridges and tunnels, not the grid's right-angle "L" turns; belts, pipes and power lines are the same problem. | **[D]** free-form (owner, 2026-10-15; the same call as the 2026-10-07 one that structures are free-form). **[P]** how: a network of nodes and spline edges with typed profiles (cross-section, width, minimum radius, maximum slope, clearance) given as data that a mod can add, ports to connect, free placement with optional snapping, and the terrain interaction chosen per edge: follow, fill and cut (block edits under it), bridge, tunnel. | Spike S7 |
| A14 | **Moving structures.** Carriages, ships, lifts: anything the player builds from blocks that then moves and turns as one thing (Create's contraptions). | **[P]** the owner wants it (2026-10-15) and says it has to be examined before it is committed (spike S8). Proposal: a moving structure is a small voxel volume with its own frame (position, orientation, velocity) in the reference-frame hierarchy (A1): meshed once and moved by transform, with collision against the world's blocks and other structures, its own lighting, and *assemble / disassemble* (world blocks to structure and back) as the only operations that remesh. A train is such a structure on bogeys that follow a path edge (A13). | Spike S8 |
| A16 | **Determinism.** What must come out bit for bit the same, and where. | **[D]** the same numbers on every machine, operating system, compiler setting and thread count, for deterministic code: generation, noise, CPU meshing, the fixed-step simulation, hashing, random numbers, anything saved or hashed (the owner, 2026-10-16). Because the base world is regenerated from a function and a save holds only the edits (A2, A11). **[P]** how: only exact float operations, none of the C library's math functions (our own `exp`, `pow`... in `math::`), no fused multiply-add (`-ffp-contract=off`), fixed-order sums, fixed-width integers, our own hash and random numbers; the CPU result is the truth and a GPU evaluation of the generation graph is a preview. Measured: fusing changes 26.5% of `a*b+c` results when FMA is on, and the C library's `expf`/`powf` differ from the correctly rounded value on about 1 input in 11,000. See `Docs/adr/002-determinism.md` | The first golden hashes passing on both operating systems in CI, at 0, 1, 4 and 16 threads |
| A15 | **Block shapes, models and block entities.** What a block can be besides a cube: slabs, stairs, shafts, cogwheels, a press head, in 24 orientations; blocks that hold state and animate. | **[P]** a block type has a shape (cube, partial, or a custom model from glTF) and optional entity data in packed ECS storage (never an object per block). Animated parts are instanced and driven by the clock: a rotating shaft's angle is its phase plus speed times time, so it costs nothing between changes of its network's speed (the particles' trick). | Phase 5 |
| A17 | **Describing data: reflection and serialization.** How the engine knows what is inside its data (names, types, ranges, versions) and writes it to text and to binary, for the editor, saves, mods, hot reload and scripts at once. | **[P]**, with the text half written 2026-10-17 (section 8.2). The three questions of the ADR were taken as answered with its recommendations when the owner said "code it": text as JSON with comments **[D]**, data of a mod that is not installed kept as opaque `Value`s and written back (mod-namespaced data only) **[D]**, macros on clang until it has reflection **[D]**. Flat runtime descriptors made by a few macros (2.2 ms of compiling per eight-field type, measured on the real code, against 47 to 92 for tables of member pointers); C++26 reflection later, when our compiler has it (clang 22.1.8 has none; GCC 16.1 has it and produced the very same descriptors in a probe). One non-template walker; text as JSON with comments through a `Value` tree, with a parser of our own and limits (written); binary with a schema table in each file and fields matched by name, so most changes need no migration (written 2026-10-20: one spelling for each value, read through the same `Value` step as text, a blob kind for bytes); the same bytes everywhere (A16). `Docs/adr/003-reflection-and-serialization.md`. | The binary form of the world and of the cooked cache, which use the format (phase 5, with the saves); getting and setting a value by path (phase 3, with the inspector and undo); the walker's speed on bulk data |

### 5.0 Cubic blocks for the ground, free-form for what is built on it [D]

The ground and the player's block constructions are **cubic blocks** (decided 2026-10-15). Roads, rails and the other
networks are **not** forced onto that grid: a road may run at any angle and turn in a real curve. That asks for a kind of
object the engine must own, not the game (A13):

- **A path network**: nodes (junctions, ends) and edges that are splines (curvature and slope limited by the edge's
  profile). The profile (cross-section mesh, width, minimum radius, maximum grade, clearance, what may cross it) is *data*, so
  a road, a rail, a belt, a pipe and a power line are the same system with different profiles, and a mod adds one by
  writing a profile.
- **Terrain interaction is a choice per edge**, because a smooth surface over stepped blocks needs a rule: *follow* (the
  surface hugs the ground within its grade), *fill and cut* (block edits under and beside it, so there is solid ground and
  no gap), *bridge*, *tunnel*. The road's own surface is a mesh generated along the spline, so the steps of the blocks
  under it do not show on it.
- **Things that move on it** (trains, cars, items on a belt) are a position along an edge, not a 3D body: cheap to
  simulate in bulk, and they can be fast-forwarded when nobody looks (A5).
- **Placement** uses the free-form rules already decided (any position and angle; snapping is a toggle), with overlap
  tests against the blocks and the other networks.
- **Saved** as nodes and control points, not as blocks.

### 5.1 No voxel LOD: exact voxels near, the far-terrain model far [D]

The project rejected chunk LOD (built, then removed on 2026-09-25), and a planet seen from orbit cannot be exact voxel
geometry anyway (10^21 voxels at 1 m). The owner's answer (2026-10-15): **a model like the far terrain the game has is fine;
voxel LODs did not look good.** So there are two representations and no levels of voxel detail between them:

- **Near:** exact voxel chunks, as in `vibe-coded`, with the generator's function as the base and the player's edits over it.
- **Far:** tiles of terrain sampled from the same generator (`vibe-coded`'s `WorldGenerator::sampleFar()`: height, water, colour per
  column), with the chunks dissolving into them at the edge of the loaded world (alpha to coverage, built in `vibe-coded`).

What this asks of the engine, and what it cannot do:

- The generator must offer a cheap *far sample* next to the exact one, and the two must agree (in `vibe-coded`: within 0.5 block of the
  voxel top for ~99% of land columns; the tile's surface block agrees in 94-98%). On a sphere the tiles are a quadtree per
  cube face instead of a flat grid.
- **Edits are invisible in the far field.** `vibe-coded`'s far terrain comes from the generator alone (nothing in it knows about
  edits), so a crater, a levelled colony or a tunnel through a hill shows only where the chunks are loaded. From orbit a
  colony would not be there. The plan needs a coarse per-tile summary of edits (a height and colour delta, a "built-up"
  mark) to be seen from far away. **[P]**, to settle in spike S2.
- A heightfield cannot show caves, overhangs or arches: they exist only in the near field (the same as in `vibe-coded`).

### 5.2 Machines and trains in the manner of Create [P: to be examined]

What Create is, in terms of what the engine must provide:

| Create | Engine primitive |
|---|---|
| Machines built from visible parts (shafts, cogwheels, belts, presses, funnels) | Block shapes and custom block models; block entities with animated parts (A15) |
| Rotational power with speed and stress, carried along adjacent parts | The block adjacency graph and a fixed-step network solver (a library of the game layer); animation by the clock |
| Contraptions: structures assembled from blocks that move and rotate as one | Moving structures (A14) |
| Trains: carriages built from blocks on bogeys, on curved tracks, with signals, stations and schedules | Moving structures on path edges (A13 + A14); signals and schedules are game layer |
| Items carried physically by belts, funnels, arms | Items as positions along path edges (A13), drawn instanced |

Scope for year 1: **the primitives, not Create's content**. One moving structure assembled from blocks, a carriage of it
running on a curved rail, a shaft and a cogwheel spinning from a network: enough to prove the engine could host something
like Create as a mod. Signals, schedules, a stress simulation and the machines themselves are the game layer, later.

Consequence for an older decision: on 2026-10-07 machines were decided to be whole glTF models, not blocky meshes. That
stays possible (a block can be a big custom model, a smelter), but the default shifts to machines **assembled from parts**;
both are the same primitive, a block with a model.

Hard parts, honestly: everything in `vibe-coded`'s renderer assumes a static world in world space (chunk meshes, the
ray-tracing structures, the kept shadow casters, the GPU culling table, the occlusion picture); a moving voxel body needs
collision against the world and other bodies, lighting that changes as it moves through lit and shadowed ground, saving
while it moves, and a frame that may itself be on a rotating planet.

---

## 6. Checklist by area

The list that exists so that nothing basic is forgotten. Each item has a tag; the order inside an area is not a schedule.

### 6.1 Core (L0)

- Build system, CI on Windows and Linux, warnings policy, sanitizers where the toolchain has them. **Y1** (CI workflow
  written, run only on a merge into `master`: section 8.2; its first run, on a throwaway branch on 2026-10-19, is green.)
- Logging and assertions (written: a global log with channels, sinks and a file per run, and `ENGINE_ASSERT` / `ENGINE_CHECK` with stack traces). **Y1**
- Crash handling (written: a crash leaves a folder with a text report, the stack and the last log lines, and on Windows a small minidump; the newest 10 are kept; **nothing is uploaded [D, 2026-10-16: no network for the moment]**; the Linux half runs in CI since 2026-10-19). **Y1**
- Configuration and cvars, command console. **Y1** (written: one registry owned by the application, typed handles that
  read without a lock, four layers (code default, base, user, command line), values checked against the type and its
  range, restart-only cvars, saved to and loaded from a JSON-with-comments document, `ENGINE_CVARS` and a
  `name=value;...` list for the command line, a change announced on the event bus, a console that turns a line of text
  into a read or a write; the first nine cvars cover the log level, the files and reports kept, the number of job
  workers, the VFS limits for mods and the profiler's switch and ring size. To do: the editor's console window and settings page, which ask the registry for
  names, ranges and tooltips; cvars that a mod declares; a command for each system as it appears.)
- Application skeleton: start-up in the right order, the layers of settings read from files, the environment and the
  command line, a console. **Y1** (written, headless: `app::Application` starts the log, the crash handler, the base
  game's files, the core cvars and the job system, mounts the mods of `--mod`, saves the user's settings through a
  temporary file, and runs the console on any stream; `Game`'s `main` makes one. To do: the main loop and the window
  (phase 2), reloading the settings file while running, a name for the application, the build id.)
- Memory: arenas and per-frame allocators, tracked allocation categories. **Y1** (written, ADR 004: `memory::Category`,
  a `pmr` resource that counts bytes and blocks in sharded atomics, with an exact limit for what a mod may hold and a
  soft budget (a warning, once for each crossing) for the engine's own; `Tracker`, the application's table of them, with
  a leak warning when it goes; `Arena` and the per-thread scratch arena with `ScratchScope`; the `memory` console
  command; the process's own figure from the system. **No replacement of the global `operator new`** **[D]**. A
  limited category is meant for rare, large allocations: 700 ns a pair with 16 threads, against 52 for `malloc`. To do:
  per-frame generations (phase 2), the profiler's counters, a thread check for the arena, and a consumer: nothing
  allocates through a category yet.)
- Job system (priorities, helping waits, fixed-piece parallel for: written; task graph and per-frame budgets: to do; work
  stealing: spike S3 did not ask for it). **Y1**
- Profiler: CPU zones and GPU timestamps, exported (`vibe-coded`'s CSV logs and sampler carry over; evaluate Tracy). **Y1**
  (CPU half written: zones in a ring for each thread, frames, every job a zone, a text summary and a Chrome trace that
  Perfetto opens, a `profile` console command and two cvars; 49 ns a zone, the clock being nearly all of it. Own recorder,
  not Tracy **[P]**. To do: GPU timestamps (phase 2), a view in the editor, a cheaper clock, counters, links between a
  submit and its job.)
- Math: float, double and fixed types; counter-based deterministic RNG; hashing; noise. **Y1** (written: integer helpers,
  hashing with xxHash64, counter-based random numbers and a normal distribution, `exp`/`exp2`/`log2`/`log`/`pow` and
  `sin`/`cos`/`atan2` (every finite float) for `float` with the same bits everywhere, gradient noise on a `double`
  position; the rules and the evidence are in `Docs/adr/002-determinism.md`, A16. To do: `tan`/`asin`/`acos`, `double`
  versions; fixed-point types wait for spike S1.)
- Reflection and serialization (binary and text), versioning of data. **Y1** (`Docs/adr/003-reflection-and-serialization.md`, A17: flat descriptors from macros, one walker, JSON with comments and a schema-carrying binary format; C++26 reflection when the toolchain has it. **Written:** the descriptors, the `Value` tree, the JSON parser and writer, the typed conversion with versions, former names and migrations, and the registry; the `Entity` and `Asset` kinds came with ADR 006, so a component can hold an entity or an asset path. **Written 2026-10-20:** the binary format with its schema table, strict (one spelling for each value) and read through the `Value` step, and the blob kind (`std::vector<std::uint8_t>`, base64 in text). **Not written:** the JSON Schema generator, access by path, types declared by mods at run time.)
- Virtual filesystem with mod overlay (layers, an exact-case index, changes seen through all the layers, folders
  confined, polling file watching: written; archive sources, writing, native file watchers: to do). **Y1**
- Test harness: unit tests, golden hashes (what `cpu_check` does, generalised), image regression on frozen poses. **Y1**

### 6.2 Assets and live iteration (L1)

- Asset database: ids, dependencies, import settings, cache. **Y1** (written, ADR 005: an asset's id is the hash of its
  virtual path **[D]** (not a GUID), the cooked cache is in the state folder **[D]**, import settings are a sidecar
  `<file>.meta`, a dependency is a file, a manifest makes a warm start cheap, a broken edit keeps the last good result,
  a mod's layer has a memory limit. To do: importers for images, models and shaders (phase 2), dependencies between
  assets' cooked results, a packed cache (a cold import is bound by Windows' file creation, about 1,300 files a second),
  a cap on the cache's size. The resource cache is connected to it (`assets::AssetResources<T>`: a resource reloads in
  place when its file changes, ADR 005 section I); no system owns data made from files yet.)
- Hot reload of shaders (Slang to SPIR-V, pipelines rebuilt), textures, models, materials, data files. **Y1**
- Texture pipeline: BCn/KTX2, mip generation, streaming of textures. **Y1**
- glTF 2.0 import (in `vibe-coded`), skeletal animation data. **Y1** (animation for the character)
- Hot reload of generation graphs and mod data. **Y1**
- Hot reload of C++ game logic in development builds (Windows DLL locking and Linux `.so` handled; state lives in the ECS). **LATER** unless spike S4 says it is cheap.

### 6.3 Rendering (L2)

- RHI and render graph with automatic barriers and transient resources. **Y1**
- GPU-driven rendering: culling and indirect draws (in `vibe-coded` for chunks, to be generalised). **Y1**
- Reverse-Z, camera-relative rendering, large-world safe shaders. **Y1**
- Atmosphere from space to ground: precomputed multiple scattering, per-body composition parameters; sky and aerial perspective. **Y1**
- Far terrain on a sphere (tiles sampled from the generator, as `vibe-coded`'s far terrain does), blended into the exact voxel
  near field; no voxel LOD (section 5.1). **Y1**
- Edits seen from far away: a coarse per-tile summary so that a colony or a crater shows from orbit. **Y1**
- Stars and the night sky from real catalogues. **Y1**
- Shadows: cascaded maps plus ray-queried where available (in `vibe-coded`). **Y1**
- Water and oceans on spheres, volumetric clouds. **LATER**
- Upscalers (DLSS, XeSS, FSR 1/3, built-in temporal) and HDR output (in `vibe-coded`: port). **Y1**
- Particles (stateless emitters in `vibe-coded`: port), decals, vegetation instancing. **LATER**
- Global illumination suited to voxel worlds (probes / voxel cone). **LATER**
- Debug rendering, GPU profiler views, wireframe and overdraw views. **Y1**

### 6.4 Universe and world (L3)

- Reference-frame hierarchy: galaxy region, star system, body, surface. **Y1**
- Orbit propagation (Kepler elements, hierarchical), body rotation, time warp. **Y1**
- Body database: real data (JPL/NASA) for the solar system; procedural description for alien bodies. **Y1** (Sol + one alien body)
- Planet generation from physical parameters (mass, radius, flux, composition, tectonic seed) feeding the climate and the
  biomes; generation as a graph of nodes evaluated on CPU and GPU, deterministic by seed. **Y1** (bit-identical on
  the CPU, which is the truth; a GPU evaluation can only be a preview: A16.)
- Real elevation data as the large-scale shape, amplified procedurally to 1 m detail. **Y1** (one body)
- Voxel storage: sparse overlay over the procedural base, chunked, streamed by distance and screen-space error. **Y1**
- Block shapes (cube, partial, custom model, 24 orientations) and block entities in packed storage, with animated instanced
  parts (A15). **Y1**
- Meshing and streaming of near field (the mesher and generator carry over as algorithms). **Y1**
- Other star systems from catalogues, travel between them. **DLC**
- Interplanetary transfers, orbital mechanics for vehicles. **DLC**

### 6.5 Simulation (L3)

- Fixed-step simulation, regions with levels of detail, analytic fast-forward. **Y1** (framework) / **DLC** (many planets)
- ECS with parallel systems and a defined ordering. **Y1** (**Written:** the registry, components by name, snapshots that save and load a world, a deferred command buffer: ADR 006. **Not written:** parallel systems, their ordering, hooks on a component being added or removed.)
- Spatial queries (voxel occupancy, adjacency, free-form object placement). **Y1**
- Moving structures (A14): own frame, meshed once, collision, lighting, assemble / disassemble, save. **Y1** (one structure
  and one carriage); assembly tools and contraption-style joints (bearings, pistons, gantries) **LATER**
- Kinetic networks (rotation, speed, stress) over the block adjacency graph. **LATER** (game layer or a mod)
- Path networks (A13): spline edges and junctions with typed profiles, free placement, terrain interaction (follow, fill and
  cut, bridge, tunnel), meshes generated along the splines, things that move along an edge. **Y1** (the kit and one road and
  one rail profile); trains, traffic and signalling **LATER**
- Factory/logistics kit (belts, ports, recipes, power) as a library on top, not in the engine core; belts are a profile of
  the path networks. **LATER**

### 6.6 Physics, character, audio

- Rigid bodies and a character controller with variable gravity; double-precision worlds. **Y1** (character) 
- Third-person camera and build camera. **Y1**
- Pathfinding for drones and characters. **LATER**
- Audio: mixer, 3D positioning, streaming, "no sound in vacuum" as a rule the atmosphere drives (`vibe-coded` has no audio). **Y1** (basics)

### 6.7 UI and menus

- Game UI framework (see A7): HUD, main menu, settings, saves, mod manager, loading of nothing (there are no loading screens). **Y1**
- Input actions and rebinding, gamepad (in `vibe-coded`: port), text scaling, colour-blind modes, localization (in `vibe-coded`: port). **Y1**

### 6.8 Editor and tools (L4)

- Docking editor, scene and world inspector from reflection, undo/redo, gizmos. **Y1**
- Generation-graph editor with live preview on the planet. **Y1**
- Asset browser, material view, shader error overlay, profiler and memory views, console. **Y1**
- Benchmark and screenshot harness (in `vibe-coded`: port the ideas). **Y1**

### 6.9 Modding

- Mod manifest: id, version, dependencies, engine API version, load order, conflicts. **Y1**
- Data prototypes (blocks, items, buildings, recipes, planets, generation nodes) loaded from files with patching. **Y1**
- Script API: versioned, sandboxed (no raw OS or file access), CPU-time budget per mod per frame. **Y1** (v0). The
  rules are in `Docs/adr/001-modding-security.md`.
- UI mods (documents + scripts), automation mods (scripts reading and commanding the simulation), world-generation mods
  (nodes and graphs). **Y1** (one of each in the demo)
- Mod manager, sharing and workshop integration. **LATER**
- SDK: documentation, templates, sample mods, a way to validate a mod. **Y1** (minimal)

### 6.10 Quality, packaging, process

- Automated tests in CI on both platforms, fuzzing of the loaders (glTF, saves, mod data). **Y1**
- Validation layers in debug, GPU-assisted checks in a nightly job. **Y1**
- Packaging for Windows and Linux, third-party licence audit (`vibe-coded` already ships `licenses/`). **LATER**
- Architecture docs, decision records, a mod SDK site. **Y1**

---

## 7. What carries over from `vibe-coded`

| Piece | Fate |
|---|---|
| Shaders: PBR, sky, water, swell, caustics, particles, HDR, lamps | Port, adapting to the new large-world conventions |
| Upscaler backends (`TemporalBackend`, DLSS/XeSS/FSR 3, built-in temporal, FSR 1), HDR output | Port |
| Job pool, profiler tools (`PerformanceLog`, `sampler`, `threadcycles`), `cpu_check` idea | Port, generalised |
| Localization, key bindings, gamepad mapping, settings persistence | Port |
| glTF loading, texture loading, PBR material model | Port |
| World generator and biomes, mesher, cave-visibility search | Port as algorithms onto the new world representation |
| Ray-tracing structure management, GPU culling and draws, shadow casters' kept regions | Reference: re-derive for the new render graph |
| Renderer orchestration, `Engine` loop, `World`, `Props`, `Factory`, `Content` (INI) | Reference only: rewritten (they assume a flat, float32 world and cubic blocks) |
| The factory game itself (machines, belts, objectives, demo) | Set aside; becomes the first game on the engine later, as a mod-like content layer |

The `vibe-coded` branch stays as the reference implementation, as `tutorial` is for the classic tutorial.

---

## 8. Phases [P]

Each phase ends with something that runs and is measured. Sizes are rough (months of one developer working with Claude,
plus or minus half) and only say how the weight is distributed: they are not a calendar.

| # | Phase | Contents | Exit criterion | Size |
|---|---|---|---|---|
| 0 | Scope and spikes | This document accepted; decision records A1 to A15 started; spikes S1 to S8; budgets; work on the `development` branch (reset from `master`) | Decisions that depend on measurements are settled | 1 |
| 1 | Foundation, no graphics | L0 and the data layer: jobs, memory, logging, profiler, cvars, VFS, asset database, reflection, serialization, ECS, tests, CI | A headless multithreaded run produces reproducible hashes in CI on both OSes. **Met 2026-10-20** (section 8.2, the row after spike S3) | 1.5 |
| 2 | Graphics foundation | Window, input, RHI, render graph, shader and texture pipeline, hot reload, debug UI, GPU profiler | A test scene reloads shader, texture and model live; the frame graph is visible | 1.5 |
| 3 | Editor and data model | Inspector from reflection, undo/redo, console, settings, localization; generation graph v1 with live preview | Change a parameter, see the terrain regenerate without a restart | 1.5 |
| 4 | Universe and planets | Frames, orbits, time, stars, atmosphere, planetary terrain LOD | Descent from orbit to the ground with no loading and no jitter | 1.5 |
| 5 | Voxel world at planet scale | Sparse edit overlay, local grids, meshing, streaming, saves; block shapes and entities (A15); port generator and mesher | Dig and build anywhere on a planet; save is small; reload restores it; a spinning shaft from a block entity | 2.5 |
| 6 | Simulation, character, audio, paths, moving structures | Fixed-step regions with sim-LOD, character controller on a sphere, physics, audio basics, the path-network kit (A13), moving block structures (A14) | Walk on the curved surface; a factory region simulated on many cores; a road and a rail at any angle with a vehicle on each, one of them a carriage built from blocks | 3 |
| 7 | Mods and game UI | Manifest, VFS overlay, data prototypes, script API v0, UI framework, mod manager | A mod written outside the repo adds a block, a building, a UI panel and an automation script, loaded live | 1.5 |
| 8 | Demo hardening | Budgets, stability, docs, packaging on both OSes, capture | The demo of section 3 runs on both reference machines | 1 |

Total about 15 months by these sizes (about 13.5 without the moving structures and block entities, A14 and A15, which are
still to be examined), which is already over a year: the cut order if time runs short is **audio depth,
number of real bodies, depth of the UI mods, Linux packaging polish**, in that order. Phases 4 and 5 may swap or overlap
once spike S2 is done.

### 8.1 Spikes (throwaway; each answers one question) [P]

| # | Question | Done when |
|---|---|---|
| S1 | Do frames + double + camera-relative rendering give a jitter-free move from 1 AU to 1 m above a surface? | A flight with no visible jitter, z-fighting or time-warp drift |
| S2 | How does the far-terrain model generalise to a sphere, and how do the voxels' grid, the dissolve and the edits' summary sit on it (A2)? | A descent from orbit to ground over an edited area, measured for frame time, seams, memory and what the far field shows of the edits |
| S3 | Does the threading model (A4) scale, and are generation and meshing deterministic across thread counts? | Same hashes at 1, 4 and 16 threads; scaling curve. **Done 2026-10-18** (below) |
| S4 | What does hot reload of C++ cost to build and to keep working (A6)? | Edit, rebuild and see the change in under N seconds on Windows, with state preserved |
| S5 | Which script runtime (Luau, Lua, WASM) for mods (A6)? | Binding cost, sandbox, per-frame budget and hot reload compared on the same small mod, and the security criteria of ADR 001: its record of sandbox escapes, a budget the script cannot disable, a memory cap, no bytecode loading, and how small the surface to remove is |
| S6 | Which game UI framework (A7)? | The same HUD panel built in the candidates, with localization and gamepad navigation |
| S7 | Can a spline network be laid over cubic terrain and look and behave right (A13)? | A rail and a road at arbitrary angles over hilly terrain, with embankments and a bridge, a vehicle on each, no gaps; save and reload |
| S8 | Can a block-built structure move as one thing over the world (A14): meshing, collision, lighting, ray-traced shadows, saving? | A 1,000-block carriage on a curved rail through lit and shadowed ground, colliding with the terrain, assembled and disassembled in place, at 60 fps; save and reload while it moves |

**S3 result (2026-10-18): the threading model scales, and the hashes were the same everywhere it was run.**

What ran: `Spikes/S3/` (`spike_s3`; off by default, `-DENGINE_BUILD_SPIKES=ON`; a full report takes 40 s in Release). A terrain
slice on `math::noise` (a height field with a sea, beaches, mountains with snow, caves and plants) and the real chunk mesher of
`vibe-coded` (vendored in `Spikes/S3/Reference/`, with a land tint sampler), 33 x 33 columns of 8 chunks: 8,712 chunks, 8.4
million vertices, 4.26 million triangles (2.12 million in the shadow meshes), 40% of the chunks empty. Each column is generated
and each chunk meshed as one piece of work on the `JobSystem`, in two ways (`parallelFor`, and one `submit` per piece); every
result goes to a slot of its own, is hashed with xxHash64, and the hashes are combined in chunk order.

- **Determinism.** Generation hash `597a2e4fad553cd3`, mesh hash `6d720e730fde8f9f` (the defaults: seed 1337, centred on column 0,0, 33 x 33
  columns; Windows). The same at 0, 1, 2, 3, 4, 6, 8, 12 and 16 workers, both ways of submitting, pieces of 1 to 128, and in
  five builds, each at 0, 4 and 16 workers (Release at all of them): Debug (`-O0`, assertions on), Debug at `-O3`, Release at
  `-O0`, Release at `-O3`, and Release at `-O3 -march=native -mfma`. The control: with only the
  generator compiled with fusing allowed (`-mfma -ffp-contract=fast`) both hashes change (Windows, Release: generation
  `1366ad0afe63c4e5`, mesh `b4b4d1a70e16c443`), so the check can fail. **Linux, 2026-10-20: the same two hashes** at 0, 1, 4
  and 16 workers, in Debug and Release, and the fused generator changes the generation hash there too (CI run 39334109937,
  on a throwaway branch). The same program, with `--expect-generation` and `--expect-mesh`, is now the phase 1 exit
  criterion's test: two CTest entries that CI runs on both systems (section 8.2). It stays as that test, a stand-in, until
  the generator and mesher of phase 5 take the job.
- **Scaling.** Ryzen 7 7800X3D (8 cores, 16 threads), Release, best of 5. The calling thread also runs jobs, so threads are
  workers + 1. One thread: 238 ms to generate (219 microseconds a column) and 399 ms to mesh (46 microseconds a chunk on
  average, 76 for one that is not empty). Speedup against that:

  | Threads | Generation, `parallelFor` | Meshing, `parallelFor` | Meshing, `submit` per piece |
  |---|---|---|---|
  | 2 | 1.96x | 1.97x | 1.96x |
  | 3 | 2.91x | 2.90x | 2.70x |
  | 4 | 3.70x | 3.52x | 3.64x |
  | 5 | 4.30x | 4.32x | 4.55x |
  | 7 | 5.99x | 5.54x | 5.59x |
  | 9 | 7.26x | 6.74x | 6.62x |
  | 13 | 8.43x | 8.27x | 8.32x |
  | 17 | 9.03x | 9.24x | 9.22x |

  Near linear up to the 8 cores, then the second thread of each core adds the last third. The jobs' thread time was 99% or
  more of the wall clock time up to 13 threads (93% to 99% at 17): the workers never ran dry, so what limits the curve is the
  hardware, not the queue. The mesher allocates its vectors through the C runtime's `malloc` and still reached 9.2x, so
  per-thread arenas are not pressing for this workload.
- **Piece size.** With 8 workers, 1 to 128 chunks per piece changes the meshing by no more than the noise (56 to 63 ms, both
  ways); generation is flat from 1 to 64 columns a piece (36 to 40 ms) and 15% slower at 128 (9 pieces for 9 threads). One
  chunk per job works.
- **What a piece costs** (jobs that do nothing, ns per piece): `parallelFor` 13 to 29 at any number of workers (the pieces
  come from an atomic counter; 3 with no workers). A `submit` per job: 87 with no workers (the queue alone), 170 with 1 or 2,
  about 500 with 4, 2,000 with 8, 6,000 with 12 and 16 (four runs; once, at 16 workers, 700): each submit wakes a sleeping
  worker and meets the others at the one mutex. Jobs of a chunk's size hide it: at 8 workers one chunk per job (46
  microseconds on average) took 3.6% longer than `parallelFor` (59.7 against 57.6 ms), and a job of a column's 8 chunks was
  within 7% of `parallelFor` at every size of pool and equal at 17 threads.
- **For A4:** the shared queues stay and work stealing is not needed at the size of these jobs. The rule is the grain: `submit`
  a job of about 50 microseconds or more, and send finer work through `parallelFor` pieces or batch it, since one thread
  that submits micro-jobs one by one pays 2 to 6 microseconds each at 8 or more workers.
- **Limits of the answer:** one machine, with 96 MB of cache (friendlier than most); Windows only; the generator slice is
  lighter than the real one; the meshes are freed as soon as they are hashed, where the engine keeps them; one submitting
  thread.

### 8.2 Progress

What exists on `development`, by phase. Update this table in the same piece of work as the code.

| Phase | Piece | Status |
|---|---|---|
| 1 | ECS registry: generational entities, one sparse-set pool per component type, views over several types (`Core/Include/ECS/`, namespace `ecs`) | Written and tested 2026-10-16: 13 tests pass in Debug and Release, clean build with `-Wall -Wextra -Wpedantic -Wshadow`, and four deliberate breakages (swap-remove, generation bump, view matching, destroy) are each caught. Not yet used by a system or the editor; no event hooks or threading (components by name, snapshots and a deferred command buffer came later: the ADR 006 row, below). |
| 1 | Event bus: typed plain-struct events, RAII `Subscription`, queued delivery at one `dispatch()` (`Core/Include/Events/`, namespace `events`) | Written and tested 2026-10-16: 21 tests pass in Debug and Release (34 with the ECS), clean build with the warnings policy, and six deliberate breakages (active flag, snapshot of the listener count, subscription order, publish order, sweeping during a dispatch, unsubscribing) are each caught. One bug found by the tests while writing it: publishing an lvalue did not compile. Single-threaded; no priorities, filters or ECS hooks; every event is one allocation (a frame arena can replace it). |
| 1 | Resource cache: `ResourceCache<T>` (one per resource type), owning `Ref<T>`, non-owning `Handle<T>`, `AssetId`, loaders as functions, reload in place, cached failures, `collect()` (`Core/Include/Resources/`, namespace `resources`) | Written and tested 2026-10-16: 22 tests pass in Debug and Release (56 with the rest), clean build with the warnings policy, and twelve deliberate breakages (generation bump, immediate free, collect of referenced data, failed reload dropping the data, cycle flag, cascade, version, Ref copy count, retrying a cached failure, reload of an unreferenced resource, generation reset on free, copy assignment) are each caught. Design choice still **[P]**: the last release keeps the data cached until `collect()` (handles die at once) instead of freeing it; unmeasured, to be settled with a real loader in phase 2. Connected afterwards to the asset database and the event bus by `assets::AssetResources<T>` (the bridge's row, below); not to the GPU; single-threaded (atomic counts and asynchronous loads come with the job system). |
| 1 | Job system: `JobSystem` (worker threads, three priorities, shared queues), caller-owned `JobGroup`, `parallelFor` with fixed pieces, waits that help, per-label statistics (`Core/Include/Jobs/`, namespace `jobs`); `platform::setCurrentThreadName` and `lowerCurrentThreadPriority` (`Core/Include/Platform/`) | Written and tested 2026-10-16: 26 tests pass in Debug and Release (82 with the rest), no warnings under the warnings policy. Twenty deliberate breakages are each caught (priority order, FIFO, the group level being raised and reset, a waiter running jobs less urgent than its group, the pieces depending on the worker count, a skipped last piece, a `parallelFor` that does not wait or enlists no helpers, the wake-ups of waiters and of workers, the waiter count, the lock that keeps a wake-up from being lost, captures destroyed before a group is released, dropped jobs releasing their group, jobs accepted while stopping, a wait that never helps, `runQueued`'s level, the group count). Run 1,360 times, up to 32 copies of the suite at once on 16 threads, without a failure; the one early failure was a statistics test comparing two samples, fixed in the test, and the header now says a sample can be a job out of step. Five of the twenty breakages got through at first and showed gaps in the tests, now closed: the two tests of the waiter's priority rule never reached it (the group finished before the waiter looked at the queue), the worker wake-up passed by the accident that workers start after the jobs are queued, and the lost wake-up needed a test that makes a job's end and a waiter's sleep meet (caught 3 of 3 repeats; it is boxed to 3 s, so it is a probe, not a proof). Fixed pieces mean a float sum combined in piece order is bit-identical at 0, 1, 2, 4 and 16 workers (tested). Not done: throughput and scaling, which is spike S3 (one mutex over the queues, a spin of 256 pauses before a waiter sleeps, both untuned; stealing only if the curve asks for it); the acquire and release orders are reasoned but x86 would not show a mistake, so TSan on Linux CI is the real check; the Linux branch of `platform::Thread` has never been built; nothing uses the pool yet (the event bus and the resource cache stay single-threaded); no task graph, frame budgets or cancellation. |
| 1 | Test framework: doctest v2.5.3 (submodule `Tests/Dependencies/doctest`), one executable, one CTest entry per `TEST_CASE` with a timeout (`Tests/`) | Adopted 2026-10-16, with the job system, replacing the minimal `Check.hpp` harness: a test that deadlocks must not hang the run, and a failed assert must show its values. The 56 tests moved mechanically. Checked before adopting it: asserts are thread-safe (80,001 of 80,001 counted from 8 threads), a failed `CHECK` off the main thread is counted and fails the run, a failed `REQUIRE` in a `noexcept` job terminates (so jobs use `CHECK`); it builds with no warnings under the warnings policy and costs about 15 to 30 ms per test file. Checked after: 56 of 56 pass in Debug and Release as 56 CTest entries, and one deliberate breakage (the generation bump) fails exactly three of them, one by crashing, without stopping the rest. Found while moving: three tests shared a name, which makes CTest run all three for each entry; renamed, and CLAUDE.md now says names are unique. Not yet: CTest labels (`unit`, `golden`, `gpu`), CI on Windows and Linux, and sanitizers (unavailable on this toolchain). |
| 1 | Virtual file system: `Vfs` over layers of `Source`s (a folder on disk, or a table in memory); the top layer wins; an exact-case index; `read`, `stat`, `list`, `walk`, `layersOf`; `mount`, `unmount` and `rescan` report changes seen through all the layers; path rules (`Core/Include/VFS/`, namespace `vfs`); `platform::listDirectory` (`Core/Include/Platform/FileSystem.hpp`) | Written and tested 2026-10-16, with the owner's two answers recorded in A10 (mods are folders in year 1; a mod adds and replaces files, never deletes one): 56 new tests, 138 with the rest, pass in Debug and Release, no warnings under the warnings policy. Two of the 56 are a randomized run against a plain model (25 seeds of 220 operations, checking every read, listing, walk, layer order, change report and case collision after each step) and a test of four readers against a writer that rescans, mounts and unmounts. Thirty-eight deliberate breakages: 35 are caught (the winning layer, change kinds, a winner that changes, the listing's skip over a directory, sorting, case folding, layer order, a failed scan, unmount, the report, a text-mode read, links followed, the stamp, the path rules one by one, and both installs without the lock, which the concurrent test catches in 20 of 20 and 14 of 20 runs, mostly by crashing). Three are not: rebuilding the view when no table changed (the same result, only slower), the folder source's own check of names (the VFS checks every path too; the only difference is that a whole badly named directory is reported once, and its test compiles only off Windows, which cannot make such names), and the high half of a file size in the native Windows listing (needs a file over 4 GiB). A first stress run of 144 (12 copies at once) had 3 failures, all from a flaw in the concurrent test (the writer could end before a reader had started, so nothing overlapped); after fixing it the new tests ran 384 more times (144 in Debug, 240 in Release, 12 copies at once) with no failure. A probe of this toolchain found what shaped the design: libstdc++ on Windows cannot make symbolic links at all, and reports a junction as an ordinary folder and walks into it, so recognising links needs the reparse tag, hence a native directory listing. Not verified: symbolic links on Windows (making one needs administrator rights, so the two tests of links to files skip themselves here; junctions, which are tested, take the same code path with another tag); the whole Linux side (`listDirectoryPortable` as the listing, links through `std::filesystem`, the test of names Windows cannot hold) was never built or run; the cost of a scan or a rescan on a large tree is unmeasured (a rescan with a change rebuilds the whole view, linear in the number of files); file sizes over 4 GiB; case collisions look at ASCII letters only; a file rewritten with the same size inside the clock's tick goes unseen; confinement is checked when a folder is scanned, not when a file is read; limits on a file's size, a layer's entries and a path's depth, and the tests of a mod folder that is itself a link and of a junction to its own parent, came in the next row; only symbolic links and junctions count as links, not every kind of reparse point (a judgment call: a OneDrive placeholder is an ordinary file); a mod can replace any base-game file, shaders included, and which paths are protected is for the mod manager and the modding security decision record (`Docs/adr/001-modding-security.md`, proposed); nothing uses the VFS yet (the resource cache's loaders are not connected to it; there is no asset database). |
| 1 | Limits on what a layer can make the VFS do, and the modding security decision record (`vfs::Limits`; `Docs/adr/001-modding-security.md`) | Written and tested 2026-10-16 (commit on top of the VFS's `8a4aaf9`). `mount` takes `Limits::untrusted()` unless given `Limits::trusted()`: a file over `maxFileSize` or a path over `maxDepth` is left out and reported (`TooLarge`, `TooDeep`), a layer over `maxEntries` (directories and skipped things count) is refused whole, a source stops scanning when it is over, a file that grew after the scan is refused by `read` before any memory is set aside, and the directory listing stops after `maxEntries + 1` entries. A name over 255 bytes now breaks the path rules (Linux cannot hold it). The numbers (64 MiB, 100,000 entries, 32 names) are proposals, not measurements. 19 new tests, 157 in all, pass in Debug and Release, no warnings; the tests that need a 5 GiB file make it sparse, so they take 0.01 s and no disk. Twenty-nine deliberate breakages, all 29 caught: every limit, each off by one in both directions, the limits passed to a rescan and to a read, the count of folders and of skipped things, the early stops, the size check at read time (the test grows a file to 5 GiB after the scan and needs the read refused), and the high half of a file size, which the previous row's survivor needed a file over 4 GiB to catch. The two link breakages are now also caught by the new test of a junction back to its own folder and to the folder above. The new tests ran 384 times, 12 copies at once, with no failure. Not verified: symbolic links on Windows and the whole Linux side (as before); the `bad_alloc` handler in `read` (a trusted layer's file that does not fit in memory; it cannot be provoked without a real machine limit); the numbers against real mods; the cost of a scan or a rescan on a large tree. Still open, and written in the ADR: reads are not confined (a link put in place after a scan is followed until the next rescan), which base-game files a mod may replace, and the three questions for the owner (section 10, question 9). |
| 1 | Math layer for deterministic code: `floorDiv`, `floorMod` and a checked `floorToInt64`; `min`, `max`, `clamp`, `mix`, `smoothstep` (glm's formulas); position hashes on 64-bit coordinates, `mix64`, `combine` and xxHash64; counter-based SplitMix64 random numbers; `exp`, `exp2`, `log2` and `pow` for `float` that give the same bits everywhere; gradient noise with a `double` position and an `int64` lattice cell (`Core/Include/Math/`, `Core/Src/Math/Hash.cpp`, namespace `math`; `Docs/adr/002-determinism.md`, A16) | Written and tested 2026-10-16: 59 tests, clean with the warnings policy and `-Werror` in Debug and Release. `Core` carries `-ffp-contract=off` as a PUBLIC option, and a second test program (`FmaTests`, the math tests built with `-mfma -O2`) fails if it is lost (tried: 3 tests fail without it). Checked against other programs: xxHash64 against the reference library in Python, the random streams against a second implementation, the golden noise field (`0xf5ef946c1d7a6018`, the same at 0, 1, 4 and 16 workers) against the old code's field hashed in Python, the noise against `vibe-coded`'s (bit for bit, on 20 million samples and on pinned ones), `Exact` against `long double` on about 21 million inputs (under 0.5001 ULP). 51 mutations of the code, 50 caught; the one that is not is a signed `+ 1` that wraps silently on x86 and only UBSan sees (the Linux job). **Not shown:** the same constants on Linux (needs the CI to run); not written: `sin`, `cos`, `atan2`, a normal distribution, fixed-point types |
| 1 | Logging and assertions: `ENGINE_ASSERT` (debug builds) and `ENGINE_CHECK` (always on) with a swappable handler and a stack trace (`Core/Include/Assert/`, namespace `assertion`); a global log with named channels (a level threshold each, checked before formatting, and a count per level), sinks (console, a file per run with the oldest deleted, an in-memory ring) and `write`, which takes finished text and is the way in for the Vulkan validation layer (`Core/Include/Logging/`, namespace `logging`); `platform::currentThreadName` and `platform::userStateDirectory` | Written and tested 2026-10-16: 37 new tests, 254 with the rest (the FMA program included), pass in Debug and Release, clean under the warnings policy and `-Werror`; the ten files that used `assert` use the macros now. Thirty-seven deliberate breakages are each caught (the threshold compare, the counts, a sink's minimum, the sequence, re-entrancy, level names, pinned levels, the ring's size, the flush rule, text mode, the rotation both ways, same-second file names, the handler installed and put back, the channel of an assertion, the `Off` guard, thread names and their limit, the state directory, the kind and place in a report, the stack's machinery frames and numbering, and `ENGINE_ASSERT` surviving `NDEBUG`); one is seen only by a hang, the re-entrancy guard (the run stops it after 60 s). Not tested: that a failure raised inside the handler aborts (it ends the program). Measured while writing it: `std::stacktrace` links on this toolchain only with `-lstdc++exp` (CMake tries the library names and defines `ENGINE_HAS_STACKTRACE`); a minidump written from an unhandled-exception filter opens in lldb with source lines (a probe, not kept); a Release build's stack has no names at all without line tables, so Release carries debug info: `-g1` (line tables) at first, and `-g` since the crash handler, because line tables alone give the right file and line but a wrong function name for a function with internal linkage (the test executable grows from 3.3 to 9.6 MB with `-g1`; generated code unchanged; one line to change). Choices made and flagged: the log is a global (a driver's thread and a failing assertion must be able to write to it), `ENGINE_LOG` sets levels from the environment until cvars exist, a line written from inside a sink is dropped and counted. Not done: the crash handler (minidump on Windows, signals on Linux: the next piece), cvars for the levels, anything on Linux (never built; that Ubuntu's `libstdc++-14-dev` has `libstdc++exp.a` is assumed, and without it only the stack is lost). |
| 1 | Crash handler: `crash::install` makes a crash (an unhandled exception, `std::terminate`, `abort`, so also a failed `ENGINE_CHECK`) leave a report folder with `crash.txt` (the cause, build, system, thread, the named stack of the thread that crashed, the last 512 log lines) and, on Windows, `crash.dmp`, a small minidump; the newest 10 folders are kept; **nothing is sent anywhere** (`Core/Include/Crash/`, namespace `crash`); the log gained `tryFlush`, `currentFile` and `MemorySink::tryEntries`, reads that give up instead of waiting for a lock the crashed thread may hold | Written and tested 2026-10-16: 30 new tests, 284 with the rest (the FMA program included), pass in Debug and Release from fresh configures, no warnings under `-Werror`. A program of its own (`Tests/CrashHelper`) crashes on purpose in thirteen ways (a write through null, a division by zero, `abort`, a failed `ENGINE_CHECK`, `std::terminate` from a `noexcept` function, a stack overflow, three of these on a worker thread, four threads at once, a crash while the report is being written, a crash inside a log sink that holds the log's lock, a crash after `uninstall`), and the tests start it as a child process and read the folder it leaves; the dump's stream directory is parsed, and its exception stream has to name the thread that the text names. Measured: 0.1 to 0.3 s from the crash to the end of the process, a dump of 50 to 60 KB (2 MB for a stack overflow, whose stack is the evidence), and the dump opens in lldb with function names and lines (`lldb -c crash.dmp CrashHelper.exe`). 49 deliberate breakages, 46 caught (the report's frames and their cut, the numbering, the rename of the finished file, the pruning in each direction, the claim that lets one thread report, a crash inside the reporting thread, the order of dump and text, the content of the dump, `tryFlush` waiting for a lock, each handler and its restoring); the 3 that are not change nothing anyone can observe (the first frame looked up as a return address, a filter left in place by `uninstall` whose events are already closed, and a 32 KiB stack reserve that the stack-overflow tests do not need). **Found on the way:** Release with `-g1` names a function with internal linkage after some other symbol (`register_frame_ctor`), so Release now carries `-g` (the Release `CoreTests` is 33.8 MB with `-g`, against 9.6 MB under `-g1` at the logging step, before this step's tests; generated code unchanged); an optimized build turns a call at the end of a function into a jump and the frame is not in the stack, so the helper keeps the frames it names; and compiling the whole tree for Linux found an ambiguous call in an existing math test (fixed). **Not shown:** the Linux half (signal handler, alternate stack, short report and full report) compiles against Ubuntu 24.04's headers but has never been linked or run, and the child-process tests skip themselves under ThreadSanitizer and AddressSanitizer, whose runtimes take the signals; a crash while a thread holds the memory sink's own lock; that the job system's workers calling `prepareCurrentThread` helps |
| 1 | CI: one GitHub Actions workflow (`.github/workflows/ci.yml`) that runs only on a push to `master`, that is, when something is merged, not on `development` and not on pull requests (the repository is private and the Actions minutes are limited) | Written 2026-10-16, **run on GitHub for the first time on 2026-10-19** on a throwaway branch (three runs; the third is green in all six jobs: 956 tests on Windows, 957 on Linux, 4 to 14 minutes a job, about 51 job-minutes a run). Windows (MSYS2 UCRT64, clang, Ninja) and Linux (Ubuntu 24.04, clang 22, libstdc++ 14), each in Debug and Release, all with `-DENGINE_WARNINGS_AS_ERRORS=ON` (a CMake option, off by default), plus two Linux jobs that run the whole suite under ThreadSanitizer and under AddressSanitizer with UBSan (Debug, the first error stops the run). `slangc` is looked for only when there is a shader to compile, so no job needs the Vulkan SDK. Checked here: the YAML parses and its trigger is only a push to `master`; the Windows job's own commands, with `-Werror`, are clean in Debug and Release with 217 of 217 tests, and `-Werror` does fail on a warning (tried on purpose); the whole tree compiles with the ASan and UBSan flags under `-Werror`. **What the first runs found:** the package names (apt.llvm.org's clang 22 with `libclang-rt-22-dev`, the MSYS2 Vulkan packages) installed on the first run, and the sanitizers ran from the second without a change to them; Linux did not compile until GLFW was told not to include OpenGL's header (`GLFW_INCLUDE_NONE`); two tests relied on the machine having many cores (the runners have two); and the Linux crash handler had three faults of its own (a joinable global thread aborting at a normal exit, `SA_RESETHAND` losing simultaneous crashes, a wrong frame-limit note), all fixed. The pinned golden hashes of the math layer, the snapshots and the binary format are the same on both systems. This is the phase 1 exit criterion's first half; the reproducible-hash test is the second and needs a generator |
| 1 | Serialization, the text half of A17: flat descriptors made by macros (`ENGINE_TYPE`, `ENGINE_FIELD`, `ENGINE_ENUM`), the `Value` tree, a JSON-with-comments parser and writer with limits, typed conversion in both directions with versions, former names and migrations, and the `TypeRegistry` (`Core/Include/Serialization/`, namespace `serialization`) | Written and tested 2026-10-17 on the owner's "code it" (ADR 003's three questions taken as answered with the recommendations): 383 tests in `CoreTests`, with the FMA program 384, pass in Debug and Release from fresh configures under `-Werror`, and the 11 new files pass `clang -fsyntax-only` for x86_64 Linux. Measured: 2.2 ms of compiling per 8-field type; typed to `Value` 90 ns per value, `Value` to text 62, text to `Value` 130 (about 145 MB/s), `Value` to typed 41 (Release, 1.1 million values). Every one of the 2^32 floats was tried against the writer's rule: exactly two (`0x15ae43fd` and its negative) need the check that the shortest text narrows back to the same float, and the tests pin both. 213 deliberate breakages, 211 caught; the 2 that are not change nothing observable. **The mutation runs found sixteen gaps in the tests**, among them unicode-escape tests that had been written as the characters themselves and so never tested an escape (now built from the backslash's character code); all closed. **Not written:** the JSON Schema generator, reading and writing one value by path (undo), types declared by a mod at run time (the binary format and the blob kind came on 2026-10-20, and the entity and asset kinds with ADR 006, rows below), keeping the data of a mod that is not installed. **Not shown:** anything on Linux beyond the syntax check; the walker's speed on the Linux compilers |
| 1 | Cvars and the command console: `cvar::Registry` (one made by the application), typed `Cvar<T>` handles that read without a lock, four layers (code default, base, user, command line), values checked against the type and a range, restart-only cvars, a flat JSON-with-comments document per layer, `name=value;...` and `ENGINE_CVARS` for the command line, a `Changed` event on the event bus; `Console` (a line of text in, a text out: `help`, `list`, `get`, `set`, `reset`, `toggle`, a bare cvar name, and commands the program adds); `CoreCvars`, the first seven (`log.level`, `log.keep_files`, `crash.keep_reports`, `jobs.workers`, `vfs.mod_max_file_size`, `vfs.mod_max_entries`, `vfs.mod_max_depth`; the profiler's two came with the profiler) (`Core/Include/Cvar/`, namespace `cvar`) | Written and tested 2026-10-17 on the owner's "code it": 70 new tests, 453 in `CoreTests` and 454 with the FMA program, pass in Debug and Release from fresh configures under `-Werror` with no warning, and all 57 `.cpp` files pass `clang -fsyntax-only` for x86_64 Linux (the six new ones also with the ASan, UBSan and TSan flags). 216 deliberate breakages, 215 caught; the one that is not cannot change anything (a text that starts with a quote and parses as JSON is always a string, so the check after the parse never fires). **The mutation runs found three gaps in the tests**, now closed: a range on a 32-bit integer was only tried with small bounds (so reading it as 16 bits went unseen), nothing defined a cvar after a document was loaded into the command-line layer, and every document test loaded into the user layer (so a load that wrote the wrong layer passed). **They also found a wart in the code:** a refused value said `outside the range 1 to 1e+05`, because `std::format` writes a `double` in the shorter of its two forms; messages and the console's `help` now use `formatNumber` (`100000`). Two of the console mutants (a tab or a line end no longer counting as a space) loop forever in the tokenizer and grew a test process to 13.8 GB and 3.6 GB before it was killed; they count as caught, and a mutation run of this layer needs a watchdog that kills a test process over 3 GB. **Choices made and flagged:** the registry's mutations (define, set, load, the console) belong to one owner thread, asserted, while reads are for any thread, so that a change and its event stay in one order; a change is announced at the bus's `dispatch()` and there are no per-cvar callbacks; the only environment variable is `ENGINE_CVARS` (`ENGINE_LOG` stays the log's and sets `log.level`'s default); a document replaces its layer, and a name it does not know waits for its definition or is kept when the layer is written. **Not written:** the editor's console window and settings page, cvars declared by mods, a command set per system, writes from other threads, a binary form. **Not shown at the time:** that anything calls the registry (the application skeleton, next row, now does); anything on Linux beyond the syntax check |
| 1 | Application skeleton: `app::Application::create` starts, in a fixed order, the log (a file per run in the state folder), the crash handler, the base game's files (layer `base`, trusted), the core cvars with their layers read lowest first (`config/cvars.json` of the base layer, the user's `settings.json`, `ENGINE_CVARS`, the command line) and the job system, then mounts the mods of `--mod` with the `vfs.mod_*` limits; `saveSettings` (the user layer, through a temporary file renamed over the old one), `runConsole(in, out)` (the cvar console plus `status`, `save`, `quit`, and later `profile`), `mountMod`; `app::parseCommandLine` (`--cvar`, `--mod`, `--state`, `--console`, `--help`); `logging::pruneFiles`; `Game`'s `main` is now a headless program that makes one (`Core/Include/App/`, `Core/Src/App/`, namespace `app`) | Written and tested 2026-10-17 on the owner's "code it": 25 new tests (24 for the application and the command line, one for `pruneFiles`), 479 in all with the FMA program (478 in `CoreTests`), pass in Debug and Release under `-Werror` with no warning, and the six new or changed files pass `clang -fsyntax-only` for x86_64 Linux. Run by hand from a scratch state folder: `Game --help`, a bad option (exit code 2 and one line on the log), a plain run (the log shows the start, `ready: 12 job workers, 0 files in 0 layers, 7 cvars`, the status, the shutdown), and `Game --console` with piped input (`jobs.workers`, `log.level warning`, `status`, `save`, an unknown command, `quit`), which wrote `settings.json` with only the level that was set, and left a log file per run. **94 deliberate breakages, all caught in the end.** The first pass ran 96: 79 caught, 17 not, and 11 of the 17 did not compile under `-Werror` (an unused parameter or capture left by the breakage), so they were rewritten into forms that compile. **The mutation run found gaps in the tests, now closed:** nothing tried `--state` (the command line's folder before the options'), that the base game is mounted without limits (a mod's depth limit would have applied to it), that settings and the base config land in their own layers (a swap passed because every test changed the value it then checked), that the level the files set is in force before the start's own `ready` line, that the log's default level is put back at the end (the test's starting level was the default), that the console's level is the option's, that `save` through the console reports a failure, that the status names a name no cvar has from every layer and shows the workers, that a command line problem carries its prefix, and that more than 20 problems are cut and counted. **It also found two pieces of code no test could tell from nothing and they were removed:** a line end added to the saved text (the dump already ends with one) and a CR stripped from a console line (the console reads a CR as white space). Two of my own slips in the runner hid survivors for a while (a missing comma in the list of test names left two tests out, so five breakages looked uncaught); the run now lists the test names one by one. One breakage (`i + keep <= size` in the pruning) is caught by a crash, since it reads past the list. **Choices made and flagged:** one `Application` at a time (the log, the crash handler and the assertion handler belong to the process; a second `create` is refused with a sentence); a wrong settings file, value, environment variable or `--mod` is a line in `startupProblems()` and on the log and never stops the start, and only a base folder that cannot be mounted does; the log keeps every file until `log.keep_files` is known, and `pruneFiles` then deletes by it (so a settings file can lower the number); the crash handler is installed before the settings are read (so a crash while reading them is reported) and installed again with `crash.keep_reports`; a mod is named after its folder; `save` is a command, never automatic; the application is called `engine` until the owner picks a name (section 10, question 7). **Not written:** a main loop and a window (phase 2), reloading the settings file while running, the build id from the build, mods' own cvar files (`onlyPrefix` waits for the mod manager); the memory arenas were the next piece and have the row below the profiler's. **Not shown:** anything on Linux beyond the syntax check (the whole start-up on Linux, the crash handler's signal half installed through the application); what the console sink prints to the real standard error (the tests check its level, the run by hand its text); timings: a fresh Release configure and build with the new files took 46 minutes of wall-clock time in this run (a Debug one 19 s, so the cost is the optimizer and the test files, and the machine was not otherwise idle), and the full mutation run 6.7 minutes in its first pass and 20.5 in the second, which shows how much the machine's load moves these numbers |
| 1 | Spike S3, the threading model and determinism of generation and meshing (`Spikes/S3/`, `-DENGINE_BUILD_SPIKES=ON`; section 8.1) | Run 2026-10-18: a terrain slice and `vibe-coded`'s real mesher on the job system, 8,712 chunks. The same generation and mesh hashes (`597a2e4fad553cd3`, `6d720e730fde8f9f`) at 0 to 16 workers, with `parallelFor` and with `submit`, at pieces of 1 to 128 and in five builds (Debug `-O0` with assertions, Debug `-O3`, Release `-O0`, Release `-O3`, Release `-O3 -march=native -mfma`); with fusing allowed in the generator both hashes change (the control). 9.2x at 17 threads on 8 cores and 16 threads, the workers 99% busy; one job per chunk within 4% of `parallelFor` at 8 workers; empty jobs cost 13 to 29 ns a piece by `parallelFor` and 0.1 to 6 microseconds by `submit`, so no work stealing, and the rule is the grain (about 50 microseconds a job). Windows only here; Linux ran in CI on 2026-10-20 (the next row). The folder stays, as the phase 1 exit criterion's test, until phase 5's generator and mesher replace it. |
| 1 | Phase 1 exit criterion, the hashes of a headless multithreaded run pinned in CI on both operating systems (`Spikes/S3/CMakeLists.txt`, `.github/workflows/ci.yml`) | Written and run 2026-10-20 on the owner's "close phase 1" (option 1 of the menu offered). Spike S3's run (a terrain slice on `math::noise` and `vibe-coded`'s real mesher, 8,712 chunks, seed 1337; section 8.1) is two CTest entries labelled `golden`. `spike_s3_hashes_are_the_pinned_ones_at_every_worker_count` runs it at 0, 1, 4 and 16 workers with `--expect-generation 597a2e4fad553cd3 --expect-mesh 6d720e730fde8f9f` (every worker count is also held against the single-thread run). `spike_s3_a_generator_that_may_fuse_gives_other_hashes` runs the same program with only the generator compiled so that `a*b+c` may be fused (`TerrainFused.cpp`, `-mfma -O2 -ffp-contract=fast`, x86 only) and passes only if the program reports another generation hash, so that a pass of the first one means something; it replaces the option `ENGINE_S3_FUSE_CONTROL`. The Windows and Linux jobs that are not a sanitizer's configure with `-DENGINE_BUILD_SPIKES=ON`; the sanitizer jobs leave the spikes out. **Result:** run 39334109937 on a throwaway branch (`ci-trial-2`, whose trigger commit is not on `development`) is green in all six jobs, and **Linux gives the same two hashes as Windows**, in Debug and Release, with the fused generator changing the generation hash there too. 958 tests on Windows, 959 on Linux, 957 in the sanitizer jobs. The pinned test takes 7.2 s on Linux and 14.5 s on Windows in Release, and 197 s and 224 s in Debug, on the runners' two vCPUs with the two tests side by side (the limit is 600 s, 2.7 times the slowest; here Debug takes 40 s, 70 s pinned to two processors, and Release 2.6 s). Windows Debug failed once in the MSYS2 setup (the package mirror answered HTTP 429, nothing of ours) and passed on a rerun. Checked: one digit of the expected mesh hash changed makes the program exit 1 and name the hash; the control's expected text does not appear in the output of the program built without fusing; the three spike sources pass `clang -fsyntax-only` for x86_64 Linux under `-Werror`. **Found while writing it:** the control's options, set on the target, came before Core's `-ffp-contract=off` on the command line, where the last one wins, so it would not have fused (seen with `ninja -t commands`, not by running it that way); they are set on a source file of its own now, where they come last. **Not done:** the Debug runs are the long ones in the CI (194 to 224 s each in a test step of 273 s on Windows), and a smaller grid or fewer worker counts would cut that, not decided; the workload is a stand-in for the real generator and mesher; no deliberate breakage beyond the two above. |
| 1 | Profiler (CPU half): `ENGINE_ZONE` and `profiler::record` into a ring of 24-byte slots for each thread (lock-free, `profiler.capacity` zones, 65,536 by default), `markFrame` (the application's `tick()`), `capture()` (a seqlock on the zone count, so a capture of a running thread never returns a torn zone), `summarize` and `formatSummary` (count, total, self time, mean and longest for each zone, the share of each thread, frame percentiles), `writeChromeTrace` and `saveChromeTrace` (the trace event JSON that Perfetto opens), the console command `profile [status | summary | dump | clear]`, the cvars `profiler.enabled` and `profiler.capacity`; every job of the job system, `events.dispatch`, `vfs.mount` and `vfs.rescan` are zones (`Core/Include/Profiler/`, `Core/Src/Profiler/`, `Core/Include/App/ProfileCommand.hpp`, namespace `profiler`) | Written and tested 2026-10-18 on the owner's "code it": 55 new tests, 534 in all with the FMA program (533 in `CoreTests`), pass in Debug and Release from the same configure under `-Werror` with no warning, each test alone in its process and all in one. **Measured** (Release, 8 cores and 16 threads): the clock is the cost. `steady_clock::now()` is 24 ns and ticks in 100 ns steps, so a zone is 49 ns when on (49 to 56 ns from 1 to 16 threads at once) and indistinguishable from an empty loop when off; a job of 46 microseconds takes the same time on or off at 0 to 16 workers (-0.4% to +0.1%); a capture of 1,048,560 zones in 16 threads takes 28 ms (42 ms, slowest 63 ms, while the threads record), the summary 4 ms, the trace 0.3 s and 94 MB, and Python's `json` module reads it. **162 deliberate breakages, 158 caught in the end.** The first pass caught 139, 11 did not compile under `-Werror` (rewritten, all caught), and 12 got through: three are orders that x86 at `-O0` cannot show (the release fence in `push`, the acquire fence and the acquire read in `copyWindow`; the Linux ThreadSanitizer job is the check), and nine got through for a reason: eight were **gaps in the tests, now closed**: a repeated thread number would have merged two threads into one track of the trace, frame times were only counted and never read against the clock, `clear` was not tried on the zones of threads that got no ring or on the one warning, the rings were never listed after one was reused, the status line's count of lost zones, the stats' count of zones from threads without a ring and the application's name in a dump were never read; the ninth is a label (the number a frame carries) that no test can tell, and it stays. **Found while writing the tests:** a test of the limit passed only because other tests had given the main thread a ring first (alone it failed), and a failed `REQUIRE` in a test with a waiting thread ended the whole test process (now the thread is released first). **Choices made and flagged:** an own recorder, not Tracy (about 600 lines, a trace Perfetto opens, 49 ns a zone; revisit if the editor needs sampling or lock profiling) **[P]**; `std::chrono::steady_clock` for the clock, `rdtsc` a measured follow-up **[P]**; the recorder is global and off by default, like the log; the zone name must be a string literal; a thread that ends keeps its ring until `clear()`, and a thread over the limit records nothing and says so once. **Not written:** GPU timestamps (phase 2), a view in the editor, a cheaper clock, counters and plots, links from a submit to the run of its job, zone arguments and colours. **Not shown:** the trace in Perfetto itself (only valid JSON, read by Python and by the engine's own parser), anything on Linux beyond the syntax check, ThreadSanitizer |
| 1 | Memory (ADR 004): `memory::Category`, a `std::pmr::memory_resource` over another one that counts live bytes and blocks, allocations, refusals and a peak in 32 shards of relaxed atomics, with an **exact limit** (one atomic and a compare-and-swap: the live bytes are never over it, `tryAllocate` returns null, `allocate` throws `std::bad_alloc`) and a **soft budget** (`Tracker::checkBudgets()`, called by the application's `tick()`, warns once for each crossing and again only after the category has fallen to 90%); `Tracker` (categories by name, a snapshot sorted by name, a leak warning for each category that still holds a block when it goes); `Arena`, a bump allocator over 64 KiB blocks with `mark`, `rewind`, `reset` and `release`, and `threadScratch()` with `ScratchScope`; `platform::processMemory()`; the console command `memory [status]` (`Core/Include/Memory/`, `Core/Src/Memory/`, `Core/Include/App/MemoryCommand.hpp`, namespace `memory`) | Written and tested 2026-10-18 on the owner's "code it" (ADR 004's two questions taken as answered with the recommendations: no global `operator new`, a hard failure only for limited resources): 64 new tests, 598 in all with the FMA program (597 in `CoreTests`), pass in Debug and Release from the same configure under `-Werror` with no warning, each test alone in its process and all in one, and every new or changed `.cpp` passes `clang -fsyntax-only` for x86_64 Linux. **Measured** (Release, 8 cores and 16 threads; a `malloc` and `free` pair is 27 ns with one thread and 52 with 16): an unlimited category adds 3.9 to 7.6 ns an allocation; **a limited one is 32 ns with one thread and 700 ns with 16**, since the one word is contended, so limits are for rare, large allocations (a mod's heap and assets), not for a hot path; an `Arena` allocation is 4.1 ns with one thread and 7.8 with 16 (6.6 times quicker than the pair), a `ScratchScope` with one allocation 7.8 to 13.6; `checkBudgets()` is 8 ns with no budgets and 2.3 microseconds with 64, once a frame; `processMemory()` 0.28 microseconds. **139 deliberate breakages, 136 caught.** The first pass caught 110 and found 18 gaps in the tests (the request exactly equal to the limit, the clamp on a block freed that the category never gave out, the budget's own edge, the character beside a name's range, the numbers in the budget warning, a leaked block of zero bytes, a request that fills a block exactly, the padding of an oversize block, an arena's equality, the cursor after `release`, `usedBytes` across blocks, the width of the name column, a trailing line end, the order of the columns, the process line's peak, the status line's number, the live count of a limited category while a block is being allocated), now closed; 4 mutants did not compile and were rewritten. **The 3 left cannot be told apart here:** the order the shards are read in and the live floor under the exact peak (both differ only under a race), and a leak check that reads blocks and not bytes (it differs only after a block is freed with the wrong size). **Not shown:** the AddressSanitizer hooks of the arena (compiled against a stand-in header, never run: the sanitizer's runtime is not installed here), the Linux half of `processMemory()`, ThreadSanitizer, and any real consumer (no engine code allocates through a category yet, so the numbers are the allocator's own cost, not a system's). **Not written:** per-frame generations (phase 2), the profiler's counters (the live bytes of each category as a plot), a check that an arena is used by one thread. The sampled peak of an unlimited category is the highest that a reading saw: a spike between two readings is missed |
| 1 | Asset database (ADR 005): `assets::AssetDatabase` over the VFS and the job system; an asset's id is the hash of its virtual path (`idOf`); `Importer` (chosen by the longest file-name suffix) with an `ImportContext` that gives the source's bytes, the **sidecar** `<file>.meta` as settings (always the first dependency, even when missing), other files as dependencies (stamp and xxHash64 of the bytes) and a `pmr` memory resource; `RawImporter`, `JsonImporter`, `TypedJsonImporter<T>`; a `CookedCache` of files named by an output key (path, importer and its version, the source's hash, each dependency's hash) with a header that is checked when the file is read; a manifest that is only a hint, so a warm start finds an up-to-date asset without any read; imports as jobs whose results come back at `update()` unless a generation stamp says the file changed again; a broken edit keeps the last good result; `assets::Updated` on the event bus at `dispatch()`; a `memory::Category` for each layer (`assets.<layer>`) with a limit for a mod's layer (cvar `assets.mod_memory_limit`); `Vfs::read(path, memory)` and `Source::read(path, max, memory)` (charged reads); `platform::SharedMutex` under the VFS; the console command `assets [status \| list \| import \| wait \| rescan \| save \| gc]` (`Core/Include/Assets/`, `Core/Src/Assets/`, namespace `assets`, `Core/Include/App/AssetsCommand.hpp`) | Written and tested 2026-10-18 on the owner's "code it" (ADR 005's two questions taken as answered with the recommendations: ids from paths, the cooked cache in the state folder): 148 new tests, 746 in all with the FMA program (745 in `CoreTests`), pass in Debug and Release under `-Werror` with no warning (a fresh Debug configure and build, and a Release build), each test alone in its process by CTest, and every `.cpp` of `Core`, `Tests` and `Game` passes `clang -fsyntax-only` for x86_64 Linux. **Measured** (Release, 8 cores and 16 threads, 4 KiB sources): a warm `scan` of an up-to-date cache is 71 ms for 10,000 assets and 395 ms for 50,000 (7 to 9 microseconds each), the manifest is written in 48 ms and 254 ms (3.3 and 16.7 MiB), a `read` of a cooked result is 55 microseconds, and the database's `apply` of an edit is 0.01 ms. **A cold import does not scale with workers** (10,000 assets: 8.6 s with none, 7.3 s with 7, 1,170 to 1,375 assets a second) because Windows makes about 1,200 to 1,400 new files with different content a second whatever the number of threads (a program of raw Win32 calls gets the same; probably the real-time scanner, not proved); the same records written into pack files take 26 to 59 ms for 10,000, so a packed cache is the known fix (decision 6 of the ADR, not written). The same measurements found that `std::shared_mutex` on this toolchain (winpthreads' lock) makes readers queue: `Vfs::stat` fell from 418,000 a second with one thread to 79,000 with 8, and with an `SRWLOCK` behind `platform::SharedMutex` it is 3.3 million with one and 13.5 million with 8. **370 deliberate breakages, 358 caught.** The first pass (376 runs) caught 242, 95 survived and 36 did not compile under `-Werror`; it found one real inconsistency (`isSidecar` measured the whole path, so a file named just `.meta` in a folder was a sidecar while the importer lookup said it was not), dead state that was removed (the stamp kept on each asset, the path in an outcome, the `force` flag of an import, the dependencies of a failed sidecar) and about 90 gaps in the tests, now closed; two more passes ran everything that was not caught. **The 12 left cannot be told apart here:** an id clash and a hash of zero (each needs a path with a chosen 64-bit hash), empty sets left in the table of dependents (only memory), a result for a removed asset read through an end iterator (undefined behaviour that comes out the same by luck), `update()` before `scan()` returning early, a sidecar's existence compared beside its hash, the stamp taken before the read and not after (needs a rescan between the two: a race), a failed write of a cooked file (needs a full disk), temporary names that repeat (Windows refuses to rename an open file; Linux only), the cache's listing not sorted (NTFS lists in name order; Linux only), a folder named like a cooked file listed as one (`file_size` fails on it anyway) and the application destroying the database after the jobs (the member order does the same; a use after free shows only under AddressSanitizer). **Not shown:** anything on Linux (the Linux half of `SharedMutex`, the cache's file calls, ThreadSanitizer and AddressSanitizer on the new code), a hash collision between two ids (refused and reported, but no test can make one), the pinned ids and keys prove nothing against an outside implementation (they are this code's own output), a cache on a network folder or under a scanner that is not Defender, the manifest at 50,000 assets inside a running frame. **Limits, stated:** the parsed `Value` trees of an importer are not counted against a layer's budget (only the bytes are); imports that run in parallel can together pass a layer's limit, and a refused one is not retried by itself; a layer's limit is read once, when its category is made; the manifest is one JSON file rewritten whole (254 ms at 50,000 assets); `read` of an asset being imported waits for every import in flight; a running import cannot be cancelled. **Not written:** dependencies on another asset's cooked result, a cap on the cache's size (`collectGarbage` is called by hand), imports with several outputs, importers for images, models and shaders (phase 2), a packed cache, reading the manifest in the background. **Open (the owner's):** one run of the CI on a throwaway branch, which costs Actions minutes (ADR 005, question 3) |
| 1 | The bridge from the asset database to the resource cache: `assets::AssetResources<T>` (a `ResourceCache<T>` whose loader is `AssetDatabase::read` plus a `Decoder<T>`; `typedJsonDecoder<T>()` for `TypedJsonImporter<T>`), driven by `assets::Updated` at `dispatch()`: `Imported` reloads in place, `Failed` changes nothing, `Removed` warns and keeps the data, and a new `Added` event (a file appears where there was no asset) loads a resource that was waiting for it (`Core/Include/Assets/AssetResources.hpp`, `Core/Src/Assets/AssetResources.cpp`; `UpdateKind::Added` in `AssetDatabase`) | Written and tested 2026-10-19 on the owner's "code it": 21 new tests (20 headless tests of the whole live-reload chain, and one of the `Added` event), 767 in all with the FMA program (766 in `CoreTests`), pass in Debug and Release under `-Werror` with no warning, five full runs in each with no failure, and all 100 `.cpp` of `Core`, `Tests` and `Game` pass `clang -fsyntax-only` for x86_64 Linux. **42 deliberate breakages, 41 caught**: the first pass of 45 caught 41 (one did not compile and was rewritten) and showed two lines of redundant code (an early return that `ResourceCache::reload` makes unnecessary, and a trim of the version table that only saves 16 bytes an asset), removed; **the 1 left cannot be told apart here** (`Added` skipping a result already seen: it differs only after a `Removed` event that was never delivered before the `Added`). Found while designing it: without an `Added` event, a resource whose first load failed because its file did not exist yet would never load when the file appears, since the database published nothing for a new file. **Limits, stated:** a resource built from another resource does not reload when the second changes (the database tracks files: a material on its texture needs a mechanism of its own, phase 2); a first `acquire` of an unimported asset imports it on the calling thread; a decoder runs on the owner thread at the dispatch (a slow one stalls the frame, and the cache cannot yet hand the work to the job system); nothing real reads an asset through it yet. **Not verified:** anything on Linux beyond the syntax check; a reload under load (there is no editor and no real asset type yet) |
| 1 | Components by name and a world that saves and loads (ADR 006): `ecs::ComponentRegistry` (a described struct registered under its stable name, found by name or by type, with function pointers to find, add and remove it); the descriptor kinds `Entity` (`null` or the number of an entity in the document) and `Asset` (a virtual path, `assets::AssetRef<T>`) and the `serialization::ReferenceContext` that lets the walker read and write them without knowing the ECS or the asset database; `ecs::saveSnapshot` and `ecs::loadSnapshot` (`{"$version", "entities": [{"<component name>": {...}}], "assets": [...]}`, an entity's number is its place in the array, all or nothing, errors as `file:line:col`); `ecs::CommandBuffer` (`destroy`, `set<T>`, `remove<T>` recorded during a view and applied after it; a command on a dead entity is skipped and counted); `Registry::entities()`; `AssetResources<T>::acquire(AssetRef<T>)`; and `ENGINE_TYPE` accepts a struct with no members (`Core/Include/ECS/`, `Core/Src/ECS/`, `Core/Include/Serialization/Reference.hpp`, `Core/Include/Assets/AssetRef.hpp`) | Written and tested 2026-10-19 on the owner's "code it" (ADR 006's two questions taken as answered with the recommendations: an entity in a file is a file-local number remapped on load; the ECS keeps one sparse set per component type, and A5's word "archetypes" is corrected to the code): 85 new tests, 852 in all with the FMA program (851 in `CoreTests`), pass in six Debug and four Release runs under `-Werror` with no warning, and all 107 `.cpp` of `Core`, `Tests` and `Game` pass `clang -fsyntax-only` for x86_64 Linux. A snapshot is the same text at 0, 1, 4 and 16 workers and whatever the order the components were registered in (a golden hash of 24 seeded worlds, the same in Debug and Release); a failed load leaves no entity. **109 deliberate breakages: 106 caught by a test, 1 refused by a `static_assert`, 1 that was dead code (removed) and 1 that cannot be told apart** (`commands_.clear()` after the buffer is moved out). The first pass (106) caught 94, 9 did not compile (8 rewritten and then all caught) and 3 survived: **a gap in the tests** (a handle whose index has the high half all ones is not null: closed), **dead code** (an `isInteger()` test and a `uint32` cap in the snapshot's version check that other checks already decide: removed) and the one that cannot be told apart. **Choices made and flagged:** the entity's number in a document is its place in the array **[P]**; a reference to a dead entity is saved as `null` and one to a live entity outside the snapshot is an error **[P]**; a command buffer has no `create` and `set` adds or replaces **[P]**; saving visits every registered type for every entity (entities times types lookups: fine for a few dozen types, to be revisited with a measurement). **Not written:** a binary format for snapshots, a snapshot as an asset with an importer, keeping the components of a mod that is not installed, parallel iteration over views, hooks on a component being added or removed. **Not shown:** anything on Linux beyond the syntax check; a timing of a large world; that anything uses it (no editor, no save file and no mod yet) |
| 1 | `sin`, `cos` and `atan2` for `float` that give the same bits everywhere (`sin` and `cos` of every finite float), `log`, and a normal distribution (`normalDouble`, `normalFloat`, `Stream::nextNormalDouble`; Box and Muller, the cosine half) (`Core/Include/Math/Trig.hpp`, `Exact.hpp`, `Random.hpp`; an addendum to ADR 002, no new decision) | Written and tested 2026-10-19 on the owner's "code it": the series run in `double` in a fixed order and round once to `float` (under 0.5001 ULP), and an argument above pi/4 is reduced by integers, Payne and Hanek's method, with a 288-bit table of 2/pi and a window of 160 bits, so 1e30 is as exact as 2.0. 27 new tests, 879 CTest entries with the FMA program, all passing in Debug and Release under `-Werror`; about 270,000 results match big-integer arithmetic written apart from the engine, and **an exhaustive run over all 1,077,342,245 finite floats above pi/4** showed the reduced fraction always has a bit set in the first word of the product (the nearest float to a multiple of pi/2, `0x6f79be45`, is 2^-29.9 of a quarter turn away), which let a search that no float needs be removed (the shorter code is bit-identical to the longer on every float). Six floats were found whose `log` depends on the last digit of `ln2`, and are pinned. The FMA program passes and a build that allows fusing fails (tried; the golden hash includes `double` results, since float results hide a fused multiply-add). **121 deliberate breakages: 115 caught, 6 equivalent** (each shown: the mantissa mask, the `+ 1` of a negation at 2^-158, `sin`'s and `cos`'s lower limit between the series and the reduction, `>=` for `>` in `atan2`); the first pass of 123 caught 108 and found two gaps (table digits that no result shows, and `ln2`'s last digit: both now pinned) and three branches no float reaches (removed). Cost, Release on this machine: `sin` 2.4 ns under pi/4 and 18 to 19 above it (the C library's 8.5), `atan2` 14 to 15, `log` 10, a normal number 23. **Not written:** `tan`, `asin`, `acos`, `double` versions, the sine half of the normal pairs. **Not shown:** anything on Linux beyond the syntax check of all 108 `.cpp` |
| 1 | The binary format and the blob kind (second half of A17, ADR 003; the two questions taken as answered with the recommendations on 2026-10-19: a blob kind, no checksum): `serialization::writeBinary` / `toBinary`, `readBinary`, `loadBinary` (`Binary.hpp`). A 16-byte header (`EBIN`, format version 1, flags 0, the length of the body), a schema of every enum and struct reachable from the root sorted by name, and a value with no names and no tags (varints, zigzag for signed, floats by their bits, a map in key order); the reader accepts only the one spelling the writer makes, so a damaged file is refused far more often than misread, and reading then writing gives the same bytes. It reads through the same `Value` step as text, so `renamedFrom`, defaults, warnings and migrations mean the same in both; a count in the data never allocates by itself; `BinaryLimits` (untrusted: 16 MiB, depth 64, 1,000,000 values; trusted: no size limit, depth 256) **[P]**. **Blob kind:** a `std::vector<std::uint8_t>` field is bytes, `Value::Bytes`, and strict base64 in JSON (any such field that used to be a list of numbers now is not). **Measured** (Release, 20,000 structs, 998,686 values): 3.3 bytes a value, 23.2% of the compact JSON; writing 11.7 times as fast as text (13.4 ns a value), reading to the typed object 1.5 times (110.8 ns, 56% of it the decode into a `Value`: a reader that skips the `Value` is the known follow-up, not written); a 64 MiB blob 17 times as fast each way. **77 new tests** (956 CTest entries with the FMA program, Debug and Release under `-Werror`, all 113 `.cpp` syntax-checked for Linux) and **235 deliberate breakages: 232 caught, 3 equivalent** (the first pass caught 224 and found one gap, only the last magic byte being tried; 7 did not compile and were rewritten). **Not written:** a binary world snapshot, a binary asset importer, a checksum and compression (the container's, A11), a reader that skips the `Value`. **Not shown:** anything on Linux beyond the syntax check, so the golden bytes were not compared across the two systems. |

---

## 9. Risks

- **Scope.** A galaxy-scale engine is years of work for a team. Mitigation: the non-goals above, the cut order, and a demo
  that proves the hard parts rather than showing breadth.
- **Seams between exact voxels and the far field.** The visible transition is the hardest thing in the pillar "seamless".
  Mitigation: the dissolve blend `vibe-coded` already has is the starting point; spike S2 before anything else depends on it.
- **The far field does not know the player's work.** Edits, caves and overhangs are not in a heightfield. Mitigation: the
  per-tile edit summary (section 5.1), and accepting that caves exist only near.
- **Hot reload of C++ has real limits** (ABI, static state, debug-information locks on Windows). Mitigation: the two-tier
  design, so that live iteration does not depend on it.
- **Realistic worlds need convincing art.** Realism in the data does not make a planet look good; the look needs
  procedural art direction. Mitigation: pick one body first and make it look right.
- **Modding surface creep.** Every exposed API is a promise. Mitigation: a versioned API, small at first, with
  sample mods that are tested in CI.
- **Mod security.** A mod is untrusted input: a malicious one could try to read or write outside its folder, run native
  code, exhaust memory or time, or reach a bug in a parser or in the script host. No sandbox is provably escape-proof,
  so the aim is layers and a small surface: no native code from mods, a sandboxed script runtime with budgets and a
  small capability-style API, the VFS as the only door to files (written; its gaps are in section 8.2), size and count
  limits and fuzzed loaders. Mitigation: the decision record `Docs/adr/001-modding-security.md` (written 2026-10-16,
  proposed, three questions for the owner) before any scripting code depends on it, and security as a criterion of
  spike S5.
- **VRAM and memory.** The 4 GB laptop already ran out with ray tracing. Mitigation: budgets from phase 0 and a memory view in
  the editor from phase 2.

---

## 10. Open questions for the owner

1. **[D]** Voxel look: cubic blocks (A3), with free-form roads, rails and buildings beside them (A13). **[D]** Block size: 1 m (2026-10-15).
2. **[D]** Exact voxels near, the far-terrain model far, no voxel LOD (section 5.1). Answered 2026-10-15.
3. **[?]** Planet sizes: real sizes (Earth 6,371 km, so surfaces of 5x10^14 m^2), or compressed for gameplay?
4. **[?]** Real solar system: how many bodies in the year-1 demo (Earth's Moon and Mars are the obvious ones)?
5. **[?]** Reference hardware and minimum GPU: are the two machines of section 3.1 the right floor and ceiling?
6. **[?]** Where does this document live from now on: the repo only, or also Notion? (The Notion roadmap of 2026-09-25 predates
   this direction and the owner says it has lost its meaning: archive it, delete it, or keep it as history?)
7. **[?]** Name: is there a working title for the engine?
8. **[P]** Create-likeness (section 5.2): machines and carriages **assembled from parts by the player** (recommended, with a
   block able to be a big model) rather than placed as finished models? And is kinetic power (shafts, gears, stress) the
   game's power system, or only the look?
10. **[?]** The generation graph on the GPU (section 6.4) is a preview only, the CPU result being what is saved and
    hashed, since a GPU cannot give the same float results as the CPU or as another vendor's GPU (A16)? Recommended yes.
9. **[?]** Modding security (ADR 001): native-code mods forbidden for good? Every mod untrusted in release builds, relaxed
   only in development builds? Which base-game files (shaders especially) may a mod replace? The first two are
   recommended yes; the third has no recommendation yet.

---

## 11. Working agreements

- No code before "code it"; decisions are made in conversation and written here or in a decision record first.
- Prototypes are throwaway and answer one question; their code is not the foundation.
- Every phase ends with a measured, runnable result; claims of speed come with numbers (hashes before and after).
- The engine is built on the `development` branch (reset from `master`); `vibe-coded` and
  `tutorial` stay untouched as references. Dependencies there: glfw, glm, imgui (docking), stb and
  tinygltf (v3.0.1, a C library with a plain C API).
- Documentation (CLAUDE.md, this plan, the decision records) is updated in the same piece of work as the code it describes.
