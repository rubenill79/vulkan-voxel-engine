# ADR 002: Determinism, the same numbers everywhere

Status: the guarantee is **[D]** (the owner, 2026-10-16: "yes identical everywhere"). The rules, the layout of the math
layer and the tests below are **[P]** until the first golden hashes pass on both operating systems in CI. The math layer
was written on 2026-10-16 and passes on Windows (see "Verification", at the end); the Linux run happened on 2026-10-19 in CI, on a throwaway branch,
and the golden hashes passed on both systems, which is the condition above (the tag is left for the owner to change). The
plan's tags apply: **[D]** decided by the owner, **[P]** a proposal, **[?]** open. It settles A16 of the plan, and the
math item of section 6.1.

## Question

What has to come out bit for bit the same, on which machines, and what does the engine give up to get it?

## Why "the same on one machine" is not enough

The world is a procedural base function plus a sparse overlay of edits (A2), and a save stores only the edits (A11). So
the base is regenerated every time a save is loaded, and a save only means what it meant if the regenerated base is
exactly the one the edits were made against. That has to hold:

- across **operating systems** (a save, a mod's test world or a bug report moves from Windows to Linux);
- across **thread counts** (the jobs system already promises this for `parallelFor`; the numbers inside have to keep
  it);
- across **builds and CPUs** (a different compiler flag, an `-march` or an ARM machine must not move a single block);
- across **versions**, until a generator version is deliberately bumped (the version is stored, so an old save keeps
  its old generator).

A difference that shows up in one input out of ten thousand is the dangerous kind: terrain looks right, a hash over a
few chunks matches, and a block is wrong somewhere in a saved world. There is no multiplayer (section 1.3), so this is
not about keeping machines in step. It is about saves, golden hashes and reproducible bug reports.

## What is covered, and what is not

**Covered, called deterministic code:** world generation and noise, meshing on the CPU, the fixed-step simulation, the
hashing and random numbers they use, and anything that is saved or hashed.

**Not covered:** rendering, particles, audio, the camera, the UI, animation, anything that is looked at and not saved.
Those may use any function they like.

**A consequence to accept [?]:** the generation graph of section 6.4 is written "evaluated on CPU and GPU". A GPU does
not give the same float results as another vendor's GPU, let alone as the CPU. So a GPU evaluation can only be a
**preview**, and the CPU result is the truth that is saved and hashed, unless a node is written in integers only.

## Rules for deterministic code

1. **Only exact operations on floats:** `+ - * /`, `sqrt`, `floor`, `ceil`, `trunc`, `round`, `fabs`, `min`, `max`,
   comparisons, conversions between float, double and integers, `ldexp`. IEEE 754 requires these to be correctly
   rounded, so every conforming machine gives the same bits. Compile-time evaluation by the compiler is exact too.
2. **No C library math functions** (`sin cos tan asin acos atan atan2 exp exp2 log log2 log10 pow cbrt hypot sinh` and
   the rest) and nothing built on them: `glm::pow`, `glm::exp`, and so on. The standard does not ask for correctly
   rounded results and no implementation promises to match another. The engine has its own versions in `math::`,
   written with the exact operations of rule 1. Nor glm's SIMD paths, which use `_mm_rsqrt_ps` (an approximation, whose
   bits are left to the CPU) in `normalize` and in a low-precision `sqrt`; they are on only with `GLM_FORCE_INTRINSICS`
   or an `-march` that turns them on, and deterministic code does not turn them on.
3. **No fused multiply-add.** `-ffp-contract=off` on every target that compiles deterministic code, as a PUBLIC option
   of `Core` (header code is compiled by whoever includes it). Never `-ffast-math`, never `-ffp-contract=fast`.
   `std::fma` is exact and allowed where it is wanted. A `#pragma clang fp contract(off)` is not used: it does not hold
   against `fast` (see the evidence), and one at the top of a header would also reach every file that includes it. What
   keeps the option in place is a test: `FmaTests` (decision 4 below) fails if it is removed.
4. **No reassociation.** Sums are made in a defined order: a loop in index order, or per fixed piece of a `parallelFor`
   combined in piece order. No OpenMP reductions, no `std::reduce`.
5. **Integers have a width and no surprises:** `int32_t` and `int64_t`, never `long` (32 bits on Windows, 64 on Linux).
   Hashes use unsigned arithmetic (signed overflow is undefined). Division and remainder of negative coordinates use
   `floorDiv` and `floorMod`, because `/` truncates toward zero and a chunk coordinate is wrong for every negative
   voxel. A `double` is converted to an integer through a checked `floorToInt64`, never a bare cast.
6. **No dependence on anything unspecified:** the order of an unordered container, an address, a thread id, the time,
   `std::hash`, an unstable `std::sort` of equal keys, and the `std::` random distributions (their algorithms differ
   between standard libraries). Randomness is `math::` only.
7. **Floats are not hashed by their bytes** unless they are canonical: `-0.0` and `+0.0` compare equal and hash apart,
   and a NaN has many bit patterns. A golden hash covers integers (block ids, quantised vertex positions) where it can.
8. **The floating-point environment is the default** (round to nearest, no flush-to-zero). A library that changes it
   on a thread would change results; the tests check it at the start of a run.

## Evidence (measured here, 2026-10-16, MSYS2 clang 22, Windows)

| Question | Result |
|---|---|
| Does fusing change `a*b+c`? | With `-mfma`, 5,290,809 of 20,000,000 random triples (26.5%) came out different. In the default build, none: the baseline x86-64 target has no fused instruction, so the problem is invisible here and appears on a CPU, a flag or an ARM machine that has one |
| Does `#pragma clang fp contract(off)` stop it? | Under the default `-ffp-contract=on`, yes (0 differences). Under `-ffp-contract=fast` (what `-ffast-math` implies), **no**: the same 5,290,809. So the pragma alone is not a defence, and the global option is what protects |
| Does an unoptimized build fuse? | **No.** At `-O0` clang left `a*b+c` as two operations even with `-mfma -ffp-contract=fast` (0 of 10,000 differed); at `-O2` about 26% did. So a Debug build says nothing about fusing, and the FMA test program is compiled with `-O2` whatever the build type |
| Is the C library's `expf` correctly rounded? | No: 1 in about 11,000 random inputs (1,637 to 1,749 of 20,000,000 in two builds) differs from the correctly rounded float |
| And `powf(x, 2.2f)`, the generator's colour gamma? | The same order: 1 in about 12,000 (1,655 to 1,666 of 20,000,000) |

Another C library has its own set of misrounded inputs, so two systems would disagree on some of them. That was not
measured, because there is no Linux machine here: it is the reason for the rule, not a result.

What `vibe-coded`'s generator needs (`Game/Src/WorldGenerator.cpp`, 1,564 lines): only **two** kinds of non-exact call,
`exp` (the weight of a biome in the blend) and `pow` (the colour gamma of 2.2 in four places, and the mountain lift's
sharpness). Everything else in it, and all of its noise (`Game/Src/Noise.hpp`), is `+ - * /`, `floor`, `sqrt` and
comparisons. So the port is small, and most of it is exact already.

## The math layer (`Core/Include/Math/`, `Core/Src/Math/`, namespace `math`; L0) [P]

- **`Hash`**: the 32-bit scramble and the position hashes of `vibe-coded`'s noise, **formulas unchanged**, so a seed
  gives the same lattice of gradients and the ported terrain can be compared with the old one up to float error;
  a 64-bit mixer (the splitmix64 finalizer); `combine`; and an incremental byte hash, **xxHash64** (`Hasher64`), for the
  golden hashes (small, fast, with published test vectors; `cpu_check`'s FNV-1a was a byte at a time). The position
  hashes take 64-bit coordinates: for any coordinate that fits an `int32_t` they are exactly the old 32-bit ones, beyond
  it the high half is mixed in, so the lattice does not repeat every 2^32 cells. Floats are hashed through
  `canonicalBits`/`addFloat`, which make `-0.0` and every NaN single values.
- **`Random`**: counter-based, so a value is a function of `(seed, stream, counter)` and needs no shared state, which is
  what a `parallelFor` over chunks wants. A small stateful `Stream` on top for sequential draws. Conversions to `[0, 1)`
  in `float` (24 bits) and `double` (53 bits). A bounded integer without bias (multiply-high). A **normal
  distribution** (added 2026-10-19 with `log` and `cos`): Box and Muller's method, the cosine half only,
  `sqrt(-2 ln(1 - u)) * cos(2 pi v)`. `normalDouble(seed, stream, index)` is made of the draws `2 * index` and
  `2 * index + 1`, so it is a pure function of its place like every other draw; `1 - u` is never 0 (it is at least
  2^-53), the angle is counted in quarter turns so that it needs no reduction by pi, and a value is at most 8.572 in
  size. The sine half is not used: a value would then depend on its neighbour's index.
- **`Exact`**: `exp`, `exp2`, `log2`, `log`, `pow` for `float` first, written with polynomials and range reduction from
  the exact operations, in `double` and rounded once to `float` at the end; the `double` versions of `sin`, `cos` and `atan2`
  were written on 2026-10-21 (ADR 008), because orbits do have to be bit-identical once anything saved or simulated depends on
  where the sun is: they are deterministic and within 1 ULP, not correctly rounded (a `double` has no wider type to work in),
  and `exp`, `log` and `pow` for `double` still wait until something needs them. The result is the correctly rounded `float` except
  for an input whose exact answer lies within about 1e-13 (relative) of the middle between two floats, where it may be the
  neighbour: the stated bound is 0.5001 ULP, and the tests hold it to that.
- **`Trig`** (`Trig.hpp`, added 2026-10-19 on the owner's "code it"; the same method and the same bound as `Exact`, so no
  new decision): `sin` and `cos` of **every finite float** and `atan2`, with the C rules for zeros, infinities and NaN
  (`sin(-0.0f)` is `-0.0f`). The series work in `double` with Horner's rule in a fixed order (sine to x^17, cosine to
  x^16, the arctangent after two halvings `z / (1 + sqrt(1 + z^2))` to the 23rd power) and round once at the end. An
  argument above pi/4 is reduced by pi/2 in **integers**, Payne and Hanek's method: the float's 24-bit mantissa times the
  digits of 2/pi that matter for its exponent (a table of 288 bits, a window of 160 in five 32-bit limbs), which gives the
  quadrant and the fraction of a quarter turn exactly; the fraction's 64 significant bits become a `double`, times pi/2.
  So 1e30 and the largest float are as exact as 2.0, and a float that lies 2^-29.9 of a quarter turn from a multiple of
  pi/2 (the nearest of all) still has its digits. Nothing here uses the C library or a fused operation.
- **`Noise`**: gradient noise in 2D and 3D, `fractal`, `ridged`, ported from `vibe-coded`. The change that matters for a
  planet: the position is a **`double`**, the lattice cell is an `int64` from `floorToInt64`, and only the fraction
  inside the cell is a `float`. `vibe-coded`'s `float` positions have a resolution of 4 m at 40,000 km from the origin,
  which would stair-step the terrain. For a position a `float` can hold, the port gives the very bits of the old code
  (the tests carry values taken from it). A position beyond about +-2^63 cells saturates: not noise, but the same
  everywhere, and no undefined behaviour.
- **`Integer`**: `floorDiv`, `floorMod`, `floorToInt64`, for the voxel coordinates of A1.
- **Small shared pieces** `mix`, `smoothstep`, `clamp`, `smootherStep`, defined here and not taken from glm, so the
  formula of a deterministic function is in one place and is under test.
- **Fixed-point types are not written yet.** The plan lists "float, double and fixed" and A1 asks for 64-bit integer
  voxel coordinates, which `Integer` covers. A fractional fixed-point type waits for spike S1 to show a need.

## What the owner has to decide

The owner said "code it" (2026-10-16) after being given the recommended answer to each of these, so they were taken as
recommended. They stay open to change: say so if one should.

1. **Noise kernel [P]:** `double` position, `int64` cell, `float` fraction (keeps `vibe-coded`'s speed, a `float` after
   the split), or `double` all through (simpler to reason about, slower to vectorise). Recommended: the first.
2. **Golden-hash algorithm [P]:** xxHash64 (recommended) or keep FNV-1a.
3. **The generation graph on the GPU is a preview only [?]**, the CPU result being the truth (see above). Recommended
   yes.
4. **A test build with FMA forced on [P]:** a second small test executable compiled with `-mfma` that must reproduce the
   same golden values, so that a broken flag shows up here, on a machine that has FMA, and not on the first user's.
   Recommended yes; it skips itself on a CPU without FMA.

## Consequences and costs

- The generator and the mesher get a few more instructions where they used `pow` and `exp`. Not measured yet; the
  hot loops (noise, interpolation) are exact operations that cost what they cost now.
- `-ffp-contract=off` is public on `Core`, so the renderer's CPU code loses fusing on a machine that has it. Small, and
  the GPU does the heavy float work.
- Every function in rule 2's list is off limits in deterministic code, including through a library. A new dependency
  that does float math in that code needs checking first.
- A numeric change in deterministic code is a change of the world: it moves the golden values and needs a stated reason,
  and a released generator is versioned instead of changed.

## Verification

Done on 2026-10-16, Windows, MSYS2 clang 22, Debug and Release, fresh configure with `-Werror`: 59 tests for the layer
(216 in `CoreTests` with the others), plus the FMA program.

1. **Published vectors.** xxHash64 against the reference library (Python `xxhash` 4.0.1): 20 lengths from 0 to 1000 at
   three seeds, and four texts. SplitMix64's first outputs for seed 0, and the values of a stream of a seed against a
   second implementation written in Python. The 32-bit finalizer against MurmurHash3's published `fmix32(1)`.
2. **Pinned values.** The position hashes (the old code's values for `int32_t` coordinates, and values beyond 2^32 that show the
   lattice does not repeat); noise samples from `vibe-coded`'s code, bit for bit; the bits of `exp`, `exp2`, `log2`,
   `pow`, and of the two series inside them; and a golden hash of a 256 x 256 field of 5-octave noise computed by
   `parallelFor`, `0xf5ef946c1d7a6018`, the same at 0, 1, 4 and 16 workers and at three piece sizes. The same field made by
   the old code and hashed with the reference library in Python gives that value too. **The same constants are compiled
   into every run, so the Linux CI job is the cross-OS check: it ran on 2026-10-19 (run 39292550197, then 39334109937, both
   on throwaway branches) and every pinned value and golden hash passed on Linux, so for what the tests pin the guarantee is
   shown; for the rest it is still held by construction (rules 1 to 8) and by the FMA program.**
3. **Accuracy of `Exact`.** About 21 million random inputs against a `long double` reference during development, and
   hundreds of thousands in the tests: under 0.5001 ULP. The series inside are held to 1e-15 against `long double`, since
   a float-level bound cannot see a slip that small.
4. **The FMA program** (`Tests/Fma/`): the tests of `Tests/Math/` built with `-mfma -O2`, which must give the same values.
   With `-ffp-contract=off` removed from `Core`, three tests fail (tried). It is built with `-O2` in every build type,
   because clang does not fuse at `-O0`; a test of its own shows the build can fuse.
5. **Mutation.** 51 deliberate breakages of the math code, one at a time (a constant, a shift, a sign, `std::exp` put back,
   the combine order, the hash made signed, big-endian reads...): 50 are caught. The first run caught 43; the other eight
   were weak tests or invalid mutants, and are now covered: an unbiased-integer test that looked at thirds of the range
   (the bias hides inside each third; the residue mod 3 shows it), no test of the exact overflow point (`50859008^5` is
   between the largest float and the overflow point), and a float-level accuracy bound that could not see a small slip
   in a series (now a double-precision test and pinned bits). **The one not caught** is a signed `cell + 1` that wraps
   silently on x86: only UBSan sees it, so it is the Linux sanitizer job's to catch.
6. **Not done:** a scan of the deterministic code for the banned calls, run as a test (it should come with the first
   real generator code). The run on Linux is done (items 2 and 7, and CI on 2026-10-19).
7. **A generator and a mesher on the job system** (spike S3, 2026-10-18, Windows): a terrain slice on `math::noise` and
   `vibe-coded`'s real chunk mesher (whose float arithmetic is `+ - * /`, `std::round` and `sqrt`, all exact) over 8,712
   chunks gave generation hash `597a2e4fad553cd3` and mesh hash `6d720e730fde8f9f` at 0 to 16 workers, with two ways of
   submitting, with pieces of 1 to 128, and in five builds, each at 0, 4 and 16 workers (Debug `-O0`, Debug `-O3`, Release `-O0`, Release `-O3`, Release
   `-O3 -march=native -mfma`). The control: compiling only the generator with `-mfma -ffp-contract=fast` changes both hashes,
   so the check can fail (the control is a Release build: as measured above, an `-O0` build would not fuse). **Linux, 2026-10-20:** the same
   two hashes at 0, 1, 4 and 16 workers on Ubuntu 24.04 (clang 22, libstdc++ 14), in Debug and Release, and the control changes
   the generation hash there too (CI run 39334109937, on a throwaway branch). Both are CTest entries now
   (`Spikes/S3/CMakeLists.txt`), so CI holds the numbers on both systems. The control is built at `-O2` in every build type,
   since clang fuses only when it optimizes.
8. **`sin`, `cos`, `atan2`, `log` and the normal distribution** (2026-10-19, Windows, MSYS2 clang 22, Debug and Release,
   fresh `-Werror` builds; 27 new tests, 879 CTest entries with the FMA program, all passing).
   - **Exact answers.** About 270,000 results (arguments from the smallest subnormal to the largest float, the floats
     nearest to multiples of pi/2, `atan2` pairs of every kind, logs, the normal inputs) against big-integer arithmetic
     written in Python apart from the engine: none was off the correctly rounded float (a near tie can be, by design: the
     two found are below). The tests hold hundreds of thousands of results to 0.5001 ULP against a `long double`, and the
     series inside to 1e-15.
   - **The reduction, on every float.** A program of its own (not in the repository) reduced all 1,077,342,245 finite
     floats above pi/4 in about a second on 16 threads: the fraction always has a bit set in the first word of the product
     (31 leading zeros at most, the two of the quadrant counted). The nearest float to a multiple of pi/2 is `0x6f79be45`,
     2^-29.9 of a quarter turn away, then `0x50a3e87f`. That removed a search for the first non-zero word that no float
     needs, and the shorter code gives the same quadrant and the same bits of `r` as the longer on every one of them (a
     control with a shift off by one differs on 3.3 million). The table of 2/pi (nine words) was worked out apart with
     Python's integers, and a test pins it.
   - **The last digit of `ln2`.** A run over every positive float found six whose `log` changes when the constant is one
     unit lower in its last place; they are pinned. Two of them are the neighbour of the correctly rounded float, by
     6e-10 and 3e-10 ULP over the half (0x3c413d3a, 0x41178feb): the near-tie case the stated bound allows.
   - **The FMA program** passes. Float results hide a fused multiply-add (one `double` in 25 moves, one `float` in a
     million), so the golden hash of the trig tests also covers `double` results (the kernels, `normalDouble`); a copy of
     `TrigTests.cpp` built with fusing allowed fails on the golden and on a kernel row (tried).
   - **Cost** (Release `-O2`, this machine, three runs within 5%): `sin` 2.4 ns for an argument under pi/4 and 18 to 19 ns
     above it, where the reduction runs (the C library's: 2.0 and 8.5); `cos` 15.5; `atan2` 14.4 to 15.5 (library 10);
     `log` 9.9 (library 2.2 to 2.7); a normal number 23 ns; arguments from 2^30 to 2^128 16 to 17 ns (library 17 to 18).
     The library's `sin` gave the same checksum as ours on every range.
   - **Mutation.** 123 deliberate breakages of the three headers, one at a time: 108 caught at the first pass. Of the 15
     others, three did not compile under `-Werror` (rewritten, then caught), two were table digits that no result shows
     (the table test above), one was the last digit of `ln2` (the six floats), three were in a branch of the reduction that
     no float reaches (the code was removed, and seven mutants of the shorter tail were added: all caught), and **six
     remain, each shown equivalent**: the mask on the mantissa (the hidden bit is set either way); the `+ 1` of the
     two's-complement negation (a bit at 2^-158, read nowhere: none of the 1,077,342,245 reductions changes); the
     limit between the direct series and the reduction for `sin` (0.5 and pi/2 give the same `float` on all 13,176,795
     floats from 0.5 to pi/2) and, below, for `cos` (the upper limit for `cos` is caught: 483 floats differ); and `>=` for
     `>` in `atan2` (at `|y| == |x|` the two formulas differ by 2 ulps of the `double` and give the same `float`).
     Final list: 121 mutants, 115 caught, 6 equivalent.
   - **Not done:** `tan`, `asin`, `acos`, the `double` versions of `exp`, `log` and `pow` (the `double` `sin`, `cos` and `atan2`
     came with ADR 008), the sine half of the normal pairs. The run on Linux has happened since (CI,
     2026-10-19): the trig tests and their golden hash pass there.
