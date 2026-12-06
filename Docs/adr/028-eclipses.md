# ADR 028: Eclipses (one body's shadow on another, on the ground and in the air)

Status: **proposed 2026-12-05, its four questions taken as answered with the recommendations (the owner's "yes continue" to "Should I start on eclipses as the next piece, writing its decision record, code and tests and committing it to `development` without pushing?", and the standing "commit it and go next").** **[P]**: how an eclipse looks is the owner's to judge in a window.
Depends on: ADR 020 (the atmosphere's composite), ADR 021 (the exposure that follows the light), ADR 022 (the system document), ADR 024 (the points), ADR 025 (the light of each body), ADR 027 (rings, which this leaves as they are).

## Context

Nothing in a system casts a shadow on anything else. When the Moon passes between the colony and the Sun, the ground stays lit; the Moon goes through the Earth's shadow at full brightness. The only shadows are a body's own night side and the rings' two.

An eclipse is a **soft** shadow: the Sun is not a point. From the Earth its angular radius is 0.00465 rad, the Moon's 0.00460 rad at the mean distance, so under the Moon the shadow is a penumbra about 3,500 km in radius around an umbra of 78 km at perigee, or around an annulus of 119 km at apogee (the mean distances of the Moon and the Earth). A shadow map of that size with a penumbra of its own shape is not what a texture does well; a sphere against a disk is a formula.

## Decisions

### A. A shadow is how much of the star's disk a sphere covers

For a point `p`, a star and an occluding sphere, both seen from `p` as disks of angular radius `r = asin(Rs / ds)` and `R = asin(Ro / do)` whose middles are `d` apart, the fraction of the star's disk covered is the area of the two disks' overlap over the star's, taken flat: none from `d >= r + R`, all of it for `d <= R - r`, `(R / r)^2` for an occluder inside the star (`d <= r - R`), and the lens between. An occluder farther than the star covers nothing. What is **visible** of the star is the product of `1 - covered` over the occluders: exact for one, and dark by a little where two cover the same part, which Sol's bodies hardly ever do.

The lens is not computed as the textbook writes it. With `x = ((d - R)(d + R) + r^2) / (2 d)` the distance from the star's middle to the common chord and `y = sqrt((r - x)(r + x))` its half length, `theta = atan2(y, x)` and `phi = atan2(y, d - x)` are the two half angles, and the covered fraction is `(s(theta) + (R / r)^2 s(phi)) / pi` with `s(a) = a - sin a cos a`, taken from its series below `a = 0.3`. Measured with a throwaway script on 2026-12-05:

- **Single precision** (the shader's), the worst of 20,000 separations at each ratio `R / r` from 0.5 to 340: at most **2.0e-7** of the disk from the double result. The textbook form (two arccosines and Heron's term) is 5.3e-3 off at `R / r = 20` and completely wrong at 260 (a planet filling the sky).
- **Flat disks against the caps on the sphere**: at most 1.6e-5 for the Moon on the Sun and 5.4e-4 for a star 5 degrees wide behind a planet 40 degrees wide.

The star's disk is **uniform**. A limb-darkened one (the linear law with `u = 0.6`) would change the covered fraction by at most **+0.037** (at 0.76 covered, the Moon on the Sun); it is a follow-up.

### B. Surfaces: per pixel, by a list of the frame and a mask of the draw

The frame's constants carry the star and up to **8 occluders** as spheres from the camera in the axes of the camera's frame, and each draw a **mask** of those that can shadow it. The mask is made on the CPU by a test that never misses: there is a point of the draw's ball that sees the occluder over the star only if from the ball's centre one ray meets both spheres grown by the ball's radius. A draw with no bit is drawn as it was. The shader multiplies **the sun's part** of a pixel's light by what is visible of the star from that point; the ambient part follows the camera's surroundings (D). A body is never in its own mask, and a body whose centre is inside the planet entry's sphere is that planet. The bodies' proxies, the planet's tiles and chunks and anything lit by the frame's sun take part.

A body drawn as a **point** gives its formula's light times the average of what is visible over the surface the camera sees lit, weighted by Lambert's cosine (256 samples of its disk).

### C. The air: per sample of the march

Each sample of the atmosphere composite's march multiplies the light it scatters, once and many times over, by what is visible of the star from the sample, with up to 4 occluders in the composite's constants (those that can shadow the ball of the planet and its air). The tables are as they were. So the umbra on the Earth seen from orbit is dark, air and all, and under totality the sky is dark overhead while the lit air far off glows around the horizon. What is missing is the light scattered many times from **outside** the shadow into it.

In a scene with a system the star is a body, drawn as a sphere or a point, so **the composite no longer adds its own disk there**: the disk of the air's description is of a fixed size and would show as a bright ring around the Moon at totality. A scene with no system keeps it.

### D. The camera's light: its own factor, held up by its surroundings

The exposure that follows the light (ADR 021) and the frame's ambient light are multiplied by `m`: what is visible of the star **at the camera**, or, for a camera in a planet's air, the larger of that and **the mean of what is visible at 8 points on a level circle around it of radius `3 / sigma`**, `sigma` the air's Rayleigh scattering in green (221 km for the Earth): about as far as the horizon's light comes from. At the middle of a total eclipse under the mean distances that mean is a few per cent, the exposure rises by about thirty, and the horizon's glow is a dim band rather than a white one. With no air `m` is the camera's own factor, and in the umbra the exposure goes to its cap. The planet under the camera is not among the camera's occluders: its night is the exposure's model already.

## The four questions

1. **How is a shadow computed?** *Recommended: the star's disk against spheres, analytically.* Against **shadow maps** (no resolution spans from a 78 km umbra to 3,500 km of penumbra on a planet 1.3e7 m across, and the softness would be a filter's, not the star's), against **ray tracing** (an optional path by the plan, and the same formula is cheaper), against **one factor for each body** (an umbra on the Earth is a spot).
2. **What is the star's disk?** *Recommended: uniform.* Against **limb darkening** (0.037 at most, a table or more arithmetic in two shaders, and no number for an alien star).
3. **Where is it applied?** *Recommended: per pixel on surfaces and per sample in the air.* Against **per frame at the camera** (nothing seen from orbit), against **surfaces only** (the umbra from orbit would lie under bright blue air, and the sky under totality would stay blue).
4. **How does the camera's light follow?** *Recommended: the factor at the camera, held up by the mean on a circle around it in air.* Against **the factor at the camera alone** (at totality the exposure goes to x8,000 and the horizon's glow is white), against **a meter of the picture** (the engine has none; it measures a model, ADR 021).

## Not in this record

Light bent through an occluder's air (the Moon in a total lunar eclipse is **black**, not red); the corona; limb darkening; the shadow of terrain or anything that is not a sphere; flattening; a ring eclipsed by a moon (no ringed body in a file has one), or a ring's own light dimmed by an eclipse; planetshine; light scattered many times into a shadow. **The almanac's eclipses do not happen on their dates**: the Moon is within 1.5 degrees of its real place (ADR 023), three diameters of the Sun, so the engine's eclipses are its own model's.

## Consequences

- A moon passing over the star darkens the ground, the air and the camera's light as it goes; a planet's shadow darkens its moons.
- A frame with nothing near a line to the star costs a test on the CPU and nothing on the GPU.
- The scene's frame constants grow to 256 bytes and the atmosphere's to 272.

## Result (coded and tested 2026-12-05 and 2026-12-06)

The code: `Core/{Include,Src}/Stars/Eclipse` (`coveredFraction`, `visibleFraction`, `mayEclipse`, `litDiskVisible`, `surroundingVisible`; not deterministic code); `SkyQuery::visible` in the atmosphere's reference; `scene::EclipseSpheres` (8 occluders), `DrawLight::occluders` and the shader's `starVisible` in `scene.slang` (the frame's constants are 256 bytes); `AtmosphereFrame::{eclipse, occluders, sunDisk}` (4 occluders, 272 bytes of constants) and the factor on each march sample in `atmosphere.slang`; in `Game`, `SceneEclipses` (`sceneShadows`, `shadowAir`), the factor on a body's light in `viewBodies`, the wiring in `SceneView` and a line in the Scene window; **`scenes/eclipse.scene.json`**.

### Measured

- **The engine's own model has the eclipse of 1 August 2008** over the colony of `sol.scene.json` (a probe of every new moon from 1950 to 2050): totality from 270,852,501.5 to 270,852,562 s after J2000 (60.5 s), the Sun 24.8 degrees up, the first contact about an hour before. It is the only total eclipse the model has at that point from 1950 to 2050 (two more leave 2 and 3% of the Sun); the real one's path crossed Siberia (the Moon is within 1.5 degrees of its place, ADR 023). The scene starts there a minute before totality.
- **Surfaces, offscreen:** on a quad shadowed by spheres seen five ways (a wider sphere with its umbra and penumbra, a narrower one with a ring of the star left, a straight edge sixty times the star, two spheres, and the Moon at perigee and apogee over a ground 8,000 km across, 1 AU from the Sun) **no pixel is more than 2 levels from the CPU model's**, the worst 0.012 of the light. The eight places of the list, the masks, a sphere behind the star and two draws with different masks are each held.
- **The air, offscreen, against the reference integrator with the same factor at each of its points:** totality from the ground 2.0% (away from the Sun) and 2.4% (toward it) at the worst pixel, with the sky at 0.6% and 0.24% of its brightness with no Moon; a partial eclipse 1.9%; an annular one 2.4%; two spheres with a third behind the star 2.8%; the shadow on the planet from 2,000 km up 1.5%; a pixel aimed straight at the Sun, which the air leaves to the body there, 2.5%.
- **In the game:** at totality at the colony the camera's factor is **3.9%** (the exposure is to rise about 25 times), 300 km up 18.6% of the Sun is to be seen; from 1 AU the Earth's point is 0.884 of its formula's light, the Moon's shadow on it; in the Earth's umbra on 28 August 2007 the Moon gives no light, and on 16 August 2008, an edge of it out, 0.0129.

### The tests and the breakages

- `EclipseTests` (6 cases: the overlap against its limits and against a count over the star's disk; what is visible under the Moon at perigee and apogee, past two spheres and past nothing; the never-missing test against 4,000 random worlds; the lit disk's average and the surroundings' circle), one case of the atmosphere's reference, 2 of the constants' structures, 3 `RenderGpuTests` cases, and 52 checks of `--scene-check` (646 in all).
- **Operator mutants:** 215 of the new code (`Eclipse.cpp`, the reference's hook, what the two types files gained, `SceneEclipses.cpp` and the new lines of `viewBodies`). The first pass caught 148; **after the tests written for its survivors 174 are caught, 1 does not compile and 40 are judged**: exact equalities where both sides give the same value or either answer is right; offsets of the sample spiral that move an average by less than its own error, and circles of eight points that are their own mirror image; allocation; values nothing reads and indices that never reach the edge tested; a star in a list that cannot cover itself; two reads past an array and one of an empty optional, which only a sanitizer sees; a bound of the never-missing test that is looser than small angles need; and the line of `SceneTypes.cpp` that writes a draw's mask, which only the GPU cases hold (it is among the breakages by hand).
- The gaps the survivors showed, closed by tests: **every body in the tests sat at the origin**, so an average over a disk that forgot where the disk was went unseen; a sphere farther than the star from a ball's middle but nearer from one side of it; a shadow on one side of a lit disk; the star listed among its own occluders; doctest's `Approx` with its default scale **took 0 for a mean of 0.06**; the points of the surroundings' circle; the first and the last of the frame's places in the air's list; the side of the path the reference asks about; in the game, **the ground's ball and the air's** (now the moments the Moon's penumbra first comes to the air, the highest ground and the sea, 64.8 and 9.3 s apart, found from the places alone) and **which sphere each body is given**, held by a made system with bodies in two lines from its star.
- **By hand**, the shaders: 33 breakages (18 in `scene.slang`, 14 in `atmosphere.slang`, 1 in `SceneTypes.cpp`). The first run, against the three GPU cases as they stood, caught 25. **Four of the 8 survivors were gaps in the sky's case**: nothing showed the air a disk wholly within the star's (an annular eclipse), a second sphere, a sphere behind the star, or a pixel aimed straight at a sun that the air must not draw. With those added the 14 of the air were run again. **29 are caught and 4 judged**: the two lines of the small segment's series, in each shader. A segment of a small angle covers little of the star, or belongs to a sphere much wider than the star, where its share is small too; by an estimate of single precision's rounding (not a measurement), what the series saves is under a byte of an 8-bit picture up to a sphere some ten thousand times the star's angle. The CPU's copy of the series is held by its tests.

### Verified (2026-12-06)

The whole suite without the GPU label: 2,368 entries in Release and 2,370 in Debug under `-Werror`, all green. `RenderTests`: 364 cases and 368,907 assertions. `RenderGpuTests` in Release: 190 cases and 102,790 assertions, the validation layer silent with its synchronization checks (run whole after the last change; Debug compiled under `-Werror`, not run). `--scene-check`: 646 checks in both builds. The 14 new or changed `.cpp` syntax-checked for x86_64 Linux.

### Where the code differs from the record

- Every body's light in the list of the bodies is multiplied by what is visible over its lit disk, a sphere's too, not only a point's: the list then says what is drawn.
- The camera counts the planet among its occluders beyond `atmosphereMaxDistance` (1e9 m) of it, where the light's model has nothing of its night.

### Not shown

A window: how totality looks (the dimming, the horizon's glow, the exposure's rise and fall, the stars), the shadow on the Earth from space, a lunar eclipse; the GPU cost of the shadows; `SceneView`'s wiring beyond what `--scene-check` holds of the functions it calls (no test links `SceneView`).
