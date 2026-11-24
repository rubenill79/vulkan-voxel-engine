# ADR 014: Terrain as data: a generation graph, evaluated on the CPU to the same bits, with a live preview

Status: **proposed 2026-11-17; the four questions of the section "Questions for the owner" were taken as answered with the recommendations on
2026-11-17 (questions 1 to 3 by the owner's "ADR 014", in reply to a proposal that carried those three recommendations; question 4, which
was added while writing the record, by "all recommended" the same day); coded and tested on 2026-11-17 and 2026-11-18, with its "Result" at the end (not
committed; the owner has not run it in a window).** Everything below is **[P]**: the numbers that would settle it
(the cost of a graph against a hand-written generator, the time from an edit to a new tile) are measurements the coding took, and the "Result" has them.
It is the second piece of phase 3 ("Editor and data model": an inspector from reflection, undo and redo, console, settings, localization;
**a generation graph with a live preview**) and the one that is its exit criterion: "change a parameter, see the terrain regenerate without
a restart". ADR 013 made data editable from inside the engine and said, in its first paragraph of "What the rest of the engine asks of
it", that the stand-in for a generator was the scene file, "since there is no generator in this repository yet". This record is that
generator's data form.

## Question

What does the engine need so that **terrain is data**: a graph of nodes that is a described value (so documents, undo, the inspector, live
reload and the editor layer of ADR 013 work on it with no code of their own), that is evaluated on the CPU to **the same bits at any
thread count and any batch size** (ADR 002), that can **reproduce what a hand-written generator gives** (the check that it is a
generator and not a toy), and that is **seen regenerating in front of you** while it is edited, without stalling a frame, without
trusting a file from a mod, and **without fixing what the sphere (spike S2) and the planet's physical parameters (phases 4 and 5) have
still to settle**?

## What the rest of the engine asks of it

1. **The plan's own words (section 6.4).** "Planet generation from physical parameters ... feeding the climate and the biomes; generation
   as a graph of nodes evaluated on CPU and GPU, deterministic by seed. **Y1** (bit-identical on the CPU, which is the truth; a GPU
   evaluation can only be a preview: A16.)" Section 6.8: "Generation-graph editor with live preview on the planet." Phase 3's exit
   criterion is the sentence in the status above. The plan's "far-terrain model" **[D]** (exact voxels near the player, tiles *sampled from
   the generator* far away) is a second consumer of the same evaluation, so a preview tile is not throwaway code: it is the first far tile.
2. **The same numbers everywhere (A16, ADR 002).** A graph is deterministic code: exact float operations only, none of the C library's math
   functions, no fused multiply-add, fixed-order sums. The result of a sample must not depend on the thread, the batch it was evaluated
   in, the order of the batch or the build.
3. **Phase 5 ports the generator (section 7).** `vibe-coded`'s generator (30 biomes, rivers, caves, a climate table) is the reference
   implementation. This record does **not** port it: it builds the data form that the ported generator will be written in, and proves it
   against the one generator this repository already has, spike S3's.
4. **Modding is a pillar.** A mod adds or replaces a graph file in the VFS like any other file; the file is untrusted data. A wrong graph
   is a message that names the node and the field, never an `ENGINE_CHECK` and never a hang (`FrameEntry`'s rule, ADR 012).
5. **Live reload and the editor (ADRs 005 and 013).** A graph is an asset that reloads in place and a document that is edited as a working
   copy; the consumer keeps the last good result when an edit is wrong, as `SceneView` does.
6. **One owner thread, no stall in a frame (ADRs 004 to 012).** Evaluation runs on the job system; what the owner thread does for a
   regeneration is bounded by a budget; a newer edit cancels the work of an older one (ADR 007).
7. **Tests that fail when the code is wrong.** The silent bugs are a result that depends on the batch, an operation that is not exact, a
   validator that lets a cycle or a type error through, a stale result that is shown. All of them are pure and testable headless.

## What exists (read, 2026-11-17)

- **The noise** (`Core/Include/Math/Noise.hpp`): `gradient` in 2D and 3D, `fractal` and `ridged`, pure functions of a `double` position and
  a `uint32` seed (the lattice cell is an `int64_t`, only the fraction is a `float`), ports of `vibe-coded`'s with exact operations only.
  `Scalar.hpp` has `mix`, `clamp`, `smoothstep` and `smootherStep`; `Exact.hpp` has `exp`, `log`, `pow`; `Hash.hpp` has the lattice hash.
  **Everything a first set of nodes needs to call exists and is tested; none of it has to be written.**
- **Spike S3's generator** (`Spikes/S3/Terrain.cpp`, 113 lines) is the one generator in the repository, and reading it shows **two different
  kinds of work**. First, *field algebra*: `continent = fractal(x/256, y/256, 4, seed)`, `mountain = ridged(x/128, y/128, 4, seed + 17)`,
  `rise = smoothstep(-0.1, 0.25, continent)`, `height = 44 + 60 * continent + 80 * mountain * rise`, and a cave field
  `gradient(x * 0.045, y * 0.045, z * 0.06, seed + 99)`; positions are `double`, fields are `float`, and the order of the float operations
  is the order of the source. Second, *a column recipe* that is not algebra: the surface is `floor(height)` clamped to 2..124; a column
  is a beach (surface at most sea level + 1: sand over sand), snowy (surface at least 92: stone over stone, with a block of snow above) or
  grass (grass over dirt, with a tall plant above where `(hash(x, y, seed + 3) >> 8) & 7 == 0`); the soil is 4 blocks deep, below it
  stone; stone from z = 3 down to the soil is carved where the cave field exceeds 0.2; water fills from the surface up to sea level 36.
  **Its pinned hash covers the block bytes only** (`generateOne`: xxHash64 of the 8 chunks of a column, the column hashes combined in
  order; 33 x 33 columns, seed 1337): **`597a2e4fad553cd3`**, the same at 0, 1, 4 and 16 workers on Windows and on Linux, in a CTest
  entry that CI runs (`spike_s3_hashes_are_the_pinned_ones_at_every_worker_count`, with a control beside it that lets the generator fuse
  and must change the hash). One thread generates a column of 16 x 16 blocks in **219 microseconds** (238 ms for the 1,089), the caves and
  the block writes included.
- **Serialization** (ADR 003) has structs, enums, sequences, optionals and `std::map<std::string, T>`; the editor's inspector draws all of
  them with Add and Remove (ADR 013). **It has no sum type**: a value that is one of several structs, by a tag, is not a kind. That is
  the one thing a node of many shapes would want, and question 4 is about it. `universe::FrameEntry` and `buildFrames` are the precedent for
  the other half: data that is validated field by field, with the item and the field named in each refusal, **before** anything that can
  reach an `ENGINE_CHECK`.
- **Assets and documents.** `TypedJsonImporter<T>` and `assets::AssetResources<T>` (ADR 005) cook a described type to canonical JSON and
  reload the resource in place; `edit::Document::make<T>` and `editor::Workspace` (ADR 013) edit a working copy and save into the editor
  layer; `Game/Src/SceneView.cpp` is the pattern (a document from a loaded resource, a rebuild when the revision moves, the last good scene
  kept when an edit is refused).
- **Jobs** (ADRs 004 and 007). `parallelFor` (pieces depend only on `count` and `grain`, so a result built per piece and combined in order is
  the same at any worker count), `JobGroup::cancel()` (the queued jobs of a group are dropped; a running one is never interrupted), the
  version stamp that makes a stale result be ignored, `jobs::Budget` for what the owner thread may spend in a frame, the rule of about 50
  microseconds a job, and `memory::ScratchScope`, a per-thread arena that a job takes its temporaries from.
- **The GPU can take a mesh made at run time.** `rhi::MeshPool::create(uploader, vertexBytes, vertexCount, alignment, indices)` may be called
  **from any thread**; the scene shader pulls a 32-byte vertex (position, normal, texcoord) by address; a `Mesh` retires itself when it is
  dropped; the uploader's budget is 16 MiB a frame. **A texture made at run time cannot**: `GpuTextures::acquire(path)` is path-based
  (ADR 010), so a colour that comes from the graph has no way to the shader except through an image that is an asset.
- **What does not exist:** any field, graph or generator type in `Core`; any evaluation of a described structure; a runtime texture.

## The design

### A. A graph is two parts of one document

1. **Fields.** A set of **named nodes**, each with an `op`, named **input ports** that point at other nodes by name and named **parameters**
   (doubles). A node is evaluated at a **sample point** `(x, y, z)` given as three `double`s (a position is never a `float` here, as
   nowhere in the engine: the evaluator reads the same `double` that ADR 008 builds) and gives one value of a type: `F64` or `F32`. A seed
   enters from outside the graph (the world's), and a noise node's own `seed` parameter is **an offset added to it**, as `seed + mountainSeed`
   is in S3.
2. **Column rules.** A small, **fixed structure** (not a language) that turns fields into blocks, for the voxel generator: the field that
   is the surface and its limits, a list of **profiles** chosen by ranges on named fields (first match wins; S3 needs only the height) each
   with a top block, a soil block and depth, and a cover block with a chance (a power of two: the test is S3's mask of the hash's bits), a
   carving field with its threshold and its range of heights, and a sea (a level and a block). Block **names** are in the document and a
   **palette** that the host passes maps them to its ids, so the graph knows no block table and an unknown name is a refusal. The preview
   does not use the rules (see E); they are here because a graph that stops at the height field cannot be shown to reproduce a generator.

The ops of version 1 are **a closed table**, about twenty, in four families (the exact list is settled by the coding and pinned as a golden
of the table, as `Usage.hpp`'s is): the sample point (`position.x`, `.y`, `.z`: `F64`) and domain arithmetic (`f64.scale`, `f64.offset`,
`f64.add`, `f64.mul`: `F64`, for scaling and for warping); noise (`noise.gradient2`, `noise.gradient3`, `noise.fractal2`, `noise.ridged2`:
`F64` in, `F32` out, with `octaves` and `seed`); and field arithmetic on `F32` (`f32.const`, `add`, `sub`, `mul`, `div`, `min`, `max`, `abs`,
`neg`, `clamp`, `mix`, `smoothstep`, `smootherstep`, and `pow`, `exp`, `log` through `math::`). **There is deliberately no multiply-add
node**: the order of association is the graph's own, and a node that fuses would invite the one thing ADR 002 forbids. A division by zero or
a `log` of a negative gives an infinity or a NaN, which is the same on every machine; a consumer that needs an integer goes through
`floorToInt64`, which saturates and makes a NaN 0.

**S3's height as the data it would be** (an illustration of the shape, not the final field names; the whole of S3 is about 25 nodes):

```jsonc
{"$version": 1, "nodes": [
  {"name": "x", "op": "position.x"},  {"name": "y", "op": "position.y"},
  {"name": "cx", "op": "f64.scale", "inputs": {"in": "x"}, "params": {"by": 0.00390625}},   // 1/256, exact
  {"name": "cy", "op": "f64.scale", "inputs": {"in": "y"}, "params": {"by": 0.00390625}},
  {"name": "continent", "op": "noise.fractal2", "inputs": {"x": "cx", "y": "cy"}, "params": {"octaves": 4, "seed": 0}},
  ...
  {"name": "rise", "op": "f32.smoothstep", "inputs": {"in": "continent"}, "params": {"edge0": -0.1, "edge1": 0.25}},
  // height = (44 + 60 * continent) + ((80 * mountain) * rise): the association is three nodes, as in the source
  {"name": "height", "op": "f32.add", "inputs": {"a": "base", "b": "ridges"}}
]}
```

A **float parameter is the document's `double` rounded to `float`**. For `-0.1`, `0.25` or `0.2` that equals the source's literal `-0.1f`,
but in general a decimal rounded twice (to `double`, then to `float`) can differ from one rounded once, in rare cases: the coding checks
every float parameter of the S3 graph against the literal it replaces, and the evaluator says the rule in its header.

### B. Compile once, evaluate in batches

`compile(graph, palette, limits)` turns the document into a **program**, plain data: the nodes in an order in which every input comes
before its user (a cycle is a refusal, since a name may point forward), the dead nodes left out, a slot for each live node, the constants
read, the types checked at every port. It returns the program or **every problem it found** (the first 20 and a count, like a `ReadReport`),
each naming the node and the port or parameter. It does **no folding and no reordering of arithmetic**: what the document says is what runs.

`evaluate(program, batch, outputs, arena)` runs the program over a **batch of sample points**, a structure of arrays, **one tight loop for
each node**: the interpreter's cost is a loop's entry for each node and a batch, not a call for each node and a sample (which is what a tree
walked sample by sample costs, question 1). The registers are arrays of the batch's length taken from the thread's scratch arena
(`ScratchScope`), so evaluating allocates nothing from the heap. **Each lane is a pure function of its own inputs**: the batch's size, its
order and the lane's neighbours cannot change a result, and the tests say so by evaluating the same points in batches of 1, 7, 64 and
1,000 and in a shuffled order and comparing bits. The noise nodes are scalar loops (a hash and a table lookup for each corner); the
arithmetic nodes are loops that a compiler may vectorize, and an exact IEEE operation gives the same bits in a lane of a vector as alone.
The proposal for how fast it must be is in the decisions, and the way to be faster if it is not is a **fused kernel for the hot chains**,
measured, not a different design.

For a column, `generateColumn(program, coordinate, seed, palette, sink)` evaluates the surface field over the column's 16 x 16 points as
one batch, then the carving field over each block column's range of heights as a batch of up to 124 points (**the long batch is where most of S3's
noise calls are**: tens of 3D samples for each block column, against eight 2D ones for its height; that the caves are also most of its
time is read from the call counts, not measured), and writes blocks through a sink that the host gives (S3's chunks, later the world's storage): `Core` does not know the
chunk layout.

### C. Determinism, as ADR 002 states it

Only `math::` functions and exact IEEE operations (`+ - * /`, `sqrt`, `fabs`, comparisons, conversions) appear in an op's evaluation;
`std::pow`, `std::exp`, `std::sin` and the rest of the C library's are not used, and **a test scans the sources of `Core/Src/Gen/` and
`Core/Include/Gen/` for them**. That scan is **a debt of ADR 002** (its verification item 6: "a scan of the deterministic code for the
banned calls, run as a test (it should come with the first real generator code)"), and this is the first real generator code, so the
record pays it here, in a form the next deterministic folder can reuse. `Core` already carries `-ffp-contract=off` as a public option;
`FmaTests` gets the evaluator's `.cpp` and the new tests compiled with `-mfma -O2`, as it has for `Universe/`, and they must give the same
goldens. A sum is in a fixed order (`fractal` adds its octaves from the first); nothing is reduced across lanes or across threads.

### D. The graph is an asset, a document and a limited input

- **A described type** (`ENGINE_TYPE(gen::GraphFile, "gen.Graph", 1, ...)`) with a `TypedJsonImporter` for the suffix `.generator.json`, an
  `AssetResources<gen::GraphFile>` for the resource, and `edit::Document::make<gen::GraphFile>` for the editor. **Nothing new is needed to
  edit it, undo it, save it into the editor layer, reload it or put it in a mod.**
- **A node is one struct**: `{name, op, inputs: map<port, node name>, params: map<name, double>}`, the shape that needs no new kind
  (question 4 weighs the alternative). **An op table** is the one place that says, for each op, its ports and their types, its parameters
  with a default, a range and a unit, its cost in units, and how it is evaluated; the validator, the evaluator and a later inspector hint
  all read it. Unknown ports and parameters, a missing one with no default, a number that is not finite or out of its range, a type that
  does not fit, a duplicate name and a cycle are each a refusal with its message.
- **Limits, because a mod's file is untrusted**: a number of nodes, a depth, a parameter range for each op (`octaves` 1 to 16), and a
  **static cost for each sample** (the sum of the ops' costs, with an octave counted for each octave) that is refused above a limit. These
  are proposals, as the VFS's 64 MiB and 100,000 are; the point is that a graph cannot be written whose one piece of work takes seconds.
  The evaluator also needs no memory but the batch's registers, so a graph's memory is bounded by nodes times batch length times 8 bytes.
- **A wrong edit keeps the last good program.** The consumer compiles a loaded resource and, when `compile` refuses, keeps the program it
  has, shows the messages (the inspector's row shows a refusal already) and logs them once.

### E. The preview: a tile of the generator, regenerated on jobs and cancelled by the next edit

The preview shows **the generator's own samples**: the same program evaluated at a grid of points (for example 256 x 256 at 4 m, a square
kilometre), so **it is not an approximation of the terrain, it is the terrain at those points**, and the far-terrain tile of the plan is
this same function over a bigger grid.

- **A request** is `{graph version, document revision, origin, spacing, count}`. The service on the owner thread, once a frame, compares the
  document's revision with the last one asked for; when it moved, it **cancels the previous request's group** (ADR 007: queued pieces are
  dropped, a running one finishes) and starts a new one with a group, buffers and a stamp of its own; a superseded request is kept until its
  group has finished and then freed. The work is a `parallelFor` over **rows of the tile as pieces of at least about 50 microseconds** (the
  grain rule), each piece one batch.
- **Only the newest result is installed**, and within a budget (`jobs::Budget`): a result whose stamp is not the newest is dropped and
  counted, as the asset database does with a stale import. The vertex bytes (position, a normal from central differences, a texcoord) and
  the indices are made **on a job**, and `MeshPool::create` is called from it, so the owner thread's part is to swap which mesh the scene
  draws; the old `Mesh` retires itself. A 256 x 256 tile is **about 3.5 MiB** (65,536 vertices of 32 bytes and 390,150 indices), inside one
  frame's 16 MiB of uploads, so it shows a few frames after it was asked for, as every mesh does.
- **What the tile shows is the height field** (the node the rules call the surface, before the `floor`), clamped up to the sea level, and its
  colour is a **texcoord into a ramp image that is an asset** (`textures/`, the existing path: sea, sand, grass, rock, snow), since a texture
  made from the graph cannot reach the shader yet. It does not show caves or block types: a section or a voxel preview is the alternative
  that question 2 did not choose, and a **runtime texture** (a `GpuTextures` path from memory) is a small follow-up that would let a second
  field, a biome, colour the tile.
- **In `Game --scene`**: an optional entry of the scene file names the graph, the frame the tile sits in, its origin and its size, as data
  that the inspector already edits; the tile is an object of the scene with a `Placement` like any other, so it is drawn camera-relative with
  everything else. The graph's own document is a second document in the same `Workspace`, with its own history (ADR 013, question 4).
- **The cost of one regeneration** has a bound that S3 gives without a new measurement: its 219 microseconds a column include the caves and
  every block write, so the height alone for the 256 samples of a column is **less than 0.86 microseconds a sample, and the 65,536 samples
  of a tile less than 56 ms on one thread**, if the graph costs what hand-written code costs; at 16 threads, a few milliseconds. The coding
  measures the real figure and the time from an edit to a tile on the screen.

### F. Where the code lives

**`Core/Include/Gen/` and `Core/Src/Gen/`**, namespace `gen`, with `Tests/Gen/`: the graph's types, the op table, `compile`, `evaluate`,
`generateColumn` and the tile function, **pure, with no graphics and no ImGui**, as `Edit/` is, so that the console and a script can drive
them and the same code is the far-terrain's. The preview service that owns the requests and their groups is `Core` too (it needs the job
system and not a GPU); **the tile's mesh and the scene wiring are in `Game`** (with the `Editor` library for the document's window), since
they need `Render`. L3 has no library of its own yet and this record does not make one: if phase 4 wants `Universe` and `Gen` apart from
`Core`, that is a CMake move.

### G. S3 as data, the acceptance test

The test that says it is a generator: **`Spikes/S3/Main.cpp` gains `--generator <file>`**, which generates the columns through the graph
(with S3's block table as the palette and S3's chunks as the sink) and hashes them the way it does today, and a new CTest entry holds **the
same `597a2e4fad553cd3` at 0, 1, 4 and 16 workers**. The spike stays, as ADR 007's work made it stay, until phase 5's generator takes the
job; the graph's answer is checked against it and not against a copy. Before the block bytes, a Core test compares the **fields** (the
height and the carving value) with the formulas **written out in the test as plain C++**, at a lattice of points that includes negative
and far coordinates, so that a failure says which field and where, not only that a hash moved.

## What is not in this record

- **GPU evaluation.** Plan question 10 stays **[?]** (question 3).
- **A node canvas** (boxes and wires). v1 edits the graph as the inspector shows any document: a list of nodes with their maps. A canvas
  is its own record and a lot of ImGui; it needs this data form first.
- **Sub-graphs, functions, a graph that includes another.** A graph is one file; `AssetRef` between graphs is not read by the evaluator.
- **The sphere.** The sample point is three `double`s and no node assumes a plane **except the 2D noises**, which on a sphere would show the
  distortion of a map projection and a seam; a planet's graph would sample 3D noise at the surface point. How the voxels' grid, the
  far-terrain model and the edits sit on a sphere is spike S2. **The planet's physical parameters** (mass, radius, flux, composition,
  a tectonic seed) and **climate and biome nodes** are phases 4 and 5.
- **Incremental evaluation.** An edit re-evaluates the whole tile; caching the unchanged nodes' registers between edits is a measured
  follow-up if the tile's time asks for it.
- **A mod's own ops.** The op table is the engine's; a mod writes graphs from it. A mod that defines an op needs the script bridge (S5).
- **A runtime texture** and the voxel (section) preview, as above.

## Decisions (all [P])

1. **A graph is a described value of named nodes**, `{op, inputs by port name, params by name}`, with a fixed column-rule structure beside
   it (A). **No sum type is added to serialization** (question 4, answered (a)); a `Variant` kind is the known follow-up for when a second consumer needs one.
2. **Evaluation is a compiled program over batches of sample points**, one loop for each node, exact operations only, no folding and no
   fused node, registers from the thread's scratch arena (B, C).
3. **The graph's result is the same bits at any worker count and batch size and order**, and is held to S3's pinned generation hash at 0, 1, 4
   and 16 workers (G). A graph that cannot reproduce S3 is a graph that is wrong, or a hash that is.
4. **Speed bar (the owner was asked to move it and did not, 2026-11-17; it is still a guess until measured): single-threaded, generating S3's 33 x 33 world through the graph takes at most 1.5 times
   what the hand-written generator does** (238 ms). The report gives the ratio at 1, 4 and 16 workers. Over the bar, the answer is fused
   kernels for the hot chains, not a different design. 1.5 is a guess at what a batch interpreter costs over noise-dominated work, to be
   replaced by the measurement. **Measured (2026-11-19, see the Result): 1.16 to 1.18 at 0, 1 and 16 workers, so the bar is met and the guess was generous.**
5. **The preview is a CPU tile of the generator's own samples**, in `Game --scene`, regenerated on jobs, cancelled by the next edit,
   installed newest-only within a budget (E).
6. **A wrong graph is messages and the last good program**, never an `ENGINE_CHECK` reachable from a file, and never a graph whose cost for
   a sample is over the limit (D).
7. **The code is `Core/Include/Gen/`** for everything that needs no GPU (F).

## Questions for the owner

**Answered 2026-11-17 by the owner, with the recommendations: questions 1 to 3 by "ADR 014" and question 4 (added by the record's author while
writing it) by "all recommended".** So: (1) a program compiled once from the document and run over batches of sample points; (2) a CPU tile of
the generator's own samples, meshed and drawn in `Game --scene`; (3) no GPU evaluation in version 1, and plan question 10 stays **[?]**; (4) one
uniform node and an op table, with no `Variant` kind added to serialization. **The speed bar of decision 4 was put to the owner as a number to
move and was not moved.** As in ADRs 011 to 013 these are the owner's word on the choices; the design stays **[P]** until the measurements
are in. The options are kept below as they were written.

1. **How is a graph evaluated on the CPU?** (a) **A program compiled once from the document and run over batches of sample points, a loop for
   each node** (recommended): the cost of walking the graph is paid once for a batch of up to 256 or more points, the long batches S3's caves
   need are what it is made for, and nothing is generated or loaded at run time; the cost is a compile step, a type checker and an op table.
   (b) **A tree walked for each sample**, each node a function call: the least code and the easiest to read, and the walk costs a call and a
   branch for every node of every sample, which for a cave field evaluated at 124 heights in each of 256 columns is the cost; it can be
   made faster only by becoming (a). (c) **Generate C++ or Slang source and compile it** (what a "node graph to shader" tool does): the
   fastest by far and a compiler in the loop of an edit, a build of what a mod gave us (the security picture of ADR 001, and spike S4's cost),
   and a determinism proof for each generated file; not for year 1.
2. **What does the preview show?** (a) **A tile of the generator's own samples, meshed and drawn in `Game --scene`, regenerated on jobs**
   (recommended): it is the terrain at those points, it is what the far-terrain model is anyway, it needs a mesh made at run time and a ramp
   image that exist, and it shows continents and mountains but not caves or block types. (b) **A section of voxels through the S3 mesher**: it
   shows the real blocks, and it is heavier and ties the preview to the chunk's shape before spike S2 has said what the chunk is on a
   sphere. (c) **A heightmap as an image in an ImGui window**: the least work and no 3D, and a texture made at run time does not exist yet,
   so it would need that first.
3. **Is there a GPU evaluation in version 1?** (a) **No** (recommended): the CPU result is the truth (A16), the preview is the same program,
   and a GPU path is a thing to measure against a CPU preview that turned out to be too slow, not to guess. Plan question 10 (a GPU graph is a
   preview only) **stays [?]**. (b) **A Slang translation of the node set for the preview only**: a faster preview of a big tile, a second
   implementation of every op that can disagree with the first, and a determinism rule that says it never counts.
4. **How does the data say what a node is?** *(Answered: (a).)* (a) **One uniform node and an op table** (recommended): `{name, op, inputs,
   params}`, the op table validating the ports and the parameters; **no change to serialization**, a document that is easy to write by hand
   and to diff, an inspector that already draws it (a map of numbers is a map of numbers); the cost is that the inspector shows every node
   as the same fields, and what a node's parameters mean is in the op table's hints and not in the type. (b) **A `Variant` kind in the
   descriptors**: a node is one of several structs, the schema is exact, the inspector shows only a node's own fields, and a mod can describe
   its own ops; the cost is a new kind through the walker, the binary format, the JSON schema, `setValue` paths, the inspector and
   their tests (ADRs 003 and 013's, mutation-tested and committed), and **a change of this document's format** (a `$version`) when it
   arrives. It is the right answer when a second consumer needs a sum type (a block's definition, an entity's behaviour) and not for this
   one; the record keeps it as the known follow-up.

## What the coding has to show

In this order; each ends with numbers, and a piece that does not meet its bar is not followed by the next.

1. **The op table, the types and the validator** (pure): a golden of the table; **each refusal with its message** (unknown op, port or
   parameter, a missing one, a type mismatch, a duplicate name, a cycle, a number that is not finite, out of range, over the limits);
   **hostile files** (a graph of 10^6 nodes, 100,000 levels of names that point at each other, a name of 10^6 bytes, a parameter of 10^300)
   through the real importer; **and a run of the loader and `compile` on random and mutated documents with an assertion handler that fails
   the test on any `ENGINE_CHECK`**, since "no file reaches a check" is the claim.
2. **The evaluator**: goldens of a fixed graph at a lattice that includes negative and far coordinates (1e9, -1e9); the property that the same
   points in batches of 1, 7, 64 and 1,000 and in shuffled order give **the same bits**; the graph's noise nodes against `math::noise` called
   directly; **`FmaTests` with the evaluator compiled with `-mfma -O2`**; the source scan for forbidden functions; the control that takes one
   exact operation out and must change a golden.
3. **S3 as data**: the fields against the formulas written out (G), then **`597a2e4fad553cd3` through the graph at 0, 1, 4 and 16 workers on
   both systems**, and **the speed ratio against 238 ms** at 1, 4 and 16 workers (the bar in decision 4).
4. **The preview service**, headless, on a pool with no workers and `runQueued()` so that "started and not finished" is a state a test can
   stand in: an edit cancels the previous request's queued pieces (the count is exact); a result that finishes after a newer request began is
   dropped; only the newest is installed; a budget that is spent still installs one; a superseded request's buffers are freed after its group
   finishes; destroying the service waits. And **the time from an edit to an installed tile** for 256 x 256 at 0, 4 and 16 workers, reported.
5. **The tile on the screen**: the mesh drawn offscreen and read back for a frozen graph (**image regression**, a tolerance of two levels, in
   `RenderGpuTests`), **zero validation messages with the synchronization checks on**, and an editor test (`EditorTests`) that a change of
   a parameter in the document moves the revision and a refused edit keeps the last tile. **The owner's run of `Game.exe --scene` is what
   shows the feel of an edit; no test does.**
6. **A mutation pass over `Core/Src/Gen/`** and the service, as every layer has had, with the survivors judged in a "Result" section.

## Consequences and costs

- **A new folder and a second op table.** The op table is one more place that knows every op; keeping the signature, the parameter range, the
  cost and the evaluation in one entry per op is what stops the validator and the evaluator from disagreeing.
- **The inspector shows a graph as maps.** A person editing `"octaves"` and `"scale"` sees the names the table gives and a tooltip key, not a
  form built for the op; that is what question 4 (a) costs, and the canvas that would replace it is later.
- **The compile step is a place for a bug that a hash would not see** if two wrong things cancel; the fields-against-formulas test and the
  hostile-input tests exist for that, and the mutation pass is the check of the checks.
- **The graph's cost for a sample can be large and honest** (16 octaves of 3D noise on a thousand nodes); the static cost limit is what keeps a
  mod's file from being a denial of service, and it is a proposal whose number only a real graph can set.
- **The tile and the voxels agree by construction** and the preview is slow to draw only as the evaluator is slow: the preview cannot
  disagree with the world, which a GPU preview or a second implementation could.
- **It does nothing for the sphere.** A flat sample point is what S3 has and what the coding can check; the choice of how a planet's graph
  is sampled is S2's, and this record's evaluator takes a point and does not care where it came from.

## Result

**Coded and tested on 2026-11-17 and 2026-11-18, in the order of "What the coding has to show"; committed on 2026-11-19, and `Game --scene` has never been run in a
window.** The decisions stay **[P]** until the owner has run it. The code is `Core/Include/Gen/` and `Core/Src/Gen/` (10 headers and 8 sources, 2,255 lines),
`Tests/Gen/` (8 files, 140 cases, 4,215 lines) with `Tests/Math/NoiseColumnTests.cpp` (5 cases), `Tests/GenFusedControl/` (a program of its own, one CTest
entry), `Tests/Support/GenFixtures.hpp` and `CanaryResource.hpp`, `Tests/Editor/GeneratorEditTests.cpp` (2 cases), the `--generator` option of `Spikes/S3`
with its document `s3.generator.json`, `Game/Src/TerrainView.{hpp,cpp}` (340 lines) with `Game/Resources/generators/terrain.generator.json` and
`textures/height-ramp.png`, and `SceneList::addMesh` in `Render`. **Verified at the end:** Release, 1,907 CTest entries without the GPU, all passing
under `-Werror` (`CoreTests` 1,510 cases, `FmaTests` 216, `RenderTests` 334, `EditorTests` 56 cases and 668 assertions, `game_scene_check` with 213 checks);
Debug, 1,908; **`RenderGpuTests` 148 cases and 101,186 assertions in Debug and in Release, with the validation layer and its synchronization checks silent**; the 31
new or changed `.cpp` pass `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers under `-Werror`.

### The numbers, in the order of the record

1. **The op table, the types and the validator.** **28 ops** (the record said about twenty): the sample point (3), domain arithmetic (5), noise (4) and field
   arithmetic (16), pinned as text by a golden (`the_op_table_is_pinned_as_text`) and checked entry by entry (ports, parameters with a default and a range,
   a cost). Each refusal has its message with the node and the field (a table of cases), 20 problems are reported and the rest counted, names are cut to 48
   bytes between UTF-8 sequences and a control character is shown as `?`. The limits are proposals: **4,096 nodes, a depth of 64, a name of 128 bytes and a cost of
   100,000 for a sample**, each tested at its edge. **Hostile files** go through the real reader (a number no `double` holds, one the op's range refuses,
   100,000 levels of nesting, a name of a million bytes), and `no_random_graph_reaches_an_engine_check_and_every_accepted_one_is_consistent` runs random and mutated
   documents with an assertion handler that fails on any `ENGINE_CHECK`.
2. **The evaluator.** The terrain graph gives **the bits of the hand-written formulas** at a lattice with negative and far coordinates (1e9, -1e9) and at ten thousand
   random places, and **the pinned golden `0x4527e143501a6513` is also the hash of the hand-written formulas**; every op gives the bits of its scalar reference at ordinary
   and at hostile points; the same points in batches of any size, in any order of the lanes, beside any neighbours and at any number of workers give the same bits.
   **`FmaTests`** compiles the evaluator and its tests with `-mfma -O2` and gets the same goldens, and the control **`gen_evaluator_that_may_fuse_gives_other_hashes`** (the evaluator
   built with `-ffp-contract=fast`) changes the hash, so a pass means something. **The debt of ADR 002's verification item 6 is paid**: `BannedCallsTests` scans the sources of
   `Core/Src/Gen/` and `Core/Include/Gen/` (18 files, and the test fails if there are fewer) for the C library's math functions, and the same scan runs over `Math/` and `Universe/`.
3. **S3 as data.** `spike_s3 --generator Spikes/S3/s3.generator.json` gives **generation hash `597a2e4fad553cd3` and mesh hash `6d720e730fde8f9f` at 0, 1, 4 and 16 workers**
   (CTest `spike_s3_generator_document_gives_the_pinned_hashes_at_every_worker_count`, label `golden`, also through the task graph). **The speed ratio, Release, idle machine, best of the
   runs, twice, in ms for 33 x 33 columns of 8 chunks (8,712 chunks): hand-written / graph.** 0 workers: 236.7 / 275.7 and 236.6 / 275.3 (**1.16**); 1 worker: 121.1 / 140.2 and 120.7 / 140.0
   (**1.16**); 4 workers: 52.7 / 66.9 and 61.5 / 65.8 (1.27 and 1.07: the 4-worker rows moved between runs by more than the ratio); 16 workers: 28.3 / 33.0 and 27.1 / 32.0 (**1.17 and 1.18**).
   **The bar of decision 4 (at most 1.5 times) is met, with 16% over the hand-written generator, and the scaling is the same (8.4 to 8.7 times at 17 threads)**, so no fused kernel is needed.
4. **The preview service.** `Tests/Gen/TileTests.cpp` (23 cases) and `TilePreviewTests.cpp` (11): the next request cancels the queued pieces of the one before and the count is exact; a result that finishes
   after a newer request began is dropped and counted; only the newest of two waiting results is installed; a budget that is spent still installs one and frees one request a call after that; a request
   that still has jobs queued is not freed; the generator is kept alive by the request and let go of when it is freed; the product (a mesh) is made once, by the last piece, from the whole tile, and not for
   a cancelled request; a refused request cancels nothing and keeps the stamp; destroying a service waits for the job that runs; **every request ends in exactly one way (installed, stale or cancelled)
   whatever the workers do**; the same tile comes out at 0, 1, 4 and 16 workers and in pieces of 0 (taken as 1), 1, 3, 4, 64 and 1,000 rows. **Time from a request to a tile of samples installed by `collect`**
   (Release, 8 cores and 16 threads, a throwaway probe that is not in the repository, the median of 40, 4 rows a piece, no `finish`): **256 x 256: 6.2 ms with 0 workers, 3.2 with 1, 1.36 with 4 and
   0.95 with 16 (14.5 ns a sample)**; 128 x 128: 1.57, 0.82, 0.36, 0.29; 512 x 512: 26, 13.3, 6.3, 3.6. The function alone on one thread is 94.6 ns a sample (256 x 256: 6.20 ms), **about ten times under the
   record's bound (less than 56 ms)**. **The mesh** (`gen::buildTileMesh`, on the finishing job) is **0.90 ms for 256 x 256** on one thread (0.14 for 128 x 128, 3.55 for 512 x 512): 65,536 vertices and 390,150
   indices, 2 MiB and 1.5 MiB, the 3.5 MiB of the record.
5. **The tile on the screen.** Three `RenderGpuTests` cases draw a frozen tile offscreen and read it back (**image regression**, a tolerance of two levels): drawn from above with its heights in the ramp the right
   way round and culled from below, lit by the slope of its own field, and a tile that is not ready adds no draw and a replaced one retires its mesh without a validation message; `SceneList::addMesh` has a
   pure case of its own (an empty mesh adds no draw). Two `EditorTests` cases: **a drag of a parameter through the inspector is one edit, the tile follows it and an undo brings the first tile back bit for
   bit**, and a name typed into a node's operation that does not exist is kept in the copy, refused with the compiler's words, and the last tile stays. `Game --scene` has a `terrain` entry in the scene file (the
   generator's path, the frame, the origin, the spacing and the count), a `.generator.json` importer, a second document in the same workspace with its own history, and a place "The terrain" in
   `demo.scene.json`; `--scene-check` has 213 checks (37 of them about the terrain). **The demo tile (192 x 192 samples) has vertices in every band of the ramp at its origin**: sea 9,829, beach 3,160,
   grass 10,565, rock 5,780, snow 7,530 of 36,864. **What an edit feels like in a window is not shown: no test says it.**
6. **The mutation pass** (below).

### The mutation pass

**Operator mutants of the code only (comparisons, arithmetic, constants, a statement taken out), each built in Debug and run against the generation graph's tests (`GenMutTests`: `Tests/Gen/` and the
Math column tests) and judged.** `Core/Src/Gen/` and `Core/Include/Gen/` outside the compiler: **921 mutants, 772 caught, 77 that do not compile under `-Werror` and 72 that survive**; the compiler
(`Program.cpp` and `.hpp`, run again from the start after the dead state below was removed): **208 mutants, 185 caught, 16 that do not compile and 7 that survive**. **In all 1,129: 957 caught, 93 that do not
compile and 79 that survive, and the 79 are all judged below.** The Math column functions (`hashPlane`, `hashWithHeight`, `Gradient3Plane`, `gradient3At`): 41 mutants, 1 that does not compile, 39 caught (one,
the sign of `highWord(z)`, only by the older Math tests of `CoreTests`) and 1 equivalent (the size of the `corners` array). **Each test written for a gap was shown to fail on the mutant it was written for (16
hand-made mutants, each built and run apart from the passes, all caught).**

**What the first passes found.** *Gaps in the tests*, now closed: the **loops that run one lane too far** (`i <= count` in an op, in the column's gather) were invisible to results, since the extra lane lands in
slack; a **canary arena** (`Tests/Support/CanaryResource.hpp`: blocks of one request each with a byte pattern after them that nobody was given) now shows any write past a register or past the arrays a column
takes, in every op and in `generateColumn`; the surface evaluated at `z = 0` with the arena dirty; the carving range at its edges (the lowest level, the margin, a block exactly one, **a column of one cell**,
where the gather has one point); a width outside 1 to 64; the fallbacks when the height itself is refused; the profile limit (64 and 65); the defaults of the rules, of a column request and of a tile request;
a first `update` whose tile is the one a default request names; an entry index one past the last; **a tile of 49 rows in pieces of 4** (the count of pieces that decides which piece makes the product: an
off-by-one there made it before the last row was in) and a piece size of 0; the cut of a name in a message at 47, 48 and 49 bytes, in the middle of a character and in bytes that are not UTF-8; the line end of
each problem; the type check of the first node of a list whose producer comes later. **One test was hollow**: the one-input domain ops (`f64.offset`) were fed from `py` so that a read of the wrong register
would show, but the program keeps only the nodes an output needs, so `py` was register 0, where an unset input points; they are fed from a sum that is register 2 now. *Dead state*, removed: `Resolved::good`
in the compiler, written in 12 places and read in none (a refused compile is decided by its diagnostics).

**The 79 survivors are equivalent or out of reach**, in six kinds: **defaults that are always overwritten** (the initializers of `Generator`'s fields, which only `compileGenerator` fills, and of `Batch::seed`, `Step::op`,
`TileResult::stamp`, `TileServiceStats::inFlight`, a request's `stamp`, `pieces` and `remaining`, and `TilePreview`'s `seenRevision_`, which is read only after `seen_`; `generator.surfaceEntry = 0` and its default are a
redundant pair, each alone survives) and values used only after a refused compile; **sizes and capacities that change no value** (the `reserve` calls, `gatherPoints` 4,095 and 4,097, the gather's capacity when there are no
caves, `tilePoints` 255 and 257, `maxParams` 3 and 5, which no op reaches); **speed only** (the cache of the noise's hashed plane); **comparisons whose two sides give the same value** (the shown height equal to its bound, an
empty last part of a batch, the gather's group loop, a zero or a one point to evaluate, `k <= count` that lands in the capacity's slack, a piece size of 2 where 1 is the minimum, an op whose cost is one octave, which no
op has); **the bounds of a tile's mesh** (a tile is a square from its corner and its heights are never below 0, so the minimum x and y is 0 and the maxima are equal, seven mutants); **a defence that nothing reaches or
housekeeping** (the service's refusal of a request that `checkTile` has passed, the guards that `evaluate` repeats, the `wait` on a group that is done, the compiler's sentinel `-1` made `-2`, flags that are only compared
with zero, the depth table's first values and a root pushed twice).

### Where the code differs from the record

- **`MeshPool::create` is called on the owner thread** (in `TerrainView::update`), not from the finishing job: the job makes the vertex and index bytes (`gen::buildTileMesh`) and the owner thread puts them in the pool and swaps
  which mesh the scene draws. The pool is an owner-thread object, and the swap needed the owner thread anyway.
- **`TilePreview`, `TileService` and `buildTileMesh` are in `Core/Include/Gen/`, not in `Game`** (section F): they need no GPU, so the console and the tests drive them with nothing else. `Game` has the scene wiring only.
- **`SceneList::addMesh`** (in `Render`) draws a mesh made from outside a model with a `Placement`, which the record did not name.
- **The carving field is gathered across columns**: `generateColumn` batches many columns' heights, up to `gatherPoints` = 4,096 points, into one evaluation, not one column's at most 124 (section B), because a long batch
  amortizes the loops; the grouping changes no value.
- **`Math` gained the column forms of the 3D gradient** (`hashPlane`, `hashWithHeight`, `Gradient3Plane`, `gradient3At`: the lattice's x and y are hashed once for a column of heights) with the one-piece `gradient` kept; the
  two give the same bits, tested.
- **The API is `compileGenerator(document, palette, limits)`, which makes a `Generator` (the program and the compiled rules), and `generateColumn(generator, ColumnRequest{originX, originY, width, seed}, sink, arena)`**
  (a width of 1 to 64, 16 by default), not `generateColumn(program, coordinate, seed, palette, sink)`.
- **The evaluator works a tile of 256 points at a time** (`tilePoints`) so that a step's registers stay in the first cache however long the batch is; the record had registers of the batch's length. The result does not depend
  on the tile (a test sweeps the sizes around it).

### Found in the owner's first `--scene` run (2026-11-19)

The run showed no terrain at all, and 125 seconds in the scene was refused: `$.terrain.graph is empty: a terrain needs a generator document` (the last good scene stayed on screen, as designed).
Two things together. **A scene that the editor had saved on 15 November, in `<state>/editor/scenes/demo.scene.json`, shadowed the repository's file**: a saved file wins over the original by ADR 013's
design, so the scene that was drawn had no `terrain` entry, and the startup log only said that the editor layer had replaced "1 files". The owner then ticked `terrain` in the scene's Inspector;
an optional is made from the struct's defaults, so `graph` was empty. **The tests of this record could not see either**: they read the repository's files and never mount a person's editor layer. Three changes:
the editor layer's mount now says in a warning which files it replaces in the layers below (the first eight, then a count, and the folder to move a copy out of); **`SceneTerrain`'s defaults are the demo's own tile**
(its graph, frame `earth.surface`, position, origin, spacing, 192 samples, seed, ramp and tint), so a ticked `terrain` shows the terrain at once; and a frame that is empty is refused with the advice to name one. The first version of this fix
gave only the graph a default and left the frame empty, on the reasoning that a frame is a name in the scene; **the owner's very next run met the refusal for the frame**, because a default that does not work when the box is ticked is no default,
and the tests had checked the refusal's words and not what a person sees. The check that matters is now `checkTickedTerrain`: it ticks `terrain` through the scene's document, as the Inspector's checkbox does, and compares the tile it gets with the demo file's, field by field. Four new `CoreTests` cases
(the warning names the replaced file and not an added one or an untouched one, says nothing when nothing is replaced, names the first eight in path order and counts the rest, and names exactly eight with no
count) and seven new checks in `--scene-check` (220 in all: the words for a wrong frame and for an empty one, the entry accepted with the frame renamed, and the four of `checkTickedTerrain`: unticking gives no tile, ticking gives one, in the demo's frame with its document, ramp and tint, asking for the demo's origin, spacing, samples and seed).
**20 deliberate breakages of the new code, in a scratch copy, all caught**: 8 of the warning (the replaced-or-added test, the limit of eight at 7, 9, `<=` and `>=`, the separator before the first name, the singular, the
early return for nothing replaced) and 12 of the scene's side (the advice for an empty frame turned round, and each default taken out or changed: graph twice, frame, position twice, origin, spacing, samples, seed, ramp and tint,
which only the check that ticks `terrain` and compares with the demo's file can see); the whole of `CoreTests` passes in Debug (1,515 cases).

### A limitation, and what is not shown

- **A drag installs nothing until it ends if one tile takes longer than the time between two edits.** Each edit cancels the queued pieces of the request before it, and only the newest result is installed, so a tile that
  is not done when the next edit arrives is never shown. At the default 256 x 256 a tile takes 0.95 to 6.2 ms depending on the workers, which is a frame or less; a tile ten times bigger on one worker would show it. The
  remedy (a coarser first tile, or installing the last request that did finish) is not written.
- **Not shown:** a window (`Game.exe --scene`: how a drag feels, the look of the ramp and the sea), the cost of drawing the tile on the GPU, anything on Linux beyond the syntax check (the pinned hashes of the S3 document are
  Windows's own; the hand-written S3's were the same on Linux in CI), caves and block types in the preview, the planet (the 2D noises on a sphere are S2's).
- **Not there yet:** a node canvas, sub-graphs, incremental evaluation between edits, a runtime texture for a second field, an op defined by a mod, `Variant` in serialization (question 4's follow-up), and the far-terrain
  tile as this same function over a bigger grid.
