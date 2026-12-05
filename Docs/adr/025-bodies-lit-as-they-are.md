# ADR 025: Bodies lit as they are (sunlight by distance, a star that shines, a proxy's albedo)

Status: **proposed 2026-12-04, its four questions taken as answered with the recommendations (the owner's standing "commit it and go next", as for ADRs 014 to 024).** **[P]**: how the sky, the Sun and the other worlds look is the owner's to judge in a window.
Depends on: ADR 021 (the pre-exposed light and the stars), ADR 022 (the system document and the proxy spheres), ADR 024 (the points, their brightness, and the jump this record is about).

## Context

ADR 024 measured how far a body's point is from its proxy sphere at the switch: 0.3 to 2.6 times out to Mars and **500 times at Neptune**, because every lit thing has the sunlight of 1 AU whatever its distance from the Sun. Reading the code for it turned up two more things:

- **The Sun's proxy is drawn with the ambient light only.** The scene shader lights a surface by `max(dot(normal, toSun), 0)` with `toSun` the direction from the camera to the star, and the half of the Sun's sphere that the camera sees has its normals the other way. Its colour of (14, 10, 4) was meant to be "above 1"; what comes out is (14, 10, 4) times an ambient term of about (0.04, 0.045, 0.06): **a dim brown disk**, and in a sky with air one darker than the sky around it, since the atmosphere composite draws its own sun disk only where nothing was drawn. This is ADR 022's, found by reading; no window and no picture has shown it.
- **Every body is lit from the camera's direction to the Sun** (ADR 024 said so and left it): from Jupiter, the inner planets are lit from the wrong side.
- **Every proxy is lit with the sun's colour after the camera's air** (ADR 020's colour of the sun at the ground under the camera, one for the whole scene): on the night side that colour is nothing, so **the Moon in a night sky is lit by the ambient term alone**. Found by reading too.

## Decisions

### A. Every body is lit from its own place

The draws of a body get **their own light**, a new `scene::DrawLight` that `SceneList::add` and `addMesh` take: the unit vector **from the body to its star**, in the camera's frame's axes and made in `double`, and a **factor on the sun and ambient colour**: the body's sunlight over the camera's, `(d_camera / d_body)^2` with the distances from the star. A **proxy** also gets **its own sun colour, the frame's before the camera's air**: its sunlight has crossed no air of ours, and the air between it and the camera is the composite's. The planet entry's tiles and chunks keep the frame's sun (it is under the camera, in the same air) with the body's direction and factor. A draw that says nothing has the frame's sun and a factor of 1, so every older picture is unchanged. `DrawData` grows from 128 to 176 bytes.

### B. The camera's sunlight divides out

The pre-exposed sun of the frame stays as it is, **the light of the camera's own surroundings**: that is the whole of the camera's sunlight taken up by the eye, at once and with no cap, in every scene with a system. So the ground under a camera at Neptune looks as it does at the Earth, and the **absolute** lights are divided by the camera's sunlight `f = (L / L_sun) (AU / d)^2` instead: the stars (ADR 021) and the bodies' points (ADR 024). A camera inside the star counts as on its surface. The atmosphere, which is the camera's own, does not change. A scene with no system has `f = 1`.

### C. A star's proxy is a source

A star's draw takes no light (factor 0) and has an **emission**, a radiance added to what the draw gives off: `S (L / L_sun) (AU / R)^2 / f`, with `S` the pre-exposed sun and `R` the star's radius. A surface's brightness does not depend on how far it is seen from, so only the exposure changes it; its flux over its pixels is then exactly the light of a point of it (ADR 024). The scene shader **limits what it writes to 60,000** (the HDR image is a half float), which a Sun's disk is always over: it is white, as the atmosphere's own disk is.

### D. A proxy has its body's albedo

A planet's or moon's proxy is no longer the placeholder `colour`: it is the colour's **hue** (scaled to a luminance of 1, as its point is) times the **reflectance of a Lambert sphere that gives the body's brightness at full phase**, `1.5 p`, with `p` the geometric albedo read from the body's own photometry (`V(1,0)` and its radius), without rings or latitude terms; for a body with no photometry `p` is two thirds of the Bond albedo, so its proxy has the Bond albedo. The same functions give the point, so **the two are one brightness at full phase**.

## The four questions

1. **How is a body lit?** *Recommended: per draw, from its own direction to the star and with its sunlight over the camera's.* Against **the camera's sun for everything** (now), against **a place of the star in the shader** (a world position in a shader, which ADR 008 keeps out; across a body the difference is its radius over its distance, 4e-5 at the Earth), against **only the factor** (a body would still be lit from the wrong side).
2. **What takes up the distance?** *Recommended: the camera's sunlight divides out of the frame's light, at once.* Against **a fixed camera** (a physical picture that is black at Neptune, with nothing to adjust it but the slider), against **ADR 021's automatic exposure** (it exists only with a `stars` entry, it is limited to between 1 and 8,000 and it takes seconds: a flight to Neptune would start dark), against **an absolute factor in the shader and an exposure that undoes it** (two numbers whose product must cancel in `float`).
3. **How is a star drawn?** *Recommended: as a source with its own radiance, in a field of the draw.* Against **a tint far above 1 lit by the ambient term** (the defect), against **leaving the star to the atmosphere's disk** (there is none in space), against **a pass of its own** (a sphere with depth is what the scene pass draws).
4. **How much does the record settle?** *Recommended: the light of the lit geometry, the star's disk and the proxies' albedo.* Not: a phase curve in the shader (a proxy stays a Lambert sphere, so the point and the proxy differ away from full phase), rings as geometry, eclipses and shadows, the atmosphere's disk and its angular size by distance, a colour from photometry, the planet entry's ground, which keeps its ramp's colours.

## Consequences

- The point and the proxy of a body agree at full phase; what is left of the jump is the phase curve (the Moon most), Saturn's rings and the planet entry's ground.
- A body is lit from the side its star is on, from any place.
- A camera far from its star sees its surroundings as at 1 AU and the stars brighter with them.
- Every scene without a system draws exactly the pictures it drew.

## Result (coded and tested 2026-12-04 and 2026-12-05)

The code: `scene::DrawLight` and a `DrawData` of 176 bytes; the lighting in `scene.slang`; `stars::sunlightAt`, `geometricAlbedo` and `lambertReflectance`; in `Game`, `BodyView::{toStar, sunlight}`, `sunlightAtCamera`, `bodyProxyLight`, `bodyGroundLight`, `objectLight` and `planetLight` (`SceneBodies`), the proxies' tint in `SceneData`, a light argument of `PlanetView::draw`, and `SceneView` dividing the stars' and the points' sun by the camera's sunlight.

### Measured

- **The albedos the photometry gives**, against the geometric albedos of NASA's planetary fact sheets (read 2026-12-04):

| | Mercury | Venus | Earth | Moon | Mars | Jupiter | Saturn | Uranus | Neptune |
|---|---|---|---|---|---|---|---|---|---|
| from the file | 0.133 | 0.698 | 0.438 | 0.121 | 0.171 | 0.528 | 0.489 | 0.489 | 0.469 |
| NASA | 0.142 | 0.689 | 0.434 | 0.12 | 0.170 | 0.538 | 0.499 | 0.488 | 0.442 |

  Two are further off for a reason the sheets show: Mercury's own `V(1,0)` there (-0.613, which is the file's) gives 0.133 with its radius, and Neptune's there is -6.94 where the file has the -7.00 of after 2000.
- **At full phase, seen with the equator edge on, a proxy and its point are one light** (to 4.7e-8, computed in `double` from the draws' numbers), where ADR 024's table had the point at 0.0019 to 2.6 times the proxy. In a picture drawn offscreen, the game's sphere lit from behind the camera gives 0.997 of a Lambert sphere's light and a point of the same ratio 1.005 of the sphere's.
- From the colony of `sol.scene.json` at its start: the Sun is 0.9675 of what it is at 1 AU; Neptune has 0.00114 of the camera's sunlight and Mercury 4.87 times it; Jupiter is lit from 131.5 degrees off the camera's sun.

### The tests and the breakages

- `BodyLightTests`: 3 new cases (the sunlight by distance, the albedo by closed forms, Sol's albedos against NASA's).
- `--scene-check`: 578 checks (18 new, and the proxies' tint check changed on purpose).
- `RenderGpuTests`: 3 new cases (a draw's own direction, share, sun and emission; the 60,000 limit; the game's sphere lit from behind the camera against a Lambert sphere and against its point), and the older case that edits the scene shader's source now edits its new output line (it failed on the old one).
- **Operator mutants:** the three new functions of `BodyLight.cpp`, 12 of 12 caught; the new code of `SceneBodies.cpp`, 31, of which 27 were caught (2 after new checks: a camera far from its frame's origin, and views cut short at the planet's index), 1 did not compile and 3 cannot be told apart (two on a star's zero distance to itself, one on a sunlight of zero that no valid system gives).
- **By hand:** 4 of the proxies' tint and 19 of the shader and of `SceneTypes.cpp`, all caught.

### Verified (2026-12-05)

The whole suite without the GPU label is 2,335 entries in Release and 2,337 in Debug under `-Werror`, all green except the ten `RenderTests` BMP cases that fail against the `stb` submodule as it is checked out (ADR 019's verification); `RenderGpuTests` in Release, 179 cases and 102,455 assertions, the validation layer silent (Debug not run); `--scene-check` 578 checks in both builds; the 9 changed `.cpp` syntax-checked for x86_64 Linux; the offsets of `DrawData` in `scene.slang`'s SPIR-V are the struct's.

### Where the code differs from the record

- Which draw gets which light is chosen by two functions of their own, `objectLight` and `planetLight`, so that `--scene-check` holds the choice (`SceneView` is in no test).
- A star's proxy keeps the file's colour as its tint, which nothing reads now: its draw takes no light, and its disk is the frame's sun colour.

### Not shown

A window. `SceneView`'s division of the stars' and the points' sun by the camera's sunlight, and `PlanetView` passing the light to its tiles and chunks: no test links either. What is left of the switch's jump away from full phase (the proxy is a Lambert sphere and the point follows the body's formula), Saturn's rings, and the planet entry's body, whose tiles keep their ramp's colours.
