# ADR 024: Bodies as points of light (phase 4, the planets and the Moon in the sky)

Status: **proposed 2026-12-03, its four questions taken as answered with the recommendations (the owner's standing "commit it and go next", as for ADRs 014 to 023), coded and tested 2026-12-03 and 2026-12-04, with its "Result" below.** **[P]**: how a planet looks as a point, and where it stops being one, are the owner's to judge in a window.
Depends on: ADR 021 (the star pass, a star's light and the exposure), ADR 022 (the system document and the proxy spheres), ADR 023 (the orbits held to JPL's ephemeris).

## Context

In `Game --scene` every body of a system is a proxy sphere of its radius. A pixel at the middle of a 60 degree view 1,440 pixels high is 165 arcseconds. From the Earth, Venus is at most 62 arcseconds across, Jupiter 46, Saturn 20 and Mars 25: **every planet is under half a pixel**. A rasteriser draws such a sphere only when a pixel's centre falls inside it, so in a window a planet is either invisible or one whole pixel of a lit surface, and flickers between the two as it or the camera moves; both are wrong, the second by the inverse of the share of the pixel the body covers. The Moon (11 pixels) and the Sun (12) are fine as spheres. ADR 021 gave the engine the right tool for what is smaller than a pixel: a point with a point-spread function that keeps its flux.

The other half is how bright the point is. A planet's brightness is not its albedo times its area: Mercury and the Moon surge near opposition, Venus's clouds scatter forward near conjunction, Saturn's rings change its brightness by a factor of two with their tilt, Uranus brightens when its pole faces us. The astronomers' formulas for this are published (A. Mallama and J. L. Hilton, "Computing apparent planetary magnitudes for The Astronomical Almanac", Astronomy and Computing 25, 2018, arXiv 1808.01973), and JPL's Horizons service computes apparent magnitudes that can be compared with them and with the engine. **Read first, with Horizons' own geometry at 26 dates** (2026-12-03): the paper's formulas give Horizons' magnitudes to 0.001 for Mercury, Venus, Jupiter and the Earth (seen from Venus and from Mars); the ring formula (its equation 10, planetocentric latitudes) gives Saturn's to 0.001, although the paper says Horizons leaves the rings out; the latitude formula (equation 14) gives Uranus's to 0.001; the Moon's is `V(1,0) = 0.23` with `0.026 a + 4e-9 a^4` (`a` the phase angle in degrees) to 0.001; Mars differs by up to 0.09 (the formula's rotation and season terms, which are tables) and Neptune by up to 0.11 before 2000 (its brightening between 1980 and 2000).

## Decisions

### A. A body's brightness is data in the system document

`universe::BodyEntry` gets an optional **`photometry`** (`universe.Photometry`): a list of **phase segments** by increasing phase angle, and one number for the sub-latitude. A segment holds the angle it goes up to (`upTo`, degrees), the magnitude at 1 AU from the star and from the observer at phase 0 (`magnitude`, the `V1(0)` of its formula), the coefficients of `a`, `a^2`, ... in magnitudes for each degree, optionally a **flux polynomial** in `a / 180` whose `-2.5 log10` is added (Jupiter beyond 12 degrees is published so), and optionally **ring terms** `(perSineTilt + surge * exp(-surgeRate * a)) * sin(beta)` with `beta` the effective tilt of the rings (Saturn). `perDegreeOfSubLatitude` is Uranus's: that much for each degree of the mean of the sizes of the sub-observer and sub-star latitudes. `buildSystem` checks every number and names the body, the segment and the field in each refusal; a star takes no photometry (its light is its luminosity), and rings or a latitude slope need a `rotation` (the pole). `sol.system.json` gets the formulas of the paper and the Moon's, with their sources; `aurelia.system.json` gets none.

### B. The light of a body (`Core/Include/Stars/BodyLight.hpp`)

From the body's place, the star's and the observer's (and the pole): the two distances, the phase angle and the two latitudes; then **the illuminance at the observer as a fraction of the Sun's at 1 AU**, the unit of ADR 021's stars:

- a star: `(L / L_sun) (AU / d)^2`;
- a body with photometry: `V = V1(a) + 5 log10(r d / AU^2)` with its ring and latitude terms, the ratio from `V` as for a star of that magnitude, times `L / L_sun` of the system's star. **Beyond the last segment's `upTo` the shape of a Lambert sphere continues from its value there** (to nothing at 180 degrees), since no formula is published;
- a body without: **a Lambert sphere** whose geometric albedo is two thirds of its Bond albedo.

Not deterministic code (ADR 002): the numbers are for a picture and compared by tolerance.

### C. When a body is a point

A body whose **apparent diameter is under 2 pixels** at the middle of the view is drawn as a point of light, and its proxy sphere (or, for the body the planet entry draws, its tiles) is not drawn. At 2 pixels and over it is drawn as before. A hard switch.

### D. How the points are drawn

The star pass gets a second entry, **`addPoints`**: the same pipeline (additive, depth-tested against the cleared sky), a buffer of its own for each frame slot that holds the frame's constants and up to 1,024 points, written when the pass records. The points' constants hide nothing behind a horizon (the star shader's horizon would hide the camera's own planet, which lies straight down); instead **the CPU leaves out a point whose line from the camera passes through the sphere of the planet under the camera** (the planet itself excepted: a body whose centre is inside that sphere), and the depth test hides it behind anything drawn. A fragment adds at most **60,000** (the HDR image is a half float), as the atmosphere composite clamps the sun's disk. The atmosphere composite, which comes after, gives a point its extinction as it does a star. A point's light is `pi * the pre-exposed sun colour` (ADR 021) times its ratio times its colour: **white for a star, the body's `colour` scaled to a luminance of 1 for the rest** (white if the colour is black).

### E. The oracle

`Tests/Support/HorizonsFixtures.hpp` gets Horizons' apparent magnitudes at the 26 dates (the planets and the Moon from the Earth's centre, the Earth from Venus and from Mars). The test computes them **with the engine's own geometry** (`sol.system.json` through the frame tree) and its photometry, so the orbits, the poles and the formulas are held together, against bars taken from the measured differences.

## The four questions

1. **Where does a body's brightness come from?** *Recommended: published empirical formulas as data in the system document, and a Lambert sphere for a body that has none.* Against **a Lambert sphere for everything** (the Moon differs from a Lambert sphere of any albedo by 1.4 magnitudes between phases; Saturn's rings are not there at all), against **a fit of our own to Horizons** (numbers nobody can check against a source), against **the brightness of the proxy as drawn** (a placeholder's colour is not a photometry).
2. **When is a body a point?** *Recommended: under 2 pixels of apparent diameter, a hard switch.* Against **a cross-fade between the two** (the scene pass has no blending; a dithered proxy and a faded point is a design of its own for a moment that lasts a few frames of a flight), against **both at once** (the light twice), against **a switch by distance in metres** (a pixel is not a distance).
3. **How are they drawn?** *Recommended: the star pass's pipeline with a per-slot buffer and constants of their own, and the planet's occlusion on the CPU.* Against **adding the bodies to the star catalogue** (the catalogue is directions at infinity written once; bodies move every frame), against **a pass and a shader of their own** (the same arithmetic twice).
4. **How much does the record settle?** *Recommended: the brightness in V and a point of the body's colour.* Not: the colour from photometry (`B-V`), rings as geometry, eclipses and shadows (a Moon in the Earth's shadow stays bright), Mars's rotation and season terms, Neptune before 2000, light time, glare or bloom, the proxy lit from the Sun at the body's place (it is lit from the camera's).

## Consequences

- The planets are in the sky of every scene with a system, with the brightness an almanac gives them, from any place in it.
- **The brightness jumps at the switch**: the proxy is a placeholder's colour lit with the sun's light as at 1 AU, whatever the body's distance from the Sun, and not the photometry. The factors are in the Result.
- Saturn's rings drop out beyond 6.5 degrees of phase, as the paper's formula for them stops there (never from the Earth).
- A mod's system gives its bodies a brightness with a few numbers, or gets a Lambert sphere's.

## Result

Coded 2026-12-03 and 2026-12-04: `universe.Photometry` in `Core/Include/Universe/Bodies.hpp` (checked and printed in `Bodies.cpp`, with the pole of every body that turns), `Core/{Include,Src}/Stars/BodyLight`, the photometry of `sol.system.json`, Horizons' magnitudes in `Tests/Support/HorizonsFixtures.hpp` and `Tests/Stars/BodyLightTests.cpp`, `StarPass::addPoints` and the clamp in `stars.slang`, `Game/Src/SceneBodies.{hpp,cpp}` and its wiring in `SceneView` (a body index on each proxy and on the planet entry; the Scene window's "Bodies" list shows each body's magnitude, from two of its radii out, and whether it is a point or behind the planet).

### The brightness against Horizons

With the engine's own geometry (`sol.system.json` through the frame tree, 1950 to 2050, 26 dates), the largest difference from Horizons' apparent magnitude:

| body, seen from | magnitude | where | distance from the Sun | from the observer | phase angle |
|---|---|---|---|---|---|
| Mercury, Earth | 0.0019 | 2019-03-03 | 1.1e-4 | 1.8e-4 | 0.037 deg |
| Venus, Earth | 0.0009 | 1996-06-11 | 4.8e-5 | 1.7e-4 | 0.015 deg |
| Mars, Earth | 0.087 | 2015-11-20 | 1.9e-4 | 6.9e-4 | 0.011 deg |
| Jupiter, Earth | 0.0040 | 2045-09-09 | 7.7e-4 | 1.0e-3 | 0.018 deg |
| Saturn, Earth | 0.0072 | 2019-03-03 | 1.8e-3 | 1.6e-3 | 0.024 deg |
| Uranus, Earth | 0.0028 | 2045-09-09 | 3.9e-4 | 4.1e-4 | 0.007 deg |
| Neptune, Earth | 0.111 (0.0013 after 2000) | 1959-10-30 | 3.4e-4 | 3.5e-4 | 0.007 deg |
| Moon, Earth | 0.160 | 2008-03-09, near new | 9.4e-5 | 1.6e-2 | 2.3 deg |
| Earth, Venus | 0.0008 | 1996-06-11 | 4.8e-5 | 2.7e-4 | 0.009 deg |
| Earth, Mars | 0.0018 | 2050-08-15 | 4.9e-5 | 7.0e-4 | 0.025 deg |

(The two columns of distance are relative differences.) Mars is the rotation and season terms that are not there, Neptune before 2000 its brightening, and the Moon the periodic terms of its orbit that ADR 023 left out (1.6% of distance and 2.3 degrees of phase). **The control** (the rings and the sub-latitude term taken out) is 0.94 off for Saturn and 0.069 for Uranus. The 13 extremes the paper names are within 0.0053, but Mars's two are 0.024 and 0.031.

**A finding in the data:** Horizons applies the phase term of Uranus only above 3.1 degrees and Neptune's only above 1.9 (below it gives `V(1,0)`), so both are two segments in the document, the first of them flat.

### In the scene

`--scene-check` (35 more checks, 560 in all: 11 of them hold the occlusion by a sphere, the choice of what is drawn and the points' frame with numbers done by hand) on `sol.scene.json`: from the colony at the start, on a view 1,440 pixels high, the Sun is 11.4 pixels across and the Moon 12.1 (spheres), every other planet is under 0.21 pixel (a point); the magnitudes that came out of the elements and the document are Venus -3.91, Mars 1.51, Jupiter -2.08, Saturn 0.25, Uranus 5.77, Neptune 7.72 and Mercury 5.00 (near inferior conjunction), the same as from the Earth's centre by way of the root within 4.4e-4; on the ground the 2 of 9 other bodies more than 1.31 degrees under the horizontal are hidden by the Earth and no other, and 30 km up on the night side 7 of 9 under 5.55 degrees; from Jupiter the Earth is a point (0.019 pixel) and the Sun still a sphere (2.32 pixels); from Saturn the Sun is a point of magnitude -21.94.

**Cost on the CPU:** `viewBodies` takes 1.5 microseconds a frame for Sol's 10 bodies, and 1.7 with `bodyPoints` (Release, one thread, five rounds of 200,000 calls in a copy of the scene check).

### The picture

Four `RenderGpuTests` cases (offscreen, validation with synchronization checks, silent): points drawn with the stars' normalisation (their flux to 8%, their places to 0.1 pixel), a point moved to a new place every frame over both slots is where this frame put it and nowhere else, a catalogue star and a point at one place add up, a surface hides a point behind it, a frame draws at most 1,024 (said once on the log) and refuses a second list, and the clamp.

**A finding that no reading made until the numbers were written down: the Sun as a point does not fit the HDR image.** At the switch its peak pixel is 1.24e5 (whatever the resolution), 1.9 times the largest half float: a Sun seen from just past 5.8 AU on a 1,440 pixel view would have written an infinity into the picture. The shader clamps a fragment at 60,000; between the switch and 1.44 times its distance (5.8 to 8.3 AU there) the point's light is cut at its peak, which the tone curve shows as the same white.

### The jump at the switch

Computed from the shader's lighting and the document's numbers, at full phase (not measured in a picture): the point's light over the proxy's, as the proxy is drawn today and as it would be if its light fell off with the body's distance from the Sun:

| | Mercury | Venus | Earth | Moon | Mars | Jupiter | Saturn | Uranus | Neptune |
|---|---|---|---|---|---|---|---|---|---|
| as drawn | 2.6 | 2.5 | 1.9 | 0.30 | 0.27 | 0.044 | 0.011 | 0.0028 | 0.0019 |
| with the fall-off | 0.39 | 1.3 | 1.9 | 0.30 | 0.62 | 1.2 | 1.0 | 1.0 | 1.7 |

**Beyond Mars the jump is the lit geometry's light**, which is the sun's as at 1 AU everywhere: a proxy at Neptune is 500 times too bright. What is left with the fall-off is the proxy's placeholder colour against the photometry. The sun's light by distance, and an exposure that follows it, is the follow-up this measurement asks for (not done here: it changes how every lit thing in the scene is lit).

### The tests and the breakages

**Operator mutants of the brightness code** (`BodyLight.{hpp,cpp}` and the new lines of `Bodies.{hpp,cpp}`, one build and one run of the brightness tests for each): 107, of which 97 were caught the first time, 5 did not compile and 5 survived. One survivor was a gap (a phase angle exactly at a segment's end, closed by a case at 90 degrees) and the other 4 cannot be told apart (a share of zero gives an infinite magnitude either way; the square root of zero is zero; a Lambert sphere's value at the end of a tail is above zero wherever a tail is reached; the logarithm of a ratio of zero gives the same infinity).

**The game's point code** (`SceneBodies.{hpp,cpp}`, a whole `--scene-check` for each mutant): 77, of which 50 were caught the first time and 27 survived. The survivors showed that nothing held what a sphere hides at its own edges, which views are drawn, or the frame the points are drawn with: `hiddenBySphere` is public now, and 11 checks with numbers done by hand (a camera at the planet's very centre among them) catch 17 of them. **The 10 left cannot be told apart** (3 of the guard against a radius or a distance of zero, which no body has and which gives the same answer; 4 exact equalities of doubles: a body at exactly its radius, a diameter of exactly 2 pixels, a centre exactly on the planet's sphere, a distance of exactly zero; 2 member defaults that are overwritten; a `reserve`).

**Written by hand** for what the operators do not reach: 16 breakages of `addPoints` and the shader's clamp, 15 caught by the four new GPU cases and the shader's structure test, and **1 that those tests cannot tell apart**: the points of every frame slot written into the first slot's buffer. The offscreen tests wait for each frame before they ask for the next, so only the two frames in flight of a window would read a buffer while it is written. And 3 of the body indices `SceneData` gives, all caught by `--scene-check`.

### Verified (2026-12-04)

The whole suite without the GPU label is 2,332 entries in Release and 2,334 in Debug under `-Werror`, all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as it is checked out (ADR 019's verification); `RenderGpuTests` in Release, 176 cases and 102,391 assertions, the validation layer silent (Debug not run); `--scene-check` 560 checks in both builds; the new and changed `.cpp` syntax-checked for x86_64 Linux.

### Where the code differs from the record

- Uranus and Neptune are two segments each (above).
- The planet under the camera is excepted from its own occlusion by geometry (a body whose centre is inside its sphere), not by the name the planet entry gives.
- The shader's clamp and the refusal of a second list in a frame were not in the record.
- The Scene window shows a magnitude only from two radii out.

### Not shown

A window: how the planets look as points, whether 0.75 pixel is wide enough, the switch while flying toward a planet (the jump above), the Sun from the outer system. The GPU time of the points pass. Anything on Linux beyond the syntax check. Not there yet: a point is at infinity for the depth test, so anything drawn hides it, even behind it (a moon under 2 pixels in front of its planet's few-pixel sphere is not seen); Mars's rotation and season terms; Neptune before 2000; the colour from `B-V`; rings as geometry; eclipses and shadows; light time; glare and bloom; the sun's light by distance.
