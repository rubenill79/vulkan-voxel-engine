# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A CMake-based multi-platform (Windows/Linux) project scaffold for a voxel engine, split into a
`Core` library and a `Game` executable.

## Build

Toolchain is always MSYS2 with clang + Ninja (single-config generator), on both Windows and Linux —
there is no MSVC/Visual-Studio-generator support to worry about. Required MSYS2 (`ucrt64`)
packages: `mingw-w64-ucrt-x86_64-clang`, `-clang-tools-extra` (clangd), `-ninja`, `-gdb` (used by
VS Code's `cppdbg` launch configs — see below), `-lldb`. CMake itself is installed standalone
(not an MSYS2 package).

```sh
# Configure (first time / after adding source files or CMake changes to dependencies)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug

# Build
cmake --build build

# Run (working directory must be the build dir — shaders are loaded via a relative path)
cd build && ./Game.exe   # ./Game on Linux
```

Release build: `-DCMAKE_BUILD_TYPE=Release`. `RESOURCES_PATH` (see `Game/CMakeLists.txt`) switches
automatically based on `CMAKE_BUILD_TYPE`, no manual editing needed.

Requires the Vulkan SDK installed and discoverable (`VULKAN_SDK` env var), used both for
`find_package(Vulkan)` and to locate `slangc` for shader compilation.

Submodule dependencies must be checked out: `git submodule update --init --recursive`.

There are no tests or linters configured in this repo yet.

## Folder architecture

- **`Core/`**: static library with the engine/runtime code (`Core/CMakeLists.txt`). Sources are
  globbed from `Core/Src/*.cpp` (`CONFIGURE_DEPENDS`, so new files are picked up on reconfigure).
  Public include dir is `Core/Include`. Links `glfw`, `glm`, `imgui`, `stb`, `tinyobjloader`,
  `Vulkan::Vulkan` `PUBLIC`, so anything linking `Core` gets these transitively.
- **`Game/`**: the executable (`Game/CMakeLists.txt`), links `Core`. Sources globbed from
  `Game/Src/*.cpp`. Owns `Game/Resources/` (assets, shaders, textures). The Slang shader
  (`Game/Resources/Shaders/shader.slang`) gets compiled to SPIR-V at build time via `slangc`
  (found via `VULKAN_SDK`), output to `<build-dir>/Shaders/slang.spv`. Textures
  (`Game/Resources/Textures/`) get a plain copy step (no compilation) to `<build-dir>/textures/`.
- **`Core/Dependencies/`**: git submodules, wired up in `Core/Dependencies.cmake` — `glfw`
  (windowing/input), `glm` (math), `imgui-docking/imgui` (Dear ImGui, docking branch), `stb/stb`
  (`nothings/stb`, only `stb_image.h` is actually used), `tinyobjloader/tinyobjloader`
  (`tinyobjloader/tinyobjloader`, OBJ model loading). Lives under `Core/` (not the repo root)
  because `Core` is what links them. `imgui-docking/CMakeLists.txt`, `stb/CMakeLists.txt`, and
  `tinyobjloader/CMakeLists.txt` are all hand-written by us — imgui-docking's because upstream
  ships none at all, the latter two because upstream's own build (stb: none exists; tinyobjloader:
  a full project with tests/examples/install rules) isn't what we want. imgui-docking's builds core
  ImGui + the GLFW/Vulkan backends; stb's and tinyobjloader's are each just an `INTERFACE` include
  path (nothing to compile — the one `.cpp` that needs the actual `stb_image`/`tinyobj` function
  bodies defines `STB_IMAGE_IMPLEMENTATION`/`TINYOBJLOADER_IMPLEMENTATION` itself, see below).

## CMake wiring notes

- `find_package(Vulkan REQUIRED)` is called once, in the root `CMakeLists.txt`, before
  `add_subdirectory(Core)`. The resulting `Vulkan::Vulkan` target is therefore visible in every
  subdirectory added afterwards (`Core`, `Core/Dependencies/imgui-docking`, ...) without repeating
  the call — don't re-add it there.
- `Core/CMakeLists.txt` does `include(Dependencies.cmake)` before defining the `Core` target, so
  the `glfw`/`glm`/`imgui`/`stb`/`tinyobjloader` targets exist by the time `Core` links against
  them. Build order is root → `Core` (→ its own dependencies) → `Game`.
- Single-config generator (Ninja) is assumed throughout; there's no `$<CONFIG>`-subdirectory
  handling for multi-config generators (Visual Studio / Ninja Multi-Config) since they aren't used.
- `#define STB_IMAGE_IMPLEMENTATION` and `#define TINYOBJLOADER_IMPLEMENTATION` (which pull in
  `stb_image.h`'s/`tiny_obj_loader.h`'s actual function bodies, not just declarations) both live at
  the top of `Core/Src/Device.cpp` — the one `.cpp` that calls into either library
  (`Device::createTextureImage()`, `Device::loadModel()`). Only one TU in the whole program may
  define each of these, so don't add them anywhere else.

## VS Code

`.vscode/launch.json` needs the **CMake Tools** and **C/C++** extensions (uses
`${command:cmake.launchTargetPath}`/`${command:cmake.launchTargetDirectory}`, resolved to whatever
target/kit is currently selected in CMake Tools). It has two `cppdbg` entries, "Debug Game" and
"Run Game", which are structurally identical — `cppdbg` has no per-configuration way to skip
attaching `gdb`. To actually run without a debugger: select "Run Game" and press **Ctrl+F5** ("Run
Without Debugging"), not F5 (F5 always attaches `gdb`, regardless of which entry is selected).
There's deliberately no `tasks.json` — kept minimal on purpose.

A `.clangd` config at the repo root forces C++ parsing (`-xc++`) and the right standard
(`-std=gnu++26`) for any file clangd can't match to a `compile_commands.json` entry on its own.
Headers never get their own entry (only `.cpp` files do), and clangd's default heuristic for
guessing a header's flags — find a same-named `.cpp` — fails here since sources live in a separate
`Src/` tree from `Include/`. Without this, headers get misparsed as C (`class` reads as an unknown
identifier).
