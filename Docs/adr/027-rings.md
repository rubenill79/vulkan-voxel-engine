# ADR 027: Rings (Saturn's, drawn, so that a ringed body's sphere is as bright as its point)

Status: **proposed 2026-12-05, its four questions taken as answered with the recommendations (the owner's "yes commit and continue" after "say "continue" and I'll take Saturn's rings next", and the standing "commit it and go next").** **[P]**: how the rings look is the owner's to judge in a window.
Depends on: ADR 022 (the system document), ADR 024 (the points, their photometry and the switch), ADR 025 (the light of the proxies), ADR 026 (the sphere's phase curve, which leaves the rings out).

## Context

ADR 026 made a body's sphere as bright as its point, with one exception: **Saturn's point counts its rings and its sphere has none**. At the start of `sol.scene.json` the point is 1.94 times the globe. And from close by, where a ring is the most recognisable thing in the sky, there is nothing.

**A simple physical ring made of published numbers already gives the light the almanac gives.** The numbers are NASA's Saturnian Rings Fact Sheet (`nssdc.gsfc.nasa.gov/planetary/factsheet/satringfact.html`, last updated 2022-04-19), the middle of each range it prints:

| | radius, km | optical depth | albedo |
|---|---|---|---|
| C ring | 74,658 to 91,975 | 0.2 | 0.21 |
| B ring | 91,975 to 117,507 | 1.45 | 0.5 |
| Cassini Division (the sheet gives no radii: what lies between B and A) | 117,507 to 122,340 | 0.05 | 0.3 |
| A ring | 122,340 to 136,780 | 0.7 | 0.5 |

Each band taken as a thin slab that scatters light once, adding up the globe, the rings in front of it, behind it and over the sky, the globe's shadow on the rings and theirs on the globe, over the light of the almanac's formula for Saturn (`sol.system.json`), with the sun and the observer at one elevation over the ring plane (a throwaway probe on 2026-12-05 first; these are the numbers of the test that replaced it, `Tests/Stars/RingsTests.cpp` with `Tests/Support/RingReference.hpp`):

| elevation \ phase angle, degrees | 0 | 1 | 3 | 6 |
|---|---|---|---|---|
| 5 | 1.019 | 1.010 | 1.017 | 1.030 |
| 15 | 1.006 | 0.995 | 1.010 | 1.038 |
| 27 | 1.002 | 1.004 | 1.028 | 1.068 |

Nothing in it is fitted. (The column at 0 includes the formula's own opposition surge, decision B; without it the model is more than 12% under there, and without the rings at all the globe is less than half the formula.)

## Decisions

### A. Rings are data of a body

A body of a system document may have **`rings`**: bands (`universe.RingBand`), each an `inner` and an `outer` radius in metres, an `opticalDepth` (seen straight through) and an `albedo`. At most 16, in order outward, not overlapping, each outside the body. The ring plane is the body's equator, so a body with rings needs a `rotation`; a star takes none. Every refusal names the body and the field. Saturn in `sol.system.json` gets the four bands above.

### B. A band is a slab that scatters once

With `mu` and `mu0` the sines of the elevations of the viewer and of the sun over the ring plane, `tau` the optical depth and `A` the albedo, the band's brightness as a fraction of that of a white surface facing the sun (`I/F`) is

- seen from the lit side: `2 A mu0 / (mu + mu0) (1 - exp(-tau (1/mu + 1/mu0)))`,
- seen from the other side: `2 A mu0 / (mu0 - mu) (exp(-tau / mu0) - exp(-tau / mu))`, and `2 A (tau / mu) exp(-tau / mu)` where the two are equal,

and `exp(-tau / mu)` of what is behind comes through. So `A` is the brightness of an opaque band with the sun and the viewer equally high. The almanac's formula brightens the rings sharply within a degree or two of opposition; **the rings' light is multiplied by the formula's own surge**, `stars::ringSurge`: the ring light of the body's photometry at the camera's geometry over the same without its surge term. It is 1.32 at exact opposition with the rings at 27 degrees, 1 within a part in 100 beyond 2.4 degrees, and 1 for a body whose formula has no ring terms.

### C. A full-screen pass draws them

`rings::RingPass`, after the stars and the points and before the air. For each pixel it intersects the view ray with the ring plane and takes the bands **averaged over the pixel's width in radius**, so that a ring narrower than a pixel keeps its light. Where the ring is nearer than the surface the pixel shows (by the depth), the pixel is the ring's light plus what comes through of what was there. **The body's shadow falls on the rings** (the ray from the ring's point toward the sun meets the body's sphere) and **the rings' shadow on whatever surface is seen** (the ray from that surface toward the sun crosses a band). It reads the HDR image and the depth and writes a new HDR image, as the atmosphere's composite does: no blend state. One pass for each ringed body that is drawn as a sphere or as the planet's tiles, the farthest first, at most 4.

### D. The light is the body's

A ring is lit as its body's proxy is (ADR 025): from the body's direction to its star, by the sun before the camera's air, times the body's sunlight over the camera's, in the hue of the body's colour; no ambient light. A body drawn as a point has no ring pass: its formula counts the rings.

## The four questions

1. **Where do a body's rings come from?** *Recommended: bands in the system document, from published ranges.* Against **a radial profile from spacecraft pictures** (far more detail, but an asset with a licence of its own and a loader), against **procedural noise** (no source to hold it to).
2. **How are they drawn?** *Recommended: a full-screen pass that intersects the plane.* Against **a flat mesh in the scene pass** (a blended pipeline, an order against the stars, and thin gaps that alias), against **dithered coverage in the opaque pass** (speckle with one sample a pixel).
3. **How are they lit?** *Recommended: single scattering on both sides, the two shadows and the formula's surge.* Against **a flat colour lit as a surface** (wrong at every tilt but one, and no way through it), against **multiple scattering and a particle's phase function** (numbers the sheet does not give).
4. **How is their light held to the point's?** *Recommended: nothing is fitted: the published numbers as they are, and the difference is measured.* Against **a factor for each frame that forces the equality**, as ADR 026's for the globe (it needs the integral over what hides what in every frame, and it would hide a model that is wrong), against **one fitted constant**.

## Not in this record

Saturn's flattening (its sphere is the mean radius, so the gap to the C ring is wider than the real one); the Encke and Keeler gaps (the sheet gives no widths), the D and F rings; the faint rings of Jupiter, Uranus and Neptune; light between the rings and the globe in either direction; the size of the sun's disk (shadow edges are sharp); the point's formula beyond 6.5 degrees, which has no rings in it; a ring between the camera and the ground of a planet entry with air (the air's pass takes the pixel for the ground behind it), which no body in a scene has yet; a star or a body drawn as a point in front of a ring (points have no depth, so the ring dims them as if they were behind it).

## Consequences

- Saturn from close by has its rings, and its sphere with them is within a few per cent of its point at the angles it is seen from the inner system.
- A surface of any kind behind the rings, as seen from the sun, is darkened by them: a moon among them, and later a ship.
- A frame with a ringed body in view has one more full-screen pass and one more HDR image.

## Result (coded and tested 2026-12-05)

The code: `universe::RingBand`, `BodyEntry::rings` and `BodyInfo::rings` (`Bodies`), Saturn's four bands in `sol.system.json`; `Core/{Include,Src}/Stars/Rings` (`ringReflectance`, `ringTransmission`, `ringSurge`); `Render/{Include,Src}/Rings/` (`RingTypes`, 384 bytes of constants read by address, and `RingPass`) and `rings.slang`; in `Game`, `bodyRings` and the pass in `SceneView`.

### Measured

- **Saturn with its rings against the almanac's formula**, nothing fitted: the table of the context above. At 5 degrees of phase with the sun 20 and the viewer 16 degrees over the plane, 1.019. With the sun and the viewer 27 degrees up, the globe without its rings is under half the formula.
- **Offscreen, a ringed globe against a reference worked out ray by ray** (`Tests/Support/RingReference.hpp`, 16 rays a pixel), seen six ways (the lit face, the unlit one, a low sun with long shadows, from under the plane, in a frame turned in the root, and a globe 7.5 times the size): **0.9977 to 1.0013 of the reference's light**, and at most 101 of 24,577 even pixels off by more than 0.015 and 2%.
- A ring a third of a pixel wide keeps 0.983 of its light, with no pixel it mostly crosses dark. Saturn's rings 3 degrees from edge on keep 0.995. A narrow ring 5 degrees from edge on, with the camera level and rolled 60 degrees: 1.000 and 1.003 of the light, the pixels apart by 4.9% and 10% of it.
- A camera among the rings, just over their plane, with a lens of 100 degrees: no pixel off among the 12,546 that look away from the plane and the 11,696 on the ring.
- Surfaces in front of and behind a ring, with the shadows of the ring on them: every pixel away from an edge within 0.012 and 2%. A narrow ring's shadow slanting across a surface under a sun 8 degrees up: 0.986 of the light it takes, the pixels apart by 11% of it.
- **The pass costs 0.14 ms of GPU time at 2560 x 1440** (RTX 3060 Ti, timestamps, the median of 80 frames of a throwaway probe, three runs), the same with Saturn filling the screen and with its rings 100 pixels across: every pixel that looks toward the plane walks the bands.
- In `sol.scene.json`: from the colony Saturn is a point and nothing is drawn; from its place (4.1 radii away, 41 degrees from full, 614 pixels across at 1440p) its rings are, with a surge of 1 there and 1.301 on the line to the Sun.

### The tests and the breakages

- `RingsTests` (7 cases: the slab's formulas against a numerical integral over the slab, the limits, reciprocity, the surge against the formula's numbers and each of its guards, Saturn against the formula and the controls without rings and without surge), `BodiesTests` (5 cases: carried and printed, Saturn's and nobody else's, written and read back, 15 refusals, the edges of the ranges), `RingConstantsTests` (5, no GPU), `RenderGpuTests` (8 cases), and 12 checks of `--scene-check` (594 in all).
- **Operator mutants**: 113 of `Rings.cpp`, the rings' part of `Bodies.cpp`, `RingTypes.cpp` and `bodyRings`. 104 caught, 2 not compiling, 7 equivalent: the guard that returns 0 early for no albedo, no depth or a sun in the plane (the formulas give 0 there), a line exactly in the plane in `ringTransmission`, a tilt of exactly nothing, a comparator of distances that never tie, and a cap that removes nothing at exactly four.
- **By hand**, 38 breakages of the shader and the pass: 37 caught. The one left is the clamp of what is behind the ring, which the scene pass has already made.
- The gaps the survivors showed, closed by tests: the last angle of the surge's segment; a segment without a ring term; a ring term with no light of its own; a band read past the ones named; the camera frame's turn checked only on the x axis, which the ecliptic's tilt does not move; **every GPU picture had a globe of radius 1, so a distance left in metres where radii were meant passed**; nothing looked away from the ring plane (a ring behind the camera drawn ahead of it went unseen), nothing measured a pixel's footprint on a slant, and no surface behind the body lay under a ring's shadow.

### Verified (2026-12-05)

The whole suite without the GPU label: 2,359 entries in Release and 2,361 in Debug under `-Werror`, all green. `RenderGpuTests` in Release: 187 cases and 102,653 assertions, the validation layer silent with its synchronization checks (Debug not run). `RenderTests`: 362 cases. `--scene-check`: 594 checks in both builds. The 11 new or changed `.cpp` syntax-checked for x86_64 Linux.

### Where the code differs from the record

- The pipeline is asked for even with nothing to draw, so that it is built before the first ring is in view; while it is not built, the picture goes on without rings.
- The rings' shadow falls only on surfaces within 100 radii of the body and not on one the body itself hides from the sun (which the engine does not darken: no eclipses yet).
- The shadow's footprint on a surface is the pixel's width there, spread by one over the sun's sine (at most 20): exact for a surface facing the sun, an overestimate for one lying flat under the rings.

### Not shown

A window: how the rings look, their shadows on the globe and the globe's on them, the change to a point as the camera leaves, and `SceneView`'s adding of the pass, which no test links.
