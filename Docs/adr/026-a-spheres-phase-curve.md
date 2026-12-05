# ADR 026: A body's sphere follows its phase curve (as bright as its point away from full phase too)

Status: **proposed 2026-12-05, its four questions taken as answered with the recommendations (the owner's "continue" to "I'd take the phase curve next", and the standing "commit it and go next").** **[P]**: how the other worlds look is the owner's to judge in a window.
Depends on: ADR 024 (the points, their photometry and the switch), ADR 025 (the light of the proxies and their albedo).

## Context

ADR 025 made a proxy and its point one light at full phase. Away from it they still differ, for two reasons.

**The proxy is a Lambert sphere and the point follows the body's published formula.** The point's light over a Lambert sphere's of the same full phase, from `sol.system.json` (equator edge-on; a throwaway probe over `bodyIrradianceRatio`, 2026-12-05):

| phase angle | 0 | 15 | 30 | 60 | 90 | 120 | 135 | 150 | 165 | 175 | 179 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Mercury | 1.00 | 0.55 | 0.41 | 0.28 | 0.22 | 0.20 | 0.19 | 0.16 | 0.21 | 1.26 | 83 |
| Venus | 1.00 | 0.98 | 0.92 | 0.81 | 0.84 | 1.24 | 1.85 | 3.65 | 17 | 341 | 24,446 |
| Earth | 1.00 | 1.01 | 0.99 | 0.88 | 0.74 | 0.68 | 0.75 | 1.11 | 3.60 | 51 | 4,921 |
| Moon | 1.00 | 0.72 | 0.55 | 0.37 | 0.29 | 0.24 | 0.24 | 0.29 | 0.66 | 6.8 | 555 |
| Mars | 1.00 | 0.78 | 0.68 | 0.70 | 0.65 | 0.52 | 0.52 | 0.52 | 0.52 | 0.52 | 0.52 |
| Jupiter | 1.00 | 0.93 | 0.87 | 0.82 | 0.86 | 1.17 | 1.49 | 1.49 | 1.49 | 1.49 | 1.49 |
| Saturn (globe) | 1.00 | 1.00 | 0.96 | 0.87 | 0.89 | 1.17 | 1.63 | 3.07 | 3.07 | 3.07 | 3.07 |
| Uranus | 1.00 | 0.92 | 0.87 | 0.81 | 0.84 | 1.11 | 1.58 | 3.12 | 4.13 | 4.13 | 4.13 |
| Neptune | 1.00 | 0.91 | 0.84 | 0.77 | 0.79 | 1.07 | 1.44 | 1.44 | 1.44 | 1.44 | 1.44 |

At quarter phase the Moon's sphere is 3.5 times as bright as its point and Mercury's 4.5 times; near new, Venus's sphere is a small fraction of its point.

**A proxy also takes the frame's ambient light**, a fill for the faces of the things around the camera that no light reaches. On a sphere it lights the whole disk: by the shader's numbers (an ambient term 0.0157 of the sun's) it adds 2.4% at full phase, 7% at quarter, 49% at 135 degrees and more than the sunlit crescent itself at 150.

## Decisions

### A. A planet's or moon's sphere has one factor, its body's phase curve

`stars::phaseFactor(body, geometry)` is **the light of the body's globe by its own formula over the light of a Lambert sphere of its geometric albedo**, both at the camera's geometry: the phase angle at the body between its star and the camera, and the latitudes for a body with a slope over them (Uranus). The game computes it for each body each frame from the numbers its point is made of, and multiplies it into the proxy's own sun colour (`DrawLight::sunColor`). So the light of the whole disk is the point's at any angle. A body with no photometry is a Lambert sphere: its factor is exactly 1.

### B. The factor is the globe's, and at most 100

Rings are left out: the sphere is the globe, as its albedo already is (ADR 025). The factor is held to `stars::maxPhaseFactor`, **100**: a Lambert sphere's light goes to nothing at new phase while some formulas do not, and Mercury's, Venus's, the Earth's and the Moon's pass 100 between 171.8 degrees (Venus) and 179.1 (Mercury).

### C. A body's sphere takes no ambient light

`scene::DrawLight` gains **`ambient`**, the factor on the frame's ambient term (1 unless said), in `DrawData::emission.w`, which nothing used. A planet's or moon's proxy has 0. Its night side is black, and in a sky with air the atmosphere composite puts the sky in front of it.

### D. Nothing else changes

The star's sphere (a source), the planet entry's tiles and chunks (ground, which keeps the ambient term for its shadows) and every other object are drawn as they were.

## The four questions

1. **Where does the phase curve go?** *Recommended: one factor for the whole draw, from the phase angle at the body's centre, made on the CPU.* It is exact for the disk's light at the switch, and at the point of the surface under the camera at any distance (that point's phase angle is the centre's); elsewhere on the disk the angle differs by at most the body's angular radius (14.5 degrees from 4 radii out). Against **a factor for each fragment from its own phase angle** (right across the disk from close by, but the curve then has to reach the shader, as a table in a bigger `DrawData` or a buffer of its own, and it is as unbounded at grazing views), against **a reflectance model** (Hapke, Lommel-Seeliger: parameters the file does not have, and the point would equal the sphere only through a numerical integral), against **leaving it** (the jump above).
2. **What lights a body's sphere besides its sun?** *Recommended: nothing.* Against **keeping the ambient term** (the figures above), against **planetshine** (a model of its own).
3. **What is in the factor, and how large may it be?** *Recommended: the globe's formula with its latitude term, without rings, at most 100.* Against **with rings** (from within 6.5 degrees of full, an open ring is up to 2.5 times the globe's light, which would be spread over a globe with no ring in sight), against **holding the factor from 150 degrees** (Venus's sphere 4.7 times dimmer than its point at 165), against **no bound** (infinite at exactly new).
4. **How much does the record settle?** *Recommended: the light of the whole disk.* Not: how it is spread over the disk (Lambert's, where the real Moon is flat), rings as geometry, eclipses and shadows, planetshine, how a crescent thinner than a pixel rasterises, the planet entry's ground.

## Consequences

- A body's sphere and its point are one light at every phase angle below the bound, so what is left of the jump is Saturn's rings, the planet entry's ground and how a thin crescent falls on pixels.
- From close by, a body's surface grows brighter or darker as the camera moves round it, as the whole disk does in the formula.
- A body's night side is black.
- Every scene without a system draws exactly the pictures it drew.

## Result (coded and tested 2026-12-05)

The code: `stars::phaseFactor` and `maxPhaseFactor` (`BodyLight`, where the point's light is now one function with or without the rings); `scene::DrawLight::ambient` in `DrawData::emission.w` and one line of `scene.slang`; in `Game`, `BodyView::phaseFactor`, and `bodyProxyLight` multiplying it into the proxy's own sun and taking its ambient away.

### Measured

- **Each of Sol's bodies' spheres with its factor is its point** to 8e-15 (in `double`, at every 0.01 degree below the bound, equator edge-on).
- The factor goes from 0.161 (Mercury at 153 degrees) up to the bound for Mercury, Venus, the Earth and the Moon. Mars's is never over 1, Neptune's 1.44, Jupiter's 1.49, Saturn's 3.07 and Uranus's 4.13.
- From the colony of `sol.scene.json` at its start:

| | Mercury | Venus | Moon | Mars | Jupiter | Saturn | Uranus | Neptune |
|---|---|---|---|---|---|---|---|---|
| degrees from full | 165.2 | 8.6 | 161.1 | 0.6 | 7.6 | 4.5 | 1.8 | 0.8 |
| factor | 0.210 | 0.996 | 0.470 | 0.987 | 0.978 | 0.901 | 1.022 | 1.000 |

  So Mercury's sphere had been 4.8 times too bright there and the Moon's 2.1 times. Every proxy, lit as the game lights it, is as bright there as its point (the worst 8.0e-8 apart), **but for Saturn, whose point has its rings: 1.94 times its globe**.
- Offscreen, the game's sphere lit from 60, 90 and 135 degrees, with the frame's ambient light on and the draw's off, gives 0.998, 0.996 and 0.992 of its factor times a Lambert sphere's phase.

### The tests and the breakages

- `BodyLightTests`: 5 new cases (the factor by a closed form and against the point; exactly 1 for a Lambert body and a star; the bound at its two sides and nothing where there is no light; rings left out and the latitude slope kept; Sol's bodies up to the angle where each reaches the bound).
- `--scene-check`: 582 checks (4 new, and the comparisons of two lights now include the ambient factor).
- `RenderGpuTests`: no new case, two grown (a draw's own ambient factor, a mesh's draw too; the game's sphere lit from the side): 179 cases and 102,468 assertions.
- **Operator mutants** of the new code of `BodyLight.cpp`: 14, of which 13 are caught (one after a new check: a formula that gives no light when full) and 1 cannot be told apart (`<` or `<=` where the globe is exactly 100 times the sphere).
- **By hand:** 6 of `BodyLight` (rings counted or left, the latitudes, the distance of 1 AU, the bound), 8 of the game's (the view's factor, the proxy's sun and ambient, the ground's ambient) and 7 of the shader and `DrawLight`, all caught.

### Verified (2026-12-05)

The whole suite without the GPU label is 2,340 entries in Release and 2,342 in Debug under `-Werror`, all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as it is checked out (ADR 019's verification; fixed in the commit after, see ADR 010's amendment); `RenderGpuTests` in Release, 179 cases, the validation layer silent (Debug not run); `--scene-check` 582 checks in both builds; the 6 changed `.cpp` syntax-checked for x86_64 Linux.

### Where the code differs from the record

- The factor is 0 where a body's formula gives no light (a flux polynomial that is not above zero, or exactly new past a formula's last angle), which the decisions did not say.

### Not shown

A window: how the other worlds look at quarter and crescent, and from close by as the camera moves round them.
