# ADR 001: Modding security

Status: **proposed** (2026-10-16). Nothing below is **[D]** until the owner says so; the plan's tags apply: **[D]** decided
by the owner, **[P]** a proposal, **[?]** open. It settles the security side of A6 (scripting and mods) and A10 (the
virtual file system), and has to be accepted before any scripting code depends on it.

## Question

Modding is a pillar, so the engine will run files and code written by people the player has never met, downloaded from
a site or, later, a workshop. What may such a mod do, and what must it never be able to do?

## Threat model

**The attacker** is the author of a mod (or someone who edits a mod on its way to the player). They want one of:

1. run native code on the player's machine;
2. read files outside the mod, or write anywhere (documents, saves of other games, startup folders);
3. send what they read out, or fetch more code in;
4. freeze, crash or exhaust the game: memory, disk, CPU time, a file of 40 GB, a folder of millions of files;
5. break other mods, or the saves, in ways the player cannot trace back.

**Not in scope:** cheating (the game is single-player, so a mod that gives the player money is a feature), and a
player who attacks their own machine. **No promise of proof:** no sandbox has ever been shown escape-proof. The aim is
a small surface, several layers so that one bug is not enough, and tests aimed where bugs are likely. A player who
installs a mod is still trusting its author a little, and the mod manager must say so.

## What the attacker's route goes through

A mod is files. Everything it does reaches the engine through exactly three doors, and each gets its own rule:

| Door | What comes through | Rule |
|---|---|---|
| The file system | paths, file bytes | the VFS is the only way in; layers are confined and limited (section 3) |
| Parsers | data files, images, models, audio, compressed data | sizes and counts checked before parsing, loaders fuzzed (section 4) |
| The script host | calls from scripts into the engine | a small capability API, a sandboxed runtime with budgets (section 2) |

## Decisions

### 1. No native code from mods **[P]** (recommended; the owner's call)

A mod is data and scripts. It is never a DLL or a shared object, in any build the player gets, and the engine has no
code path that loads a library named by a mod. The development-only reload of the game's own C++ module (A6, spike S4)
is compiled out of release builds, so it cannot become a way to load one. This removes the largest class of attack at
the cost of mods that need native speed; those have to be asked for as engine features, which is also better for
versioning (A6 wants a designed, versioned surface).

### 2. Scripts run in a sandboxed runtime behind a capability API **[P]**

- **Capabilities, not permissions to check.** A script is handed the functions it may call, scoped to its mod: read its
  own files and the base game's through the VFS, read and write its own save area (with a quota), query and command the
  simulation through the versioned API. Anything not handed over does not exist for it: no `io`, `os`, `debug` or
  `package`, no `load` of text or bytecode from outside, no way to reach the host's globals.
- **Budgets, enforced by the host and not by the script:** CPU time per mod per frame (the plan already says this),
  memory per mod, call depth, string and table sizes, and the number of calls into the host per frame. A mod over a
  budget is stopped and told so; the game goes on.
- **Host functions validate everything.** Their arguments come from the attacker. Handles are generational (the ECS and
  the resource cache already work this way), so a stale or forged one is refused, never dereferenced. No raw pointers
  cross the boundary.
- **Precompiled bytecode is never loaded** from a mod: it is the usual way out of a managed runtime.
- **No network** in year 1 (no capability for it), and no process creation.
- **Spike S5 judges the runtimes (Luau, Lua 5.4, WASM) on this as well as on speed:** their record of sandbox escapes
  and how they were fixed, an instruction or time budget that cannot be disabled by the script, a memory cap, no
  bytecode loading, and how small the surface that has to be removed is.
- **Later, optionally:** run the scripts in a separate low-privilege process (a job object or AppContainer on Windows,
  seccomp or Landlock on Linux). It costs latency on every call, so it is not a year-1 plan, but the API is to be
  designed so that it could move out of the process without changing.

### 3. Files: the VFS is the only door **[P]**, and most of it exists

Done (`Core/Include/VFS/`, section 8.2 of the plan):

- Virtual paths only: names joined by `/`, no `..`, no absolute paths or drive letters, no `:` (an alternate data stream
  on Windows), no names Windows reserves, valid UTF-8, no name over 255 bytes.
- What exists is what the scan found; a read names a path that is in the index, never a path handed to the operating
  system.
- A folder layer does not follow symbolic links or junctions, and says so (`Skipped`, reason `Link`).
- Limits per layer (`vfs::Limits`): a layer is untrusted unless it is mounted with `Limits::trusted()`. A file over
  `maxFileSize` and a path deeper than `maxDepth` are left out and reported; a layer with more than `maxEntries` entries
  is refused whole; a file that grows after the scan is refused at the read, before any memory is set aside for it. The
  numbers (64 MiB, 100,000 entries, 32 names) are proposals, not measurements.
- A mod can replace a base-game file, add files, and never delete one **[D]**.

Open or not done:

- **Reads are not confined, only the scan is.** A link put in place after a scan is followed by the next read until the
  next rescan. This needs someone who can already write into the mod's folder, so it is a low risk, but it is a real
  window; closing it means opening files without following links (`O_NOFOLLOW`, or a handle check on Windows) and is
  best done with the first platform code that has a reason to.
- Only symbolic links and junctions count as links, not every kind of reparse point (a OneDrive placeholder stays an
  ordinary file). A judgment call; the stricter rule would drop the player's own cloud-synced mod folders.
- Linux was first built and run in CI on 2026-10-19 (the suite passed); Windows symbolic links to files have not been
  tested (they need administrator rights).
- **[?] Which base-game files may a mod replace?** Today any: textures, data, shaders. A replaced shader is compiled by
  the GPU driver, which is a large surface to hand to a mod. The options are an allow-list of replaceable areas, a rule
  that shaders and anything executable-like come only from trusted layers, or nothing (leave it to the mod manager's
  warnings). Needed before the mod manager is written, not before the data loader.
- The total of what a mod loads (memory, not only the size of one file) is for the asset layer's budgets, not the VFS.

### 4. Parsers **[P]**

Every loader of mod data (data files, PNG and other images through stb_image, glTF through tinygltf, audio, zstd, saves
with mod data) is parsing hostile input. For each:

- limits checked before the work: sizes, counts, dimensions (an image of 60,000 by 60,000 pixels), and the ratio of
  decompressed to compressed size;
- failure is a value (`std::expected`), never a throw out of a job or an `assert`: a bad file is reported, the mod is
  disabled, the game goes on;
- fuzzing in CI from the day a loader lands (the testing rules in `CLAUDE.md` already ask for it), seeded with the
  committed fixtures. stb_image has a history of memory-safety bugs; treat it as the most likely first escape.

### 5. Trust levels **[?]** (recommended: every mod untrusted in release builds)

Two kinds of layer exist in the VFS already: trusted (the base game, the editor's own files) and untrusted (mods).
Proposal: in a release build every mod is untrusted, always; a development build may relax individual rules (a longer
script budget, a debugger) for the mod being developed, and says so on screen. No setting lets the player grant a mod
more, because the player cannot judge it; if a real need appears it is reopened as its own decision.

## What the owner has to decide

1. **Native-code mods: forbidden for good?** (Section 1. Recommended: yes.)
2. **Every mod untrusted in release builds, relaxed only in development builds?** (Section 5. Recommended: yes.)
3. **Which base-game files may a mod replace?** (Section 3. No recommendation yet; the shader case needs a look.)

## Consequences and costs

- Scripts are slower than native code and have a smaller API than a native mod would. That is the price, and the API
  has to be good enough that nobody feels they need the DLL.
- Budgets mean that a slow mod misbehaves visibly instead of making the game slow. That needs a place in the editor
  overlay (the job system's `sampleStats()` is the model).
- The fuzzing and the limits cost CI time and some rejected files from legitimate mods; the limits are per mount
  precisely so that they can be raised in one place.

## Verification plan

A claim of security comes with a test that fails when it is false, as in the rest of the project: a mod folder with a
link to a secret is mounted and the secret must not be reachable (done for junctions); a script that tries `io`,
`os`, `load`, an endless loop, an allocation bomb and a deep recursion must be stopped by the host, with the game
alive (when the runtime exists); every loader has a fuzz target with a corpus. Each is mutation-tested once: break the
guard and see the test fail.
