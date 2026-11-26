# ADR 016: Voxels on a sphere: a cube-sphere lattice turned to the home colony, chunks that follow it (spike S2, second piece)

Status: **proposed 2026-11-26; its four questions, in the section "Questions for the owner", were taken as answered with the recommendations the same day, when the owner said
"commit it and go next, dont stop until ran out of tokens"; coded and tested the same day with its "Result" at the end, not committed, never run in a window.** Everything below is **[P]**: the plan's
A2 (how the voxels' grid maps onto the sphere) stays **[P]** until the measurements in "What the coding has to show" are in and the owner has seen it in a window.
It is the second piece of spike S2 ("how does the far-terrain model generalise to a sphere, and how do the voxels' grid, the dissolve and the edits' summary sit on it", plan section 8.1).
ADR 015 ended with "how the voxels' grid sits on the sphere (A2, still **[P]**): a cube-sphere grid, or local grids on the tangent plane under this far field", and with the remark that
whichever the answer, **the function the voxels sample is its `height(direction)`**. This record is that choice, and the voxels' half of the agreement with the far tiles. **It does not
include the dissolve between them, the summary of edits, a live view, or the real (greedy) mesher of phase 5**: each is the next piece, and "What is not in this record" says what each needs from this one.

## Question

What does the engine need so that **exact voxel chunks of 1 m can cover a planet from the ground down and up to the height of its mountains**: a **grid with one address for every block
on the planet** (an edit, a save and a neighbour lookup must not depend on where the player stands or on what was built before), **no seam between two chunks that shows**, blocks that
are **cubes of 1 m where the player builds** (the owner's decision, plan section 5.1), generated from **the same function as the far tiles** so that the two agree, **the same bits at any
thread count** (ADR 002) and **camera-relative at every distance** (ADR 008)?

## What the rest of the engine asks of it

- **Cubic blocks of 1 m [D]** (the owner, 2026-10-15), with partial-height shapes. A sphere has curvature, and **no lattice of exact cubes covers it**: whatever is chosen, blocks stop being
  cubes somewhere. The numbers below say where, and how far from a cube they are.
- **No voxel LOD [D]**: every chunk that exists is exact; the far field is ADR 015's tiles.
- **Edits are a sparse overlay of the generator** (A2, A5): an edit needs a **stable key for a block** that does not depend on the order things were built in. A scheme in which a new local grid is
  made where the player first digs has keys that depend on history; a scheme with regions has seams at the regions' borders, where a wall that is built across one stops being a wall.
- **Determinism [D]** (ADR 002): the position of a block's corner is a function of integers and `double` operations that are exact or fixed-order, so that two chunks that share a corner
  compute the same bits on every machine.
- **The mesher, the lighting, the physics and the factory simulation of `vibe-coded` all assume a Cartesian grid.** A grid that is **a Cartesian grid in index space and a smooth
  warp of it in space** keeps all of their logic (neighbours are `+-1` in an index, a face is an axis) and changes only what turns an index into a position.

## Measured while writing this record

Throwaway scripts (not in the repository), on the unit sphere, on the tangent mapping of ADR 015 (`a = tan(pi s / 4)`), a cell being the quadrilateral between four neighbouring lattice vertices.
A "width" is the length of a cell's edge on the sphere, relative to the cell at a face's centre (1.000), whose edges are exactly `radius * pi / (2 N)` for `N` cells along a face; the "shear" is
the angle between a cell's two edges minus 90 degrees.

**Over the whole sphere** (six equal faces): widths from 0.708 to 1.000 of the centre's (0.761 to 1.075 of the mean), the area of the largest cell 1.411 times the smallest, the longest edge 1.411
times the shortest of the same cell, and **the angle between the edges from 60.1 to 120 degrees**: at a cube's corner three faces meet at 120 degrees and the cell there is a rhombus. The share of the planet whose
cells have a shear of at most 2 / 5 / 10 / 15 / 20 / 30 degrees is **22.5 / 43.3 / 66.7 / 82.2 / 92.4 / 100%**. **A lattice that does not care where it is turned is cubes in a quarter of the planet and rhombi
in the rest.**

**Seen from a face's centre** (the case in which the cube is turned so that the home colony is there), the worst cell on the ring at each angular distance, on an Earth:

| from the centre | on the ground | worst shear | widths | longest edge over shortest |
|---|---|---|---|---|
| 1 degree | 111 km | 0.01 degree | 1.000 | 1.000 |
| 5 degrees | 556 km | 0.22 | 0.996 to 1.000 | 1.004 |
| 10 degrees | 1,112 km | 0.88 | 0.985 to 1.000 | 1.015 |
| 20 degrees | 2,224 km | 3.56 | 0.940 to 1.000 | 1.064 |
| 30 degrees | 3,336 km | 8.21 | 0.866 to 1.000 | 1.155 |
| 40 degrees | 4,448 km | 15.1 | 0.766 to 1.000 | 1.305 |

**Within 1,100 km of its centre a face's blocks are cubes to 1.5% in size and 0.9 degree in angle**; within 2,200 km they are within 6% and 3.6 degrees. A colony is a few kilometres across, a
planet's inhabited part a few thousand at most, and **the 8 corners are 6,082 km from any face's centre on an Earth**.

**The size of the lattice on an Earth**: a face's side is `radius * pi / 2 = 10,007,543 m`, so `N = 10,007,552` cells (a multiple of the chunk's 32: 312,736 chunks a side), 6.0e14 columns on the
planet, 3.1e5 chunks a side. A cell's index fits `int32` for any body up to a radius of about 1.3e9 m, far more than a planet.

**Smaller facts.** A chunk of 32 cells is 32 m across: the sag of a straight chord of that length over an Earth is `32^2 / (8 R) = 2.0e-5 m`, so **the one flat quad that a merged run of faces would be
differs from the warped surface by 20 microns**; a column tapers with depth as `(R + k) / R` (1.6e-5 over 100 m down). A tile (ADR 015) costs 380 ns a sample; a chunk's surface needs 34 x 34 = 1,156 of
them, **0.44 ms**, before any block is made.

## The design

### A. The lattice: a cube-sphere with the tangent mapping, turned

**A cell is `{face, i, j, k}`**: `i` and `j` count cells along the face's two axes (ADR 015's `faceAxes`: `i` along `a`, `j` along `b`, the face's outward normal being `a x b`, so **`(i, j, k)` is
right-handed on all six faces**) and `k` counts layers outward. A face has `N x N` columns. The lattice vertex `(i, j)` has the face coordinates `s = (2 i - N) / N`, `t = (2 j - N) / N`
(**exact ratios of integers**: the same rule as the tiles, so an edge or a corner vertex is the same bits from every face that holds it, the first test written), the direction
`faceDirection(face, s, t)` of ADR 015 and then the body's **orientation** (below).

**The same mapping as the far tiles, and not the same cube.** The tile quadtree and the voxel lattice meet only through `height(direction)`; the dissolve is made per pixel; neither needs the other's
vertices. So the lattice has its own `N` (a multiple of 32, so that the centre cell of a face is 1.000 m: `N = round(pi R / 2 / 32) * 32`) and **its own orientation, a unit quaternion**: the
body's lattice frame is the body frame turned by it. A planet's document will say it; **the default is the identity, and a colony's home is brought to a face's centre by turning the cube**.
A world is made with its home (the owner's choice of a landing site, or a rule for a procedural planet), which fixes the orientation; it is not changed afterwards, since it is what every
edit's key means. A real planet's turn is also a choice of where the 8 corners go, and **they can be put in oceans** (an Earth has far more than enough water for eight places 109 degrees apart).

### B. Layers: exactly 1 m, centred on the reference radius

A layer `k` spans the radii `base + k` to `base + k + 1`, **exactly 1 m, so the blocks' height is a cube's whatever the column** (a column tapers inward as `(R + k) / R`, 1.6e-5 over 100 m). `base`
is the planet's reference radius less half a layer, **so that a cell's centre is at integer height above the sea level and a column whose terrain is at height `h` is solid up to layer `floor(h)`**:
the top of that layer is `floor(h) + 0.5`, so **the voxel's top is within half a block of the terrain in either direction**, and **the surface level is ADR 014's own `floor(field)`** (a profile's range means the
same). The cell's own centre is `(base + k + 0.5) * direction`.

### C. Chunks: 32 x 32 x 32 cells, a Cartesian grid in index space

A chunk is `{face, ci, cj, ck}`: the cells `32 ci ... 32 ci + 31` and the same for `j` and `k`. **Its vertices are `(base + k) * vertexDirection(i, j)` in `double` made from integers, then made relative to the
chunk's own origin (the corner nearest the planet's centre) and cast: a vertex that two chunks share is computed by both from the same integers and differs by at most the `float`'s spacing at 32 m,
4e-6 m (two roundings of 2e-6).** There is no skirt and no crack: no triangle of one chunk's mesh ends in the middle of the other's edge, because the lattice is shared. The mesher sees an array of 32^3 blocks and
its padding of 34^3, exactly as `vibe-coded`'s does; only the function that turns an index into a position is new.

### D. Neighbours across a cube's edges: integer folds

In a doubled integer system a cell's centre is `(c_a, c_b, +-N)` with `c = 2 i + 1 - N`, a lateral step is 2, and **stepping off the face (`c` would be `N + 1`) folds the cell around the edge**: the coordinate along
that axis becomes `+-N` (the neighbour's normal) and the old normal coordinate loses 1 towards the centre. That is **exact integer arithmetic**, and a test checks it against the geometry for every cell of small
planets (the neighbour's shared edge has the same two vertices, bit for bit, and the neighbour of the neighbour is the cell). **At a cube's corner there is no diagonal cell** (three cells meet at the vertex, so a corner cell has two lateral neighbours and the third place is empty):
the culled mesher of F reads only the six face-adjacent cells, so it never asks for the empty one, and the padded columns that are asked for by the surface's 34 x 34 samples take a column past two edges as
**the fold in `i` with `j` held inside** (`paddedColumn`): eight places on a planet, and the one rule that a mesher at a corner depends on. The diagonal cells of an ordinary chunk's padding (the 12 edges of the 34^3 block)
are made like any other and never read by a culled mesh; a mesher with ambient occlusion would read them, and at a cube's corner they are undefined (the fold's choice) until that record decides what a corner's occlusion is.

### E. A block is a function of its cell

The terrain's height at a column is the planet's graph at the column centre's direction (`radius * direction`, as ADR 015: **the same function as the far tiles, at the same point**); the surface level is
`floor(h)` (a NaN is the lowest); a cell is **solid** at `k <= surface level`, **water** above the surface up to the sea level, **air** above. What the ground is made of (stone, soil, a top by height) is a small fixed
set of rules in code for this piece, **a placeholder**: the planet document's `columns` (ADR 014's rules, with caves and covers) read for a planet is the next record's. A chunk's padded blocks are made from its
34 x 34 surface samples, so **a cell's block never depends on which chunk asked**, including across a face's edge: a test compares the padding of one chunk with the neighbour's own cells.

### F. The mesh: culled faces, no merging

A solid cell's face is a quad when the cell it faces is air or water; a water cell's face when it faces air. Positions from C, normals from the quad's own corners, counter-clockwise from outside on every
face, the engine's 32-byte vertex with the texcoord `u` from **the same height ramp as the tiles** (the height of the face's cell above the sea), so that the colours agree without a palette. **No
greedy merging**: a surface chunk is about 1,000 quads and 145 KB (measured: see the Result); the real mesher of phase 5 (`vibe-coded`'s, vendored in `Spikes/S3/Reference/`) merges and is a port of its own.

### G. Which chunks, around a point

`chunksAround(lattice, point, radius)` samples the tangent plane around the point on a grid of **8 m** out to **the radius plus 16 m** (a chunk is at least 22 m across, so a chunk that holds a point of the
ball holds a sample within 8 m of it, and 16 m of reach covers the worst case) and collects the chunks that hold the cells of the samples, with the layers that the sphere of the radius spans, deterministically and **with no
special case for an edge or a corner**: a sample that crosses one simply lands in the other face. A test holds it against dense sampling of the ball, on edges, corners and a turned lattice. (The first draft said 16 m and a
reach of 48; the reach was made smaller after the first run showed that a ball of 1 m asked for 12 chunks.)

### H. Where the code lives

The pure half is in `Core/Include/Planet/` and `Core/Src/Planet/` (`Lattice.hpp`: shape, cells, vertices, folds and the orientation; `Voxels.hpp`: chunk keys, generation of blocks, the culled mesher,
`chunksAround`); the picture is a `RenderGpuTests` case, drawn offscreen through ADR 010's scene pass. Nothing in `Game` yet.

## What is not in this record

- **The dissolve** between voxels and tiles at the edge of the loaded chunks (alpha to coverage in `vibe-coded`), and the choice of which tiles are not drawn under the chunks: **the next record**, which
  needs this one's chunks and the agreement measured here.
- **The summary of edits** for the far field (plan section 5.1) and the **sparse overlay** itself (A5; phase 5): this record gives an edit its **key** (`{face, i, j, k}`), nothing more.
- **Lighting, ambient occlusion, the real mesher, the streaming of chunks around a moving camera** (the budget, the priority, the cancel), **a block table with data, caves and covers** (ADR 014's
  `carve` and `cover` on a sphere), **partial-height shapes** and **collision**.
- **A body that is not a sphere**, the choice of the turn for a real planet, **the home's choice** (a game rule), and **a second lattice for a second colony on a body** (one world has one orientation here).
- **Gravity and a character on a sphere** (phase 6).

## Decisions (all [P])

1. **The voxel grid is a cube-sphere lattice with the tangent mapping: `{face, i, j, k}`, `N x N` columns a face, the same mapping as ADR 015's tiles and not necessarily their cube.**
2. **The lattice's orientation is a field of the body, a unit quaternion, fixed when the world is made; a colony's home is brought to a face's centre.**
3. **`N` is the multiple of 32 nearest to `radius pi / 2` metres, so that the centre cell is 1.000 m.**
4. **Layers are exactly 1 m, `base = radius - 0.5`, the surface level is `floor(h)` and a voxel's top is within half a block of the terrain.**
5. **A chunk is 32 x 32 x 32 cells `{face, ci, cj, ck}`; its mesh is relative to its origin, with positions made from integers.**
6. **Neighbours across a cube's edges are an integer fold, checked against the geometry; a corner has no diagonal cell, the culled mesher never reads one, and a padded column past two edges is the fold in `i` with `j` held inside.**
7. **A cell's block is a function of the cell** (the planet's graph at the column's direction, `floor`, a placeholder rule set); a chunk's padding is made, not fetched.
8. **The mesh is culled faces with the height ramp's `u`, no merging.**
9. **`chunksAround` samples the tangent plane; it has no case for an edge.**
10. **The pure half is in `Core/Include/Planet/`; the dissolve, the overlay, the view and the real mesher are the next records.**

## Questions for the owner

**Taken as answered with the recommendations on 2026-11-26** ("commit it and go next, dont stop until ran out of tokens"). **Question 1 is the one that changes what the player sees**: it keeps
**[D] cubic blocks of 1 m** true where the player builds and gives it up elsewhere, and it is the owner's to confirm in a window.

1. **Which grid do the voxels live on?** (a) **A cube-sphere lattice, the cube turned so that the home colony sits at a face's centre** (recommended): one address for every block of the planet
   (`{face, i, j, k}`, which an edit, a save and a neighbour lookup use), no seam anywhere, rows that are great circles (a belt along a row stays at one height over the ground), the mesher's and the
   simulation's Cartesian logic unchanged; **cubes to 1.5% and 0.9 degree within 1,100 km of home**, parallelepipeds up to 30 degrees of shear far from it, and eight corners where three cells meet. (b)
   **Local grids on the tangent plane, one for each fixed region** (the quadtree's tiles at some level): exact cubes everywhere, and **a seam at every region's border**: two neighbouring grids are
   rotated by `size / R` (0.036 degree at 4 km) and offset by a fraction of a block, so a wall built across a border has a gap or an overlap of up to a block, and the colony builder's belts,
   pipes and foundations cross borders. (c) **Local grids anchored where the player first builds**: exact cubes and no fixed seams, **but a key that depends on history** (the order of building),
   grids that overlap where two colonies meet, and a terrain between colonies that still needs a grid of its own. (d) **The same lattice with the cube unturned**: no world parameter, and a quarter of
   the planet is cubes, and a third is more than 10 degrees from square. Rejected: it makes the owner's decision true by accident.
2. **Does the voxel lattice share the far tiles' cube?** (a) **No: the same mapping and its own orientation** (recommended): the lattice's turn is the world's home, and the far tiles stay on the body's
   axes, with nothing to change in ADR 015's code. (b) **Yes, one cube for both**: the dissolve could match vertex to vertex, and the tile quadtree would be turned too, which moves every tile's key
   with the home.
3. **What do the blocks of a column come from, for now?** (a) **A small fixed set of rules in code, a placeholder** (recommended): stone below, soil above it, a top chosen by height, water up to the
   sea: enough for the agreement and the picture, and it leaves ADR 014's `ColumnRules` (made for a flat column of 128 blocks, with `height` and a compile check against it) alone. (b)
   **Extend `ColumnRules` for a planet now**: the right end state and a change to a pinned format (S3's hashes ride on it).
4. **How much of S2 is this record?** (a) **The lattice, chunks, generation, a culled mesher, the agreement with the tiles and one picture** (recommended). (b) **Also the dissolve and the live view in
   `Game --scene`**: the whole of S2's voxel half in one record, with a drawing question (which tiles are not drawn under the chunks) that this record's measurements would answer first.

## What the coding has to show

1. **The lattice** (pure): the vertex coordinates exact (`s` of two neighbours computed from the same integers); **the vertices of all twelve edges and all eight corners bit-identical from every face that
   holds them** (small `N` exhaustively, an Earth's `N` at sampled indices), with the control that a `normalize` in another summation order is not; **`(i, j, k)` right-handed on all six faces and under a
   turn**; `cellOf(cellCentre(c)) == c` for random cells of an Earth and for random directions (the direction lies inside the cell's four vertices' hull); **the cells' sizes against the measured table**
   (centre 1.000 m at `N`'s Earth, 0.985 to 1.000 at 10 degrees, the corner's 120 degrees); the turn composes (a turned lattice's cell is the unturned one's direction turned, to the bit).
2. **Neighbours**: for every cell of small planets and every side, **the neighbour shares the edge's two vertices bit for bit, the neighbour of the neighbour on the side that faces back is the cell**,
   all 24 fold relations of the cube's faces covered; the corner padding rule; a path around a corner (three steps of one side) comes back in 12 steps (3 on a face's loop of four around a vertex).
3. **Chunks**: `chunkOf` and the cells of a chunk partition the planet; **`chunksAround` holds every cell within the radius** against dense sampling of the ball, at random points including edges, corners
   and a turned lattice, and no chunk farther than the radius plus a chunk's diagonal.
4. **Generation**: **a cell's block is the same from any chunk that holds it, in its own cells or its padding, across a face's edge too, bit for bit**; the same blocks at 0, 1, 4 and 16 workers, with a
   golden hash of a set of chunks; the surface level is `floor(h)`; water, air and solid in the right order; a chunk entirely above or below the terrain is recognised without a fill.
5. **The mesh**: a mesh against a brute-force count of exposed faces of a random block array; **no face between two solid cells**; every triangle counter-clockwise from outside on all six faces; vertices
   reproduce the lattice's `double` positions within the `float` bound; **two chunks' shared corner is within 2e-6 m**; a golden hash of a mesh.
6. **The agreement** (the number the plan asks for): over thousands of land columns (the planet scene's ground, a face's edge, a corner, a turned lattice), **the voxel's top against the far tile's surface at
   the same point**, for tiles of 0.6, 1.2, 2.4 and 4.8 m spacing: the share within half a block and the percentiles of the difference, against `vibe-coded`'s "within 0.5 block for about 99% of land columns".
7. **The picture** (`RenderGpuTests`, offscreen, validation and synchronization checks on): a frozen patch of chunks at the planet scene's ground from 20 m and 200 m, the tile of the same place for
   comparison, and **across a face's edge**: no background pixel and no hole where two chunks meet or where the fold is.
8. **A mutation pass** over the new code, with the survivors judged in a "Result" section.
9. **The owner's run** is the next record's (there is no view yet); nothing here is run in a window.

## Consequences and costs

- **A face's edges and the cube's corners are where bugs will be**, as with ADR 015's mapping: twelve folds, eight corners, three faces' axes at each, and an exact test of them is the first test written.
- **Blocks are cubes only near home.** Far from it (more than about 2,000 km) the player's blocks are parallelepipeds, which the owner has to accept or change the grid for (question 1). The orientation is
  fixed with the world, so **a world cannot change its home**, and a planet with two colonies far apart has one of them off-centre (a body with two homes is a new question).
- **A chunk of surface is about 145 KB without merging** (measured, see the Result; the first estimate was 190 KB): a ball of 256 m has 319 chunks with faces and 45 MiB of mesh, and a radius of 400 m (by area) about
  780 chunks and over 100 MB. The record's picture uses a radius that fits; the real mesher's merging, or a smaller radius, is what the view needs, and is a measurement for the record that adds it.
- **The lattice is a second set of numbers to keep in step with the first**: the same mapping in two places (tiles and voxels) means a change to `tangentCoordinate` moves both, which the shared
  function and a test of the two agreeing on the same vertex hold.

## Result (2026-11-26)

**Coded and tested the same day, not committed, never run in a window.** The pure half is `Core/Include/Planet/{Lattice,Voxels,ChunkMesh}.hpp` and `Core/Src/Planet/{Lattice,Voxels,ChunkMesh}.cpp`; the tests are
`Tests/Planet/{LatticeTests,VoxelTests,VoxelAgreementTests}.cpp` (42 cases: 20 of the lattice, 21 of the chunks and 1 of the agreement, about 2,960,000 assertions in Debug, 4 s) and one case of
`RenderGpuTests` (`voxel_chunks_cover_the_ground_inside_a_face_and_across_a_cubes_edge_...`). `FmaTests` compiles the same files with `-mfma -O2` and gives the same goldens (`Tests/CMakeLists.txt` gives it
`ENGINE_SOURCE_DIR`, which the agreement test reads the planet document through). The pinned values are this code's own first output: the lattice's `{0x7f7f640e70dc5793, 0xee4f9eb0a7939a1b}`, a set of chunks'
blocks `0x335644700c966a5f` at 0, 1, 4 and 16 workers, and a surface chunk's mesh `0x8cfaefb48bc91f64` (1,073 faces; the hash leaves out the texcoord's `v`, which a test checks by itself).

### What "What the coding has to show" got

1. **The lattice**: met. Vertices of all twelve edges and eight corners are the same bits from every face (small `N` exhaustively, an Earth's at sampled indices, with the control that another order of summing
   is not); `(i, j, k)` is right-handed on every face and under a turn; `cellAt` finds the cell of a cell's centre; the cells' sizes follow the record's table (1.000 m at a face's centre, the corner's rhombi
   of 60 and 120 degrees); a turned lattice is the unturned one's direction turned, to the bit.
2. **Neighbours**: met. For every cell of small planets and every side the neighbour shares the edge's two vertices bit for bit and has the cell for a neighbour on the side that faces back; the three cells at
   a corner are each other's neighbours.
3. **Chunks**: met. `chunkOf` and the cells of a chunk partition the planet; `chunksAround` holds every cell of the ball against dense sampling (an Earth at random points, at edges and corners and on a
   turned lattice, and a planet of 100 m where the tangent plane rises 5 m over the point's layer).
4. **Generation**: met. A cell's block is the same from any chunk that holds it, in its own cells or in its padding, across a face's edge too; the blocks are the same at 0, 1, 4 and 16 workers.
5. **The mesh**: met, **with 4e-6 m for two chunks' shared corner and not the 2e-6 m written above** (each chunk rounds its own `double` position to a `float` once: two roundings of 2e-6 m at 32 m).
6. **The agreement**: met, and **the number is the plan's to read with care**. Over 2,500 random land columns of a 300 m disc round the planet scene's "Above the ground" (a point of the generator's land
   1,665 m above the sea) on four lattices (that ground at a face's middle, at a face's edge, at a cube's corner and 25 degrees from a face's middle) and four tile spacings (0.6, 1.2, 2.4 and 4.8 m), **99.68
   to 99.96% of the columns' voxel tops are within 0.5 m of the far tile's surface at the same point, all within 1 m, the worst 0.504 m**; the tile is at most 0.008 m from the graph. `vibe-coded`'s was "within 0.5
   block for about 99%". **It holds nearly by construction**: the top is `floor(h) + 0.5`, so it is within half a metre of the graph whatever the lattice, and the tile adds only its own interpolation error; so
   what it measures is how smooth this planet document is against the tile's spacing (nothing finer than tens of metres), and a document with finer relief would show more. The test pins thresholds
   (99.5% within half a metre, all within a metre) with the numbers in its message.
7. **The picture**: met in a narrower form than written. **One distance**, not two: a camera 12 m above the ground looking 46 degrees down, the chunks within 40 m, at a face's middle (16 chunks on one face) and
   across a cube's edge (24 chunks on two faces): **0 background pixels in both, and with the chunk that holds the middle of the picture left out 2,928 of 9,216**, so the picture can show a hole. **The colour
   comparison with the far tile's picture is vacuous** (0 of 9,216 pixels differ, the largest difference 0, because the test's ramp image is one colour), so it shows that the two cover the same pixels and not that
   they have the same colours; the `u` of a face is checked by the mesh test instead. A ramp with a gradient is a better picture for the piece that adds the dissolve.
8. **The mutation pass**: below.
9. Nothing here was run in a window.

### Measured

Release, this machine, one thread, the planet scene's ground (the real `planet.generator.json`, 25 nodes), a throwaway probe that is not in the repository:

| ball | chunks | solid | empty | with faces | generate | mesh | faces | surface mesh |
|---|---|---|---|---|---|---|---|---|
| 32 m | 42 | 0 | 14 | 14 | 22.5 ms | 9.1 ms | 14,693 | 2.1 MiB |
| 64 m | 160 | 32 | 64 | 32 | 77.2 ms | 19.9 ms | 33,422 | 4.8 MiB |
| 128 m | 810 | 270 | 360 | 98 | 397 ms | 55 ms | 93,932 | 13.6 MiB |
| 256 m | 5,015 | 2,107 | 2,399 | 319 | 2,290 ms | 154 ms | 308,657 | 44.7 MiB |

`chunksAround` takes 49 microseconds for 32 m and 0.9 ms for 256 m. **A chunk costs 0.46 to 0.54 ms to generate whatever it holds** (1,156 samples of the graph, 380 ns each, are 0.44 ms of it), **a mesh 0.5 to 0.65 ms**,
and **a surface chunk is about 1,000 faces and 140 to 150 KB** (the 190 KB above was an estimate). **Two findings the numbers make:** (1) **87% of the chunks of a ball are solid or empty and cost the same
as the ones with faces**, because a chunk's 34 x 34 surface is sampled again for every layer of its column; sampling a column once for all its layers would cut generation by the number of layers (about 16 at 256 m:
an estimate, not measured), and it is the first change the view's streamer needs. (2) **The surface band is thin**: 319 chunks of 5,015 have anything to draw, so a view's cost is the surface's faces, not the ball's volume.

### Where the code differs from the record

- **The padding at a cube's corner** (section D): a corner cell has two lateral neighbours and no third; the culled mesher reads only the six face-adjacent cells, so it never asks for the missing one, and a padded
  column past two edges is the fold in `i` with `j` held inside. The text of section D and decision 6 were corrected.
- **`chunksAround`** samples every 8 m out to the radius plus 16 m (the first draft said 16 m and a reach of 48, which asked for 12 chunks for a ball of 1 m). **Its limit:** the sampling is of the tangent plane, so a ball
  that is a sizeable part of the planet's own radius (the ball seen from the centre spans `tan(asin(r / L))`, not `r`) is not covered; for a planet of kilometres and a ball of hundreds of metres the difference is
  under a millimetre, and a test on a planet of 100 m holds a ball of 20 m. It is not the way to ask for a whole small moon.
- **A chunk with only water in it** is `Empty` (it has no face: nothing draws water against water), and one with the sea's surface through it is `Mixed`; the record said "entirely above or below the terrain". The
  test has the sea's top layer at the padded block's first layer and one below it.
- **`generateChunk` on a key that is not the lattice's** (a face that is not there, a layer beyond what an index holds) is an `ENGINE_CHECK` that, with a handler that returns, gives the key back with no blocks
  and reads no cell of a face that does not exist.
- **The fold**: `neighbour` computes the new indices as `(c + N) / 2`, a floor of a positive number, instead of `(c + N - 1) / 2`; the two are the same and the second hid a mutant in every constant of it.
- `Cell` and `ChunkKey` no longer declare `operator==` (a defaulted `<=>` brings one with it) and `chunksAround` no longer sorts a second time (the keys come out sorted: the columns are, and `ck` runs up inside each).
- The lattice's orientation is checked to a length of 1 within 1e-9, and `makeLattice` normalises a turn that is off.

### Mutation testing

**672 mutants** of the six files (operators, numbers by one, `if` negated, statements and `ENGINE_CHECK`s removed; a build and a run of the 42 cases of `planet_lattice_*` and `planet_voxels_*` for each; the original
restored after each). **The first pass: 538 caught, 46 that do not compile and 88 that survived.** The 88 were:

- **12 on code that the pass led to remove or rewrite**: the two stores in `neighbour`'s fold that a later one overwrote or that nothing read (`c[normalAxis]` the first time and `c[stepAxis]`), the `- 1` of the
  index that integer truncation made redundant, the second sort of `chunksAround`, and the `ENGINE_CHECK` of `generateChunk` (it did not stop the work: it does now). The rewritten fold and `generateChunk`
  were run again site by site: 47 caught, 5 that do not compile and 6 that survived, 2 of them sites already judged and 4 judged below.
- **46 gaps in the tests, now closed**, and a rerun of exactly those sites against the new tests killed them: `makeLattice` for any radius other than the Earth's (its `cells` and `baseRadius` were the struct's own
  defaults, so removing the statements changed nothing a test saw); the orientation's tolerance; the exact message of a chunk past the face's edge; the sea's top layer at the padded block's first layer; a mesh that
  draws water against the ground and the ground against water (**an inverted `isSolid` survived because no random block array had water in it**); the texcoord's `v`; **the mesh's bounds, which nothing had read**,
  including a mixed chunk with no face and one with a single face; the block numbers (they are a format, now pinned) and the defaults of `Cell`, `ChunkKey`, `ChunkBlocks`, `Lattice` and `VoxelRules`, with the
  rock and snow lines at their edges; and `chunksAround` on a small planet, where a column's cells lie in different layers and **removing the `ck = 0` of the column's key gave a list with duplicates**.
- **34 judged equivalent or out of reach**: the identity turn leaves a direction as it is (4: `isIdentity`'s `==`), a radius of exactly 0 gives the same 32 cells, the orientation's tolerance at exactly 1e-9,
  `position / length` against `* length` (a direction is a ratio), a sign that is +1 or -1 so that `< 0`, `<= 0` and `< 1` agree (6), the bound of `facing`'s loop past a hit (2: a miss is an assert), `chunksAround`'s
  sampling (7: the cost of a larger count of steps, the outermost ring and the disc's edge, a mirrored grid that is the same grid, and a constant for the key's layer that `unique` does not care about), the explicit
  `kind = Empty` that is the default (1), arrays one longer or wider than anything reads (5), `maxLatticeCells` at 2^27 and 2^29 (2: a proposal that a test would only restate), and in the rewritten fold an
  array of 4 that nothing reads past 3, an array of 2 whose third element is an out-of-bounds write that only AddressSanitizer sees (the CI's job), and `+ 1` of a cell's doubled coordinate that the floor
  absorbs (2).

**Not mutation-tested:** the GPU test (`RenderGpuTests` has no harness for it here) and `VoxelAgreementTests`' own arithmetic (a measurement, with its numbers in its message).

### Not shown

A window; **the GPU cost of the chunks** (the picture is drawn offscreen at 96 x 96); the streaming of chunks around a moving camera (a budget, a priority, a cancel; the column cache above); the dissolve and the
choice of which tiles are not drawn under the chunks; the colours (the picture's ramp is one colour); the real mesher (merging; a block table with data; ambient occlusion would need the diagonal cells of the padding,
which at a cube's corner are undefined); anything on Linux beyond the syntax check of the 7 new or changed `.cpp`.

### Amendment (2026-11-26, found while writing ADR 017)

`checkChunkRequest` accepted any `int32` layer index, but a chunk at layer 2^26 starts at cell 32 x 2^26 = 2^31, which does not fit the cell's `int32` `k`: the key's layer is refused outside -2^25 to 2^25 chunks
now (`Voxels.cpp`; the limit case of `VoxelTests.cpp` says so). The streamer of ADR 017 asks for keys from `chunksAround` only, so nothing there reached it; a key from a file or a mod could have.
