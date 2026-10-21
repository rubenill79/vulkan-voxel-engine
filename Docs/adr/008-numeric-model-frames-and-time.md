# ADR 008: The numeric model: positions, reference frames, the universe clock and double-precision functions

Status: proposed 2026-10-21 with three owner questions, which were **taken as answered with the recommendations when the
owner said "code it" (2026-10-21)**: the integer clock, `double` functions within 1 ULP, and a first coding of value types,
functions and measurements only. **Coded and measured the same day** (the section "Result" at the end has the numbers); decisions
4 to 6 are **[D]** by those answers, decisions 1 to 3 are validated by the headless measurements and stay **[P]** only for the
half that needs a window. It is the headless half of spike S1 (the plan's A1 and A12: "do frames + double + camera-relative
rendering give a jitter-free move from 1 AU to 1 m above a surface?"). The other half, the picture itself (reverse-Z across nine
orders of magnitude, an atmosphere seen from space), needs a window and waits for phase 2. This half needed none and decided what
the math layer lacked: `double` functions and, possibly, fixed-point types (the answer to the second is no).

## Question

How are a position, an orientation and a moment of time represented and combined so that a view from 1 AU to 1 m above a
surface has no visible jitter, the deterministic code (ADR 002) still gives the same bits on every machine, and time can be
warped by a large factor without drift?

## What the rest of the engine asks of it

1. **Nothing visible jitters at any scale** (the plan's pillar of seamless travel). The GPU works in `float`; a `float` at 6,371
   km from its origin has 0.5 m of resolution and at 1 AU 16 km. Whatever reaches the GPU must have been made small first.
2. **Frames nest.** A star, a planet's orbit, the planet's rotating body-fixed frame, a tangent frame of a local grid (A2), a
   moving structure (A14: a carriage with its own frame), a vehicle on it. A thing is placed in one of them, and anything may
   be asked where it is in another.
3. **Time warp is free and deterministic** (A12): a body's pose is an analytic function of the clock, not a state that is
   stepped, so jumping a century costs the same as a frame, and a save holds the clock and not the bodies.
4. **The same bits everywhere** (A16, ADR 002). Orbits and rotations are deterministic code as soon as anything saved or
   simulated depends on where the sun is (solar power, day and night, a sky seen by the generator). They need `sin`, `cos`,
   `atan2` and a Kepler solver in `double`; the math layer has the `float` ones only.
5. **Voxels are integers** (A1): a block is an `int64` coordinate in its planet's frame; a chunk's offset from the camera is
   an integer difference, exact, made small before it becomes a `float`.
6. **A budget:** a transform costs tens of nanoseconds and a frame transforms some thousands of things; the frame tree is
   recomputed once a frame, not once per use.

## What exists

- `double` and `float` arithmetic that is exact and the same everywhere (`+ - * / sqrt`, no fused multiply-add: ADR 002).
- `float` `sin`, `cos`, `atan2`, `exp`, `log`, `pow` made by working in `double` and rounding once (ADR 002); **no `double`
  version**, because there is nothing wider to work in. ADR 002 lists "double versions of `Exact` and `Trig`" as not there yet.
- glm's `dvec3` and `dquat` as storage and serialization (`GlmTypes.hpp`), and `math::noise` on a `double` position with an
  `int64_t` lattice cell.
- The spacing of the numbers, which is the whole problem: a `float` is 0.5 m at 6,371 km and 16 km at 1 AU; a `double` is
  9.3e-10 m at 6,371 km and **3.1e-5 m at 1 AU**. A `double` clock in seconds is 1.2e-7 s at 10^9 s (32 years) and 1.2e-4 s at
  10^12 s (32,000 years), and the Earth moves 30 km every second: 3.6 mm of orbit at the first, 3.6 m at the second.

## The design

### A. Frames: a tree of poses, evaluated at a time

```cpp
struct Pose { glm::dvec3 position; glm::dquat orientation; };      // child frame in its parent, exact operations only
enum class Motion { Fixed, Orbit, Spin, Free };                    // how a frame's pose depends on the clock
```

- A **frame** has a parent and a `Motion`: `Fixed` (a pose that does not change: a tangent frame on a planet), `Orbit` (Kepler
  elements: the pose is a function of the clock, with a fixed number of solver iterations so it is deterministic), `Spin` (an
  axis, a rate and a phase), `Free` (a pose that the simulation owns and steps: a vehicle, a structure). Orbit and Spin need no
  state, which is what makes time warp free.
- **`worldPose(frame, time)`** composes the chain to the root in `double`, in the order of the tree. The tree is shallow (about
  six levels) and evaluated once a frame into an array, parents before children; the same time gives the same array on every
  machine.
- **`transform(point, from, to)`** goes up from `from` to the common ancestor and down to `to`. A point is always moved in
  `double`; a `float` is made only at the end (B).
- The root is the universe's barycentre; no body is special. A position that the ECS stores is `{frame, local double3}` (the
  component comes with the world, phase 5); this record only needs the value types and the functions.

### B. Camera-relative: the only place a `float` is made

`relative(frame, local, cameraFrame, cameraLocal)` = transform the point into the camera's frame in `double`, subtract the
camera's position in `double`, **then** cast to `float`. Every vertex and every object the GPU sees is a `float` offset from the
camera, so what is near the camera is exact to a fraction of a millimetre whatever the distance to the origin, and what is far
has a relative error of 6e-8 of its distance, which is far below a pixel. The chunk of an integer voxel grid is better still: the
difference of two `int64` coordinates is exact, and becomes a `float` only when it is small.

No origin is ever shifted and nothing is rebased; the cost is one transform and one subtraction per object, which is the
tens of nanoseconds of requirement 6.

### C. The universe clock is an integer

A12 says a `double` of seconds. The numbers above are against it for long warps: the Earth's phase would jitter by metres at
32,000 years, and `t mod period` computed from a `double` t loses its own digits. **Proposal: the clock is an `int64` count of
ticks of 2^-20 second** (0.95 microsecond; 278,000 years of range), exact, associative, the same everywhere, and a save holds
it as it is. An orbit's phase is `(ticks mod periodTicks)` in integers, converted to `double` only at the end, so the phase has
the full 53 bits whatever the age of the universe. A fixed simulation step that is a power of two of a second (64 Hz, 32 Hz,
128 Hz) is an exact number of ticks (16,384 for 64 Hz); 60 Hz is not (17,476.27), so a simulation at 60 Hz counts its own steps and derives
its clock from the count. Time warp is a rational factor applied to the integer step (`ticks += step * numerator / denominator`
with a defined rounding), not a `double` multiplied each frame.

### D. `double` functions: deterministic, not correctly rounded

The `float` functions are correctly rounded because a `double` is there to compute them in. A `double` has no wider type. A
correct rounding needs double-double arithmetic (about 106 bits from exact operations, Dekker's products since there is no
fused multiply-add) and costs several times more. What orbits and rotations need is that **every machine gives the same bits**
and that the error is far below what is seen. **Proposal: `sin`, `cos`, `atan2` (and `sqrt` is already exact) in `double` as
polynomials in exact operations, deterministic and within 1 ULP, with the Payne-Hanek reduction the `float` ones already
have**, measured against a reference made in double-double in the tests (not in the engine), with the maximum error stated
and pinned. A Kepler solver with a fixed number of Newton steps on top, so that no result depends on a convergence test.

### E. What `fixed-point` is for

A1 mentioned integer coordinates, and the plan says the fixed-point types wait for this spike. The question the measurement
answers is whether an entity's position in a planet's frame needs one. The case against: a `double` position is exact to 1e-9 m
there, sums of exact operations are the same on every machine, and the voxel grid is already `int64`. The case for: a `double`
accumulated over a billion steps (`position += velocity * dt`) drifts and cannot be compared for equality. **Proposal: no
fixed-point type unless the measurement of the accumulated drift (below) says a simulation needs it;** a planet-sized exact
position, where it matters (a saved building), is an `int64` voxel coordinate plus a small `float` offset in the voxel.

## What is not in this record

- **The picture:** reverse-Z with an infinite far plane over 1 m to 1 AU, one depth range or several, the atmosphere from space,
  shadows at distance: phase 2 and the rest of spike S1.
- **The ECS component and the world's storage of positions:** phase 5. This record is the value types and the functions.
- **Physics in a rotating frame** (Coriolis and the like), N-body orbits, and anything that is not an analytic orbit.
- **A mod's own bodies:** a mod gives Kepler elements as data (ADR 003's descriptors); the frame tree is built from data.

## Decisions

1. **A position is `{frame, local double3}`; a pose is a `double` position and a `double` quaternion; frames form a tree whose
   root is the universe's barycentre.** [P]: measured headless (below), not yet seen on a screen.
2. **A frame's pose is an analytic function of the clock (`Fixed`, `Orbit`, `Spin`), or the simulation's own (`Free`).** Time
   warp costs nothing. [P], as above.
3. **Camera-relative rendering is the only place a `float` is made: transform and subtract in `double`, then cast.** No origin
   shift, no rebasing. [P], as above; and **a transform goes up to the common ancestor and down, never through the root** (the
   root route costs the spacing of 1.5e11 m, 3e-5 m, in every point of a planet: measured).
4. **The universe clock is an `int64` count of ticks of 2^-20 second** (question 1). **[D]**
5. **`double` `sin`, `cos`, `atan2` are deterministic and within 1 ULP, not correctly rounded** (question 2). **[D]**
6. **No fixed-point type until a measurement asks for one** (question 3). **[D]**; the measurement was made and does not ask
   for one (below).

## Questions for the owner

1. **The clock: `int64` ticks (recommended) or a `double` of seconds, as A12 says?** The integer clock is exact and has no
   drift or jitter at any age; the price is converting at the edges and a simulation rate that is a power of two of a second
   or counts its own steps. A `double` is simpler and is fine for decades; it jitters metres at tens of thousands of years of
   warp. The unit (2^-20 s) and the simulation rate (64 Hz or 60) are part of this.
2. **`double` functions: within 1 ULP (recommended) or correctly rounded like the `float` ones?** The first is a few times
   cheaper to write and to run, and the same on every machine, which is what the guarantee asks. The second matches the
   `float` functions' promise and costs double-double arithmetic in the engine.
3. **Is the first coding only the value types and functions of A to D, with the measurements below, and no component, no
   world storage and no window?** I would stop there: it is the part that can be proved headless.

## What the coding has to show

- **Tests:** a pose composed and inverted (a round trip in a chain of six frames, at 6,371 km and at 1 AU); `Orbit` at known
  points (a circular orbit, a parabolic limit is out of scope, an eccentric one at its periapsis and apoapsis); the Kepler
  solver's fixed step count against a high-precision reference; the clock's conversions at the edges (a warp factor, a negative
  jump, the largest tick); `double` `sin`/`cos`/`atan2` against a reference, every special value, and the argument reduction
  at huge arguments; golden hashes of 100,000 poses at 0, 1, 4 and 16 workers, with the `FmaTests` program holding them under
  `-mfma`.
- **Numbers, Release:**
  - the round-trip error of the frame chain in meters, over a million random points at each level of the tree;
  - **a flight from 1 AU to 1 m above a surface sampled at a thousand log-spaced distances: the angular error of the
    camera-relative offsets in pixels at 3840 x 2160 and 60 degrees of vertical field of view, against the naive `float`
    absolute positions.** The target is under 0.1 pixel at every distance; the naive method should fail it by orders of
    magnitude, which is what shows the check can fail;
  - the drift of a `double` clock and of an integer one over 10^9 steps, and the Earth's phase error at 10^9, 10^11 and 10^12
    seconds under each;
  - the accumulated error of `position += velocity * dt` in `double` over 10^9 steps at the radius of a planet, to answer
    question 3's fixed-point point;
  - the cost of `worldPose` for a tree of 64 frames, of `transform` and of `relative`, and of the `double` functions against
    the C library's.
- **A pass of deliberate breakages**, as for every piece.

## Consequences and costs

- Every renderer path takes a camera and an offset, never a world position: it is a rule that a review has to hold, and the
  editor's gizmos and the physics debug draw are the places it is most easily broken.
- An integer clock is one more type to convert at the edges (the log's timestamps, the profiler's clock and the audio's are not
  universe time and do not change).
- The `double` functions are code with a measured error and not a proof; the reference that checks them is in the tests, and
  the maximum error is written down with the pinned values.

## Result (2026-10-21)

**What was written** (nothing beyond the value types and functions, as agreed): `Math/DoubleDouble.hpp` (Dekker and Knuth's exact
operations: `twoSum`, `twoProduct` by Veltkamp splitting since there is no fused multiply-add, a double-double sum, product and
quotient), `Math/TrigDouble.hpp` (`math::sin`, `cos`, `sincos`, `atan2` of a `double`), `Universe/Clock.hpp` (`Time`, `Duration`,
saturating arithmetic, `durationFromSeconds`, `toSeconds`, `ofSteps`, `phaseOf`, `Warp`), `Universe/Pose.hpp` (`Pose`, quaternion
product and rotation, `axisAngle`, `compose`, `inverse`), `Universe/Kepler.hpp` (`OrbitElements`, `solveKepler`, `orbitPosition`)
and `Universe/Frames.hpp` with `Src/Universe/Frames.cpp` (`FrameTree`: `add`, `evaluateLocal`, `evaluateWorld`, `worldPose`,
`relativePose`, `transform`, `relative`). Spike `Spikes/S1/` measures them (`spike_s1 --check` is a CTest entry).

**The double functions (decision 5).** The reduction is Payne and Hanek's with a table of 1,280 bits of 2/pi and the product kept
in double-double; the kernels are the `float` ones' series evaluated in double-double at the end. Measured against a reference in
double-double made in the tests (not in the engine), over every region of the argument (small, the quadrant edges, the nearest
floats to multiples of pi/2, 1e300 and the largest double): **`sin` and `cos` 0.76 ULP at worst, `atan2` 0.54 ULP**, so within 1
ULP, not correctly rounded. The C rules for the special values hold (`sin(-0.0)` is `-0.0`, `atan2` of zeros and infinities, NaN).
Cost, Release: 2.0 ns under pi/4 (the C library's: 1.8), about 30 ns for a reduced argument (4 to 9), `atan2` 48 to 76 ns (8),
`solveKepler` 322 to 372 ns. A Cody and Waite fast path for moderate arguments is the follow-up only if a profile asks for it.

**Kepler (decision 2).** A fixed 8 Newton steps from Danby's start `M + 0.85 e sign(sin M)`, no convergence test. Measured over
4,000 values of M for each eccentricity: at most 4e-16 rad of error up to e = 0.95 and 7e-16 at 0.99; **7 steps leave 3e-8 at 0.99
and 8 steps leave 2e-3 at 0.999**, so `FrameTree::add` refuses an eccentricity above 0.99 (a comet that needs more is a hyperbola
or a parabola, out of scope here) and the iteration count is a constant in the header with these numbers beside it.

**The clock (decision 4).** An hour of 60 Hz steps from 10^9, 10^11 and 10^12 seconds: the `double` of seconds is off by -3.4e-3
s, -0.879 s and +12.3 s (the Earth's position: 101 m, 26 km, 360 km), the integer clock by nothing. Over 10^9 steps of a 60 Hz
simulation the `double` is off by +0.406 s (Earth 11.9 km) and a clock that adds the rounded step (17,476 ticks) by -254 s
(7.45e6 m); `ofSteps(n, 60)` is within one tick, always under it, and a warp of 1/3 over 2 x 10^7 steps is exact (`Warp` keeps
the remainder). `phaseOf` takes the remainder in integers; above 2^53 ticks a remainder a few short of the period would round to
1.0 in the quotient, so it is held at the largest double below 1 (found by the tests, fixed).

**Frames and camera-relative offsets (decisions 1 and 3).** Round trip of a point through the whole tree: at the radius of a
planet (6,371 km) at most 9.8e-9 m; through the root at 1 AU 1.57e-5 m; **by the common ancestor at 1 AU 7.3e-13 m**. Routes in
the test tree (`FramesTests.cpp`, against a reference in double-double): between frames that share a near ancestor the engine's
route is exact to 2.8e-7 m and the route through the root costs 3.5e-5 to 6.4e-5 m; from the Sun's frame to a point of a planet
1.25e-4 m, which is four spacings of a `double` at 1.5e11 m: the limit of the representation, not of the code. **The flight** (1,000 log-spaced distances from 1 AU to
1 m, 8 times each, 3840 x 2160, 60 degrees, 1,870.6 pixels per radian): the engine's offsets are **1.06e-4 pixel at the worst, at
every distance** (target 0.1); `double` positions in the root frame fail at 0.035 pixel at 1 to 10 m; **`float` positions in the
root frame are off by 2.2e3 pixels at 1 to 10 m (the offset is lost altogether) and up to 1.2e5 pixels at 10 to 100 m**, so the
check can fail. Cost, Release: `evaluateLocal` 131.5 ns a frame (8.4 microseconds for 64 frames, almost all of it the Kepler solves),
`evaluateWorld` 4.7 ns a frame, `worldPose` of one depth-6 frame 1,140 ns, `transform` 65 ns, `relative` 53 ns.

**Fixed point (decision 6).** `position += velocity * dt` for 10^9 steps of 0.0216667 m at 6,371 km: a plain `double` sum is off by
0.794 m (1.7e-10 m a step); a Kahan sum or one product (`position0 + velocity * (n * dt)`) by about 5e-10 m; an `int64` of 2^-32 m
by 5.9e-2 m (its own rounding of the step). **No fixed-point type is needed**: use the closed form or an integer count of steps,
and keep positions in the small local frame they belong to.

**Tests.** The suites `Tests/Math/DoubleDoubleTests.cpp`, `TrigDoubleTests.cpp` and `Tests/Universe/` (clock, Kepler, poses,
frames) pass in Debug and Release under `-Werror`, with the golden hash of the frame tree pinned at 0, 1, 4 and 16 workers; the
`FmaTests` program compiles the math tests and the Universe ones with `-mfma -O2` and holds the same values, so a fused
multiply-add anywhere in this code would fail them.

**Deliberate breakages.** 269 (clock 43, poses 31, Kepler 25, frame tree 56, double-double 22, `double` trig 92): **265 caught, 4 that
cannot be told apart.** The first pass caught 246; 17 survived and 6 did not compile under `-Werror` (an unused variable left by the
breakage; rewritten, and all caught but one, which showed a gap of its own). It found **10 gaps in the tests, now closed** (14 of
the breakages): the normalisation of a quaternion was never tried with all four parts non-zero (2 breakages); a first frame that
has a parent (the check and the early return, 2); a spin axis of length 0.99 and of 1.01, the two edges of the unit-length test (2);
an orbit frame with a tilted fixed orientation (the fixture's was the identity); a double-double sum whose high parts cancel, where the
pair must carry the rounding error of the low parts' sum (2); `atan2` for arguments between 2^-1019 and 2^-990, where the rescale keeps
the error term of the division out of the subnormal numbers; the **third correcting term of the division**, which a quotient of two
plain doubles cannot show (the remainder is 2^-107 either way) and two full double-doubles do (2^-105.3 with it, 2^-104.0 without);
**the reduction of an argument within 2^-20 of a multiple of pi/2** (the tests had no argument whose remainder starts at the first or
second bit of a word of the fraction, so a shift of a whole word was never taken: the changed code gave a factor of two, or the next
word or-ed into the high bits, and went unseen), now a sweep of 20,000 arguments at distances from 2^-40 to 2^-20 from 200 multiples;
and the last two terms of the arctangent series, **x^31/31** and the last bit of the coefficient 1/9, which move a result in about 1
in 23,000 and 1 in 750,000 of the ratios just under 1/4 (258 and 8 of 6 million, searched by a program of its own) and in almost
none elsewhere: eight of those inputs are pinned, all ones where the engine's result is the correct rounding of the reference's,
which the changed series misses. **The 4 left**, each looked at: Dekker's product with 2^27 for Veltkamp's 2^27 + 1 (exact on
2 x 10^8 random full-mantissa pairs with either constant, checked by a program of its own; the constant stays the textbook's);
the last bit of word 36 of the table of 2/pi (digit 1,184; the largest double reads up to digit 1,161); the `+ 1` of the
two's-complement negation in the reduction (a unit of the fraction's 190th bit, which shows only if a carry runs through more than
120 bits, that is for a double within 2^-120 of a multiple of pi/2, and the nearest is 2^-61.5); and the bound of the scan for the
first non-zero word of the fraction (it needs 96 leading zero bits; the worst double has 63, which the assertion below the scan
states).

**Not shown:** anything on Linux beyond the syntax check of the eight new `.cpp` files and the spike (the Linux CI runs only
after a merge to `master`); the picture (phase 2); the cost of the frame tree with real data (a tree of 64 frames is a model);
orbits of eccentricity above 0.99, and a mod's bodies as data.
