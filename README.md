# vulkan-voxel-engine

Personal notes — how this project is built and wired together, so future-me doesn't have to
re-derive it from the CMake files every time.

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
  use (see `.vscode/launch.json`), don't skip it or "Debug Game" won't work.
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
# Configure (first time / after adding source files or CMake changes to dependencies)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug

# Build
cmake --build build

# Run — working directory MUST be the build dir, shaders load via a relative path
cd build && ./Game.exe   # ./Game on Linux
```

Release build: `-DCMAKE_BUILD_TYPE=Release`. `RESOURCES_PATH` (see `Game/CMakeLists.txt`) switches
automatically based on that build type — no manual editing.

## How the CMake is wired together

Configure order, top to bottom:

```
CMakeLists.txt (root)
├─ find_package(Vulkan REQUIRED)      # once, before anything else — see note below
├─ add_subdirectory(Core)             → target: Core (static lib)
│   ├─ include(Dependencies.cmake)
│   │   ├─ add_subdirectory(Dependencies/glfw)             → target: glfw
│   │   ├─ add_subdirectory(Dependencies/glm)              → target: glm
│   │   ├─ add_subdirectory(Dependencies/imgui-docking)    → target: imgui
│   │   ├─ add_subdirectory(Dependencies/stb)              → target: stb
│   │   └─ add_subdirectory(Dependencies/tinyobjloader)    → target: tinyobjloader
│   └─ target_link_libraries(Core PUBLIC glfw glm imgui stb tinyobjloader Vulkan::Vulkan)
└─ add_subdirectory(Game)             → target: Game (executable), links Core
```

**Why split into `Core` + `Game`:** `Core` is meant to hold the actual engine/runtime code
(rendering, voxel logic, etc.) as a static library. `Game` is the thin executable on top —
`Main.cpp` + owning `resources/` (assets, shaders). The split exists so that, later, other
front-ends (e.g. an editor, or a headless tool) could link `Core` without dragging in `Game`.

**Why `find_package(Vulkan REQUIRED)` only lives in the root file:** a target created by
`find_package` in one directory scope is visible to every subdirectory added afterwards. Since the
root file calls it before `add_subdirectory(Core)`, `Vulkan::Vulkan` is already available inside
`Core`, `Game`, and `Core/Dependencies/imgui-docking` — calling `find_package(Vulkan)` again in
those files would be redundant (it used to be duplicated in two places; removed once I noticed).

**Dependency link graph:** `Core` links `glfw`, `glm`, `imgui`, `stb`, `tinyobjloader`,
`Vulkan::Vulkan` as `PUBLIC`, so anything linking `Core` (i.e. `Game`) automatically inherits all
of them without re-declaring `target_link_libraries`. `imgui` itself links `glfw` +
`Vulkan::Vulkan` `PUBLIC` because its Vulkan and GLFW *backends* (`imgui_impl_vulkan.cpp`,
`imgui_impl_glfw.cpp`) need those headers.

**Why `Core/Dependencies/` lives under `Core`, not the repo root:** `Core` is the only target that
actually links these libraries (`Game` gets them transitively through `Core`), so `Core/CMakeLists.txt`
does `include(Dependencies.cmake)` itself, right before defining the `Core` target — that file used
to be `Dependencies.cmake` at the repo root, included from the root `CMakeLists.txt` instead.
`include()` doesn't change the current source directory, so the `add_subdirectory(Dependencies/glfw)`
paths inside it still resolve relative to `Core/`, right where the submodules now live.

**Dependencies are git submodules, not vendored/fetched:** `glfw`, `glm`, `imgui-docking/imgui`,
`stb/stb`, and `tinyobjloader/tinyobjloader` all live under `Core/Dependencies/` as submodules (see
`.gitmodules`). GLFW ships its own CMake, so `Dependencies.cmake` just disables its
docs/tests/examples/install targets before adding it. GLM ships its own CMake too. **Dear ImGui
does not** ship a CMakeLists.txt at all — `Core/Dependencies/imgui-docking/CMakeLists.txt` is
hand-written by me to compile core ImGui plus the GLFW/Vulkan backend files as one `imgui` library
target. **stb doesn't either** (it's a grab-bag of unrelated single-header libraries with no build
system at all, and we only use one of them, `stb_image.h`) — `Core/Dependencies/stb/CMakeLists.txt`
is hand-written too, but there's nothing to actually build: it's an `INTERFACE` library that just
exposes `Core/Dependencies/stb/stb/` as an include path. **tinyobjloader ships one, but it's not
what we want** — its own `CMakeLists.txt` builds a full project (tests, examples, install rules)
for a library that's really just one header (`tiny_obj_loader.h`), so
`Core/Dependencies/tinyobjloader/CMakeLists.txt` is hand-written too, same `INTERFACE`-include-path
shape as `stb`'s. `#define STB_IMAGE_IMPLEMENTATION` and `#define TINYOBJLOADER_IMPLEMENTATION`
(each needed in exactly one `.cpp`, to pull in the actual function bodies rather than just
declarations) both live at the top of `Core/Src/Device.cpp`, since that's the only file that calls
`stb_image`/`tinyobj` functions (`Device::createTextureImage()`, `Device::loadModel()`).

I considered just vendoring `stb_image.h` directly (a single file, no submodule) instead — that's
the more common way to consume stb libraries, since they're explicitly designed to be dropped into
a project as one file. Went with the submodule route instead to keep every third-party dependency
consistent with how `glfw`/`glm`/`imgui-docking` already work, and because the whole `nothings/stb`
repo is tiny (~6 MB) so the "pulls in a lot of unrelated headers" downside barely matters. `stb` has
no tagged releases at all (no `git tag` on the upstream repo, ever) — the submodule just sits at
whatever commit was the tip of `master` when it was added, same as pinning to "latest" means for any
of the other submodules that also don't tag releases. `tinyobjloader`, unlike `stb`, does tag
releases, so it's pinned to its latest tag (`v2.0.0rc13`) instead of a `master` tip.

**Shader build step (`Game/CMakeLists.txt`):** the Slang shaders
(`Game/Resources/Shaders/`: `scene.slang`, `shadow.slang` and `lines.slang`, which all `#include` the shared
`common.slang`) are compiled to SPIR-V by custom commands at build time — not manually. Each runs `slangc`
(located via `VULKAN_SDK`) targeting `spirv_1_4+spvRayQueryKHR`, outputting one module per file to
`<build-dir>/Shaders/<name>.spv`. That's why the app has to run with the build dir as its working
directory: it loads the shaders from the relative directory `"Shaders"`.

**Texture copy step (`Game/CMakeLists.txt`):** textures under `Game/Resources/Textures/` get a
plain `add_custom_command` copy (no compilation, unlike shaders) to `<build-dir>/textures/` at
build time, same relative-path-from-the-build-dir reasoning as the shader step. Currently just
`texture.jpg` (the tutorial's own CC0 sample image), loaded via `stbi_load("textures/texture.jpg", ...)`
in `Device::createTextureImage()`.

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

- **`Core/`** — static library, engine/runtime code. Public include dir: `Core/Include`. Sources
  globbed from `Core/Src/*.cpp` (auto-picked up on reconfigure, `CONFIGURE_DEPENDS`). Also owns
  `Core/Dependencies/` (git submodules) and `Core/Dependencies.cmake` (wires them up), since `Core`
  is what links them.
- **`Game/`** — executable. Sources globbed from `Game/Src/*.cpp`. Owns `Game/Resources/`.

See `CLAUDE.md` for the same info trimmed down for Claude Code's context.
