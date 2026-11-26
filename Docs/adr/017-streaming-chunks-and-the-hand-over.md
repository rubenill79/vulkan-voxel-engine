# ADR 017: Streaming voxel chunks around a camera and the hand-over to the far tiles (spike S2, third piece)

Status: **proposed 2026-11-26; its four questions, in the section "Questions for the owner", were taken as answered with the recommendations the same day, when the owner said "commit it and go next";
coding follows in three steps (the streaming, the hand-over, the view), each with its own "Result" at the end of this file as it is done.** Everything below is **[P]**: the plan's A2 stays **[P]** until
the owner has seen the descent in a window.
It is the third piece of spike S2 ("how do the voxels' grid, the dissolve and the edits' summary sit on [the sphere]", plan section 8.1). ADR 016 gave the lattice, the chunks, a block that is a
function of its cell, a culled mesh and one finding: **a chunk costs 0.5 ms to generate whatever it holds, because its 34 x 34 surface is sampled again for every layer of its column, and 87% of a ball's
chunks are solid or empty**. It left "what is not in this record": the dissolve between voxels and tiles, and the streaming of chunks around a moving camera. This record is those two, and the view in
`Game --scene` that makes them visible. **It does not include the summary of edits, the sparse overlay, the real (greedy) mesher, lighting or colliders.**

## Question

How does a camera that moves at the speed of a flight (a few metres a second on foot, hundreds of metres a second above the ground) keep **exact chunks of 1 m around it, nothing missing that it
can see, under a memory budget, with no frame longer than the budget**, and **where the chunks end, show the far tiles with no hole, no flicker where the two surfaces cross and no step that a
player takes for terrain**?

## What the rest of the engine asks of it

- **No voxel LOD [D]**: every chunk that exists is exact; what is far is ADR 015's tiles, and **the two are two samplings of the same function**, so near the ground they differ by at most half a
  block (ADR 016: 99.7% of land columns within 0.5 m, all within 1 m) plus what a slope does across a block.
- **Jobs of about 50 microseconds or more per `submit`** (ADR 007), a priority, a cancel by group and a budget for what the owner thread does in a frame; **a result that arrives after it is not
  wanted any more is dropped, never an error** (ADR 007, ADR 014's tile service, ADR 015's `TileStreamer`).
- **The same bits at any number of workers** (ADR 002): a chunk is a pure function of its key, so what is resident when the streaming has finished is the same set of chunks, with the same blocks and
  the same mesh, at 0, 1, 4 and 16 workers; the order they arrive in is the only thing that varies and nothing reads it.
- **Memory is budgeted** (ADR 004): a category for the chunks' meshes with a soft budget; nothing is refused, an overrun is said once.
- **Camera-relative at every distance** (ADR 008): a chunk's mesh is relative to its own origin, so a camera 6,370 km from the planet's centre or at a metre from a block's face sees the same numbers.
- **The GPU half has an upload budget a frame** (ADR 010, 16 MiB by default): a chunk shows up a few frames after it was asked for.

## Measured while writing this record

(Release, this machine, the planet scene's ground; numbers of ADR 016's Result unless said.)

- A column of chunks costs, by ADR 016's table: **1,156 samples of the graph (0.44 ms)**, a fill that is 0.02 to 0.05 ms for a layer, a mesh of 0.5 to 0.65 ms for a surface chunk. A ball of 256 m is
  5,015 chunks in about 300 columns, 319 of them with faces: **sampling once for each column instead of once for each chunk is 5,015 samplings to about 300**.
- **The far tiles' cell at the finest level is 0.6 m and a tile is 38 m wide**, so a tile that straddles the edge of the loaded chunks is the usual case, not the exception: **a whole tile cannot be hidden
  or shown by a yes or no from the CPU**, and a function of distance inside the shader is the only thing that does not have a seam at every tile's border.
- **The voxel's top is `floor(h) + 0.5` above the reference radius and the tile is at `h`**: the voxel is above the tile by up to 0.5 m and below it by up to 0.5 m (a layer's centre is at an integer height),
  and on a slope `s` the tile varies by `s / 2` metres across half a block, so **at the steepest slope the shape allows (0.05 for the planet scene; 2 for a cliff) the two surfaces cross** wherever the chunks and
  the tile are both drawn at full height: that is a flicker in a frame, not a seam.

## The design

### A. The unit of a job is a column

A **column** is `{face, ci, cj}`: the chunks of every layer over one 32 x 32 patch. A job takes a column and the list of its layers that are wanted, **samples the 34 x 34 surface once**, fills each wanted
layer (`fillChunk`, which already recognises an `Empty` and a `Solid` chunk without making blocks) and meshes the `Mixed` ones that have faces, and returns every chunk in one record. It is about 1 to 3 ms
(a sampling, a few fills, one or two meshes): well over the size rule. The result of a chunk is **bit for bit what `generateChunk` and `buildChunkMesh` give for it**, since each lane of the evaluator is
a pure function of its point (ADR 014): a test holds the two together.

### B. `ChunkStreamer`: tiles' streamer for columns

The same contract as `TileStreamer` (ADR 015, section F), with a column in place of a tile: `want(chunks)` takes **chunk keys, most urgent first**, groups them by column keeping the first appearance of
each (a column is as urgent as its most urgent chunk), submits the columns that are not out while there is room (`maxInFlight`, 16 columns), cancels a column that is out and has no chunk in the list
(a queued one is skipped when its turn comes; one that runs stops between two layers), and keeps no record of what it handed out. `collect(out, budget)` takes the finished chunks in the order they finished,
the first always, so a spent budget still makes progress. **A layer wanted after its column was submitted is made by the next job of that column** (the owner asks again after `collect`), which re-samples
the surface: a cost only when the camera climbs or dives past a layer boundary, and not worth a cache across jobs (a cache is a second thing to size and to keep in step with the first).

### C. `ChunkField`: what is wanted, what stays

The owner thread's orchestrator for one body, with no GPU in it. `update(camera, frame, budget)`:
1. **The wanted set**: `chunksAround(lattice, camera, loadRadius)`, made again when the camera has moved `reselect` metres (8 by default) from where it was made, **ordered by column**: the columns
   nearest first (a column's distance is that of its nearest chunk) and, inside a column, its chunks nearest first. **Nearest first chunk by chunk was the first design and the measurement took it back**: it
   interleaves the layers of neighbouring columns, so a job (a column) is asked for again and again and the surface is sampled 3.7 times for each column instead of once (949 samplings for 256 columns);
   by column it is 256, and the settling time of a ball of 256 m halves (562 to 267 ms on one thread).
2. **Collect** what finished, within the budget; each chunk is recorded as resident (its kind, its faces, the bytes of its mesh) and handed to the caller **once**, in `built()`.
3. **Request** the chunks of the wanted set that are not resident, nearest first, up to `maxRequest` (512) a frame; a cursor remembers where the first missing one was, so a settled field costs nothing.
4. **Evict** (a) every resident chunk **farther than `keepRadius`** (`loadRadius` plus a margin of one chunk: the hysteresis that a camera pacing a border needs), and (b) under the memory budget, the
   least recently used chunks outside the wanted set (`Residency`, ADR 015): a chunk of the wanted set is never evicted for the budget, and a budget that the wanted set alone passes is reported
   (`overBudget`), not obeyed. The keys go to the caller in `evicted()`.
The field **keeps no mesh**: the caller (the view) puts each built mesh where it is used and frees it when the key is evicted, as `PlanetView` does for tiles.

### D. The hand-over: the tile sinks under the chunks, the chunks dissolve at their edge

Two functions of **the distance from the camera** (a `HandOver{inner, outer, drop}`, `inner < outer`; `t = smoothstep(inner, outer, d)`), the same in `Core` (so they are tested) and in the scene shader (so
they are drawn):
- **A tile's vertex is moved `drop * (1 - t)` metres toward the planet's centre** (along the radial, constant over a tile: it is 38 m across and the radial turns by 6e-6 radian over that). Inside `inner`
  the tile is `drop` below the terrain, **under every voxel top by construction** (`drop` is 2 m: the voxel is at most 0.5 m below the graph, a slope adds half a block times its steepness, and ADR 016
  measured every column within 1 m); beyond `outer` it is at its own height. A missing chunk is then a patch of tile `drop` lower, not a hole.
- **A chunk's fragment is kept with the probability `1 - t`**, by interleaved gradient noise of the pixel (`discard` below it): the chunks dissolve into the tile as the tile rises to meet them, **with no
  blending, no sorting and no multisampling** (the scene renders one sample).
`outer` is the load radius less a chunk's diagonal (the chunks that are not there yet cannot be seen), and `inner` is four fifths of it: `HandOver::forLoadRadius`. A draw says which it is (a mode in its
data): the scene shader does nothing for a draw whose mode is 0.

### E. The draw's data grows

`DrawData` (96 bytes) gets a `float4 handOver` (`x` mode: 0 none, 1 tile, 2 chunk; `y` inner; `z` outer; `w` drop) and a `float4 down` (`xyz` the unit vector toward the planet's centre in the camera
frame's axes, made in `double` and cast last like the offset): 128 bytes, two cache lines, the same for every draw. A tile's `down` is its centre's direction from the camera frame's point of view, so the shader has
no planet position in it. The static layout checks and the tests that spell the offsets are updated in the same change.

### F. The view in `Game --scene`

`PlanetView` gets a field: **the voxel chunks around the camera**, made by a `ChunkField` for the planet's lattice (the shape and the graph it already has, **a lattice whose turn comes from the scene
entry's `voxels.home`**, a direction that `turnHomeToFaceCentre` puts at the middle of face 0: data, so the lattice is the same in every run and does not depend on where the camera first was),
**a mesh pool of their own** (as the tiles have: 145 KB for a surface chunk; the pool's size is the memory budget), meshes put in on the owner thread within the upload
budget, a category `render.chunks` with a soft budget, drawn camera-relative with mode 2, and the tiles drawn with mode 1. `scenes/planet.scene.json` gets the places "On the ground" and "Across the edge"
(a point at a cube's edge), and `--scene-check` checks the field (the selection, the residency after a flight and the drops) with no window.

## What is not in this record

- **The summary of edits and the overlay** (A5, phase 5), **the real mesher**, **lighting and ambient occlusion**, **colliders** (phase 6).
- **Caves and covers on a sphere** (ADR 014's `ColumnRules` for a planet): the blocks are still the placeholder rules of ADR 016.
- **A chunk cache on disk**: a chunk is a pure function and costs about a millisecond; a cache is for edited chunks (phase 5).
- **Time-slicing a column's job** and **a priority that knows the camera's velocity** (chunks ahead first): measured first, in the view.

## Decisions (all [P])

1. **A job is a column: one sampling of the surface for all the layers wanted over it.**
2. **`ChunkStreamer` has the tile streamer's contract: want most urgent first, at most 16 columns out, cancel what is not wanted, collect within a budget, no record kept.**
3. **`ChunkField` makes the wanted set from `chunksAround`, again each 8 m, by column nearest first; evicts by distance with a margin and by the budget under LRU outside the wanted set; keeps no mesh.**
4. **The hand-over is two functions of the camera's distance: the tile sinks `drop` metres toward the centre inside `inner`, and the chunk dissolves by noise from `inner` to `outer`.**
5. **A draw's data carries the hand-over (mode, radii, drop) and the direction down: 128 bytes.**
6. **The view is the owner's `Game --scene --scene-file scenes/planet.scene.json`; it has a mesh pool, a category and a budget of its own.**

## Questions for the owner

**Taken as answered with the recommendations on 2026-11-26** ("commit it and go next"). **Question 2 is the one that changes what the player sees** at the edge of the loaded ground, and is the owner's
to confirm in a window.

1. **What is one job?** (a) **A column: one surface sampling for every layer wanted over it** (recommended): 5,015 samplings become about 300 in a ball of 256 m, and a job is a millisecond or more.
   (b) **A chunk**, as the code is today: 0.5 ms for every chunk, and 87% of the time is spent on chunks that have nothing to draw. (c) **A chunk, with a cache of columns' surfaces shared between jobs**: the
   same samplings and a mutex, a size to choose and a second thing to keep in step with the first.
2. **How do the far tiles and the chunks meet?** (a) **The tile sinks under the chunks (`drop`) and the chunks dissolve at their edge by noise, both as functions of the distance** (recommended): no hole
   where a chunk is late, no flicker where the surfaces cross, no tile to hide or show by a yes or no. (b) **Hide the tiles whose area is wholly inside the loaded ground**: a tile is 38 m wide, the
   edge of the loaded ground cuts tiles, and the part of a tile under the chunks still crosses the voxel tops. (c) **A constant depth bias on the chunks**: a bias in depth is a different distance at
   every range, and it does not help where a slope makes the surfaces cross. (d) **A stencil or a clip volume that cuts the tiles at the chunks' edge**: exact, with a second pass and a shape to
   build; and a missing chunk is a hole.
3. **How does a chunk dissolve with one sample?** (a) **Screen-door dithering: `discard` by interleaved gradient noise, in the scene fragment shader, under the draw's mode** (recommended): no new
   pipeline, no blending, depth stays right. (b) **Alpha to coverage**, as `vibe-coded` did: needs multisampled targets, which the engine does not have (ADR 011: "multisampled transients: not shown").
   (c) **Alpha blending**: sorting, and a transparent chunk that writes no depth shows what lies behind it.
4. **How much is this record?** (a) **The streaming, the hand-over and the view in `Game --scene`** (recommended): the whole of the descent over loaded ground in one place, the S2 exit's picture.
   (b) **The streaming and the hand-over only**, the view the next record: the pure half with its pictures, and nothing for the owner to see.

## What the coding has to show

1. **The column job is a pure function**: the chunks it makes are **bit for bit `generateChunk` and `buildChunkMesh`** of each (kind, range, blocks, mesh), for layers above, in and below the ground and on
   an edge and a corner; **the same chunks at 0, 1, 4 and 16 workers** with a golden over a set of columns; and **it samples once**: the cost of a column of 16 layers against 16 chunks, measured.
2. **`ChunkStreamer`**: what is wanted comes out, nearest first as far as `maxInFlight` allows; a column that is no longer wanted is cancelled (queued: never run; running: stops between layers); a
   result for a column wanted again is handed out; nothing is made twice while it is out; at most `maxInFlight` are out; `collect` obeys a budget and always takes one; the destructor leaves no job running.
3. **`ChunkField`**: after a flight of N metres the resident set is **exactly the wanted set** at 0, 1, 4 and 16 workers (and the same meshes, by hash); a camera that paces a border by less than the
   margin makes no chunk twice (**hysteresis**); the eviction by distance, by the budget (LRU, never a chunk of the wanted set) and the overrun report; a settled field with the camera still does no work
   (a counter); every chunk is handed out once and every evicted key once.
4. **The hand-over's functions**: `t` at the ends and the middle, monotone, the tile's drop `drop` inside `inner` and 0 beyond `outer`, the chunk's keep probability `1 - t`, `forLoadRadius`; **the shader
   and the C++ agree** (a picture whose pixels are predicted by the functions).
5. **The pictures** (`RenderGpuTests`, offscreen, validation and synchronization checks on; tile and chunks in two flat colours): **no tile pixel inside `inner` where there are chunks** (over a flat and over
   a steep ground), **the tile alone beyond `outer`**, the ring a mixture whose share of chunk pixels falls from 1 to 0; **no background pixel through the ring, and none where a chunk is missing** (the tile
   shows, lowered); and the same picture 3.9e11 m from the origin.
6. **The view**: `--scene-check` flies the planet scene's places with the field, the meshes in a pool, and says what was resident, the bytes, the longest `update`, the longest frame's upload.
7. **A mutation pass** over the new code, with the survivors judged in a "Result".
8. **The owner's run** is `Game.exe --scene --scene-file scenes/planet.scene.json` ("On the ground"); nothing here is run in a window.

## Consequences and costs

- **A tile is drawn `drop` lower under the chunks, so a draw that is a tile must say so** (mode 1): a tile that forgets it z-fights with the chunks. The scene check draws both and a test counts.
- **`DrawData` grows by a third** (96 to 128 bytes): every draw pays for what two draws use; at 10,000 draws that is 320 KB more in the ring.
- **`discard` in the scene fragment shader turns early depth testing off for that shader's pipeline on some hardware**: every scene draw pays, not only the chunks. Measured in the view's Result; the
  remedy, if it matters, is a second fragment entry for the chunks.
- **The wanted set is a ball**: a camera that dives from 3 km to the ground wants chunks that are mostly sky; `chunksAround` already makes only the chunks of the layers the sphere spans, and the load
  radius is the cost knob: **a ball of 256 m is 5,015 chunks and 45 MiB of mesh for the 319 that have faces**, 100 MiB at about 400 m.
- **A chunk a flight overtakes is made and dropped**: the streamer cancels what is queued, and what runs is handed out and then evicted by distance; the cost is at most `maxInFlight` columns of wasted work.
- **The hand-over's radii are the load radius's**: a smaller radius is a closer edge and a cheaper field, and nothing else in the design depends on it.

## Result: step 1, the streaming (coded and tested 2026-11-26)

`ChunkStreamer` and `ChunkField` (`Core/Include/Planet/ChunkStream.hpp`, `ChunkField.hpp`; `Core/Src/Planet/`), no GPU in either. **Measured** (Release, 16 threads, the planet scene's ground, a ball of 256 m: 4,352
chunks in 256 columns, 268,165 faces):

- **One chunk at a time (ADR 016's `generateChunk` and `buildChunkMesh`) 2,115 ms on one thread; a job for each column 260 ms, 8.1 times as fast, with the very same 268,165 faces** (the test holds the two
  together bit for bit). The surface is sampled once for each column and the layers above the highest surface in it are `Empty` without a fill.
- **A field settles (every wanted chunk resident, no column out) in 267 ms at 0 workers, 50 ms with 7 and 34 ms with 15.** With the chunk-by-chunk order of the first draft it was 562 ms at 0 workers: 949 column
  samplings for 256 distinct columns; ordered by column it is 256 (decision 3, and a test that counts the samplings).
- **Flights over the ground at 20 and 100 m/s** (paced at 60 Hz): **no wanted chunk within 64 m of the camera was ever missing**, the resident set peaked at 46.7 to 47.3 MiB for a load radius of 256 m and 4,352
  chunks (38.9 MiB at rest), and the field's `update` took p99 1.5 to 1.7 ms and at most about 2 ms. **Those are the frames that make the wanted set again (one in 8 m of travel); `chunksAround` alone is 0.43 ms of it,
  and the rest is the sort, the membership against the resident set and the eviction scan**: the follow-up, if a frame budget asks, is to make the set on a job (it is a pure function of the camera's chunk).
- **Tested** by `Tests/Planet/ChunkStreamTests.cpp` (16 cases: the column's chunks bit for bit against `generateChunk` and `buildChunkMesh` above, in and below the ground and on an edge and a corner; a golden over a
  set of columns, `0xc2fb7c71284ab274`, at 0, 1, 4 and 16 workers; the order of asking, `maxInFlight`, a cancelled column, a column wanted again, the budget with the first column always taken, the destructor) and
  `Tests/Planet/ChunkFieldTests.cpp` (22 cases: the options' edges, the resident set exactly the wanted one after a flight at 0, 1, 4 and 16 workers with the same meshes by hash, the column order, hysteresis with a margin-0
  control, the eviction by distance and by the budget (LRU, never a wanted chunk, `overBudget`), a settled field doing no work, a column's samplings, a result that arrives for a chunk no longer kept, the frame
  number that must not go back). `FmaTests` runs both with `-mfma -O2`; the banned-calls scan covers the new files (it found a `std::sort` in the first draft: `std::stable_sort` now).
- **A gap that the tests found in ADR 016's code**: `checkChunkRequest` accepted any `int32` layer index, but a layer of 2^26 metres makes a cell's `k` overflow; the key's layer is refused from -2^25 to 2^25 now
  (`Voxels.cpp`; the limit test of `VoxelTests.cpp` says so).

**Mutation pass** (operator mutants of `ChunkStream.cpp`, `ChunkField.cpp` and their two headers, each run once against the `planet_chunk*` cases): **277 mutants, 197 caught the first time, 26 that did not
compile and 54 that survived; the survivors gave 8 new cases, and a rerun of exactly those 54 against them caught 18 more (215 caught in all) and left 36, all judged equivalent or out of reach.** The gaps
the survivors showed, now closed: a field's counters and flags before its first update (`selections`, `scans`, `discarded` and `overBudget` read as other than zero and false), the number of columns out in the
stats, an eviction list that was never emptied, **a chunk that arrives after the camera has moved and is still near** (it must be kept, handed out and not dropped by the budget in the same update: the position
it is judged by, and the frame test that protects it), `overBudget` going back to false when the camera leaves the ground, **the stop of the budget loop on the very byte** (a budget that the oldest chunks fill
exactly drops exactly those and is not over it), **the least-recently-used order itself** (an outside model that keeps its own frame for each chunk, the refresh of the chunks a selection still wants included, held
against the field's evictions at every update of a walk of three positions), columns of one chunk each, the timing arithmetic of a column's job, the streamer's two checks (a null program and a world that fails
`checkVoxelWorld`) and the load radius's own sentence. **The 36 judged:** 17 initial values that every path overwrites (`ChunkBuilt`'s surfaces, the stats' fields that `stats()` fills, `ChunkInfo`, `Entry::frame`,
`lastFrame_`, `firstMissing_`, and the flags `selected_` and `needScan_`, which differ from their mutants only for a camera within 8 m of the planet's centre); 3 `reserve` calls (speed only); 6 comparators of a
`stable_sort` whose `<=` differs from `<` only when an element is compared with itself; `kept`'s `<=` at an equality of two `double`s; the `1` of a run's end (`0` re-reads the first chunk, which is in its column
anyway) and the run's `min` (the chunks of a layer come in the order of the angle from the camera whatever the layer, so the first chunk of a column orders the columns as its nearest does, to a tie);
`sampleSurface` with a layer of 1 for 0 (it reads the column only); a face count of `> 1` for a chunk of kind `Mixed` (a chunk with exactly one exposed face does not exist); the insert of an empty range when
every finished column was taken; `<` for `<=` at the budget's first check (the loop's own check stops at once); and the three lines for **a chunk that arrives while it is resident, defence that nothing reaches**
(a column is one job at a time and a request lists only what is missing).

## Result: step 2, the hand-over (coded and tested 2026-11-26)

`Core/Include/Planet/HandOver.hpp` (header-only: `HandOver{inner, outer, drop}`, `handOverWeight`, `tileDrop`, `chunkKeep`, `chunkFragmentKept`, `handOverForLoadRadius`, `checkHandOver`) and, in `Render`,
`DrawData` of 128 bytes (`handOver` and `down`), `HandOverMode`, `HandOverDraw`, `directionInCameraFrame` and the shader's two halves (`scene.slang`: a tile's vertex moves `drop * (1 - t)` metres along `down`,
a chunk's fragment is discarded when an interleaved gradient noise of the pixel is at least `1 - t`; the distance is taken before the tile's drop, so the two halves use the same `t`).

- **Tested** by 6 cases of `Tests/Planet/HandOverTests.cpp` (the weight at the ends, the middle and a quarter, monotone, flat at both ends; the drop and the keep probability as each other's complement; the
  share of an even spread of noise that is kept equals the probability at five distances; `handOverForLoadRadius`; each refusal), 1 of `Tests/Render/SceneMathTests.cpp` (`directionInCameraFrame` in a frame at
  1e11 m with a quarter turn) and **three image cases of `RenderGpuTests`** (offscreen, the validation layer and its synchronization checks on and silent; 242 assertions, 1.2 s in Release), in two flat
  colours (chunks green, tiles red) over a plane planet whose graph is `base + slope * x`:
  1. a ring of 1e6 m everywhere: **0 tile pixels and 0 background pixels, every pixel a chunk's**; a ring of 1 m: **0 chunk pixels, every pixel the tile's**; the ring from 16 to 28 m: **the share of chunk
     pixels in each 2 m bin of the pixel's distance (known, the ground being a plane) is `chunkKeep`'s to within 0.06**, no tile pixel inside 16 m, no chunk pixel beyond 28 m and no background pixel anywhere;
     the control with a drop of 0 shows the tile through the chunks (more than 100 pixels); the tile alone shows its own height beyond the ring and sits 2 m under the chunks inside it (chunks drawn whole);
  2. **a chunk that is missing** (the one under the middle of the picture is left out): the tile shows, lowered, and no pixel is background; and over **a slope of 0.15**: no tile pixel inside the ring,
     the control with no drop crosses the voxel tops (more than 50 pixels), no background pixel through the ring;
  3. **the same picture 3.9e11 m from the origin** (0 pixels differ by more than 2 levels), and a draw with mode 0 is drawn as it was before.
- **Deliberate breakages of the shader's hand-over: 16 tried, 15 caught** (the drop removed, upward, not fading or fading the wrong way; a chunk never or always discarded or the keep probability inverted; the weight
  linear, not starting at `inner`, ending early; the noise's constants; the two mode thresholds and the tile branch never taken; the tile's `t` taken at its dropped position). The first pass caught 13 and showed
  two gaps (a drop that does not fade, and a threshold of the tile mode that also takes chunks), closed by the pictures above that draw the tile with the chunks whole and give a chunk a `down`. **The one left,
  `output.fromCamera = placed`, is equivalent**: `placed` differs from `fromCamera` only for a tile, and the chunk half reads it only for a chunk.
- **The cost of `discard` in the scene fragment shader** (the record's "Consequences"): not measured; the pictures run with it. A second fragment entry for the chunks is the remedy if the owner's run shows a cost.

## Result: step 3, the view in `Game --scene` (coded 2026-11-26; **never run in a window**)

`PlanetView` has the field and the chunks' pool, category (`render.chunks`) and draws; the scene entry has `voxels` (`home`, `loadRadius`, `handOverDrop`, `memoryMb`; **present by default**, so that ticking `planet` in
the Inspector gives a planet with voxels, as the other defaults are the scene's own); `scenes/planet.scene.json` has `On the ground` (2.5 m over the home colony's ground) and `Across the edge` (25 m before the
seam between two faces on a plateau 1,093 m up, 5,000 km from home) and key 0 for a tenth place. **Where the code differs from the record:**

- **The lattice's turn comes from the entry's `home`, not from the camera's frame the first time** (section F): `turnHomeToFaceCentre(direction)` is the shortest rotation from face 0's outward axis (a test over
  200 random directions: the cell under the direction is face 0's middle to one cell, the rotation is the shortest, the degenerate cases are the identity or a half turn).
- **The field exists only while the camera is within reach of the ground**: its height over the ground under it (one sample of the graph, 380 ns) below `loadRadius * (1 + steepestSlope) + 8` m (229 m for the
  scene's 192 m), and is let go with its chunks when the height is more than the keep margin and 128 m over that. A field for a camera at 3 km would make columns of empty air at every step.
- **Tiles carry the hand-over while any chunk is held**; a chunk whose mesh lies beyond the ring's `outer` (less its diagonal) is not drawn at all; a chunk made again after an edit replaces the old one when its
  copy has completed, and what the new field never replaced is swept out once it has settled.
- **The empty chunks are not held**: a chunk with no faces has no mesh; the field knows it, the table of meshes does not.

**`--scene-check`** (no window, no GPU; the planet scene's checks went from 82 to 128): the entry's refusals (11 for the voxels, each naming `$.planet.voxels.<field>`), the ticked defaults (the home, the lattice's turn,
the radius, the memory and the drop), the lattice (home at the middle of face 0; "On the ground" on face 0; **"Across the edge" on face 0 looking onto another face**), and for each of the two places a `ChunkField`
settled on the jobs: **"On the ground": 1,976 chunks resident, 167 with faces, 23.1 MiB, settled in 25 ms; "Across the edge": 2,600 chunks, 200 with faces, 30.0 MiB, 22 ms**; **inside the ring the lowered tile
lies at least 1.500 m under every voxel top and no voxel top is more than 0.500 m under the surface the tile has** (6,000 random points inside `inner`, at each place: the thing the hand-over rests on); and **a
flight over the ground at 60 m/s for 3 s (180 m), paced at 60 frames a second: no wanted chunk within 64 m ever missing, 647 chunks evicted by distance, none by the budget, a peak of 29.7 MiB, the field's `update`
p50 0.000 ms, p99 0.93 ms, at most 1.06 ms**.

**Not shown:** the view in a window (the dissolve's look at the owner's resolution, the noise's pattern, how the tiles' drop reads when a chunk is late, the speed of the descent into the voxels, `--stress` with the
chunks in it), the cost of the chunks and of `discard` on the GPU, **the glue itself: `PlanetView::updateChunks`, its upload, replacement and sweep of meshes run in no test** (it is in `Game`, which no test links;
its logic is what the field's tests and the pictures cover, and moving the table of meshes into `Render` so that a GPU case can drive it is the follow-up), colours (the ramp), the edits' summary, anything on Linux
beyond the syntax check.
