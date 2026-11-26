# ADR 015: The far terrain on a sphere: a quadtree of generator tiles on each face of a cube (spike S2, first piece)

Status: **proposed 2026-11-24; its four questions, in the section "Questions for the owner", were taken as answered with the recommendations the same day ("all
recommended"); coded and tested 2026-11-24 and 2026-11-25, with its "Result" at the end (not committed; never run in a window; the mutation pass is finished: 882 mutants, 738 caught, 74 that do not compile, 70 judged).** Everything below is **[P]**: the
numbers that would settle it (how many tiles a descent selects, how much a seam shows, what a tile costs on the owner's machine) are measurements the coding
has to take, and the estimates in "Measured while writing this record" are only what sized the proposal.
It is the first piece of spike S2 ("how does the far-terrain model generalise to a sphere, and how do the voxels' grid, the dissolve and the edits' summary
sit on it", plan section 8.1) and the opening of phase 4 ("Universe and planets": frames, orbits, time, stars, atmosphere, **planetary terrain LOD**; exit
criterion: "descent from orbit to the ground with no loading and no jitter"). ADR 014 ended with "it does nothing for the sphere: a flat sample point is what S3
has", and left the choice of how a planet's graph is sampled to S2. This record is that choice, for the far half only.

## Question

What does the engine need so that **a planet can be seen from orbit down to the ground as terrain sampled from the generator**: tiles on a sphere that come
from **the same function the voxels will be generated from** (so the far field cannot disagree with the near one), with **no seam that shows**, **the same
bits at any thread count** (ADR 002), **camera-relative at every distance** (ADR 008), **no stall in a frame** (ADRs 007 and 010), and **without fixing the
two things S2 still has to settle**: how the voxels' grid sits on the sphere (A2), and what the far field shows of the player's edits (plan section 5.1)?

## What the rest of the engine asks of it

1. **The plan's words.** Section 5.1 **[D]**: no voxel LOD; exact voxels near, "tiles of terrain sampled from the same generator" far, "on a sphere the tiles are a
   quadtree per cube face instead of a flat grid"; the two must agree. A2 **[P]**: how the voxels' grid maps onto the sphere is open. Phase 4's exit criterion is
   a descent with no loading and no jitter. The risks list names the seam between exact voxels and the far field as "the hardest thing in the pillar seamless".
2. **The same numbers everywhere (A16, ADR 002).** A tile is deterministic code: its samples are a pure function of the planet's data, the tile's key and the seed,
   at any worker count and in any order; two tiles that share an edge must hold **the same bits** along it.
3. **The numeric model (A1, ADR 008).** A planet is 6,371 km in radius: a `float` position in the planet's frame is 0.5 m coarse. Every position that reaches
   the shader is a camera-relative offset made in `double` and cast last (`FrameTree::relative`, `SceneList::addMesh`); a tile's mesh must not break that.
4. **ADR 014's tile is the first far tile.** `gen::sampleTileRows` evaluates the surface program at a grid of points, `TileService` regenerates tiles on jobs and
   cancels the stale ones, `buildTileMesh` makes the mesh in the engine's 32-byte vertex, and the owner thread puts the mesh in the pool. The sphere
   generalises the grid of points and the selection of tiles; it does not need another evaluator.
5. **One owner thread, no stall in a frame.** Selection is a pure function run once a frame; sampling and meshing run on jobs; the mesh is installed on the owner
   thread within the uploader's byte budget (`render.upload_budget_mb`, 16 MiB a frame), as ADR 014's Result found it must be.
6. **Reload and the editor (ADRs 005, 013).** A planet's graph is an asset and a document like any other; an edit regenerates the tiles that are on screen and keeps
   the last good ones when the graph is wrong.
7. **Tests that fail when the code is wrong.** The silent bugs are a tile set with a hole or an overlap, two tiles that disagree on a shared edge by a bit, a
   mapping that is not the one the tests think, a culling that drops a visible tile, a normal that changes at a seam, a seam that shows only from one angle.
   All of them are pure, or an image, and are testable without a window.

## What exists (read, 2026-11-24)

- **The flat tile** (`Core/Include/Gen/Tile.hpp`): `TileRequest{originX, originY, spacing, count, seed}`, `sampleTileRows` (the surface program over a batch of
  points, 256 at a time, **each lane a pure function of its point and the seed**), `TileService`/`TilePreview` (jobs, cancel, newest result only, a document
  that does not compile keeps the last tile) and `buildTileMesh` (a grid in the tile's own coordinates, normals from central differences that are one-sided at the
  border, the texcoord's `u` a lookup into a ramp image between the lowest and the highest surface the rules allow).
- **The evaluator takes x, y and z.** `Batch{count, x, y, z, seed}`: `generateColumn` feeds the surface program `z = 0`, but the lane is a function of three
  `double` coordinates, and `position.x`, `position.y`, `position.z` and `noise.gradient3` are ops today. **There is no 3D `fractal` or `ridged`**: `Math/Noise.hpp`
  has `fractal(x, y, octaves, seed)` and `ridged(x, y, octaves, seed)` for two dimensions only, and the op table has `noise.fractal2` and `noise.ridged2`. A
  planet's graph needs the 3D forms (below), or a chain of `gradient3` nodes written out octave by octave.
- **A graph without rules is only fields** (`GraphFile::columns` is optional): `gen::compile(graph, {"height"})` gives the program the preview needs, with no
  block palette and no `ColumnRules`. The rules' `height = 128`, the surface range and the sea level are what `shownHeight` and the ramp's `u` use today; a planet
  has to give those numbers itself (question 4).
- **Frames and camera-relative drawing** (ADR 008, ADR 010): `FrameTree::relative` and `SceneList::addMesh(tree, locals, camera, placement, ...)` turn a placement
  in a frame (a `double` pose) into the camera's offset, cast last. The demo scene has the Earth's body frame (`earth.body`, a spin) and a surface frame 3 m above
  the radius, and draws the planet as a scaled sphere object (`scale` 1.2742e7, so a radius of 6,371,000 m). A tile is a placement in the body frame.
- **The mesh pool** (`rhi::MeshPool`): pages of 64 MiB of vertices and 48 MiB of indices, a mesh larger than a page gets a page of its own, ranges freed through the
  `Retirer`; the vertex shader pulls from addresses, so a 16-byte packed vertex could sit beside the 32-byte one later.
- **Double trigonometry** (`Math/TrigDouble.hpp`): `sin`, `cos`, `sincos` and `atan2` of a `double`, deterministic and within 1 ULP. **No `tan`, `asin` or `acos`**;
  a tangent is a quotient of `sincos`' two results (an exact division of two deterministic numbers), an inverse is `atan2`.
- **Nothing exists for a sphere**: no face, key, mapping, selection, planet data or far-field budget.

## Measured while writing this record

Two throwaway scripts (pure Python, kept outside the repository; **estimates that size the proposal, not engine measurements**).

**1. How much a mapping from the cube to the sphere distorts a cell** (area element of the direction with respect to the face's (s, t) square, over the whole
face, 401 x 401 points; the anisotropy is the ratio of the Jacobian's two singular values, 1.732 at a cube's corner in every mapping, because the three faces
meet there at 120 degrees whatever the parametrisation):

| Mapping | Area of the largest cell over the smallest | Linear (square root) |
|---|---|---|
| `normalize(1, s, t)` (gnomonic, the plain cube) | **5.196** | 2.28 |
| **tangent**: `normalize(1, tan(pi s / 4), tan(pi t / 4))` (equiangular) | **1.414** | 1.19 |
| S2's quadratic transform | 2.097 | 1.45 |

**2. How many tiles a quadtree per face selects** for a camera at a height above a sphere of 6,371 km, at 2560 x 1440 and 60 degrees, a tile split while its cells
are wider than a number of pixels from the nearest point of its bounding sphere, the tiles behind the horizon and outside the frustum dropped, a leaf cell
no finer than 0.5 m, the tangent mapping. The relief inside a tile is bounded by its own size times a slope of 1 (an assumption), never by more than 10 km.
With 64 cells a tile (65 samples a side), 4 pixels a cell, **tiles selected, looking straight down / at the horizon**: orbit at 1.5 radii 280 / (none in view);
1,000 km 245 / 86; 100 km 292 / 304; 10 km 628 / 712; 1 km 636 / 1,146; 100 m 268 / 1,342; 2 m 100 / 1,090. **At most 1,342 tiles, 5.7 million samples, 11.0
million triangles and 173 MB of 32-byte vertices.** The trade of the tile's size and of the pixel threshold, **the worst of those cases**:

| Cells a tile | Pixels a cell | Most tiles | Most triangles | Most vertex bytes | Tiles, median case |
|---|---|---|---|---|---|
| 32 | 4 | 3,408 | 7.0 M | 113 MB | 928 |
| 32 | 8 | 1,486 | 3.0 M | 49 MB | 488 |
| **64** | 4 | 1,342 | 11.0 M | 173 MB | 304 |
| **64** | 8 | 762 | 6.2 M | 98 MB | 328 |
| 128 | 4 | 674 | 22.1 M | 342 MB | 328 |
| 128 | 8 | 608 | 19.9 M | 309 MB | 264 |

Three things the numbers say that no reading did:

1. **The bound of a tile's relief decides the count near the ground.** The first run allowed 10 km of relief on every tile, so every tile within 10 km of the
   camera "touched" it and was split to the finest level: **240,000 tiles and 31 GB at 1 km**. Bounding the relief by the tile's own size gave 636 to 1,146. A
   selection needs **tight per-tile height bounds**, which a tile that has not been sampled does not have; where they come from is a design point (E).
2. **The count is the number of levels times a ring.** A tile of 64 cells is 76 m across at level 17 (cells of 1.19 m, the voxels' own size) and 38 m at level 18 (0.60 m,
   the finest the estimate allowed: a floor of 0.5 m on a cell); in a horizon view the middle levels (12 to 16 at 1 km) each hold about 170 tiles, so the total grows with
   the number of levels and not with the planet's size.
3. **64 cells is not obviously right.** 32 cells give 36% fewer triangles and 2.5 times the tiles (draws, jobs, cache entries); 128 cells give twice the
   triangles. The size is a constant to measure on the real renderer, with the pixel threshold, and not to fix here.

## The design

### A. Six quadtrees, a key, a lattice

A planet is a cube of six faces; each face is a quadtree. A tile is **`TileKey{face, level, i, j}`** with `0 <= i, j < 2^level`, and holds `cells x cells` cells (a
constant, 64 to start: question 1's measurement), that is `cells + 1` samples a side, so **two tiles of one level share the samples of their common edge** and a
tile's children share its corners and edge midpoints. For a planet of Earth's size (face side 10,007,543 m along its central line) a tile's cell is 156 km at
level 0, 9.8 km at level 4, 610 m at level 8, 38 m at level 12, 2.4 m at level 16, 1.19 m at level 17, 0.60 m at level 18; the finest level that is ever asked for is
set by the planet's own data and the camera, and a level never needs the mapping's inverse to be exact.

**The sample point is made from integers.** The face coordinate of sample `(a, b)` in a tile is `s = -1 + 2 * (i * cells + a) / (cells * 2^level)`, a ratio of
integers by a power of two, **exact in a `double`** up to level 40, so two tiles that share a sample compute the very same `s` and `t`, not two roundings of
the same number. The direction is the tangent mapping's: the cube's point `(1, tan(pi s / 4), tan(pi t / 4))` on the face's own axes, with the tangent as the
quotient of `math::sincos` and the length as **a sum in a fixed global order (x, then y, then z)** whatever the face, so that the six faces do the same
arithmetic on the same set of numbers. **A point on a cube's edge or corner belongs to two or three faces and must come out the same on each**: a test builds every
edge and corner sample from each face that holds it and compares the bits, and if `tan(pi / 4)` is not exactly 1 on this arithmetic, the sample at `s = +-1` is
snapped to the exact value. The sphere's point is `radius * direction` for the planet's sampling and `(radius + height) * direction` for a vertex. The inverse
(from a direction to a face, a level and `i, j`, for a camera and later for the voxels) is `atan2` and an integer divide; it is a lookup and not part of any
hash.

**The faces' axes are chosen so that `s x t` points outwards on all six**, and a test checks that every triangle of every face is counter-clockwise seen from
outside (the engine's front face), because a face whose axes are a mirror image draws inside out and nothing else would show it.

### B. A sample is the graph at a point on the sphere

The surface program is evaluated at **`position = radius * direction`, in metres, in `double`**: `position.x`, `position.y` and `position.z` are the sphere's point, and
the graph's output is **a height in metres above the reference radius** (the reference radius is the sea level when a planet says so). The graph is the same kind
of document as ADR 014's: named nodes, no column rules, `gen::compile(graph, {"height"})`. Noise of the sphere's 3D point has no seam at the cube's edges and no
pinch at the poles, by construction: this is the only reason for sampling in 3D, and the planet's graph is a **new document** (`planet.generator.json`), not the
flat terrain's, because S3's graph is a function of (x, y).

That needs **two ops that do not exist: `noise.fractal3` and `noise.ridged3`**, with `math::noise` functions to back them: 3D forms of `fractal` and `ridged` that
add octaves of `gradient(x, y, z)` in the order of the 2D code, **new goldens, in the FMA program and its control** (ADR 014's rule for every op), and a cost in the
op table (a 3D octave is 40 against 20 by the table's own units, so a planet's graph costs about twice a flat one per octave; not measured). A `double` position
of 6.4e6 m and a lattice cell of an `int64` with a `float` fraction hold a 1 m wavelength to 6e-8 m (the noise code is already written that way for far coordinates).

### C. A tile's mesh

- **Positions are relative to the tile's centre, in the body frame's axes, in `float`**, so that a tile's numbers are as large as the tile (a few metres at level 18,
  a few million at level 0, where a `float` is 0.5 m coarse and 0.5 m is nothing at 10,000 km) and **the tile is placed by translation alone**
  (`Placement{bodyFrame, centre}`, no orientation), which `SceneList::addMesh` already does. The pixel error of the two `float`s (the vertex relative to the tile's
  centre, the centre's offset from the camera) is about `1247 * 6e-8 * (tile_size / distance + 1)`, where 1247 is the pixels a radian covers at 1440 lines and 60 degrees. For a
  tile that the pixel rule split, `tile_size / distance` is at most about 0.2 (64 cells of 4 pixels), so the error is **under 1e-3 pixel**; for a finest-level tile of 38 m seen
  from the near plane (0.1 m) it is **at most about 0.03 pixel**, where the voxels will have taken over (arithmetic, to be shown by the image tests).
- **Normals come from the sphere's own geometry**: the cross product of the central differences of the 3D vertex positions, made in `double` and cast, with the
  outward side chosen by the position's own direction. ADR 014's one-sided differences at the border would give two tiles two different normals at a shared vertex
  and a visible seam in the shading; so **a tile samples a one-sample apron** (67 x 67 samples for a 65 x 65 mesh, 6.2% more) and **a shared vertex has the same
  normal in both tiles to the bit**, since it is the same function of the same samples.
- **Colour** stays ADR 014's: the texcoord's `u` is the height's place in the planet's height range (question 4 says where the range is), a lookup into a ramp image.
  Latitude, climate and biomes are later records.
- **The sea** is the clamp ADR 014 already has: a height below the sea level is drawn at the sea level, so the sea is the tile itself at height 0.

### D. The seams: skirts

Two kinds of crack are certain. **A T-junction**: a fine tile beside a coarse one has twice the vertices on the shared edge, and the terrain between two coarse samples
is not on the straight line between them. **A hairline**: two tiles of one level share every sample exactly, but each holds its vertices relative to its own centre in
`float`, so the same point is two different roundings after the camera's offset is added; a rasteriser that is watertight only for bit-identical vertices lets a
background pixel through now and then.

The proposal is **a skirt on every tile**: a strip of triangles hanging from each border vertex towards the planet's centre by a drop that bounds the tile's own
error (at least the border's local height difference between this level and the next coarser one, and never zero: a number to measure, in the planet's data until a
better rule comes). It is the one answer that covers both cracks, any difference of levels between neighbours (so the quadtree needs no "restricted" rule) and the
seams between faces; it costs **512 triangles a tile (6.2%)** and shows only where a skirt can be seen below a border, which is a measurement and not a
reason. The alternatives are in question 3.

### E. Selection: a pure function of the camera

`selectTiles(camera in the body frame, projection, planet, previous set) -> the tiles to draw`, **pure** (no jobs, no graphics, deterministic and tested without a
GPU), run once a frame on the owner thread. A tile is split while its cells, seen from the nearest point of its bounding sphere, are wider than the pixel threshold
(an input, a cvar), down to the planet's finest level; **tiles behind the horizon and outside the frustum are dropped**, with the same bounding sphere. The tile's
bounding sphere has the corners' radius plus **the tile's own relief**, and **this is the number that decides the cost** (measurement 1): a bound that is too
tight culls a tile that is visible, one that is too loose splits tiles that did not need it. The proposal for where it comes from: a tile's relief bound is the
sample range of **its parent, widened by the parent's cell size times a steepest slope** that the planet's data gives, with the planet's whole height range as the
limit at level 0; the coding has to check it against dense sampling (a property test: for random cameras and planets, **no sample of the true terrain that
projects inside the frustum lies in a dropped tile**).

**The selection never leaves a hole.** A tile that is wanted and not yet ready is drawn as **its finest ready ancestor**; the children replace a parent only when
all four are ready, and a parent replaces its children only when it is ready, so a descent shows a coarser picture for a few frames and never a gap. A property test
holds that **the leaves of any selection partition the sphere exactly once** (areas add up, no two leaves overlap), at random cameras and at the six faces' edges and
corners.

### F. Streaming, memory and drawing

- **Jobs and cancellation** (ADR 007): the tiles that are wanted and not held are requested on the job system, a group for each frame's wants, submitted nearest
  first (jobs of one priority start in submission order); the ones the next selection no longer wants are cancelled before they run, and a result for a tile that is no longer wanted is dropped and
  counted, like a stale import. A tile's work is its samples (with the apron), its heights' range and its mesh, one job (about 0.4 ms of sampling for a flat graph's 4,489
  samples at 94.6 ns, single-threaded, ADR 014's figure: a planet's 3D graph is dearer).
- **The mesh is put in the pool on the owner thread**, within the upload budget (16 MiB a frame is about 70 tiles of 228 KiB: 132 KiB of vertices and 96 KiB of
  indices, the skirts aside), and **a cache** holds the tiles by key in a
  `memory::Category` (`render.tiles`) with a **budget** (ADR 004's: soft, a warning), freed least recently drawn first and never a tile of the current selection.
  The estimate is 13 to 173 MB for the selection (measurement 2), and the cache holds what recent frames used on top.
- **Drawing** is one `SceneList::addMesh` for each selected tile, **camera-relative**, with the scene shader as it is (no GPU-driven culling in this piece; the
  selection culls). The reverse-Z projection with an infinite far plane covers 1 m to the planet's size, which the offscreen image tests at 1 m, 1 km, 1,000 km and 1 AU
  already show for objects.
- **A rebuild from nothing** (a new graph, an edit) for the worst selection (1,342 tiles of 4,489 samples) is **0.57 s on one thread and about 87 ms with 16
  workers at ADR 014's per-sample costs** (a 2D graph; a 3D one is dearer), and the viewer shows the coarse tiles that are ready while the rest arrive. How many tiles a
  descent asks for each second (the churn) is not known and is the number the budget needs.

### G. Where the code lives

The pure half (the keys, the mapping, the lattice, the selection, the sampler over a key, the mesh of a tile with its apron and skirts, the planet's data) in a **new folder of
`Core`, `Core/Include/Planet/` and `Core/Src/Planet/`, namespace `planet`**, because none of it needs a GPU (ADR 014's reason, and the layer reading that ADR 009 left:
L3's library is not decided); its sources are added to the scan of banned calls (`BannedCallsTests`). The service and the drawing are `Game`'s glue, as `TerrainView` is
(`Game/Src/PlanetView.*`), and `Game --scene` shows a planet from orbit to the ground; `--scene-check` gets a headless descent over the pure half.

## What is not in this record

- **How the voxels' grid sits on the sphere** (A2, still **[P]**): a cube-sphere grid, or local grids on the tangent plane under this far field. The tile is
  the terrain at its sample points, so whichever mapping the voxels use, **the function they sample is this record's `height(direction)`**; what S2's next piece has to
  show is the agreement between the voxels' tops and the tile's surface (the plan's "within half a block for 99% of land columns" is `vibe-coded`'s number on a plane) and the
  dissolve between them. The leaf level of 17 or 18 is chosen here so that the voxel grid's size is reachable, not so that the handover is.
- **The summary of edits** the far field shows (section 5.1): a tile's key is where a per-tile height and colour delta will hang; nothing is written.
- **The atmosphere, the stars, a ring of clouds, the look from orbit**, a light that depends on the sun's direction; climate, biomes and rivers; caves; real elevation data
  (an elevation map is another source of the same height, and a graph with an image node is a later op).
- **The body database** (phase 4): a planet's radius, sea level and height range are three fields in a scene entry, as `terrain` is, until bodies are data.
- **Geomorphing, mesh shaders, a GPU-driven cull of tiles, a packed 16-byte vertex, compression of tiles, a cache on disk.** Each is a measurement for when the numbers say it.
- **Gravity, a character on a sphere, collision** (phase 6).

## Decisions (all [P])

1. **A planet's far terrain is six quadtrees, one for each face of a cube**; a tile is `{face, level, i, j}` of `cells x cells` cells (64 to start, a constant to
   measure against 32), two tiles of a level sharing the samples of their edge.
2. **The mapping is the tangent (equiangular) one**: the area of the largest cell is 1.414 times the smallest (the plain cube: 5.196). Sample coordinates are
   exact ratios of integers, the cube's point is made in a fixed order, the tangent is a quotient of `sincos`, and **an edge or a corner sample is the same bits from every
   face that holds it** (a test, with a snap if the arithmetic needs it).
3. **A sample is the graph at `radius * direction`**, a height in metres, from a planet document with no column rules; `noise.fractal3` and `noise.ridged3` are added,
   with goldens, in the FMA program and its control.
4. **A tile's mesh is relative to its centre in the body's axes, with normals from the sphere's geometry through a one-sample apron, counter-clockwise from outside on every
   face, the texcoord's `u` from the planet's height range.**
5. **Seams are hidden by skirts**, on every tile.
6. **Selection is a pure function** of the camera, the projection and the planet, by pixels a cell from the nearest point of a tile's bounding sphere, with horizon
   and frustum culling and a relief bound that comes from the parent's samples; **the leaves partition the sphere**, and a missing tile is drawn as its finest ready
   ancestor.
7. **Tiles are made on jobs, cancelled when no longer wanted, put in the pool on the owner thread within the upload budget and cached in a category with a budget.**
8. **The first piece is the far terrain only**: no voxel mapping, no dissolve, no edit summary, no atmosphere.
9. **The pure half is `Core/Include/Planet/`**, the glue is `Game/Src/PlanetView.*`.

## Questions for the owner

**Answered 2026-11-24 by the owner, "all recommended".** So: (1) square tiles on a quadtree for each face of a cube, with the tangent mapping; (2) a sample is the sphere's
3D point in metres, as `position.x/y/z`; (3) skirts for the seams; (4) the far terrain only, with a `planet` entry in the scene file beside `terrain`. As in ADRs 011 to 014
these are the owner's word on the choices; the design stays **[P]** until the measurements are in, and **the tile's size (64 cells against 32) and the pixel threshold are
constants the coding measures**, not part of the answer. The options are kept below as they were written.

1. **What is a tile, and which mapping?** (a) **A quadtree on each face of a cube, square tiles of a fixed number of cells, the tangent mapping** (recommended): a tile is
   a square grid, which is what the evaluator, the mesher and the mesh pool already have; neighbours are arithmetic on `(face, level, i, j)`; the cells are within a factor
   of 1.19 in size over a face (the numbers above). The cost is the cube's twelve edges and eight corners, which are the seams and the places a test must look. (b) **The same
   with the plain cube mapping or S2's quadratic**: the plain one needs no `tan` and has cells that differ 2.3 times in size, so a tile's cells at the middle of a
   face are 2.3 times those at its corner and the selection's pixel rule is wrong by that much; the quadratic is 1.45. (c) **A geodesic grid (a subdivided icosahedron) with
   triangular tiles**: the most even cells and no square lattice anywhere, so the generator's batches, the mesher's grid and the index of a neighbour are all new, and
   twelve vertices have five neighbours. (d) **One latitude and longitude grid** is ruled out: the poles are a point.
2. **What does a sample see?** (a) **The sphere's 3D point in metres, as `position.x/y/z`** (recommended): one function with no seam and no pole, written as a graph, the very
   function the voxels will sample at their own points; the cost is two new ops, a new document and a dearer sample than S3's. (b) **A 2D coordinate on each face**: S3's
   graph unchanged and no new op, and the noise does not continue across a cube's edge, so every edge is a cliff. (c) **Latitude and longitude as 2D noise**: the noise
   pinches at the poles, and a cell there is not the size the rest of the engine assumes.
3. **How are the seams hidden?** (a) **Skirts** (recommended): one answer for T-junctions, hairlines, any difference of levels and the seams between faces; 6.2% more
   triangles and a drop to choose. (b) **Stitched index buffers with a restricted quadtree** (neighbours differ by at most one level): exact at a seam between levels, and a
   state of the four neighbours for every tile, more index patterns, a rule that makes the selection split more, and nothing for the hairline between equal tiles. (c)
   **Geomorphing**: the vertices slide to the coarser tile's positions as a tile nears its switch distance, so there is neither a crack nor a pop; it needs a coarse height
   for every vertex and a shader change, and is the most work for the best picture; it is what to look at if skirts are seen.
4. **Where do the planet's numbers live, and how much does this piece cover?** (a) **Far terrain only, with a `planet` entry in the scene file beside `terrain`** (radius,
   sea level, height range, the graph, its output, the seed; recommended): the smallest piece that answers S2's first half, with the body database and the voxel mapping
   left for their own records. (b) **Wait for the body database** (phase 4's data for a body: radius, mass, rotation, atmosphere, the graph): the right home, and a
   larger design to make before any tile is drawn. (c) **Include the voxel mapping and the dissolve now**: the whole of S2 in one record, which needs the mapping that
   this record's tile does not yet have a measurement for.

## What the coding has to show

1. **The mapping** (pure): the area spread of each face against this record's numbers (1.414 within a tolerance); the lattice exact (two neighbours compute the same `s`);
   **the edge and corner samples bit-identical from every face that holds them**, with the control that a plain `normalize` in another summation order is not; **every
   triangle counter-clockwise from outside on all six faces**; the inverse (direction to key) round-trips within a bound and puts a point on a face's edge on one face
   deterministically.
2. **Selection** (pure, no GPU): the leaves partition the sphere exactly once at random cameras, at heights from 1 m to 1 AU and at the cube's edges and corners; no
   hole while tiles are missing (the finest ready ancestor); monotone: a nearer camera never selects coarser tiles at the same place; **culling is conservative** against dense
   sampling of the true terrain; the counts of a descent (tiles, triangles, bytes) against the estimates above, and the churn in tiles a second at a stated speed.
3. **The new ops and the sampler**: `noise.fractal3` and `noise.ridged3` against formulas written out and pinned goldens, **in the FMA program and with the fused control**; a
   tile's samples **identical at 0, 1, 4 and 16 workers** and in any order of the keys, with a golden hash of a set of tiles; **two neighbours' shared edges identical in bits** at the four
   relations of levels.
4. **The mesh**: positions relative to the centre reproduce the world's `double` positions to the `float` bound; **a shared vertex has the same normal in both tiles**; the skirt's
   drop covers the measured difference between a tile's edge and its parent's.
5. **The picture** (`RenderGpuTests`, offscreen, validation and synchronization checks on): a frozen planet from orbit, at 1,000 km, at 10 km and at 100 m, as **image
   regression** at a tolerance of two levels; **zero background pixels along a seam** at poses chosen to show T-junctions between levels and the edge of a face; the same planet
   at the camera's four distances as ADR 010 did for an object (no jitter in `double`-to-`float`: a tile's vertices move by less than 0.05 pixel as the camera moves a metre, the bound of
   section C with a margin).
6. **The service, headless**: selection and tile jobs on a pool with no workers and `runQueued()`, with a descent from orbit to 100 m through `--scene-check`; stale results dropped
   and counted; a graph that does not compile keeps the last tiles; memory live within the category's budget; the owner thread's time for a frame bounded in the p99.
7. **The owner's run**: `Game.exe --scene` from orbit to the ground with the frame time and the tile counts in the debug window; **never run by me**, and the numbers on this machine's GPU are
   the owner's to give (ADR 009's rule).
8. **A mutation pass** over `Core/Src/Planet/` as every layer has had, with the survivors judged in a "Result" section.

## Consequences and costs

- **Cube edges and corners are where bugs will be.** Twelve edges and eight corners, six sets of axes and a fixed-order sum are the price of square tiles, and a bit-exact test
  of them is the first test written.
- **A planet is a dearer sample than S3's.** A 3D graph with 3D octaves costs about twice the 2D one per octave and a tile has 6% more samples for its apron; a rebuild of the
  worst selection is about 0.6 s on one thread. The jobs, the cancellation and the coarse-first drawing exist so that the frame never waits on it, and the cost is a picture that
  sharpens over a few frames after a fast move or an edit.
- **The tile count is decided by a bound that cannot be known in advance.** A relief bound that is too loose multiplied the count a hundredfold in the estimate; the parent's samples
  plus a margin is a proposal, and the property test against dense sampling is what stands between it and a hole.
- **Skirts are a hack that works.** They show where a drop can be seen and add 6.2% of the triangles; geomorphing is the known upgrade, and the image tests are what would say it is needed.
- **The estimates are for a plane-like worst case.** The tables above assume a camera at one of two attitudes, one slope, one resolution and a pixel rule; the coding replaces them
  with the real selection's counts, and the budget (tiles, triangles, bytes, time) is set from those and from the owner's GPU, not from this page.
- **It decides nothing about the voxels.** The next piece of S2 has to say how the voxel grid sits on this sphere, and the answer may change the tile size or the leaf level; the
  keys, the mapping and the selection do not depend on it.

## Result

**Coded and tested on 2026-11-24 and 2026-11-25, in the order of "What the coding has to show"; not committed, and `Game.exe --scene --scene-file scenes/planet.scene.json` has never been
run in a window.** The decisions stay **[P]** until the owner has run it. The code is `Core/Include/Planet/` and `Core/Src/Planet/` (8 headers and 8 sources, 1,700 lines: `Mapping`,
`Planet`, `Sampler`, `Bounds`, `Mesh`, `Select`, `Residency`, `Stream`), the 3D forms of `fractal` and `ridged` in `Core/Include/Math/Noise.hpp` and the two ops in `Core/Src/Gen/Ops.cpp`,
`Tests/Planet/` (8 files, 90 cases, 3,167 lines) with `Tests/Math/Noise3Tests.cpp` (8 cases) and `Tests/Support/PlanetFixtures.hpp`, three `RenderGpuTests` cases in `SceneTests.cpp`,
`Game/Src/PlanetView.{hpp,cpp}` (573 lines) and `Game/Src/PlanetCheck.cpp` (551), `Game/Resources/generators/planet.generator.json` (25 nodes, 19 octaves of 3D noise a sample) and
`scenes/planet.scene.json`, and a `--scene-file` option of `Game`. **Verified at the end (2026-11-26, after the mutation pass and its tests):** Release: `CoreTests` 1,613 cases and 69,266,477 assertions, `FmaTests` 314 cases and 10,943,431 assertions (it compiles the Planet sources and tests with `-mfma -O2`), `RenderTests` 334 cases and 368,333, `EditorTests` 56 cases and 668, `game_scene_check` (220 checks of the first scene and 82 of the planet's), `gen_evaluator_that_may_fuse_gives_other_hashes` and `fma_build_of_the_math_tests`, all passing, 2,010 CTest entries without the GPU label; Debug: `CoreTests` 1,614 cases and 69,473,879 assertions and the same 2,011 entries; the 28 new or changed `.cpp` and the planet's tests pass `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers under `-Werror`. `RenderGpuTests` waited at first (the GPU was at 100% with 4.9 GiB in use by something that was not these runs) and was run once later, when the GPU was at about 35% and no `Game` process existed: **151 cases and 101,429 assertions in Release, all passing, with the validation layer and its synchronization checks silent** (Debug was not run again). **Two things the full runs showed that are not the planet's:** the scene check's bound on the slowest selection was 20 ms, against a measurement of 2 to 3 ms on an idle machine, and twelve copies of the check at once on this 16-thread machine saw 26 to 39 ms and failed (a bound near a measurement is a flake on a busy machine; it is 500 ms now, which a selection that runs away still passes through, and the line above it in the log keeps the measurement); and, once in the first Debug run of the whole suite at 6 at a time, `workspace: the toolbar's Undo, Redo and Save act on their own document` (ADR 013's, in files this work did not touch) failed its `CHECK(studio.workspace.saving(*document))`, which looks for a save job that the frames after the click may already have installed; it passed alone, passed 8 times in a row at 16 at a time in both builds and passed the rerun of the whole suite, so it is a race in the test and **is not fixed here**.

### The numbers, in the order of the record

1. **The mapping** (`MappingTests.cpp`, 12 cases). The face coordinate of a sample is an exact ratio of integers and neighbours and children compute the same `s` to the bit; **the tangent
   is odd, exactly 1 at `s = 1` and monotone, so no snap was needed**; **a point of a cube's edge or corner is the same bits from every face that holds it** (every sample that lies on an edge or a corner in six
   lattices, levels 0 to 4 with 64 down to 2 cells, grouped by where they coincide), **and the controls hold: the C library's tangent with a plain `normalize`, and a length summed in another order, each
   split some of those groups, so they would not pass that test**; the six faces' axes have `u x v` pointing outwards and **every triangle of
   every face is counter-clockwise seen from outside**; the largest cell is **1.414** times the smallest and the plain cube's **5.196**, as estimated; the inverse finds the face, the coordinates and
   the tile again; the directions of a set of tiles are a pinned hash at 0, 1, 4 and 16 workers.
2. **Selection** (`SelectTests.cpp`, 14 cases, and `BoundsTests.cpp`, 7). **The leaves partition every face exactly once** (areas add up, none holds another) from 1 m to 1 AU, at random
   cameras and at the cube's edges and corners, with and without the cap; **a nearer camera never selects a coarser tile at the same place**; the horizon and frustum tests are conservative; **culling
   never drops a point of the true terrain that can be seen** (dense sampling, random cameras), **and the bounding sphere holds every point of a tile at every height of its relief and is not loose by
   more than a small factor**; the widened relief holds the true terrain by dense sampling; hysteresis keeps a split tile split at its threshold; the cover draws a ready ancestor where a leaf is
   missing and never twice. **The counts of a descent** (`--scene-check`, Release, the demo planet, 1,440 lines, 60 degrees, 4 pixels a cell, 64 cells, 24 steps from 20,000 km to 2.4 m above
   the ground): **56 leaves at 20,000 km, 272 at 5,000 km, 336 at 625 km, 593 at 20 km, 855 at 1.2 km, 1,045 at 150 m and 1,004 at 2.4 m, never more than 1,046 on the way** (the estimate was
   at most about 1,342; the cap of 3,000 at rest and 6,000 while tiles are made was never near). At 8,704 triangles and 242 KiB a tile (4,485 vertices of 32 bytes and 26,112 indices, the skirts
   included) that is **9.1 million triangles and about 247 MiB for the worst selection** (arithmetic from the counts, not a reading of the category; the estimate had 11.0 million triangles and 173 MB at
   1,342 tiles), and the cache holds the ancestors and the base set on top. **The selection itself took at most 2.16 ms** on the owner thread (0.09 ms at 20,000 km), with the
   relief looked up through a `std::function` for every tile visited: **a cost to bring down** (the selection need not run again for a camera that has not moved, and the lookup can be a table), not
   one the record budgeted.
3. **The ops and the sampler** (`Noise3Tests.cpp`, 8 cases; `SamplerTests.cpp`, 9). `noise.fractal3` and `noise.ridged3` give the bits of `math::noise::fractal` and `ridged` of three coordinates,
   whose one octave is exactly the 3D gradient and whose octaves are added in the order of the 2D code; their values stay in the documented range at the coordinates of a planet, are continuous across
   a lattice cell's edge there, depend on `z`, are pinned at those coordinates and give one golden field at any number of threads; the cost table says `2 + 44` and `2 + 48` for each octave (the
   record said a 3D gradient is 40 against 20; the table adds the octave's own arithmetic). **A tile's samples are identical at 0, 1, 4 and 16 workers and in any order of the keys** (a pinned hash),
   in pieces of rows of any cut; **neighbours of one level hold the same heights on their shared edge and apron, a parent's sample is the same bits in each child that holds it, and a point of a cube's
   edge has the same height from every face**. **The fixture planet's real slope is within the 0.05 its shape declares.** `FmaTests` now builds `Core/Src/Planet/` and runs `Tests/Planet/` with
   `-mfma -O2` (314 cases at the end of the mutation pass) and gets the same pinned values. **One gap against the record: the fused control has no case of its own for the new ops**; `gen_evaluator_that_may_fuse_gives_other_hashes`
   fuses the 3D gradient that they are built from (its cave field) and changes its hash, and the new ops add octaves of that gradient with a multiply and an add, which a fused build would change in the same
   way, but that is an argument and not a test. **`BannedCallsTests` scans `Core/Src/Planet/` and `Core/Include/Planet/`** (16 files, and fails if there are fewer) for the C library's math and the
   unordered containers (the scan also refuses `std::sort`, which is not stable across libraries for equal keys: the selection and the residency use `std::stable_sort`).
   **A tile's cost on one thread** (Release, a throwaway test that is not in the repository, the demo planet's graph, median of 40, levels 0, 6, 12 and 18 alike): **samples 1.71 to 1.83 ms for 4,489
   (about 380 ns a sample, 20 ns an octave) and the mesh 0.27 to 0.28 ms**, so a tile is about 2.0 ms and the worst selection about 2.1 s on one thread, against the record's 0.57 s (a 2D graph with a
   fraction of the octaves, and no mesh). The descent below made its **2,587 tiles in 1.13 s on the jobs**.
4. **The mesh** (`MeshTests.cpp`, 11 cases). A tile has 4,225 grid vertices and 260 of skirt (4,485) and 24,576 grid indices and 1,536 of skirt (26,112), the counts the record gives; positions
   relative to the centre are the world's `double` positions to the `float` bound; the centre is the middle sample and the bounds hold every vertex; **the normals are the central differences of the apron's
   positions, and a vertex that two tiles share has the same normal in both to the bit**; across a cube's edge the two sides' normals agree to a small angle; every grid triangle faces outwards and every skirt
   triangle faces away from its tile; **the skirt hangs from the border by the drop** (twice the slope times the cell, never more than the whole range, never zero; a test shows it covers the
   difference measured between a tile's border and its parent's) and borrows the border's normal; the sea is the tile at the sea level; **a graph that gives NaN makes a finite mesh**; a set of meshes is
   a pinned hash at any number of workers.
5. **The picture** (three `RenderGpuTests` cases in `SceneTests.cpp`, offscreen, validation and synchronization checks on): **image regression on a 96 x 96 picture, drawn offscreen and read back, each case with the validation layer's synchronization checks on and zero messages** (Release and Debug; the whole `RenderGpuTests` is
   151 cases and 101,429 assertions in both, 41 s each). **(a) From orbit**: the camera three radii out, its field making the disc 0.8 of the picture's half height, over the six faces' tiles of level 1: every pixel well inside the disc is a tile and every one well
   outside is the background (no hole at a seam, an edge or a corner, no stray), the covered area is within 4% of the disc's, and the pixel the camera looks at has the colour of the ramp's texel under the full sun.
   **(b) The seams**: tiles of two levels meeting (one in the middle of a face, one at its corner, so that two borders are the cube's edges), seen from 30 km up and 60 km out on the coarser side over 8 poses:
   **0 background pixels with the skirts and 158 without them** (the control: the same tiles with the grid's indices alone have cracks that these poses see). **(c) From 100 m**: the selection for a camera on the
   ground (82 leaves) draws ground below the horizon and the background above it, and **the same planet in a frame 3.9e11 m from the origin gives the same picture, pixel for pixel (0 differ)**: the camera-relative
   offsets are made in `double`. **Each can fail**: three deliberate breakages of `Mesh.cpp`, each built and run (the grid's triangles wound the other way, the normals pointing inwards, the skirts of two sides wound the
   other way), **were caught** (the first two by all three cases, the third by (b) and (c)), and the file was restored byte for byte.
6. **The service, headless** (`StreamTests.cpp`, 9 cases; `ResidencyTests.cpp`, 6; `Game --scene-check`, 220 checks of the first scene and 82 of the planet's). A job is **one tile** (about 2 ms, well over the
   size rule of ADR 007), at most 32 out at a time, taken from the front of the wanted list, so the jobs start in the list's order; a tile no longer wanted is skipped when its turn comes, one that
   finishes after it stopped being wanted is handed out and counted, a tile the planet cannot hold is refused and counted; **a streamed tile is the tile a direct build makes and is the same at any number of
   workers**; a streamer destroyed with jobs queued does not hang and leaves none behind; the residency drops the least recently used first, never a tile used this frame or one to keep, and matches a plain
   model over random runs. **In the check**: the descent above never reached the cap, **with every wanted tile made each step draws exactly its leaves, with no hole and no stand-in**, a selection made again
   from the tiles' own relief is the one the tiles were made for, no job is left when it ends, and **before any tile is made the base set (3 tiles) stands in for the whole view with no hole**; an edit of a node of
   the document (`c2500`) changes the tile at the ground point and **an undo brings the first tile back bit for bit**, a node whose op does not exist is kept in the copy and refused with the compiler's words
   naming the node, and a missing output does not compile; **each of 15 refusals of the scene entry names its field** (`$.planet.radius`, `$.planet.pixelsPerCell`...); ticking `planet` in the Inspector
   gives the scene's own planet and not a refusal (the lesson of ADR 014's first window run); every place of `planet.scene.json` is above the ground (2,973 m at "3 km up", 78 m at "Above the ground"),
   and the camera's speed follows the distance to the ground (8.8 million m/s at "Orbit", 39 m/s at the last place); **a flight from 1 AU out arrives 30 m above the ground in 105.7 s of simulated time
   and 6,341 steps with three handovers** (star, planet, moon, planet). The graph over 40,000 points of the sphere gives **-1,152 to 5,046 m with 53.8% of the planet under the sea**, inside the
   declared -3,000 to 7,500, and **the steepest slope found, 0.0759 (over 10 m), is within the declared 0.15** and the declaration is under twice it.
7. **The owner's run: not done.** `Game.exe --scene --scene-file scenes/planet.scene.json`, from "Orbit" to "Above the ground" with F1's windows open, is the owner's; the frame time, the tile counts and what
   the descent looks like are not known from here (ADR 009's rule).
8. **The mutation pass** (below).

### The mutation pass

**Operator mutants of the code only (comparisons, arithmetic, constants, a statement taken out), each built in Debug under `-Werror` and run against the planet's tests (`PlanetMutTests`: `Tests/Planet/` and the 3D noise tests), in
isolated copies of the repository, up to four runners at once and about 45 to 55 seconds a mutant. All 882 mutants of `Core/Src/Planet/` and its headers were run, each once, against the tests as they stood at that moment (the first 416 before the
first batch of added tests, the other 466 after it): 676 caught, 74 that do not compile (an unused parameter or field under `-Werror`, a `static_assert`) and 132 that survived. The 132 survivors showed the gaps below; a rerun of exactly
those survivors against the tests written for them, in five rounds, killed 62 of them; 70 stay, judged one by one. Result: 738 caught, 74 that do not compile, 70 judged equivalent or out of reach, 882 in all.**
The mutants lived only in the isolated copies and never in the repository's own files.

**Gaps in the tests that the survivors showed, now closed and each shown to fail on its mutant:** the frustum test's plane normal had no test of its length (`outside` with `normHorizontal` and `normVertical` taken out, or `1 - tan^2`, passed: a
comparison with an independent oracle and a direct case at 90 degrees now stand there, and a camera whose up is not square to its forward or not a unit); `checkShape` was tried only through the scene's refusals, never at the edge of a number (the radius 0 and
1e9, a range of no width, a sea at an end of the range, the slope 0 and 100, the finest level 28 and 29: nine mutants); the inverse of a direction with a NaN or an infinity in one component; the streamer's room of 0 and of 1, its 32 jobs out by default, the
time its jobs took counted inside the time of the run, the count of unwanted tiles after a skipped one, and a cancel of everything queued; **`reliefBound` looking up the nearest ancestor that has samples, with no test that had only a grandparent known (the loop stopping at
the parent, or at once: three mutants, and the one that matters for a descent)**; **the horizon's core being `radius + lowest` and not `radius - lowest` (a core 6 km higher, so a sphere that can be seen may be culled), and the lowest shown height being the sea's when
there is one**; the bounding sphere's centre being the middle sample and holding the tile of a small planet whose relief is most of its radius; the hysteresis of the face itself (a root that was split stays split, a leaf is not started) and of a deep leaf; **the cap
of the selection, which ends at the largest multiple of three that fits (each split adds three leaves)**; a ready tile of the first level not drawn over the stand-in of its face and one under a stand-in not drawn either (`coverWithReady`'s walk up must look at the
face itself: the random cover test had leaves from a deep selection and none of the first level); a ramp position of a range one float wide being 0 and never NaN; a default tile key being the root of face 0; and the shape's defaults being the record's finest level and cells.

**The 70 that stay are equivalent or out of reach** (judged by reading, and where a number could settle it, by a program: `validCells`'s `cells - 1` made `cells - 2` accepts and refuses the same values from 2 to 1024):
- **initial values and sizes that are overwritten before they are read, or arrays one longer** (19): the three arrays of 3 made 4 in `Mapping.cpp`, the four `t0`, `b0`, `t1`, `b1` of the skirt's seam that are set before use, the defaults of `Mesh`'s `gridSide` and `gridIndexCount`, the shape's seed, the table's `bytes` and `frame`, the sampler's `cells` and `side`, the selection's `leaves` and the cover's `standIns` (which the producing function assigns, and the new test checks the assigned value), and three fields of the streamer's stats that `stats()` computes;
- **capacities and choices that change no value** (18): `reserve` of the index buffer in six forms and `reserve` taken out in the selection's two places, `Stream.hpp`'s `maxReliefEntries` (the table of ranges is cleared when full, which only costs a recomputation; the test uses its own option), `nearestDistance` (the closest a camera is taken to a tile's sphere, 1 mm: 1 cm or 0.1 mm changes nothing for a cell of over a centimetre), `+ 0 * gridSide` and `- 0`, `maxCells` 1025 (not a power of two, so no new valid number), `validCells`'s mask as above, and the explicit `operator==` of `TileKey` made `!=` (a defaulted `<=>` declares `==` itself, so the line is redundant);
- **comparisons whose two sides give the same value** (22): `s <= 0` where only the sign of a zero changes (never reached: the sign is of a face coordinate that is not 0), `normalSign >= 0` when the sign is never 0, `shown >= lowest`, `shown >= highest` and `shown <= sea` where both sides give the same float, the two minimum and maximum updates of the sampler on equal values, the camera inside a sphere returning early where the plane test could not fire, `highest >= core` (both give an angle of 0), the sorts' `<` and `<=` over keys that are unique (`Select.cpp` three, `Residency.cpp` two), the bounds' `first` flag (twice) where the tile's centre is itself a vertex, `at.level == 0` read as 1 where a tile of the first level is in the base set anyway, the early return of `evict` when the table is exactly at its budget (the loop under it stops at once on `bytes_ > budget`; the test that evicts at exactly 600 of 600 is there) and an empty `insert` when everything was handled; **two are exact-equality boundaries of floating-point numbers that no input can be made to hit** (`apart - reach >= ...` of the horizon and `pixels >= threshold` of the split);
- **a defence that nothing reaches** (7): the table of faces' fallback for a face of 6 or more, which a valid key never has (twice), the sampler's guard for a count of 0 or a buffer of another size (twice) and its duplicated `ENGINE_CHECK`, and two `ENGINE_CHECK`s of the streamer's constructor;
- **a loop that runs one lane too far and writes into scratch memory only** (2, `Sampler.cpp`): nothing shows it through a result, and the planet's `sampleTile` takes the thread's scratch arena, so the canary resource that found the same fault in `Gen` cannot be given to it;
- **a race window** (2, `Stream.cpp`): `done.skipped` after the samples are made, when a tile is cancelled during its own sampling; a test needs a hook inside the job to put the cancel exactly there.

### Where the code differs from the record

- **The relief bound** is the tile's own samples when they are known, else the nearest ancestor's that has them widened by that ancestor's cell, else the planet's whole range (`reliefBound`), not "the parent's"
  alone; so that an ancestor can stand in for a tile whose samples do not exist yet, **`wantedTiles` asks for the leaves, four levels of ancestors above each and the base set of levels 0 and 1**, coarsest
  first and nearest first within a level (the base set is what covers a hole).
- **Hysteresis** (a split tile stays split until its cells are narrower than 0.8 of the threshold) is in the selection; the record did not name it.
- **The declared numbers of the demo planet** are a range of -3,000 to 7,500 m and a slope of 0.15, tighter than the record's guesses (`Shape` also carries `finestLevel`), and the scene check holds them to what the graph
  does: the heights found stay inside, the slope found is within the declaration and the declaration is less than twice it.
- **The skirt's drop** is twice the slope times the cell (a neighbour a level coarser has cells twice as wide), capped by the planet's range and never zero, a rule and not a measured border difference; the test shows it
  covers the difference between a tile's border and its parent's on the fixture planet.
- **A tile is one job** and not a group of rows (the preview's way): about 2 ms, past the size rule, with the tile's range kept for the selection after its mesh is gone.
- **The scene entry** (`planet`) has the graph and output, the frame, the radius, the sea, the height range, the slope, the seed, the cells, the finest level, the pixels a cell, the memory of the tile cache (512 MiB
  by default, the category `render.tiles`, a soft budget), the ramp and a tint; `Game` has `--scene-file` so that the planet's scene can be opened (`scenes/planet.scene.json`) and `--scene-check` runs both scenes.
- **Tiles have a mesh pool of their own**, sized for tiles and not for models, and the mesh is put in it on the owner thread as the staging ring has room, a tile made again replacing the old one only when its copy has completed.
- **The fused control** has no case of its own for the new ops (item 3).

### Not shown

A window (`--scene` with the planet: how the descent looks and feels, the seams and the skirts at the owner's resolution, the look of the ramp and the sea from orbit, F1's tile counts); the cost of the real scene shader
over a million triangles (the GPU tests draw a few dozen tiles of 16 cells); the GPU memory of the cache on the owner's machine; the churn of tiles per second of a fast flight (the check counts tiles per step, not
per second); the selection's cost with the relief lookup tabled; anything on Linux beyond the syntax check of the new and changed `.cpp`. **Not there yet** (the record's "What is not in this record" stands): the
voxels' grid on the sphere and the dissolve, the edits' summary, the atmosphere and the stars, geomorphing, a GPU-driven cull of tiles, a packed vertex, a cache on disk, the body database.
