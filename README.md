# vulkan-voxel-engine

Personal notes — how this project is built and wired together, so future-me doesn't have to
re-derive it from the CMake files every time.

## What this is

An engine for **planetary-scale voxel worlds**: seamless travel from orbit to the ground and from
planet to planet, all of it editable, with an in-engine editor, live reload, multithreading and
modding. The scope, the decisions and the phases are in [`Docs/ENGINE_PLAN.md`](Docs/ENGINE_PLAN.md).

What's in the repository right now is the build scaffold (a `Core` static library, a `Game`
executable and the third-party dependencies wired up) and the first pieces of engine code: the
entity-component registry in `Core/Include/ECS/` (components can also be found by name, a world saves to and loads from
a JSON snapshot, and a command buffer applies changes after a system's loop), the event bus in `Core/Include/Events/`, the
resource cache in `Core/Include/Resources/`, the job system in `Core/Include/Jobs/` and the virtual
file system (the game's files as layers, where a mod's folder goes on top of the base game's) in
`Core/Include/VFS/`, and the math layer (hashing, random numbers, exact functions and noise that give the
same bits on every machine) in `Core/Include/Math/`, and the assertions (`ENGINE_ASSERT`, `ENGINE_CHECK`, with stack
traces), the log (channels, sinks, a file per run, a way in for the Vulkan validation layer) and the crash handler (a
report folder with the stack and the last log lines, and on Windows a small minidump) in `Core/Include/Assert/`,
`Core/Include/Logging/` and `Core/Include/Crash/`, and the description and serialization of data (a struct says what it
is made of with a few macros, and is written to and read from JSON with comments, with versions, old names and
migrations, one field reached by a path for the editor's undo, and a JSON Schema written out of it) in
`Core/Include/Serialization/`, and the engine's settings (named, typed cvars in layers, with ranges,
restart-only values, a file format, a command-line form and a text console) in `Core/Include/Cvar/`, and the profiler (CPU zones recorded per thread, a text summary and a Chrome trace that
Perfetto opens) in `Core/Include/Profiler/`, and memory (tracked categories that count what goes through them, with an
exact limit for what a mod may hold and a soft budget for the engine's own, and a linear arena with a scratch arena for
each thread) in `Core/Include/Memory/`, and the asset database (importers chosen by file name, settings in a sidecar
file, a cooked cache that a start with nothing changed reuses without reading a source, background re-import when a
file changes, the last good result kept when an edit is broken, and the resource cache reloading its data in place when
its file changes) in `Core/Include/Assets/`, and the headless
application skeleton that starts these pieces in order (log, crash handler, cvars and their files, job system, base game,
the asset database and mods on the file system, a console) in `Core/Include/App/`, with their tests in `Tests/`. `Game` is a headless
`main` for now: `Game --help` lists its options and `Game --console` reads commands from standard input. The first spike, S3 (`Spikes/S3/`, off by default), measured how the job
system scales and checked that generation and meshing give the same hashes at any thread count; CI runs it with the hashes
pinned, on Windows and on Linux.

## Branches

| Branch | What it is |
|---|---|
| `development` | Where the engine is built. Starts at the "Initial project scaffold" commit. |
| `vibe-coded` | The previous project, a voxel factory game. Reference implementation: its algorithms get ported, its measurements are the baseline. Read it with `git show vibe-coded:<path>`. |
| `tutorial` | The classic Vulkan tutorial, complete. |
| `master` | Reset to a root scaffold commit of its own. |

Each branch has its own dependencies (zstd, the upscalers' SDKs and tinyobjloader are only in
`vibe-coded`), so a build folder belongs to one branch, and going back to `vibe-coded` needs
`git submodule update --init --recursive`.

## Prerequisites

- [Vulkan SDK](https://vulkan.lunarg.com/), installed with `VULKAN_SDK` set (used both by
  `find_package(Vulkan)` and to locate `slangc` for shader compilation).
- [MSYS2](https://www.msys2.org/), `ucrt64` environment, with:
  ```sh
  pacman -S mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-clang-tools-extra \
            mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-gdb mingw-w64-ucrt-x86_64-lldb
  ```
  `clang` is the compiler, `clang-tools-extra` gives `clangd` for IDE support, `ninja` the
  generator, and `gdb`/`lldb` are the debuggers — `gdb` is what VS Code's `cppdbg` launch configs
  use (see `.vscode/launch.json`), don't skip it or "Debug Game" won't work. `C:\msys64\ucrt64\bin`
  has to be on `PATH`.
- **CMake** itself is *not* an MSYS2 package here — installed standalone
  (`C:\Program Files\CMake`), separate from the MSYS2 install. Toolchain is always MSYS2 clang +
  Ninja, on both Windows and Linux — no MSVC/Visual Studio generator support.

## Getting the code

```sh
git clone --recurse-submodules <repo-url>
# or, if already cloned without --recurse-submodules:
git submodule update --init --recursive
```

## Build & run

```sh
# Configure (first time / after adding source files or CMake changes to dependencies).
# The compilers have to be named: with MSYS2 the default cc/c++ are GCC, not clang.
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++

# Build
cmake --build build

# Test: every test is in one executable (Tests/), registered with CTest
ctest --test-dir build --output-on-failure

# Run from build/Game: the build puts the compiled shaders there (Shaders/slang.spv)
cd build/Game && ./Game.exe   # ./Game on Linux
```

Release build: `-DCMAKE_BUILD_TYPE=Release`. `RESOURCES_PATH` (see `Game/CMakeLists.txt`) switches
automatically based on that build type — no manual editing. The spikes (throwaway programs that each answer one question of the
plan) are off by default: `-DENGINE_BUILD_SPIKES=ON`, then `build/Spikes/S3/spike_s3`; CI turns them on for the two tests that pin S3's hashes
(`ctest -L golden`).

The code so far (the ECS registry, the event bus, the resource cache, the job system, the virtual
file system, the math layer, the assertions, the log, the crash handler, the serialization layer, apart from its
one header `GlmTypes.hpp`, which describes glm's vectors, the cvars, the profiler, the memory layer and the asset database) uses none of the third-party libraries. Their wiring was checked with a throwaway program that used all five (glm,
glfw, imgui, stb_image, tinygltf), built and run, then removed.

**Tests** are in `Tests/`: one executable, `CoreTests`, written with [doctest](https://github.com/doctest/doctest)
(a submodule under `Tests/Dependencies/`; `CHECK(...)` stays active in Release) and registered with CTest as one entry
per test, each with its own timeout. The sanitizers are not available on this MSYS2 clang install (their runtime
libraries are missing), so the tests lean on live-instance counters and on checking against a plain model here, and the
sanitizers (ThreadSanitizer, AddressSanitizer, UBSan) run in CI on Linux. CLAUDE.md has the testing policy.

**CI** is a GitHub Actions workflow (`.github/workflows/ci.yml`) that builds and tests on Windows and Linux, and runs
the tests under the sanitizers on Linux. It runs only when something is merged into `master`, not on every push.
It ran for the first time on 2026-10-19, on a throwaway branch, and passed all six jobs.

## How the CMake is wired together

Configure order, top to bottom:

```
CMakeLists.txt (root)
├─ find_package(Vulkan REQUIRED)      # once, before anything else — see note below
├─ add_library(EngineWarnings INTERFACE)   # -Wall -Wextra -Wpedantic -Wshadow, for our own targets
├─ add_subdirectory(Core)             → target: Core (static lib)
│   ├─ include(Dependencies.cmake)
│   │   ├─ add_subdirectory(Dependencies/glfw SYSTEM)             → target: glfw
│   │   ├─ add_subdirectory(Dependencies/glm SYSTEM)              → target: glm
│   │   ├─ add_subdirectory(Dependencies/imgui-docking SYSTEM)    → target: imgui
│   │   ├─ add_subdirectory(Dependencies/stb SYSTEM)              → target: stb
│   │   └─ add_subdirectory(Dependencies/tinygltf SYSTEM)         → target: tinygltf
│   ├─ target_link_libraries(Core PUBLIC glfw glm imgui stb Vulkan::Vulkan)
│   └─ target_link_libraries(Core PRIVATE tinygltf EngineWarnings)
└─ add_subdirectory(Game)             → target: Game (executable), links Core
```

**Why split into `Core` + `Game`:** `Core` is meant to hold the actual engine/runtime code
(rendering, the world, simulation, etc.) as a static library. `Game` is the thin executable on top —
`Game/Src/main.cpp` (an empty `main` for now) and `Resources/` (assets, shaders). The split exists so that other front-ends (the
editor, a headless tool, a test) can link `Core` without dragging in `Game`. The plan splits the
engine into layers (L0 to L5); how they map onto libraries is not decided yet.

**Why `find_package(Vulkan REQUIRED)` only lives in the root file:** a target created by
`find_package` in one directory scope is visible to every subdirectory added afterwards. Since the
root file calls it before `add_subdirectory(Core)`, `Vulkan::Vulkan` is already available inside
`Core`, `Game`, and `Core/Dependencies/imgui-docking` — calling `find_package(Vulkan)` again in
those files would be redundant.

**Warnings:** `-Wall -Wextra -Wpedantic -Wshadow` are set on an `INTERFACE` target, `EngineWarnings`
(root `CMakeLists.txt`), that only our own targets (`Core`, `Game`, `CoreTests`) link `PRIVATE`, so the
third-party code isn't held to them and they don't spread to whatever links `Core`. The dependencies are
added with `add_subdirectory(... SYSTEM)` (`Core/Dependencies.cmake`) so that their headers are system
includes and their warnings are not ours to fix; today none of the five warns under these flags. No
`-Werror` by default: a new compiler version adding a warning shouldn't break the build on someone's machine. CI turns
it on (`-DENGINE_WARNINGS_AS_ERRORS=ON`).

**Dependency link graph:** `Core` links `glfw`, `glm`, `imgui`, `stb`, `Vulkan::Vulkan` as
`PUBLIC`, so anything linking `Core` (i.e. `Game`) automatically inherits all of them without
re-declaring `target_link_libraries`; `tinygltf` it links `PRIVATE`, since only the one `.cpp` that
loads glTF files (not written yet) includes it. `imgui` itself links `glfw` +
`Vulkan::Vulkan` `PUBLIC` because its Vulkan and GLFW *backends* (`imgui_impl_vulkan.cpp`,
`imgui_impl_glfw.cpp`) need those headers.

**Why `Core/Dependencies/` lives under `Core`, not the repo root:** `Core` is the only target that
actually links these libraries (`Game` gets them transitively through `Core`), so `Core/CMakeLists.txt`
does `include(Dependencies.cmake)` itself, right before defining the `Core` target (the file is
`Core/Dependencies.cmake`, not one at the repo root). `include()` doesn't change the current source directory, so the `add_subdirectory(Dependencies/glfw)`
paths inside it still resolve relative to `Core/`, right where the submodules live.

**Dependencies are git submodules, not vendored/fetched:**

| Library | Folder | Version |
|---|---|---|
| glfw | `Core/Dependencies/glfw` | 3.5.1 |
| glm | `Core/Dependencies/glm` | 1.0.3 |
| Dear ImGui (docking) | `Core/Dependencies/imgui-docking/imgui` | v1.93.0-docking |
| stb | `Core/Dependencies/stb/stb` | tip of master |
| tinygltf | `Core/Dependencies/tinygltf/tinygltf` | v3.0.1 |

GLFW ships its own CMake, so `Dependencies.cmake` just disables its docs/tests/examples/install
targets before adding it. GLM ships its own CMake too. **Dear ImGui does not** ship a
CMakeLists.txt at all — `Core/Dependencies/imgui-docking/CMakeLists.txt` is hand-written by me to
compile core ImGui plus the GLFW/Vulkan backend files as one `imgui` library target. **stb doesn't
either** (it's a grab-bag of unrelated single-header libraries with no build system at all, and we
only use one of them, `stb_image.h`) — `Core/Dependencies/stb/CMakeLists.txt` is hand-written too,
but there's nothing to actually build: it's an `INTERFACE` library that just exposes
`Core/Dependencies/stb/stb/` as an include path. **tinygltf ships one, but it's not what we
want** — its own `CMakeLists.txt` builds tests, a fuzzer and examples, for a library that's
really one C source file (`tiny_gltf_v3.c`, with `tiny_gltf_v3.h` and `tinygltf_json_c.h` beside
it), so `Core/Dependencies/tinygltf/CMakeLists.txt` is hand-written too: unlike `stb`'s it builds
that file as a static library (C11), with `TINYGLTF3_ENABLE_FS` on (files are read from disk
with stdio) and its own stb_image support off, so that an image comes out as encoded bytes and
the engine decodes it with the one stb_image it has. `#define STB_IMAGE_IMPLEMENTATION` (needed in
exactly one `.cpp`, to pull in the actual function bodies rather than just declarations) lives in
the `.cpp` that decodes textures, which doesn't exist yet on this branch.

I considered just vendoring `stb_image.h` directly (a single file, no submodule) instead — that's
the more common way to consume stb libraries, since they're explicitly designed to be dropped into
a project as one file. Went with the submodule route instead to keep every third-party dependency
consistent with how `glfw`/`glm`/`imgui-docking` already work, and because the whole `nothings/stb`
repo is tiny (~6 MB) so the "pulls in a lot of unrelated headers" downside barely matters. `stb` has
no tagged releases at all (no `git tag` on the upstream repo, ever) — the submodule just sits at
whatever commit was the tip of `master` when it was added, same as pinning to "latest" means for any
of the other submodules that also don't tag releases. `tinygltf`, unlike `stb`, does tag
releases, so it's pinned to the tag `v3.0.1` — version 3, the C rewrite with a plain C API (`tg3_*`
functions; version 2, a header-only C++ library with another API, is on the tag `v2.9.7`, which is
what the `vibe-coded` branch uses, so porting its loader means rewriting it for the C API) —
instead of a `master` tip. Models are glTF files; there is no OBJ loader on this branch.

**Shader build step (`Game/CMakeLists.txt`):** the Slang shader
(`Game/Resources/Shaders/shader.slang`, a single file with `vertMain`/`fragMain` entry points) is
compiled to SPIR-V by a custom command at build time — not manually. It runs `slangc` (located via
`VULKAN_SDK`) targeting `spirv_1_4+spvRayQueryKHR`, outputting to
`<build-dir>/Game/Shaders/slang.spv`, next to the executable: that is why the game is run from
`build/Game`.

The step is guarded with `if(EXISTS ...)`, and the shader doesn't exist yet, so today the build only
prints that it was skipped (without the guard ninja hard-fails the whole `Game` build over a missing
input). The plan's asset pipeline (decision A10, with hot reload) is what replaces it. Nothing
copies textures or models: there is nothing to copy yet.

## VS Code

`.vscode/launch.json` needs the **CMake Tools** and **C/C++** extensions. It has two `cppdbg`
entries, "Debug Game" and "Run Game", which are actually identical under the hood — `cppdbg` has no
per-configuration way to skip attaching `gdb`. To run *without* a debugger: select "Run Game" in
the dropdown and press **Ctrl+F5** ("Run Without Debugging"), not F5 — F5 always attaches `gdb`
regardless of which entry is selected. No `tasks.json` on purpose, kept minimal.

**`.clangd`:** headers under `Core/Include`/`Game/Include` don't get their own entry in
`compile_commands.json` — only `.cpp` files do. clangd normally guesses a header's compile flags by
finding a same-named `.cpp` file, but that heuristic assumes header and source sit in the same
directory, which they don't here (`Include/` vs `Src/`). Without a match, clangd falls back to
generic flags that don't force C++, and a bare `.h` gets parsed as C — `class` shows up as "unknown
type name". The `.clangd` file forces `-xc++ -std=gnu++26` as the fallback so that never happens,
whichever file clangd can't otherwise match.

## Project layout

- **`Docs/`** — the engine plan (`ENGINE_PLAN.md`) and, as they get written, the decision records
  (`adr/`).
- **`Core/`** — static library, engine/runtime code. Public include dir: `Core/Include`. Sources
  globbed recursively from `Core/Src/` (auto-picked up on reconfigure, `CONFIGURE_DEPENDS`) and grouped
  by subsystem like the headers (`Core/Src/<Subsystem>/X.cpp` implements `Core/Include/<Subsystem>/X.hpp`,
  and `Tests/<Subsystem>/` tests it). Also owns
  `Core/Dependencies/` (git submodules) and `Core/Dependencies.cmake` (wires them up), since `Core`
  is what links them.
- **`Game/`** — executable. Sources globbed from `Game/Src/*.cpp`. Owns `Game/Resources/`.

Plain headers + `.cpp` files, not C++20 modules: the previous project measured both (75 s vs 10 s
for a clean build) and went back. See `CLAUDE.md` for that and for how the work is done here, trimmed
down for Claude Code's context.
