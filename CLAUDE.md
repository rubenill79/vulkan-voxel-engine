# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A CMake-based multi-platform (Windows/Linux) project scaffold for a voxel engine, split into a
`Core` library and a `Game` executable.

## Working with the user on this project

The classic Vulkan tutorial (docs.vulkan.org/tutorial/latest) is complete and preserved on the
`tutorial` branch (also pushed to `origin/tutorial`) — don't rewrite that branch's history, and don't
treat its version of this file as current; it documents a workflow (fetch-and-diff chapter
attachments, verbatim comment preservation) this project has moved past. `master` was reset back to
just the root "Initial project scaffold" commit, and `development` (branched from that reset
`master`) is where active work happens now.

**What's being built:** the "Building a Simple Engine" series
(docs.vulkan.org/tutorial/latest/Building_a_Simple_Engine/), adapted toward an actual voxel engine
rather than followed as a generic rendering-engine demo. Start with the "Engine Architecture" chapter
(architectural patterns, component systems, resource management, rendering pipeline design, event
systems) to get the fundamental structure in place. Beyond that, chapter order isn't fixed — which of
Camera Transformations, Lighting & Materials, GUI, Loading Models, Subsystems, Tooling, Mobile
Development, and Advanced Topics comes next depends on what the voxel engine actually needs at the
time, not the tutorial's own ordering.

**Not a diff-and-transcribe workflow.** Unlike the classic tutorial, "Building a Simple Engine" has
no per-chapter "complete code" attachment to fetch and diff — it's architectural prose that
explicitly invites deviation ("treat the code as a starting point... even challenge some of our
design decisions"). Read a chapter for the concepts, then design and write code that actually fits a
voxel engine, rather than transcribing an example. Work from the chapter prose itself — don't fetch
the tutorial's own `attachments/simple_engine/` example codebase or Bistro test assets unless we get
stuck on something specific and need to see how they solved it.

**Plain headers + `.cpp` files, not C++20 modules.** The engine was first written as C++20 modules
(matching the tutorial's own code) and then converted back to headers (`Core/Include/Engine/*.hpp`,
`Core/Src/*.cpp`) after measuring it on this toolchain (Windows, clang 22 + libstdc++, Ninja): a clean
build took 75 s vs 10 s with headers + a precompiled header; editing one low-level module rebuilt 17
files (69 s) vs ~6 s for the equivalent header edit; every module that touched Vulkan embedded its
own ~60 MB copy of Vulkan-Hpp (839 MB of `.pcm` in total, since `import std` isn't available with
libstdc++ and the SDK's `vulkan` module needs it); and clangd memory-maps the build's `.pcm` files,
which on Windows blocks ninja from rewriting them. Don't reintroduce modules without re-measuring.

**Still true from the classic-tutorial phase:**
- User says "code it" / "write it" to trigger implementation, "commit it" to trigger a git commit —
  never write application code or commit unprompted.
- Verify with an actual `cmake --build build` — often a full `rm -rf build` reconfigure + build,
  plus running the exe to check for validation-layer errors — before claiming something works. Never
  assert success without actually testing it.
- Prefer `git commit --amend` over a new fixup commit when a fix belongs to a piece of work that's
  still effectively "in progress" from the user's perspective.
- Pure CMake/build-tooling/`.clangd`/documentation scaffolding not tied to a specific piece of engine
  work gets folded into the root "Initial project scaffold" commit — never left scattered across
  unrelated commits. The surgical procedure, used repeatedly and safely throughout the
  classic-tutorial phase: `git branch backup-before-<description>` → isolate the scaffolding diff
  (`git stash push --keep-index -u ...`, or a plain stash of everything else if nothing's staged) →
  detach HEAD to the root commit (the working-tree diff carries forward automatically) →
  `git commit --amend` → `git rebase --onto <new-root> <old-root> <branch>` to replay every later
  commit → `git stash pop` to restore other WIP → a full clean rebuild to verify → `git branch -D`
  the backup branch once verified.
- End every commit message with the `Co-Authored-By`/`Claude-Session` trailer given in the session's
  own system reminder.
- **Never force-push `master`** — a hard rule, not a judgment call, even on direct request. When the
  remote needs updating after a history rewrite, tell the user the exact command
  (`git push origin master --force-with-lease`) and let them run it themselves.
- Don't reach for an interactive clarifying-question tool on open-ended architecture-polish
  questions — state a plan or just make the reasonable call, and wait for direct correction rather
  than asking upfront. Foundational, hard-to-reverse direction calls (like the ones that shaped this
  section) are a different matter — worth actually asking about.

**Architectural principles** (from the classic-tutorial phase, still generally true — apply to
whatever class/module structure the engine ends up with):
- A resource or method belongs in whichever unit needs only its own state.
- Cross-cutting *per-frame* orchestration (drawing a frame, recording command buffers, transitioning
  resource state) stays in one clearly-designated orchestrator, not scattered across resource-owning
  units.
- Cross-cutting *setup-time* logic that needs two units' state stays with whichever one's constructor
  already receives the other as a dependency, rather than inventing a third "owner."
- A tiny helper needed identically in two unrelated places gets duplicated rather than extracted into
  a shared-utility file for just two call sites — revisit only if a third call site appears.
- C++ destroys members in reverse declaration order — member declaration order matters for correct
  teardown whenever RAII wrappers depend on each other.

## Build

Toolchain is always MSYS2 with clang + Ninja (single-config generator), on both Windows and Linux —
there is no MSVC/Visual-Studio-generator support to worry about. Required MSYS2 (`ucrt64`)
packages: `mingw-w64-ucrt-x86_64-clang`, `-clang-tools-extra` (clangd), `-ninja`, `-gdb` (used by
VS Code's `cppdbg` launch configs — see below), `-lldb`. CMake itself is installed standalone
(not an MSYS2 package).

```sh
# Configure (first time / after adding source files or CMake changes to dependencies). The compiler
# must be given explicitly: on this MSYS2 setup the default cc/c++ resolve to GCC, not clang.
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++

# Build
cmake --build build

# Run (working directory must be build/Game — shaders/textures/models are loaded via relative paths)
cd build/Game && ./Game.exe   # ./Game on Linux
```

Release build: `-DCMAKE_BUILD_TYPE=Release`. `RESOURCES_PATH` (see `Game/CMakeLists.txt`) switches
automatically based on `CMAKE_BUILD_TYPE`, no manual editing needed.

The game keeps what the menus change for the display, graphics, culling and environment (sky, clouds, water, colors) in
`settings.ini`, in the working directory (`build/Game`): plain `name = value` lines, written by the game within a second of
a change and read at startup (`Engine::applyStartupSettings()` before the engine exists, for the window's size, the
anti-aliasing and the graphics card; `Engine::loadSettings()` and `LightingController::loadSettings()` after). Delete the file to reset. The
command line still wins over it for what it can set.

Which GPU the game draws with: `graphics.gpu` in `settings.ini` (Settings > Graphics > Graphics card, used from the next start, since the device is made once with the
window) holds a GPU's name as `Device::getGpus()` lists it; empty, or a name no suitable GPU has, picks the best one (`Device::pickPhysicalDevice()`: a discrete GPU before an
integrated one, since on a laptop with two the loader lists the integrated one first); a second card of one model has ` #2` after its name, a third ` #3`, so that a name
says which card is meant. `GAME_GPU=<name>` picks a card for one run without touching the setting (`EngineConfig::gpuOverride`, read in `Main.cpp`; the settings window says so
when it is in force), which is what a test script wants. The log line `GPU: ...` at startup says which one is in use.

Requires the Vulkan SDK installed and discoverable (`VULKAN_SDK` env var), used both for
`find_package(Vulkan)` and to locate `slangc` for shader compilation.

Submodule dependencies must be checked out: `git submodule update --init --recursive`.

The first configure also downloads the upscalers' SDK files (DLSS's NGX SDK 63 MB, XeSS's library 78 MB, AMD's FidelityFX API 9 MB: pinned by commit and checked by hash, into
`Core/Dependencies/{ngx,xess,ffx}/sdk`, which git ignores; `-DENGINE_DLSS=OFF`, `-DENGINE_XESS=OFF`, `-DENGINE_FSR3=OFF` skip them, and a download that fails only drops that upscaler).

There are no tests or linters configured in this repo yet. What there is for the CPU side of the engine is `Tools/cpu_check.cpp` (not part of
the default build: `cmake --build build --target cpu_check`, then `build/Tools/cpu_check.exe [radius [repeat [x y [gen|mesh]]]]`): with no window
and no GPU it generates the terrain around a point, meshes it and runs the search of the caves' culling, and prints the CPU time of each and a hash
of the blocks, the meshes and the search results. A change that is meant to be only faster (the generator, the mesher, `Frustum`, the search) is
checked by running it before and after with the same arguments: the hashes have to be equal. It is also what to run when the game must not be
launched. (`GAME_BENCHMARK` runs the game itself on a scripted flight; with `GAME_BENCHMARK_POSE` and `GAME_BENCHMARK_FREEZE` it holds one frozen
picture, for comparing pictures pixel by pixel; see `Game/Src/Benchmark.hpp`.) `cpu_check` also prints how many triangles the chunks' shadow meshes
have next to their opaque faces.

Pictures of the game without a window on the screen (so that they can be taken while somebody else uses the machine, or by a tool): `GAME_HIDDEN=1 GAME_SCREENSHOT=file.png`
saves the picture of a frame (the swap chain image copied into a buffer, `Renderer::requestScreenshot()`; no menus unless `GAME_SCREENSHOT_UI` is set) after
`GAME_SCREENSHOT_AT` seconds of game time (20) and quits. `GAME_FACTORY_DEMO=1` builds the factory demo where the camera looks six seconds before that, and
`GAME_SCREENSHOT_POSE="x,y,z,distance,pitch,yaw"` puts the camera there three seconds before it. Give the camera a place to start from with `GAME_BENCHMARK=5` and
`GAME_BENCHMARK_POSE` (the pose run lasts 14 s times the number, so the picture has to be taken before). Run such tests from a build folder of their own (`build-shot`) when the
game may be in use, and stop only the process that was started: the user plays in `build/Game`, and a running `Game.exe` also blocks linking there.

Measuring the GPU needs the game: run `GAME_BENCHMARK=1 Game.exe` from `build/Game` (the log is in `Logs/`), and split the frames by whether the sun's shadow
pass was drawn (`shadow_meshes` > 1000 in `-frames.csv`): with `env.dayLength` at 10 the route mixes day and night frames, and the two cost very
different amounts. Two things about pictures: `display.fullscreen = true` in `settings.ini` is captured as a white screen (use windowed), and the
game's window has to be in front of the others when the screen is captured. A frozen pose (`GAME_BENCHMARK_FREEZE`) stops the performance log, so
timings need an unfrozen pose.

## Folder architecture

- **`Core/`**: static library with the engine/runtime code (`Core/CMakeLists.txt`). Sources are
  globbed from `Core/Src/*.cpp` (`CONFIGURE_DEPENDS`, so new files are picked up on reconfigure).
  Public headers live in `Core/Include/Engine/` (include dir `Core/Include`, so they're included as
  `"Engine/Window.hpp"`). Links `glfw`, `glm`, `imgui`, `stb`, `tinyobjloader`, `zstd`, `Vulkan::Vulkan`
  `PUBLIC`, so anything linking `Core` gets these transitively (`tinygltf` privately: only `GltfLoader.cpp` includes it).
- **`Game/`**: the executable (`Game/CMakeLists.txt`), links `Core`. Sources globbed from
  `Game/Src/*.cpp`. Owns `Game/Resources/` (assets, shaders, textures). The Slang shader
  (`Game/Resources/Shaders/*.slang`: `scene`, `shadow`, `lines`, `cloud`, `sky`, `wireframe` and the compute shaders `occlusion`, `cloudmap`, `airmap`, `skymap` and `cull`, sharing `common.slang`) gets compiled
  to one SPIR-V module each at build time via `slangc` (found via `VULKAN_SDK`), output to
  `<build-dir>/Game/Shaders/<name>.spv`. Textures and models
  (`Game/Resources/Textures/`, `Game/Resources/Models/`) get a plain copy step (no compilation) to
  `<build-dir>/Game/textures/` and `<build-dir>/Game/models/`. The app icon (a grass block drawn with the game's own tiles) is
  `Game/Resources/Icons/` (PNGs in several sizes, plus `game.ico`): the PNGs are copied to `<build-dir>/Game/icons/` and set as the
  window's icon at startup (`Window::setIcon()`, `EngineConfig::windowIcons`), and on Windows `Game/Resources/game.rc` builds `game.ico`
  into the executable (CMake's `RC` language, via `windres`) for Explorer and shortcuts, a second time under the name `GLFW_ICON`, which GLFW uses as its windows' class
  icon (without it a window that has no icon of its own yet shows Windows' generic one: the game's taskbar button, made while it starts up, and the ImGui windows that leave its window).
- **`Core/Dependencies/`**: git submodules, wired up in `Core/Dependencies.cmake` — `glfw`
  (windowing/input), `glm` (math), `imgui-docking/imgui` (Dear ImGui, docking branch), `stb/stb`
  (`nothings/stb`, only `stb_image.h` is actually used), `tinyobjloader/tinyobjloader`
  (`tinyobjloader/tinyobjloader`, OBJ model loading), `zstd/zstd` (Zstandard v1.5.7, compresses
  saved chunks), `tinygltf/tinygltf` (`syoyo/tinygltf`, on the tag v2.9.7, the last of version 2: the default branch is a C rewrite with another API; header-only
  `tiny_gltf.h` and its `json.hpp`, glTF loading). Lives under `Core/` (not the repo root)
  because `Core` is what links them. `imgui-docking/CMakeLists.txt`, `stb/CMakeLists.txt`,
  `tinyobjloader/CMakeLists.txt`, `tinygltf/CMakeLists.txt` and `zstd/CMakeLists.txt` are all hand-written by us —
  imgui-docking's because upstream ships none at all, the others because upstream's own build (stb:
  none exists; tinyobjloader: a full project with tests/examples/install rules; zstd: the CMake
  project lives in `build/cmake` and builds the CLI, tests and shared library too) isn't what we
  want. imgui-docking's builds core ImGui + the GLFW/Vulkan backends; stb's and tinyobjloader's are
  each just an `INTERFACE` include path (nothing to compile — the one `.cpp` that needs the actual
  `stb_image`/`tinyobj` function bodies defines `STB_IMAGE_IMPLEMENTATION`/`TINYOBJLOADER_IMPLEMENTATION`
  itself, see below); zstd's is a static library of just `lib/common`, `lib/compress` and
  `lib/decompress` (no dictionary builder, legacy formats or assembly: `ZSTD_DISABLE_ASM=1`).

- **Content** (`Game/Resources/Content/`, read by `Game/Src/Content.cpp`): blocks added without touching the code, so that adding one is a PNG tile and a few
  lines in `blocks.ini` (ids 41 to 255, explicit and never changed, since a saved world holds them); the build copies the folder to `build/Game/content`,
  the game reads it at start (mistakes are printed as `Content: ...` and the rest still loads), and the blocks come last in the Build menu. See its
  `README.md`. Models too: a glTF file in `Content/models/` is a thing that can be put anywhere (`Core/Src/GltfLoader.cpp` reads it with tinygltf, as the tutorial's "Loading glTF" chapter does, and turns what it read into a `ModelData`; `Core/Src/ModelRenderer.cpp` and `Game/Resources/Shaders/model.slang` draw it with a metallic-roughness material, lit like the world and casting a shadow;
  `Game/Src/Props.cpp` keeps the ones placed, and they are saved in a `PROP` section by the file's name). `Tools/make_sample_models.py` writes the samples (a crate, a pipe, a lamp and the factory's, in
  `Tools/factory_models.py`: beveled metal parts, from `Tools/glb.py`, with procedural PBR pictures from `Tools/surfaces.py`: painted and brushed metal with seams, rivets and chips,
  rubber with tread, brick, ore; plain Python, no libraries).
  A model with a `role` in `models.ini` (belt, machine, chest, item: `Game/Src/MachineSpec.hpp`) takes part in `Game/Src/Factory.cpp`: ports in the middle of the
  sides of its box (back, front, left, right: `in`/`out`), an output joined to the input that is at the same place and has the items going the same way, belts moving items
  (spaced 0.4 apart, backing up when blocked; several outputs are taken in turn: a splitter; several inputs: a merger; a turn is a belt whose output is at a side),
  machines working by a recipe (`recipe = 2 ore_chunk -> ingot`, `time`) or digging the blocks under them (`mines = iron_ore -> ore_chunk`, `yield`, `dig_depth`, `dig_radius`: a miner uses
  blocks of the world up, through `Factory::Ground` that `Main.cpp` gives it, and the half-dug blocks are kept in the `FACT` section), chests keeping what comes (and, with an `out`, putting it out at a `rate`); an input can take only some items (`takes_back = gear`); stepped at the engine's
  fixed rate, state kept by the props' ids and saved in a `FACT` section. Machines can burn fuel (`fuel`, `burn`: `Factory::burnFuel()`; the smelters burn coal), outputs can filter what they let out (`gives_*`: the sorter), a belt's output
  can be higher or lower than its input (`out_height`: `belt_up` and `belt_down`; the items lean with the slope), machines can draw power and generators give it through wires
  (`power`, `generates`, `reach`, `role = pole`: `Factory::linkPower()` and `shareOutPower()`, a network's machines all get the same share and work at that pace), and a machine
  can have parts that spin or slide while it works (`animate`: other models drawn by `Factory::drawParts()` from the seconds worked; the sample models' moving parts are files of
  their own made by `Tools/factory_models.py`). The README in the folder says how to add a machine. What the player carries is `Game/Src/Inventory.cpp` (saved in
  an `INVT` section); `Game/Src/InventoryWindow.cpp` has the windows (`I`: the inventory; a right click on a chest or machine, from `BuildController`: what is in it, with
  take and put buttons, through `Factory::take()`/`put()`), and taking a model away gives what it held to the inventory (`Factory::takeAll()`). A model's `cost` (`Props::costOf()`) is taken from the inventory by
  `BuildController` unless "Free building" is on (it is by default; saved with the build state). `World > Factory demo here`
  (`Game/Src/FactoryDemo.cpp`, wired in `Main.cpp`) flattens the ground where the camera looks and puts a working plant of the sample models on it.
- **PBR** (the world's surfaces are lit as materials, `Graphics > PBR materials`, `graphics.pbr` in `settings.ini`): each tile has a normal map made from its own picture (the brighter
  pixels are higher), a roughness and a metalness (`makeBlockMaterials()` in `Game/Src/Blocks.cpp`: a table for the game's own tiles, the flecks of ore metal or glossy), in a
  second texture bound beside the tiles (`Material`'s `numbers`, binding 1 of set 1). `scene.slang` works the sun's GGX shine and the sky's mirror image out per pixel (the
  BRDF functions in `common.slang`, shared with `model.slang`), from the face's direction (3 bits of the vertex flags) and the normal map's frame (from derivatives, as for a model);
  wet ground gets smooth, snow hides the shine; diffuse light is what is not mirrored (kD = (1 - F)(1 - metallic), and the sky's share by the split-sum reflectance), highlights get a
  soft knee (`softClip`) instead of a hard cut, a normal-mapped pixel that changes fast gets rougher (`specularAntialiasing`), and the normal map's frame comes from both
  derivatives (`normalMapFrame`: a mirrored picture still bends right). There is no tone mapping on purpose: the sky, the clouds, the water and the world's own colors are
  graded for the display, and the swap chain is sRGB (the hardware makes the gamma curve: nothing in the shaders does). It fades out between 90 and 150 blocks from the camera, where the relief is smaller than a pixel (that is why it costs next to
  nothing in a far view: within the noise far away). Not on water, ice, plants, or in the water's reflections. The sky a surface mirrors (`environmentAt()`) and the ambient light it is
  lit by (`skyAmbient()`) are read from two small cube maps that are baked once a frame (`Core/Src/SkyMap.cpp`, `skymap.slang`, bindings 5 and 8 of the global set) and not
  worked out in the world's shader: the gradient and the glows are a dozen powers and exponentials, and since a branch that is not taken still costs the shader its registers,
  nothing short of taking the code out of it helped (the near view's chunk pass: 0.59 ms with PBR on, 0.29 with it off, 0.46 with the baked sky). The sky cube (32 texels a face)
  holds the sky and the ground as they are in its first level and, in the levels after it (5 in all: roughness 0, 0.25 ... 1), the same blurred by the GGX lobe of a rougher and
  rougher surface (64 samples each, from the sky's formulas; no sun disc, moon, stars or clouds: the sun's shine is its own analytic term), so one fetch gives what a surface of any
  roughness mirrors. The bake is two compute passes: `skyBakeMain` for the first level (a thread a texel) and `skyFilterMain` for the others and the irradiance (a group of 64 threads
  a texel, one sample each, added up in the group: with one thread doing its 64 to 384 samples one after another the pass cost 0.18 ms, a long wait on one thread; in groups it costs nothing you can see). The irradiance cube (8 a face) holds how much light the sky and the ground give a surface facing each way as a share of the average over all directions, with half
  of how far its color is from gray kept: `skyAmbient(N)` is `globals.ambientColor` times it, so the lighting controller still sets how bright the ambient light is and its tint, and
  the surface gets more from the sky above, the horizon's warmth from the side at sunset and less from below (the flat terrain without PBR, and the water, keep the same ambient light
  everywhere). The sparkle of a far tile is met by making it rougher by the picture's detail level (`CalculateLevelOfDetail`), which is cheaper than the normal's derivatives
  (`specularAntialiasing` is still the models').
- **Lamps** (point lights): a model with `light = r g b` in `models.ini` (and `light_intensity`, `light_radius`, `light_offset`: the sample `lamp`) gives a light that `Props::draw()` hands
  to the renderer every frame (`Renderer::addPointLight()`, like `drawModel()`). The renderer keeps the 32 that reach farthest toward the camera (`MAX_POINT_LIGHTS`), nearest first, in the
  global uniforms (`lightParams`, `lightPositions`, `lightColors`), and `lampLight()` in `common.slang` adds each one's light to the world's opaque surfaces and to the models: scattered
  (times the surface's color and the baked occlusion) and, for the surfaces lit as materials and the models, the GGX shine; the falloff is the inverse square of the distance plus a
  block, brought to nothing at the radius by a window, so there is no edge. The terrain without PBR takes the diffuse part only. With `RayTracingOptions::lightShadows` (`rt.lightShadows`,
  the Ray tracing tab; off by default like the other ray options) the nearest `MAX_LAMP_SHADOWS` (4) cast shadows: a ray from the surface to the lamp (stopping 0.35 short of it, so that
  the lamp's own bulb does not shadow what it lights), against the chunks and models within `LAMP_SHADOW_REACH` (96 blocks) of the camera, which the world marks `DrawItem::traced` like
  the reflections' (`Renderer::getTracedSurfaceDistance()`), under the mask `RT_MASK_SHADOW`. Without it the light goes through walls. The code of the lamps costs the scene's
  fragment shader registers (so how many pixels it works on at once) even where it is never run: with it in, the near view's chunk pass went from 0.55 to 0.70 ms with no lamp
  anywhere. So `scene.slang` has a specialization constant, `LAMPS_ENABLED` (constant 0), and `Pipeline` makes the opaque and the dissolving pipelines twice, with the lamps' code and
  without (`getPipeline(lamps)`); `Renderer` binds the ones with the lamps only in the frames that have a lamp (`lampsActive`), so a world without lamps costs what it did (the
  models' shader has the lamps' code always: it is a few pixels). With four lamps near, the factory demo view costs the same as without them (2.92 ms of GPU time at 2560x1331, 8x
  MSAA); ray traced shadows for them add 0.2 to 0.4 ms (the structure, and four more rays in the chunks' pass).
- **Ray tracing** (`VK_KHR_acceleration_structure` and `VK_KHR_ray_query`, used when the GPU has them and `GAME_NO_RT` is not set: `Device::supportsRayTracing()`; nothing needs
  them): there is no ray tracing pipeline (no shader binding table): the shaders that already draw the scene trace ray queries, as the tutorial's ray tracing course does.
  `Core/Src/RayTracing.cpp` keeps a bottom level structure for every mesh in range that casts a shadow (the chunks' merged shadow meshes, built straight from the mesh pool's
  pages, whose buffers have device addresses: their 16-bit positions are read as snorm and the instance's transform scales them back, so no geometry is copied;
  `MeshRange::serial` says which mesh a structure is for, since a pool range is given out again) and for every model (once). It builds the missing ones nearest first within
  a budget per frame (64 structures, 400000 triangles, and about 2 ms of CPU spent making them, not counting the walk through the candidates: making one costs the driver tens of microseconds, so the reflections, which put every chunk's opaque meshes in range in it, stalled the recording of the frame for 11 or 12 ms while new land came in range; `RayTracing::setBuildCpuBudget()`, `rt.buildBudgetMs` in `settings.ini`, the Ray tracing tab's "Structures" slider; 0 is no limit), and `rt_cpu_ms`/`rt_build_ms` in the log say what it costs), drops those that are not asked for for a while, and rebuilds the top level structure every frame (one for each frame slot, made once for 32768 instances,
  so that the descriptor sets name it for good; binding 6, and the table of what the instances are made of at binding 7). `RayTracingOptions` (`Renderer::setRayTracing()`,
  `rt.*` in `settings.ini`, the settings window's tab) switches on ray traced sun shadows: the shadow pass is not drawn then (its map is only put in the layout the
  descriptors say, and `shadowParams.w` is 0), and `tracedSunVisibility()` in `common.slang` shoots rays from the surface (moved out along its normal) to the sun's disc: one ray
  to a place of it that differs from pixel to pixel (a dithered soft edge), or two, or a middle ray and two probes and, only for a pixel at the edge of a shadow, up to N
  (smoothest, and dearest: a pixel at an edge holds up the ones it is shaded with); one ray beyond 160 blocks. The same function serves the models (`model.slang`) and the
  shafts of light (`sunReaching()`, in the compute pass of `airmap.slang`). The casters are the ones the shadow map's culling already chooses (the sun's frustum and the outline of
  what is seen: `DRAW_SHADOW`), limited to `RayTracingOptions::distance`; the culling that uses last frames' shadow map is switched off meanwhile (`OcclusionBuffer::invalidate()`).
  The ray queries cost registers even where they are not used, so the scene's, the models' and the air's shaders are built twice (`-DRAY_TRACING`: `scene_rt.spv`,
  `model_rt.spv`, `airmap_rt.spv`) and the pipelines are made again (`Renderer::rebuildPipelines()`) when traced shadows or reflections are switched on or off. Measured (2560x1331,
  8x MSAA, RTX 3060 Ti): one hard ray costs what the shadow pass did (near view 0.47 ms of shadow pass against 0.09 for the structures and 0.35 for the ray; far view, 300 blocks:
  +1 ms), and each ray after the first about as much again (0.75 ms near), which is why the default is two.
  `RayTracingOptions::reflections` (off by default; with it off, or without ray queries, the water is what it always was: the planar mirror pass) makes the water and the ice mirror
  the world by rays instead: the world marks the opaque faces of every chunk within `reflectionDistance` of the eye as `DrawItem::traced` (whether the camera sees them or not: a
  reflection shows what is behind it too), they go into the same structure under the instance mask bit `RT_MASK_REFLECTION` (the shadow rays use `RT_MASK_SHADOW`; when the shadows
  are not traced the same faces carry both bits, so that what a reflection shows is shadowed), and `traceSurface()` in `scene.slang` finds the nearest one and shades it as the
  world is shaded: the triangle's three 16-byte vertices are read through the addresses of the instance table (binding 7: texture coordinates, tint, tile, normal, occlusion), the
  tile is sampled at a detail level from the distance, the sun gets a shadow ray of its own up to 160 blocks. A model is its average color (`Model::getAverageColor()`); what
  the ray does not reach shows the sky and the clouds, and the last 40% of its reach fades into them. No pass draws the world again for the water then
  (`Renderer::isTracingReflections()` empties the mirrors of the frame): at the lake view (one height of water in view, 2560x1331, 8x MSAA) 4.1 ms of GPU time against 4.7-4.8 with the
  mirror pass, and with three heights the saving is bigger. The price is range: nothing beyond `reflectionDistance` (256 blocks by default) is mirrored, where the planar picture
  has the far terrain too. Ice is the same with the ray turned a little by a noise that differs from pixel to pixel (its frosted blur).
- **Ray tracing's CPU and memory cost** (2026-10-11, RTX 3050 Ti laptop): with reflections traced, `RayTracing::record()` used to sort every candidate (30k+ chunk meshes within
  `reflectionDistance`) and look each up in a node based map every frame (4 to 7 ms of CPU, plus the world making and the renderer going through 30k+ items that are not drawn).
  Now (1) the structures of meshes are found by serial in one flat open-addressing table (`RayTracing::meshTable`, read ahead with a prefetch; only the meshes without a structure
  are sorted, and only the nearest few hundred of them), the instances are made in the CPU's memory and copied whole, and the sweep that drops unused structures looks at an eighth
  of the table a frame; (2) the list of meshes is kept from frame to frame while the eye stays in one chunk-sized cell, no chunk within its reach changes (`World::setMeshes()` makes the list out of date only for a
  chunk that is within the reach: what streams in at the edge of the world does not) and the
  shadows are not traced: the world gives no traced items then (`World::isTracedSetKept()`; the list is made for the cell's middle and a reach 14 blocks longer, so it holds for
  any eye in the cell; `Renderer::setTracedSetKept()`, `RayTracing::beginFrame(..., keepMeshes)`; the renderer tells the world when a list was built or was missing, so a skipped
  frame cannot leave it believing in a list that is not there; `GAME_NO_RT_KEEP=1` gives the list every frame, to compare: the pictures differ by 0.01% of the pixels by more than 2);
  (3) the structures' memory is limited (`RayTracing::setMemoryBudget()`, `rt.memoryMegabytes`, the Ray tracing tab's "Memory for structures"; automatic is an eighth of the biggest
  device heap): the reflections' structures took 0.8 to 1 GB on the 4 GB laptop and the game died with `ErrorOutOfDeviceMemory`; what does not fit waits, nearest first, and near the
  limit the structures nobody asks for are dropped after 8 frames, not 120; (4) a mesh's structure is built with `eAllowCompaction`, the size it comes to compacted is asked for
  (`vkCmdWriteAccelerationStructuresPropertiesKHR`, one query pool for each frame slot, 256 queries) and read when the slot is used again, and a structure that comes to fewer units
  is copied into a place of that size (`RayTracing::compact()`, `vkCmdCopyAccelerationStructureKHR` in compact mode); the table and the kept list's instances are pointed at the
  copy (`stagedPlaces`), the old one is retired like a dropped one (the frames in flight may still trace it). It about halves them: the same flight holds 32768 instances (the
  top level structure's limit) in 220 to 400 MB, where the 519 MB budget left 15 to 25k meshes waiting. Measured (benchmark
  route at half length, 1920x1009, 8x MSAA, view 64, reflections only): low flight 12.7 -> 8.6 ms a frame with a 519 MB budget (RT off: 6.3), `rt_cpu_ms` 3.2 -> 2.0; with the
  compaction 7.7 ms, nothing waiting for memory.
  Also found with it: the occlusion and shadow reducers' pictures (and the GPU draws' counters) were read by the CPU from write-combined memory, 2 to 5 ms a frame, and 18 ms when the
  laptop was in its slow state; they are cached memory now (`HOST_READBACK`, `Buffer` falls back if the device has no such type): 0.1 ms.
- **The CPU's heat with the rays traced** (2026-10-12; `Tools/sampler.cpp` + `Tools/profile_report.py`, `GAME_CHECK_ITEMS`, `GAME_NO_CULL_FAST`, `GAME_NO_RT_KEEP`): the game was reported to make
  the CPU hotter than it should. Measured with the settings in use (1920x1009, DLSS 50%, RT shadows + reflections + lamps at 1024 blocks, 144 FPS cap, Mailbox, the performance windows on,
  still pose over the terrain (the factory demo was not in it: `GAME_FACTORY_DEMO` only built it for a picture then), 114 FPS and GPU bound at 8.6 ms): the main thread 80% of a core, the workers 1.2 cores, the whole process 2.5 cores. `sampler` (suspends each thread of a
  running process a few hundred times a second and writes where it was; `profile_report.py` adds it up by thread, module and function, with the game's symbols from `nm`) said where:
  tens of thousands of `DrawItem`s per frame (a matrix, a material, a dozen fields: 144 bytes) that are not drawn, made in fresh memory (the slices of the cull were new vectors each frame:
  allocation and page faults), copied together by `World::appendDrawItems()`, gone through for placements by `Renderer::buildDraws()` and copied again into `RayTracing`'s candidates; and
  `ImGui_ImplGlfw_NewFrame()` setting `GLFW_MOUSE_PASSTHROUGH` of every window every frame, which GLFW answers with `GetWindowLong`, `GetLayeredWindowAttributes`, `SetWindowLong` and
  `SetLayeredWindowAttributes` (a tenth of the main thread's busy time). What was done, each checked to give the same pictures or the same lists: (1) a chunk the GPU draws that has nothing
  else to draw is asked only whether it casts into the sun's rays and whether other rays hit it (`CullContext::fastRays`: no camera frustum, caves' search, occlusion picture, mirrors,
  fading or water); `GAME_CHECK_ITEMS=1` culls again by the full path every 120 frames and compares the items field by field (28 comparisons over a load, 0 differ),
  `GAME_NO_CULL_FAST=1` uses the full path; (2) those meshes are `RayItem` records (56 bytes, `Renderer::setRayItems()`, `RayTracing::addMeshAt()`) in a list of their own; the cull's slices
  are kept from frame to frame with the room their lists grew to (a static pool: late workers of an old job never touch them, since a job only touches a range it took); (3)
  `Core/Dependencies/imgui-docking/glfw_attrib_cache.{h,cpp}` (force-included into `imgui_impl_glfw.cpp` only, so the submodule is untouched) passes on a window attribute only when it
  changes; (4) the sun's shadows' casters are kept from frame to frame like the reflections' meshes (`CasterRegion`, `World::pendingRegion` / `confirmedRegion`): a frame makes the list from
  what the sun's frustum and outline let through with a margin of 24 blocks (and from the middle of the eye's cell, with a reach longer by the cell's half diagonal), and the next frames
  keep it while the same cell, epoch and settings hold and `CasterRegion::holds()` (geometry: the part of the new frame's prism that lies in its frustum, made as lenient as the box
  tests are, inside the kept region made larger by the margin) says that everything the new frame lets through is in it; a chunk's mesh changing within the reach, a chunk the GPU's
  table does not hold, or an entity that casts a shadow (`World::setRayKeepAllowed()`) make it be made again; `GAME_CHECK_ITEMS=1` also tests every kept frame against the exact casters
  (4000 kept frames over a benchmark flight: 0 missing), `GAME_NO_RT_KEEP=1` gives the list every frame. Measured: still pose over the terrain, 114 -> 119 FPS (the GPU's time is the
  same, the CPU side waits less), the main thread 80 -> 26% of a core, the workers 12.3 -> 5% each, the whole process 2.5 -> 1.1 cores, the CPU side of the frame 7.1 -> 2.2 ms; the benchmark
  flight at half length (a fast fly, the list is made again every other frame): main thread 79 -> 67%, the process 2.2 -> 2.0 cores. The frame limiter (`FrameLimiter`) slept to
  1.5 ms before the frame was due and then looked at the clock: at 144 a second a core spinning for a fifth of every frame. A high resolution timer wakes 200 to 500 microseconds late
  (900 in ninety-nine of a hundred: measured), so the stretch follows how late the sleeps have been (250 to 1500 microseconds); with the rays off and a light scene at the 144 cap the
  main thread went 46 -> 24% of a core and the process 115 -> 50% (the same 143.5 FPS). A window that is not in front (or is minimized) draws 20 frames a second at most
  (`display.backgroundThrottle`, Settings > Display > In the background; not under `GAME_BENCHMARK`, `GAME_SCREENSHOT`, `GAME_HIDDEN` or `GAME_TEST_CHANGES`). The GPU's side, the same
  day: the top level structure (32768 instances) took 1.9 to 2.1 ms of an 8.7 ms frame, built whole every frame (`gpu_shadow_ms` is that build while the shadows are traced). Each frame
  slot now remembers what its structure was built from (`RayTracing::listVersion`, which changes when the list's instances do, and a hash of the models' instances after it): the same
  list and models do nothing (no copy, no build: `rt_tlas` 0 in the log), the same list with models that moved copies only the models and refits it in place (`rt_tlas` 1: it is
  built with `eAllowUpdate`), anything else builds it whole (2). `GAME_NO_TLAS_SKIP=1` builds it whole every frame, `GAME_TLAS_REFIT=1` refits whenever the list is the same (to check
  the refit with the layers: none of their messages came of it). The models are padded with inactive instances (no structure) to a multiple of 32, because a refit needs the same number
  of instances and the items on the belts, which are models, come and go: in the built factory demo that took the whole builds from 14% of the frames to 1.5% (the others: a refit,
  or nothing), the structure's time 1.8 -> 0.95 ms and the GPU's busy time 6.9 -> 6.6 ms. Measured at a fixed 50% scale: the GPU's busy time 8.67 -> 7.87 ms (the scene pass reads 1.1 ms longer without the build in front
  of it: not all of the 2.1 ms is gained, and why was not looked into), 114 -> 125 FPS; with dynamic resolution on the frames go to a higher render scale instead. Not done:
  `RayTracing::record()` still copies and selects the nearest 32768 of the list in a frame that makes it, and the driver's own threads (about a third of a core) are the GPU's
  command volume. Dynamic resolution spends every spare millisecond: with the convolutional network the frame is 2.6 ms of GPU work at 50%, and the scale went up to 100% to fill
  the 144 FPS budget (6.8 ms: 94% busy, 139 FPS). `graphics.dynamicMaxScale` (Settings > Graphics > Highest scale, the start is 1) limits how far it goes up: at 50% the same frames
  were 2.8 ms (40% busy) at 144 FPS. That setting and the DLSS model are the two things that decide how hot the GPU is.
- **The main thread under a moving camera** (2026-10-13; `Tools/threadcycles.cpp`, `Tools/profile_report.py`, `Frustum::contains()`, `ChunkVisibility::search(..., margin)`, `GAME_NO_RT_LAZY`,
  `GAME_NO_COMPACT_DEFER`, `GAME_SEARCH_MARGIN`): "the main thread is at 100% in the Threads window" was looked at with the benchmark flight (borderless, no frame limit,
  DLSS 65%, rays traced to 1024 blocks, the performance windows on). What it was not: the fence wait (`vkWaitForFences` costs no processor time here: 4 ms a call, 0.01 ms of CPU; measured around the
  calls), the Threads window's counting (`GetThreadTimes` says 98.5% and the exact cycle counts 99.3%: `threadcycles`), nor a spin in the driver. A still camera over the factory demo is 25 to 35% of a core;
  the run of the flight over the land was 85 to 100% (CPU bound at 9 to 10 ms a frame). (A windowed run with a hidden window misleads: ImGui then puts its windows, the dockspace's
  too, in platform windows of their own, 5 ms of every frame go to `ImGui::RenderPlatformWindowsDefault` and the main thread reads 98%: the runs here are borderless, where the
  windows cannot leave the game's. With no frame limit, `display.frameLimit = 0`, nothing paces the loop but the GPU.) What it was: serial work on the main thread that a moving camera makes every frame. (1) The list of meshes the rays' structures hold was made again in 85 to 98% of the
  frames of the flight: a chunk that streams in or goes out at the edge of the world made it out of date (a few a frame, within the reach of the rays: 1024 blocks is the whole loaded world),
  which costs the world's culling 30 thousand items, the renderer a pass over them and `RayTracing::record()` the selection of the nearest 32768 (2 to 2.5 ms of the main thread, and the top level structure built whole).
  Now a chunk that has nothing to draw and had nothing (air: most of what streams in) changes nothing, one beyond the farthest mesh of a list that was cut to what fits is not in it (`RayTracing::getListReach2()`),
  and one far from the eye across the ground (more than 128 blocks) that comes or goes only marks the list stale: it is made again when it has been stale for 100 ms or the eye leaves its cell
  (`World::setMeshes()`, `staleList`; `GAME_NO_RT_LAZY=1` makes every change count at once). The list was made in 9% of the frames of the flight then instead of 90%. (2) Pointing the instances at the
  compacted copies of the structures changed the top level structure (built whole) in every frame that built some: the copies are made when the list is made again, or after 30 frames, or when memory is
  short (`RayTracing::compact()`; `GAME_NO_COMPACT_DEFER=1` makes them at once), and a frame that keeps the list and has no new model builds nothing (`rt_tlas` 0). (3) The caves' search
  (`ChunkVisibility::search()`, a fifth to a third of what was left) was made whole in every frame that the camera moved: now it is made for the camera's frustum with its planes moved out by a margin
  (16 blocks; `Frustum::widened()`, `GAME_SEARCH_MARGIN`), kept while the camera's frustum is inside that one (`Frustum::contains()`: the corners of its pyramid, cut at the grid's reach, are inside every
  plane) and the viewer's chunk is the same, and what changes in the grid is not a reason to search again unless the search was in it: a chunk that came (it has no stamp of the search) is searched into
  from the chunks next to it that the search went into (`ChunkVisibility::extend()`: their regions are stepped again, which changes nothing but the way into the new chunk, and the search goes on from there),
  a chunk whose regions were not known and now are only has all its regions marked reached (what is found beyond it can only be less than what the search found: more is drawn for a while, never less),
  and a chunk that the search went into and that goes or changes otherwise makes it be made again. The results are a superset of the exact search's, only for chunks that the camera's own frustum test
  then keeps or throws out as before (that test is made when a chunk is drawn). `log: search` is 0 none, 1 whole, 2 added to, 3 kept; `rt_list` is 1 when the list was made. Checked: `cpu_check` (the
  exact search's hashes are what they were, and "incremental search: ok": 2153 chunks taken away and brought back for each of five cameras give the same as a search made whole, ones that come with
  unknown regions and are refined give a superset, a camera moved by 3 blocks and 0.4 degrees keeps the search and holds all the exact one finds for a frustum 3 blocks smaller), `GAME_CHECK_ITEMS=1`
  (every 120 frames the kept search against one made now from nothing for the frustum a little smaller: 0 lacking over a flight; 0 items differ; 0 casters missing), `GAME_GPU_DRAW_CHECK=1` (the
  borderline commands it always has), the validation layers (a pose over the factory demo and a flight: only the known swap chain semaphore messages), pictures of a frozen pose with and without
  the three (0.00% of the pixels differ at the overhead pose, 0.09% by more than 2 at the factory one). Measured (the benchmark flight at half length, borderless, no limit, RTX 3050 Ti laptop):
  134.1 -> 157.9 FPS, the main thread's work 5.75 -> 3.38 ms a frame (culling 1.93 -> 0.85, recording 1.85 -> 1.0), the main thread 78% -> 53% of a core, the process 2.21 -> 1.86 cores, the
  frames of the run over the land (15 to 42 s) 8.97 -> 4.5 ms of work (9.3 -> 7.2 ms a frame: GPU bound then). `GAME_FACTORY_DEMO_COPIES=36` (that many more of the factory demo, 40 blocks apart, built with the first: about 2900 models) at a still pose: the main thread 38% of a core, GPU bound at 8.6 ms.
  Two more things found on the way, both older than this: (4) the walk that drops the structures nobody asked for (an eighth of the table a frame) ran before the list was gone through, so after
  a hundred frames or more of a kept list (the camera still: a second at a high frame rate) the first frame that made the list again dropped an eighth of the structures that
  it holds, which were then built again at 64 a frame (thousands: a part of the shadows and reflections left out, and the builds' CPU time, for a second or two after the camera
  moved); the walk is made after the list has marked what it holds (`RayTracing::record()`: `rt_waiting` 5370 -> 2310 in the first second of the flight's motion). (5) The device was
  lost now and then, 1 in 6 of the hidden borderless runs, about a second after the factory demo was built (`vk::DeviceLostError`, `nvlddmkm` event 153). `Device::reportFault()`
  (VK_EXT_device_fault), which `Engine::run()` calls when the device is lost (the destructors' own `waitIdle` threw it again while the first one unwound, and only that one was told),
  said: a read of address 0, and an instruction pointer fault, in a shader. The suspect was the refit of the top level structure, which the items on the belts (models that come and
  go) took through instances that went from none to a structure and back: it is a refit now only when what each instance names, with its mask and flags, is what the structure was built
  with (`Slot::builtShapeHash`), else it is built whole (the demo at a still pose: 72% of the frames refit, 11% build whole, 17% skip). 0 losses in 40 runs after that, against 4 in 24 and 2 in
  16 before it. `GAME_NO_TLAS_REFIT=1` never refits.
  The same day, the smaller pieces (each a few percent of the main thread's frame in the profile): `ChunkStreamer`'s columns are a grid that wraps around (`ColumnTable`: a place holds the column that
  is there, and the loaded ones are a list that the scan for what to unload goes through) instead of a hash table walked whenever the focus changed column (`stream_ms` 0.45 -> 0.11 ms in the flight; a
  column that has the place of another one when the focus jumped far gives that one up: `GAME_TEST_JUMPS="14,5000,0;28,0,0"` jumps the camera at those seconds and the loaded columns fill the ring
  again, in the release and the debug build, where the world's asserts are); `World::getBounds()` is kept as chunks come and go (worked out again only when one on the edge goes: it was a pass over
  every chunk in every frame that the streaming changed anything); the sorts of the translucent items and of a mirror's are `sort`s that order the ones that are as far by their numbers, which gives
  what the stable sorts did; `RangeAllocator`'s trees take their nodes from a pool of their own (`std::pmr`, on the heap so that the allocator can move); and the meshes that the cull gives for the
  rays and are not drawn (`RayItem`, now in `RayTracing.hpp`) are made into candidates, looked up and made into instances by `RayTracing::addItems()` / `stageItems()`, a range of 2048 at a time on
  the workers and put together in order (`GAME_CHECK_RT_STAGE=1` goes through the list again on one thread, as it was gone through before, and compares: no difference over a flight). The last one
  saved little (the frames that make the list are dominated by making the structures: 64 builds are 1.7 ms of the main thread, 12 microseconds each to make and as much to record, and 20% of the
  flight's frames have them): the structures' creation on the workers, and their build commands in secondary command buffers, would be the next piece of that. Pictures: the frozen factory
  pose of this build is what a run with every shortcut off gives (0.11% of the pixels by more than 2), and the one from before the walk that drops structures was moved (4) was not: 7.9% differed,
  by 4.5% by more than 24, along the platform's edge, where structures the walk had dropped were still waiting (what the camera that stood still then did not show, a picture of it did).
  Tried and not kept: reading the cells and the regions of the steps ahead in the search with prefetches (no gain: the grid of a view is in the caches of a hot loop; 1.0 to 1.7 ms before and after).
  Not done: the search made whole (a camera that leaves its margin or a chunk that changes where it went) is still the largest piece of the main thread's frame in a flight (1.2 to 1.5 ms of
  the frames that have it, about a tenth of them), `ChunkStreamer::update()` (6%: it looks through the columns when the focus changes), `RangeAllocator` (4%: a tree of free runs, each allocation a
  heap allocation), `World::raycast()` for the pointer (3%). A frame limit of 0 (what `display.frameLimit` was in the player's settings) paces nothing but the GPU.
- **A full list of instances starved the chunks nearest the eye** (2026-10-13; `GAME_CHECK_RT_LIST`, `rt_cut` and `rt_swapped` in the log): with the rays reaching 1024 blocks the top
  level structure's 32768 instances are full within seconds (over the sea too: every chunk's shadow mesh and opaque mesh), and `RayTracing::record()` staged every mesh that had a
  structure *first* and built the ones without one only while the list had room, nearest first among them: a chunk that changed near the eye (a factory demo put on the water, a
  block built) had no structure, so no shadow and no reflection, for as long as the farther ones held the list, and the list was cut to the nearest only afterwards. In the picture it was
  a platform's shadow on the sea floor with whole chunks missing in it (a comb), which came back or went away as the eye moved far enough for some far chunks to leave the reach, and
  that every comparison of two runs of the same build had agreed on. Now a mesh that waits and is nearer than the farthest instance takes that instance's place (`spotFor()`: the
  farthest ones, at most a frame's builds of them, are written over in place, the top level structure is built whole), what waits is kept in `missing` only while it is nearer than
  the farthest instance, and `rt_swapped` says how many places were taken. Found with `GAME_CHECK_RT_LIST=1` (every 30 frames: `stale` instances that name another structure than
  their mesh has now, candidates inside the list's cut that are not instances, candidates with no structure, and how many of them are within 100 blocks: 11 of the last kind for 600
  frames after the demo was built, 0 now; the picture of the same pose: 4.7% of the pixels differ, all at the platform and its shadow) with a camera that hops now and then
  (`GAME_TEST_JUMPS="seconds,x,y;..."`: the jumps are to *world* coordinates, so a return has to name the pose's own). Two more causes of the same picture were found after it (the
  player said "it still happens, much less"): (1) the cut itself: it kept the instances at exactly the cutoff distance (the several meshes of a chunk are as far as each other) *as they came*,
  so that the list was full before the last of the strictly nearer ones was reached, and a nearer instance that sat late in the list, or in the place of a far one, was left out
  although it was waiting for nothing (it has a structure: nothing builds it again, and a kept list stays that way until it is made again). Now the nearer ones are counted first and only
  as many ties as fill the list are kept, in the list's order (`GAME_CHECK_RT_LIST=2` said "1 inside the cut lost (1 within 100 blocks)" for hundreds of frames of a hop test, 0 now);
  (2) the memory budget: with it full (`rt.memoryMegabytes`, or an eighth of the biggest heap: 512 MB on a 4 GB card) the structures of the far chunks, which every list asks for and
  so stay "used", held all of it and a mesh near the eye waited for ever (`rt.memoryMegabytes=200`: 11 meshes within 100 blocks, built 0, indefinitely). Now a build that is refused for
  memory first lets go of the structures nothing in the list or in this frame's builds holds, and then of the farthest instances' (the ones farther than the mesh that waits, at most 16
  for one mesh: their instances become inactive spares, which the next builds take: `rt_dropped` says how many), then retries; what is let go of is freed after the frames in flight,
  like a dropped one. `GAME_CHECK_RT_LIST=2` checks every frame and prints only when something near is lacking (and what: `lost near: serial ...`). The eviction churned at first,
  found with the debug tree under the validation layers and `rt.memoryMegabytes=30` (the debug run's world only comes to 68 MB, so a tight budget is what makes it run): a ring of
  meshes at nearly the same distance (the sea's chunks) held the memory's edge, the nearest waiting one was always a little nearer than the farthest held one, and every frame built 3 to 4
  structures and let go of as many for ever (`rt_built` = `rt_dropped` = 3.7, 4480 waiting, a still camera). Now a mesh takes the place or the memory of another only when it is
  *clearly* nearer (`clearlyNearer()`: by a chunk or a tenth of the distance), and after 8 builds in a row refused for memory the rest of the frame's candidates do not ask the driver
  for their size (a few microseconds each, 256 a frame): at 200 MB the steady state is `rt_cpu_ms` 0.29 with 25520 waiting and no builds, and 0.03 with the default budget. The
  eviction ran in 14155 frames of a debug run (50531 structures let go of) with no validation message.
- **GPU culling and draw commands** (`Core/Src/GpuDraws.cpp`, `Game/Resources/Shaders/cull.slang`; `culling.gpu`, menu "Cull and draw the chunks on the GPU", `GAME_NO_GPU_DRAWS`):
  the CPU used to cull every chunk each frame (`World::cullRange()`) and write every pass's draw commands (`Renderer::buildDraws()`): at a long view distance most of what it did.
  Now `World` keeps a table of the chunks' opaque meshes on the GPU (`GpuDraws::add()/remove()` from `setMeshes()`: one 64-byte entry for each mesh, the faces that look out, each
  region's part, the merged shadow mesh) and a copy of the caves' search grid (`ChunkVisibility::takeGpuUpdates()`: the search itself is still the CPU's, one thread), says each
  frame what the camera, the sun and the reflections see (`GpuCullParams`, filled in `World::appendDrawItems()` from the same `CullContext`), and `cull.slang` (one thread for each
  entry) decides what `cullRange()` decided (frustum, the search's reach, the picture of nearer surfaces, the sun's outline and pictures, reflections, the dissolving edge, then the
  runs of faces each pass draws) and writes the commands into a segment for each (pass, pool page), with counts that `vkCmdDrawIndexedIndirectCount` reads (main, dissolving,
  shadow, one for each reflection: `GpuDraws::recordDraws()` from `recordMainBatches()`, `recordShadowPass()` and `recordMirrors()`). The CPU still makes the draw items of what is
  see-through, the plants (`gpuCovered` chunks with none of these are skipped by `cullRange()` before any test), the far terrain and the models. While rays are traced the
  structures still need the chunks as meshes and places (`rayTracing->addMesh()` in `buildDraws()`), which the GPU's draws do not give: for the chunks within the rays' reach
  (`World::setRayReach()`: `RayTracingOptions::distance` plus a chunk's box for the sun's shadows, `getTracedSurfaceDistance()` for the reflections and the lamps' shadows)
  `cullRange()` makes items that are not drawn (`DrawItem::rayOnly`: `DRAW_SHADOW` says it casts a shadow, `traced` that other rays hit it), and with the shadows traced the
  kernel makes no shadow commands (`FLAG_NO_SHADOW_PASS`: the shadow map is not drawn). It is used when the frame can (`Renderer::canDrawOnGpu()`): not in the wireframe
  views, with the frustum culling off, or with more than 64 pool pages; a chunk that does not fit in the table (262144 entries) is drawn by the CPU. The main pass is not drawn nearest ring first on this path (the rings never
  measured a difference), and the order within a page is not the chunks' order, so a pixel on a shared edge can come out the other way (frozen-pose pictures: 0.00% of the pixels
  differ at the low pose, 0.16% by more than 2 on 1-pixel edges of far terraces at the overhead one). Checked: `GAME_GPU_DRAW_CHECK=1` makes the CPU draw and compares, each frame,
  the commands each pass of the GPU came to with the ones the CPU's decisions come to (`GpuDraws::expect()`; mismatches go to stderr): over a benchmark flight a command in a few
  thousand is missing, a borderline float. Measured (same build, still pose 700 blocks up, 2560x1331, 8x MSAA): CPU 5.28 -> 3.83 ms a frame (draw commands 0.98 -> 0.16, cull
  2.38 -> 1.96, recording 0.14 -> 0.31), GPU 8.07 -> 8.20 (the culling pass 0.11 ms, `gpu_cull_ms` in the log); the very same 34072 commands and 3.66M triangles. In a long
  flight over the land (overhead still) the CPU goes 10.3 -> 7.3 ms. What is left of the CPU in a heavy view is the search (2 to 3.4 ms), then mesh integration. The search is not made again when
  nothing it depends on changed (`ChunkVisibility::search(..., allowReuse)`: the same chunk, exactly the same frustum planes, and no chunk set, opened or removed; since
  2026-10-13 the frustum may also be inside the one searched with a margin, and a chunk that comes is searched into: see "The main thread under a moving camera"): with the camera still the cull of the overhead view goes 4.2 -> 1.0 ms of CPU (RTX 3050 Ti laptop, still pose at the start of the benchmark route);
  a moving camera searches every frame as before. `cpu_check` passes false, to time the search.
- **Reflections only where there is water** (`culling.mirrorArea`, menu "Draw the reflections only where there is water", `Engine::setMirrorCropping()`): the water mirrors the world
  through a picture drawn from the other side of its plane, and reads it at its own place on the screen turned left to right (`terrainReflection()` in `scene.slang`: `uv = (1 - x,
  y)`, moved by the ripples, and the ice's frost blurs it over 10 pixels), so only that part of the picture is ever looked at. Each frame `Engine::render()` tells a `WaterScreen`
  (`Core/Include/Engine/Mirror.hpp`) every horizontal surface of water or ice that the camera could see (`World::addWaterSurfaces()`: the chunks that have some, found in a
  small map kept by `setMeshes()`, at the heights of `ChunkMeshes::waterLevels`; `FarTerrain::addWaterSurfaces()`: the tiles' water), it projects their four corners, and gives each
  mirror (the surfaces within 0.6 of its height are its own, as the shader takes them within 0.55) the rectangle that holds them, turned left to right and widened by the most a
  ripple moves the reflection (0.115 of the picture times the ripples), the ice's blur and a margin of filtering: `MirrorView::area`. `Renderer::recordMirrors()` draws into that
  rectangle only (the render area and the scissor; the backdrop's depth clears are cut to it too), and the chunks and tiles are culled against the mirror's frustum narrowed to it
  (`MirrorView::cullMatrix`, used by `World::cullRange()`, the GPU's culling parameters and `FarTerrain`; a far tile's water is the rectangle of its cells that have some,
  `FarTerrain::Tile::waterLow/High`, not the whole tile). A surface that reaches behind the camera, or no surface on the screen, leaves the whole picture, and the search stops
  when it has found that the picture is needed whole (`WaterScreen::isWhole()`: a sea). `mirror_area` in the log says how much of the pictures is drawn (1: all), and
  `GAME_MIRROR_DEBUG=1` prints what was found for each mirror about once a second (the rectangle on the screen, the part of the picture, and whether a surface reached
  behind the camera). One rectangle holds all of a mirror's water, so it only helps where the water is one body on part of the screen: over the sea, or with lakes and rivers spread
  across the view, the rectangle is the whole screen and nothing is saved (an earlier version of this, 2026-10-02, was reverted for that). Measured on the RTX 3050 Ti laptop
  (1920x1080, 8x MSAA, view 64), a pose on the coast with the sea in the upper half of the view: `mirror_area` 0.53, the reflection pass 1.5 -> 1.0 ms and GPU busy 6.4-6.9 -> 5.7-5.8 ms,
  the picture the same (frozen-pose pictures differ by 0.05% of the pixels by more than 2, none of them at the water's edge), the search about 0.25 ms of CPU (`shadow_fit_ms`).
- **Water depth** (2026-10-14; `Water::depthShading`, `water.depthShading` in `settings.ini`, Water menu > "Depth shading", `waterDepth` in the global uniforms): the water of the chunks
  was one see-through tile (alpha 0.62) everywhere, so the floor of a deep sea showed through as much as a puddle's. Now the mesher (`ChunkMesher.cpp`: `waterDepthAt()`, `depthCode()`)
  works out how deep the water is under each corner of the top of a water face (the mean of the four columns that meet there, in sixteenths of a block; a column with no water counts
  as none, so the water thins out toward a shore; the padded blocks' last layer under the chunk counts as eight blocks more, since the water goes on), keeps it to few values (halves of a
  block to 3, whole blocks to 8, twos after that, so the top of a sea still merges into big quads) and carries it in the **x of the vertex's normal**, with y and z of 1 to say so (a unit
  vector cannot have both above 0.95, so the far terrain's slopes never match; the face's normal is straight up anyway). `scene.slang` `vertMain` reads it (`fragLight.z`, in blocks) and
  the water branch of `shadeFragment()` takes `gone = 1 - exp(-0.34 depth)`: alpha from 0.22 (clear, the bottom shows) to 0.95, and the color times (0.24, 0.44, 0.74) (red goes first),
  before the Fresnel mix with the sky or the traced reflection. `depthShading` 0 gives the old look exactly. The far terrain's water was already darker where it is deep
  (`WorldGenerator::sampleFar()`), and is not changed. Cost (`cpu_check 40 5 -163 198 mesh`, the sea and a lake): +4.1% triangles (the shore's gradient breaks merges), +6% mesher CPU
  (each column of a layer is gone through once: `columnDepths`; the first version scanned each column 16 times and was +56%), no GPU cost measured (one `exp` in the water's pixels).
  Looked at (RTX 3050 Ti hidden runs, the demo over the sea and beside a lake, rays traced): the shore is clear and the water darkens and blues with depth; over the open sea the sky's
  mirror image dominates so the difference is mild (0.01 to 0.03% of the pixels by more than 24, mean difference 2.4 to 3.1). A debug build under the validation layers: clean.
  Also in the same water branch of `shadeFragment()` (`Water::caustics`, `Water::foam`, `waterDepth.yz`): *shore foam* (`shoreFoam()`: where the depth is under about a block, patches of
  noise that swell and fade; seen in pictures along a lake's shore) and *caustics* (`causticLines()`: the sun's light focused by ripples on the floor, added to the water layer at the place the
  floor is seen through it, in the share the layer lets the floor show: two Voronoi nets (`causticNet()`: bright thin lines where the two nearest of a scatter of moving points are as far
  as each other) that drift in different ways, so that the lines cross brightest; the cells are about a block, and in blocky style the place is in eighths of a block; it shows where
  the water is under 12 blocks deep, `exp(-0.22 depth)` weaker with depth, times the sun's light on the water, so none in a shadow). Looked at (2026-10-14, the lake of the test pose at
  a sun azimuth that lights it, 1 block deep; the lake is in a hill's shadow at the settings' azimuth 35, where `sunAmount` is 0 and nothing shows: that is correct): the net is a
  warm mottling of the floor, about +25 to +45 of 255 at its lines with the gain 3.0 (1.6 was too faint to see at the user's low sun, 10 degrees, whose N.L is about 0.2); the first
  version (two ridged value noises) read as blocky smears and was replaced. Cost not measured separately (9 point hashes twice, only in water pixels of shallow water).

- **Swell** (2026-10-14; `swellAt()`, `swellHeight()`, `waterNormal()` and the white caps in `scene.slang`, `Water::swell`, `water.swell` in `settings.ini`, Water menu > "Swell", `waterDepth.w`): the
  water only rippled (`waterNormal()`: noise that drifted the same way whatever the weather), so a sea was a flat mirror. Now three long waves (21, 13.3 and 8.7 blocks, 0.50 / 0.32 / 0.18 of
  the height, turned 0, 0.8 and -1.2 radians off the wind so that the crests are not parallel, the place they are worked out at moved by a slow noise of a few blocks so that they do not make a lattice, at half the deep water phase speed, `sqrt(g / k)`; the shorter the sooner they fade with
  distance: gone at 375, 600 and 1500 blocks, and their height is modulated by a slow noise, patches of the sea a few dozen blocks across that drift with the wind) run along the clouds' wind
  (`globals.cloudLayout.zw`) and tip the surface's normal by their slope, times a height of 0.10 blocks in a breeze to 0.52 in a wind of 30 blocks/s. Everything that takes the normal
  follows (the planar mirror's displacement, the traced reflection, the Fresnel term, the sun's glitter). In blocky style the place is in squares of a quarter of a block, as the ripples.
  *White caps*: on the crests (height plus a noise, over a threshold that falls as the wind rises: none under about 3 blocks/s, patches at the default 8.5, a good many at 25) of
  water that is more than 3 to 6 blocks deep or whose depth is not known (the far sea), white as the shore's foam, opaque, up to 900 blocks. *Lapping*: the depth that the shore's clear
  shallows and foam are worked out from moves with the swell's height (0.6 of it, where the water is under 3 blocks), so the foam line goes in and out with the waves. The surface itself
  stays flat: the water's top faces are merged into quads of up to 16 by 16 blocks, so a vertex displacement would need them cut up (a sea's chunk is 2 triangles now; as 1 by 1 faces
  it would be 512) or a tessellation stage; the silhouette of a wave against the shore is what that would give. Cost (RTX 3060 Ti, 2560x1331, the sea at wind 26, two runs each): the
  water's pass 0.65 -> 0.69 to 0.70 ms, the GPU's whole frame 4.81 to 4.84 -> 4.90 to 5.00 ms. Looked at: pictures of the sea with the swell off and on at wind 26 (71% of the pixels
  differ by more than 2, 7% by more than 24: the first version, a little stronger) and at the default wind (52%, 1.9%): bands that run along the wind across the far sea and the sun's glitter, caps in rows on the crests, foam
  patches along the shore; where the water is shallow the floor shows through and little changes. At wind 26 the glitter near a shore has dark blobs where the tipped surface mirrors the
  far shore's trees. A debug build under the validation layers: clean. The motion (time) was not watched, and not looked at with the temporal upscalers.

- **The sea floor and the caustics' pattern** (2026-10-14, after "the water looks very repetitive, like a chessboard"; `FLAG_SUBMERGED`, `PendingFace::submerged`, `causticLines()` in `scene.slang`):
  looked at close, the water was the tile of the sea floor (a dark rim on every block, the same grain in each) seen through a see-through layer, so the floor was a grid of identical squares, and
  over it the caustics' net had one cell size and one strength everywhere. (1) The mesher marks the opaque faces that look into water (`cell.submerged`: the block in front is a fluid that is
  translucent; part of `canMerge()`, +4 triangles in 4.84 M over the sea and a lake, the mesher's CPU the same) as the *sign of the occlusion byte* of their vertices (it is 57 to 127 as a light, never
  negative; `vertMain` takes the sign as `FLAG_SUBMERGED` and `abs()` as the light, and the rays' reflection reads `abs()` too). (2) `shadeFragment()` reads the tile of a submerged face 2.5 levels
  coarser (`SampleBias`: the rim and the grain are what the level takes out), shades each block by 0.9 to 1.1 of a hash of its place (so no two neighbours repeat), and gives it no material (a sea
  floor is not a window on a sharp surface). (3) The caustics: the second net is 0.62 of the first's scale (cells of different sizes), the lines are multiplied by patches of a noise a few dozen blocks across that
  drift with the wind (0.12 to 1: some of the floor has none), and they fade out between 25 and 130 blocks from the camera, where a cell is a few pixels. Looked at (the sea and lake pose, 2560x1331, default wind
  and 26): no grid on the floor, caustics in patches; a debug build under the validation layers: clean. The GPU's cost was not measured (the same texture read, one hash more in the floor's pixels).

- **Water variation** (2026-10-14, after "the water still looks too uniform"; `waterGust()`, `waterTone()`, `Water::variation`, `water.variation` in `settings.ini`, Water menu > "Variation",
  `waterMore.x`): the water was the same everywhere, only more or less deep. Everything is in the fragment shader (no geometry, no memory), and `variation` 0 gives what there was.
  (1) *Rough and smooth patches* (`waterGust()`: three scales of value noise, about 60, 20 and 7 blocks, that drift with the wind at 0.9 blocks/s; 0 smooth, 1 rough): they multiply the
  ripples' tilt (0.3 to 1.8) and the swell's height (0.55 to 1.45), and add ripples of their own, finer (3.7 and 8.3 cycles a block, faded out between 30 and 170 blocks from the
  camera: they would only shimmer), in the rough ones only; the white caps are most of them in the rough ones (0.2 to 1.8 times). (2) *Tone* (`waterTone()`: patches of about 90 and 23 blocks
  and a mottling of a block that fades out between 40 and 260 blocks; -1 to 1, faded out beyond 700 to 2000): the water's color times 1 + 0.22 t, warmer and greener where it is
  positive and bluer where negative, the depth that the shading is worked out from times 1 - 0.5 t (the bottom shows more where it is clear), and the Fresnel term times 1 - 0.28 t
  (more or less sky in it). The far terrain's water has the tone and the ripples too, not the depth. (3) *The sea bed* (the faces that look into water: see the bullet above) is not one
  color: patches of a few dozen blocks that go from lighter and warmer (sand) to darker and greener (weed), and a finer mottling, times `variation`. Looked at (the sea and lake pose,
  2560x1331, default wind and 26): the patches show over the whole sea, rough ones with glitter and caps, smooth ones that mirror the sky, and the bed in warm and cool patches under
  the shallows (47% of the pixels differ by more than 2 from variation 0 in the first version, which was too faint over the shallows and was made stronger). Cost (RTX 3060 Ti, 2560x1331,
  the sea at wind 26, two runs each, borderless with no frame limit): the water's pass 0.84 -> 1.00 to 1.01 ms (the noise: about 14 hashes of value noise a pixel of water), the whole
  frame 5.15 to 5.26 -> 5.22 to 5.40 ms (inside the runs' noise); a debug build under the validation layers: clean. The motion (the patches' drift) was not watched.

- **Plants in the wind** (2026-10-14; `plantSway()` in `scene.slang`, `Renderer::setPlantSway()`, `graphics.plantSway` in `settings.ini`, Settings > Graphics > "Plants and trees in the wind", `plantParams` in the
  global uniforms): the plants (flowers, grass, ferns: `emitPlant()`'s crossed quads, the vertices with the cutout bit) were rigid. `vertMain` moves each of their vertices by the clouds' wind
  (`globals.cloudLayout.zw`: its direction, and its strength by its speed, 30 blocks/s being all of it): the height of the vertex on the plant is read from the tile's v (0 at the top, 1 at the
  foot: the foot stays), it bends by the square of that, a gust is a wave that travels with the wind (a few seconds long) and each plant (by its block) has a flutter of its own; the plant
  sinks a little as it leans. All of it is in the vertex shader, no CPU or memory cost, and it needs no new draw: plants are drawn only by the camera's main pass (no shadow, no reflection,
  no rays), so no other shader has to agree. The upscalers' motion vectors know only the camera's, so a plant leaves a faint trail with DLSS/XeSS/FSR 3 at the amplitude of a few
  pixels (not looked at under DLSS). Looked at: pictures with the sway off and on at wind 25 (4.5% of the pixels differ by more than 2, flowers moved 2 to 5 pixels along the wind); the
  motion itself (time) was not watched. A debug build under the validation layers: clean. The benchmark poses cannot put the camera low enough to see a plant's lean up close.

- **Trees in the wind** (2026-10-14; `BlockType::sways`, `foliageSway()` in `scene.slang`, `World::getSwayTiles()`, `Renderer::setSwayTiles()`, `swayTiles` in the global uniforms, `sways = true` in
  `Content/blocks.ini`; the same slider and `graphics.plantSway` as the plants): the leaves are ordinary cube blocks in the opaque mesh, not cutout plants, so they needed a mark. The mesher
  (`ChunkMesher.cpp`) works out for each corner of a face of a block with `sways` whether it is *free*: none of the eight blocks that meet at that lattice point is a block that stays
  (`HOLDS_BIT` of the `kinds` table: not air, not a plant, not other foliage), so a corner next to a log, the ground, glass or water is pinned and nothing opens between the leaves and what holds
  them; a lattice point is free or not for every face that has it, so the faces move as one. A free corner is marked in the vertex by a 1 (of 127) in a component of the normal that is 0
  (a face's normal is along an axis: the light is not changed), and `vertMain` reads that only for the tiles of foliage (`globals.swayTiles`, a bit for each of the 128 layers, made by
  `World::setBlockTypes()` from the blocks that sway: the far terrain's slopes have normals like that too, which is why the tile is looked at as well) and moves the *drawn* position by
  `foliageSway(world)`, a function of the place and the time only (a slow gust that travels with the wind and leans the crown along it, and a rustle of a few blocks' wavelength; 0.05 to 0.25
  blocks of lean by the wind's strength, a few hundredths of rustle). The lighting, the shadow map, the traced shadows and the reflections' structures see the leaves where they are meshed:
  the movement is a quarter of a block at most, and the shadow of a crown does not sway with it. A face with a free corner is not merged with the faces beside it (a merged quad's edge is straight
  between its corners, while the unmerged faces next to it move each by the wind's own curve: hairline cracks): +1.5% triangles in a spruce forest (`cpu_check 40 5 600 -200 mesh`: 4915082 ->
  4987032), mesher CPU +5 to 8% there (1.06 to 1.12 s -> 1.12 to 1.20 s; the test of the corners is seven reads of `kinds`). The meshes' hash changes (the normals), the blocks' does not. Looked at:
  pictures of an oak meadow and a spruce forest with the sway off and on (16% and 30% of the pixels differ by more than 2, 1.9% and 0.5% by more than 24: the crowns lean along the wind and
  their texture slides; at full resolution no crack opens inside a crown or between it and the trunk); a debug build under the validation layers: clean. The motion itself (time) was not
  watched, and not under the temporal upscalers (their motion vectors know only the camera's: a faint trail is expected, as for plants).

- **Lamp glow** (2026-10-14; `Game/Resources/Shaders/glow.slang`, `Pipeline::getGlowPipeline()`, `Renderer::recordLampGlow()`, `Renderer::setLampGlow()`, `graphics.lampGlow` in `settings.ini`, Settings > Graphics >
  "Lamp glow", `lightParams.z`): a soft halo around each lamp of the frame's light list (the same `lightPositions` / `lightColors` that light the world), so that a lamp reads as a light and not as a
  pale ball. One camera-facing quad per lamp, made by the shader from the vertex and instance numbers (like the rain: no vertex buffer; `draw(6, frameLights.size())`), added to what is there
  (blend One/One), depth tested and not written, after the translucent batches and before the rain and the clouds; the quad is brought 0.5 block toward the camera so that the bulb does not cut
  its middle. Size from the lamp's radius (0.8 + 0.06 radius, 0.9 to 3 blocks, never less than 1.2% of the distance); strength by how bright the lamp is, 12% of it by day (the ambient light's
  average between 0.06 and 0.35 is the dusk), none beyond 500 blocks, and less through haze (`airOpticalDepth`). The falloff is smooth and exactly zero at the quad's edge: a first version
  quantized to squares in blocky style (as the sun and the moon are) and read as a pale square patch. No bloom chain: the scene is LDR on purpose, and this is what a bloom would give for the
  lamps alone. Not drawn in the water's mirror passes or the rays' reflections (a lamp is not seen in them), and the upscalers have no motion for it beyond the camera's (it is a thing in the
  world, so that is right). Looked at (the factory demo with the sun at 0 and the ambient at 0.05, and by day): the lamps glow at night, and by day it is barely there; a debug build under the
  validation layers: clean. Cost not measured (32 quads at most).

- **Lamps in the water** (2026-10-15, after "las lamparas no reflejan la luz en el agua"; `lampGlint()` in `common.slang`, `Pipeline::getTranslucentPipeline(lamps)`, `lightParams.w`, `GAME_NO_LAMP_GLINT`):
  the lamps lit the opaque world and the models, but not the water: the water is a see-through surface, and the translucent pipeline was the one pipeline made without the lamps' code
  (`LAMPS_ENABLED` is false there), the planar mirror's picture has no lamp glow (the halo is not drawn in mirror passes) and a traced reflection shows a lamp model as its average color
  lit by ambient and sun only, so a lamp over the sea left no path of light on it. Now (1) the translucent pipeline is made twice like the opaque ones (`translucentPipelineLamps`, bound in
  the frames that have lamps: `lampsActive`, in the main pass and in the mirror passes), and (2) the water's mirror branch (and the ice's) adds `lampGlint()`: for each lamp within
  3 radii (`LAMP_GLINT_REACH`: a smooth surface throws a lamp's image to an eye far from the lamp, where the lamp does not light the water at all) a GGX lobe by the water's own rippled
  normal (roughness 0.22; ice 0.42, flat), Fresnel with f0 0.02 (ice 0.04), the lamp's color and the inverse-square falloff (the window at the longer reach), the bulb's size
  (`LAMP_BULB_RADIUS` 0.3) widening the lobe with Karis' energy normalization so that it is a path and not a one pixel sparkle; times `lightGain(1.0)` (it is a light's mirror image, so
  brighter than white in the HDR mode as the sun's glint is) and divided by the layer's alpha (what the layer lets show of what is behind it is not the glint's share). Added after the
  Fresnel mix, so it is the same in the planar and the traced paths. The nearest lamps that cast rays (`lightParams.y`) are blocked by what is in the way (only where the glint is above
  0.003: a ray to the lamp for every water pixel was +0.33 ms; for the pixels that show it +0.05). Looked at (the night factory demo from a low pose, 2560x1331, DLSS 59%, rays traced):
  broken vertical paths of light under each lamp on the open water beside the platform, none where the platform hides the water; from the high pose the paths are under the platform's
  edge and hidden. Cost (RTX 3060 Ti, 6 lamps, two runs each, alternating, `GAME_NO_LAMP_GLINT=1` against not): the water's pass 0.50 -> 0.55 ms, the GPU's busy time 5.35 -> 5.43 ms. A debug
  build under the validation layers (Fifo): clean. Not done: the lamps' *halo* is still not in the mirror (the bulb's image is the model's, or the average color when traced), the glint is
  not occluded by anything but the traced lamp shadows (without `rt.lightShadows` the light goes through walls here too), and the far terrain's water (the backdrop's pipeline) has none.

- **Smoke, steam and sparks** (2026-10-15, after "what next": which machines work, and some life in the factory; `Core/Include/Engine/Particles.hpp`, `Game/Resources/Shaders/particles.slang`,
  `Renderer::addEmitter()` / `setParticles()`, `Pipeline::getParticlePipeline()`, `Factory::drawEmitters()`, `emit` in `models.ini`, `MachineSpec::emitters`, `graphics.particles` in `settings.ini`, Settings >
  Graphics > "Smoke and steam"): a machine with `emit = smoke 0 0 1.34; steam 0.3 0 0.9 size 0.1; sparks 0 0 0.9 rate 10` lets particles out of those places (its own space, so they turn and scale with it)
  for as long as it works (`Factory::drawEmitters()`: working, with fuel if it burns any, with power if it draws some; what is in the air goes on after it stops; a generator's are stronger with its load).
  *Nothing is simulated.* A particle is a camera-facing quad whose place, size and opacity are a function of its age, and its age follows from the clock (`Clouds::time`, the simulation's: it pauses
  with it) and its number, so there is no vertex buffer, no per-particle memory and no CPU work between frames: the renderer keeps the nearest 64 emitters within 192 blocks (`ParticleEmitter`: place,
  kind, size, rate, strength, seed, and the clock times at which it began and ended, and the run before that one), puts them in the global uniforms (`particleParams`, `particleEmitters`: four
  float4 each) and `recordParticles()` draws `PARTICLES_PER_EMITTER` (48) instances of 6 vertices for each, after the translucent batches and the lamps' halos and before the rain and the clouds
  (the same slot as `glow.slang`: depth tested, not written, both faces; not in the mirror passes or the traced reflections). The particle numbered n of an emitter is let out at (n + phase) / rate, the
  newest is `floor(time * rate - phase)` and an instance's slot says how many before it this one is; it is drawn if it was let out while the emitter was on (between the start and the end, or the run
  before) and is younger than the kind's life (smoke 5 s, 7 a second; steam 2.6 s, 12; sparks 0.8 s, 20), at most 48 in the air. Smoke rises (about 1 block/s, 8% either way, slowing; steam 2), leans with the clouds' wind
  by its strength (`globals.cloudLayout.zw`), wanders and grows (its radius times 1 + 3.8 sqrt(age / life)) and goes from nearly black to grey, lit by the sky and a part of the sun only (dark at night, which
  reads well against the sky; the lamps do not light it); steam is whiter, faster and gone sooner; sparks are thrown out and fall under gravity, and are *added* (alpha 0 with the pipeline's
  premultiplied blend, One / OneMinusSrcAlpha), hot to red, as a light (`lightGain()`: above white in the HDR mode). A puff is a bell (`exp(-3.2 r^2)`) with a little value noise on it, so that those
  that overlap make a column and not a string of discs. The player's amount thins them by each particle's own random number (the same ones always), they fade out within 3 blocks of the camera (one puff
  must not fill the picture) and at the far end of the reach, and in haze (`airOpticalDepth`). The factory keeps for each machine the renderer's clock at which its run began and ended and the run before
  (`Machine::emitFrom` / `emitUntil` / `previousFrom` / `previousUntil`): a stop shorter than 0.6 s is bridged (the plume goes on), a longer one keeps the old run so that its tail is not cut off, and a
  third run within the life of the first drops the first one's tail (the only pop left). The first version drew balls with gaps between them in the press's steam: each particle's rise speed was
  random over 0.85 to 1.35 blocks/s for smoke and 1.7 to 2.4 for steam, so the faster ones caught up with those before them (bunching, 12 a second at 2 blocks a second is 0.17 blocks apart: they should have overlapped); a
  narrower spread (+-8%) and the bell shape give columns. Looked at (the factory demo, 2560x1331, DLSS and bilinear, by day and with the sun at 0 and the ambient at 0.05, HDR on and off): the
  smelters' smoke leans downwind and widens, the presses' steam is two white columns, the assembler's sparks are small orange points; with the layers (`build-debug`, Fifo) no message; `Content: 35
  models, 0 problems`. Cost (RTX 3060 Ti, rays traced, DLSS, 10 blocks from the plumes, two runs each alternating, `graphics.particles` 1 against 0): the GPU's busy time 9.081 / 9.107 against 9.066 /
  9.094 ms (+0.014: inside the noise), the CPU side +0.01 ms; the draw is at most 64 x 48 quads, and a plume close to the camera is overdraw, which the near fade keeps small. Not done: the motion
  itself (time) was not watched, and not under the temporal upscalers beyond a still picture (their motion vectors know only the camera's and the models': a faint trail is expected, as for plants);
  no soft particles (a puff that meets the chimney or the ground has a hard edge: small, since a particle is small and faint where it begins); no sorting among particles or against the water's
  translucent faces beyond the draw order; no shadows from smoke and none in the water's mirror or the traced reflections; and the particles are only for machines (`role = machine`), not for a
  decorative model (a campfire) or for a miner's dust.
- **Upscaling** (2026-10-12; `Core/Src/Upscaler.cpp`, `Game/Resources/Shaders/upscale.slang`, AMD's FSR 1 headers in `Game/Resources/Shaders/fsr/`, MIT):
  the scene can be drawn smaller than the window (the render scale, 33 to 100%: the picture is resolved into `Swapchain::getSceneImage()`) and is stretched to the window's size
  by `Graphics > Upscaler`: `UpscaleMode::Bilinear` (the hardware's blit, as it always was) or `UpscaleMode::Fsr1` (`graphics.upscaler = fsr1`, `graphics.upscaleSharpness`):
  EASU (edge adaptive Lanczos, one fragment pass, into a window sized RGBA8 picture) then RCAS (sharpening, into the swap chain image). Both work on gamma values, so the scene's
  sRGB image is read through a UNORM view of itself (`Swapchain::getSceneGammaView()`, the image is made with `eMutableFormat`) and RCAS makes its output linear again (the swap
  chain's sRGB format does the encoding). No half floats (the device does not enable them): `FsrRcasCon()` is written out in the shader. FSR 1 is spatial: it needs only the
  picture, so it works on any GPU, with MSAA as it is. `UpscaleMode::Taau` (`graphics.upscaler = taau`, "Temporal (built in)") is the groundwork for the temporal upscalers
  (DLSS, XeSS, FSR 2 and 3, which need exactly these inputs) and a working one itself: `Renderer::render()` moves the scene's projection by a sub-pixel jitter (Halton 2, 3,
  8 * (window / picture)^2 phases, at most 64; `jitteredProjection`; the culling, the occlusion pass and the models still use the unmoved matrices) and puts the jitter in the
  uniforms (`fadeMore.yz`, clip space: the sky's rays follow it, `sky.slang`; the reflections have none); after the scene pass `Upscaler::recordTemporal()` makes a motion
  vector for every pixel from the depth (the resolved depth image, which the occlusion pass already makes) and the two cameras (`temporal.slang motionFragMain`: this frame's
  jittered clip space to the last frame's unjittered one, `reproject` worked out in double; it knows only the camera's motion: things that move by themselves leave a trail),
  then `taauFragMain` weighs the 3 by 3 samples around each output pixel (a gaussian, `exp(-5 d^2)`, about a pixel wide), reprojects the history (Catmull-Rom, five taps), holds
  it to the range of those neighbours in YCoCg and blends (0.1 of this frame, more where the pixel moves; all of it off the picture or on a reset), into the history image
  (RGBA16F, the window's size, two of them), and RCAS sharpens that into the swap chain image. A reset (first frame, size change, the camera 48 blocks away from last frame's)
  makes the picture just the frame's. The scene keeps a picture of its own at any size while this is chosen (`Swapchain::setKeepSceneImage()`). While a temporal upscaler is
  chosen the scene is drawn with 2 samples (the fewest: there is no single sample path) whatever `graphics.msaa` says (`Renderer::applyPendingChanges()`, the Graphics tab says so), since the
  jitter anti-aliases: the chunks' pass went 5.7 -> 3.5 ms and GPU busy 10.15 -> 7.56 ms at the overhead pose (8x -> 2x, same run of the same route). Measured: at a still pose the picture is
  nearer to the 8x MSAA native one than bilinear or FSR 1 are (mean difference from native 2.1 to 2.3 at 50% scale, by the kernel's width, against 2.5 for bilinear and 2.6 for FSR 1; 1.1 at 100%
  scale); its passes cost 0.31 to 0.33 ms (`gpu_upscale_ms`, see below). Validated with the layers (a flight with dynamic resolution, and the live-changes test): no message of its own. Measured (RTX 3050 Ti laptop, 1920x1009, 8x MSAA, benchmark route at half length; GPU busy ms, over-flying / low flying): native 12.75 / 5.71,
  bilinear 67% 10.31 / 4.16, FSR 1 67% 10.48 / 4.42 (the two passes cost 0.2 to 0.3 ms), FSR 1 50% 9.35 / 3.74: the scene is bound by geometry (the shadow pass and the chunks'
  vertices), not by pixels, so the scale buys about a fifth of the frame at 67%. Quality mode buttons (FSR's steps: 77, 67, 59, 50, 33%). `Engine::setDynamicResolution()`
  (`graphics.dynamicResolution`, `graphics.dynamicTargetFps`, `graphics.dynamicMinScale`): the render scale follows the GPU's busy time (smoothed, `gpuMs` minus the wait for the
  image): in steps of 5% (at most 15% down or 10% up at a time, not more often than every 1.5 s, since a change makes the scene's pictures again with the device idle).
  Validated with the layers (`build-debug`, a flight with FSR 1 and dynamic resolution changing the scale): no message of its own.
- **DLSS, XeSS and FSR 3** (2026-10-12; `Core/Include/Engine/TemporalBackend.hpp`, `Core/Src/Dlss.cpp`, `Xess.cpp`, `Fsr3.cpp`, `Core/Dependencies/{ngx,xess,ffx}`; `graphics.upscaler =
  dlss | xess | fsr3`, `graphics.dlssPreset`): the vendors' temporal upscalers take the place of the built-in blend, on its inputs. `Upscaler::recordBackend()` makes the motion vectors (the
  camera's from the depth, `motionFragMain`, then the models' own drawn over them: `ModelRenderer::recordMotion()` and `modelMotionVertMain` take each visible copy's clip space matrix of this
  frame and of the last, the last found as the nearest copy of the same model within 1.5 blocks since copies have no identity, and test against the resolved depth; `GAME_NO_MODEL_MOTION=1`
  leaves them out), hands the library the scene's gamma view (the UNORM view of the sRGB image: LDR, not HDR; in the HDR mode the linear float picture, and the library is told so: *Phase 4* under HDR output), the resolved depth, the vectors (in units of the picture: each library is told
  the render size as their scale), the jitter in pixels (right and down, as the projection was moved) and a storage image (RGBA16F, the window's size), and RCAS sharpens the result into the
  swap chain image. A library is a `TemporalBackend` (`evaluate`, `hasFeature`, `releaseFeature`): started the first time its mode is chosen, with the device idle
  (`Renderer::applyPendingChanges()`), its feature (the network and the history) let go of when another upscaler is chosen, remade when the size changes (FSR 3 only when the window's does), and a
  failure while drawing falls back to the built-in blend from the next frame (`getUpscaleMode()` does the same for a mode this machine can't run). All three are optional: the SDK files are
  downloaded at the first configure into `Core/Dependencies/<name>/sdk` (not in git, pinned by commit and sha256, about 150 MB: `-DENGINE_DLSS=OFF`, `-DENGINE_XESS=OFF`, `-DENGINE_FSR3=OFF`
  skip them), the libraries and their licenses are copied next to the executable (`licenses/`), and without them the code compiles to "not supported" and the list entry is greyed.
  *DLSS* (NGX SDK 310.9.1, `nvngx_dlss.dll`): NVIDIA's `nvsdk_ngx_d.lib` is an MSVC /MD build whose COMDAT sections GNU ld drops, so `Core/Dependencies/ngx/ngx_prepare.cpp` (a host tool the build runs)
  takes the six objects the Vulkan side needs out of it, clears the COMDAT flag, turns the symbols an earlier object defines into local ones and renames `.drectve`, and `ngx_shim.cpp` supplies what
  MSVC's runtime gave them (the security cookie and check, the /GS handlers, the CFG pointers, `operator new/delete` under MSVC names, `_Init_thread_*`; `__security_check_cookie` must keep every
  register, and MinGW's own CFG dummies sit in a data section that cannot run). `Device` enables the extensions NGX lists (`Dlss::getRequiredExtensions()`: `VK_NVX_binary_import`,
  `VK_NVX_image_view_handle`, `VK_EXT_buffer_device_address`, `VK_KHR_push_descriptor`) when the GPU has all of them, with the core buffer device address feature; the layers' one message about
  the extension beside the core feature (VUID-04748) is dropped in `Context.cpp`, since NGX does not make its features without it. The quality value is never `UltraQuality` (FAIL_UnsupportedParameter),
  and the output needs TRANSFER_DST (NGX clears it). `graphics.dlssPreset` 0 is NVIDIA's transformer network (presets K, L, M), 5 the convolutional preset E (Settings > DLSS model; the start is 5: with the rays traced the transformer
  network was 4.3 ms of the laptop's 8.7 ms frame against 0.9 ms for the convolutional one, and the two pictures of the factory demo at 50% are hard to tell apart).
  *XeSS* (XeSS SDK 3.0.2, `libxess.dll` 2.0.2.68, MIT headers): loaded by name (no link step); needs `VK_EXT_mutable_descriptor_type` and storage images written without a format (`shaderInt8`
  and `shaderIntegerDotProduct` are enabled where the GPU has them: its DP4a path), takes the depth as ShaderReadOnlyOptimal (`TemporalBackend::wantsShaderReadOnlyDepth()`, the depth is moved
  there and back around the call), the LDR flag, and the quality setting whose input range holds the picture's size. *FSR 3* (FidelityFX SDK 1.1.4's prebuilt `amd_fidelityfx_vk.dll`, the FSR 3.1
  upscaler through the five functions of the FidelityFX API, MIT): the context is made for the window's size with dynamic resolution on (a change of render scale does not remake its pipelines);
  it takes the camera's near and far planes and field of view (worked out from the projection), the non linear color flag (the picture is gamma encoded), storage images read and written
  without a format, and the KHR names of what Vulkan 1.1 and 1.2 made core (`vkGetImageMemoryRequirements2KHR` and the like: it calls them unchecked and a device only gives them out with the
  extension enabled, which `Device` does; it crashed without); its own luma history (made R16G16B16A16_SFLOAT, declared Rgba8 in the shader) draws a layers' message at every dispatch,
  which `Context.cpp` drops by the variable's name. Measured (RTX 3050 Ti laptop in its fast state, 1920x1009, 67%, benchmark route at half length; `gpu_upscale_ms`, the upscaler's passes from
  the end of the occlusion pass to the end of the scene): FSR 1 0.28 ms, built-in temporal 0.31 to 0.33, DLSS transformer 1.9, DLSS convolutional 0.9, XeSS 1.95; FSR 3 1.1 (measured later, 50% of 1080p over the ray traced terrain: FSR 1 0.27, built-in temporal 0.30, DLSS convolutional 0.89, FSR 3 1.08, XeSS 1.85, DLSS transformer 4.3). The laptop
  has a slow state (on battery, or hot) in which everything costs 2 to 3 times as much: compare within a run only. Pictures (the factory demo at 50%, still pose): DLSS and XeSS keep the
  belts' items and the spinning drills clean, FSR 3 and the built-in blend leave a short trail behind the items. Validated with the layers: DLSS and XeSS no message of their own, FSR 3 the one above.
- **HDR output** (2026-10-14/15; `Core/Include/Engine/DisplayHdr.hpp` + `Core/Src/DisplayHdr.cpp`, `HdrOutput.hpp/.cpp`, `Game/Resources/Shaders/hdr.slang`, `Swapchain::isHdr()`,
  `Renderer::setHdrRequested()`, `display.hdr` / `display.hdrPaperWhite` / `display.hdrPeak` / `display.hdrHighlights` in `settings.ini`, Settings > Display > HDR): a *mode*, off by default, that changes nothing
  for the player without it (the SDR path is the code that was there, with no extra pass, no polling and no extra memory: `hasSceneImage()` is `isScaled()` then). Needs a monitor
  that is in HDR mode (Windows' own switch): `queryHdrDisplay()` (DXGI `IDXGIOutput6::GetDesc1`: the colour space says whether HDR is on and `MaxLuminance` is the peak;
  `DISPLAYCONFIG_SDR_WHITE_LEVEL` is the "SDR content brightness", 1000 = 80 nits) is asked only while the mode is requested, every 3 s (1.5 s while it runs; 0.4 ms), and the mode
  follows the monitor's switch both ways (a picture made for HDR on a monitor that is not clips and blows out); elsewhere than Windows `known` is false and the surface's formats
  decide. The surface is scRGB, `R16G16B16A16_SFLOAT` + `EXTENDED_SRGB_LINEAR_EXT` (1.0 = 80 nits; the instance extension `VK_EXT_swapchain_colorspace` is enabled when it is
  there, and SDR formats are not affected: `chooseSwapSurfaceFormat()` still picks sRGB); `Swapchain::createSwapChain()` falls back to SDR when the surface or the format features
  (colour attachment + blend + sampled + linear filter + transfer source) are missing, and `Renderer::getHdrProblem()` says why in the settings window. *The pipeline*: the
  scene is RGBA16F linear light (`Swapchain::getSceneFormat()`: what the world's pipelines, the models' and the mirrors' images are made for; the shaders always wrote linear and
  the hardware's sRGB encoding did the rest in SDR, so what is <= 1 is the very picture of SDR, and a sample > 1 is kept instead of clamped before the MSAA resolve), the upscalers
  work on perceptual values and so encode a linear input on load with the extended sRGB curve (`linearInput` in `upscale.slang` and `temporal.slang`; intermediates and history are
  float; RCAS decodes to linear), and the output pass (`hdr.slang`, `HdrOutput`) takes the scene (or the upscaled picture, `Swapchain::getOutputImage()`) and the menus: they are
  drawn into a picture of their own (`getUiImage()`, an SDR sRGB format, cleared to 0,0,0,0, so `Renderer::getColorFormat()` is `getUiFormat()` and ImGui's pipelines and
  viewports never change) and composited as `scene * (1 - ui.a) + ui.rgb * paperScale`. Highlights above white are rolled off by a tanh on the brightest channel toward
  `peak / paperWhite` (hue is kept; NaN and infinities are zeroed, the rest clamped to 64). `paperWhite` is the brighter of 203 nits and the system's SDR white level unless set (80..1000 nits, 0 = automatic;
  Windows' SDR brightness is often at its lowest, 80 nits, which read as darker than the SDR mode: see below), `peak` the monitor's unless set (200..10000). A change (the request, the monitor's switch, the settings) goes through
  `Renderer::applyPendingChanges()` with the device idle: swap chain, upscaler, the libraries' features and the pipelines are made again, as for the sample count. Screenshots are
  SDR: a float16 swap chain image is divided by the paper white and encoded as sRGB8, clamped, and `Screenshot (HDR): above white: ...` says how much of the picture the file
  could not show. Debug: `GAME_HDR_DISPLAY=off|on` pretends the monitor is not / is in HDR mode (the fallback path, or the mode on a machine without an HDR monitor),
  `GAME_TEST_CHANGES=hdr` (steps 19 to 29: on, FSR 1, built-in temporal, borderless and back, rays, DLSS, off, bilinear at native, on, off; `=1` runs the old steps only, any
  other value both).
  Verified (RTX 3050 Ti laptop, a monitor in HDR mode with peak 455 nits, 2560x1331): the HDR picture of the sea against the SDR one of the same case differs in 2.0% of the pixels by
  more than 2 and 0.4% by more than 24 (two SDR runs against each other: 1.4% and 0.08%), the 0.4% being the sun's glint, where SDR clamps each channel before the resolve and HDR
  keeps the hue; FSR 1 and the built-in temporal upscaler at 67% differ from their SDR pictures by 4.9% and 3.6% of the pixels by more than 2 (0.4 to 0.5% by more than 24); DLSS
  started and gave a picture that looks right (not compared); the menus composite to the same picture as SDR (paper white 200); with the monitor pretended off the swap chain stays
  sRGB; toggling HDR on and off live, through the upscalers, a window change and the rays, under the validation layers gave only the messages that the old steps give by themselves
  (a zero-height swap chain and a presentable image used before it was acquired, both while the window's mode changes). Cost, over the benchmark flight (130 s, bilinear, 4x MSAA, no
  rays, run twice each, alternating): GPU 6.69 ms in SDR, 7.02 ms in HDR (the scene pass +0.12 ms, from the 8-byte samples; the rest is the output pass and the menus' picture, not
  measured apart, and 3.5% more triangles from the way the route weighs its frames), SDR unchanged by construction, not measured against the build before.
  *Highlights* (2026-10-15, `displayParams` in `GlobalUniforms`, `lightGain()`, `softClip()` and `capHighlights()` in `common.slang`, `Renderer::getHdrHeadroom()`,
  `display.hdrHighlights`, Settings > Display > HDR > Highlights): the headroom is `1 + (peak / paperWhite - 1) * share` (the share is the player's slider, 100% by default, and it
  scales the whole room: the lights' gain, the ceiling and the output pass's roll-off all use it, so at 0 the picture is the SDR one, each channel cut off at white by `hdr.slang`).
  `displayParams` = (x: the lights' gain, y: the ceiling, z: the knee, w: 1 in HDR); on SDR it is (1, 1, 0.85, 0), which is what `softClip()` always did, and the lights' gain is
  1, so SDR is unchanged by construction. What is a *light* is drawn `lightGain()` times brighter than white: the sun's disc (all of the headroom, in the sky and where the water
  mirrors it: `skyBodiesOver()`, which is the glint), the moon (0.6 of it), the stars (0.5), the glow of the air around the sun (0.5, added in `skyColorAt()` only: the sky that
  surfaces mirror and are lit by is baked without it, so the light does not change with the display), a model's emissive part (`model.slang`: the lamps' bulbs) and the lamps' halo
  (`glow.slang`). What is not a light is *not multiplied*: the sun's and the lamps' GGX shine, the sunlit snow and the lamps' light on a surface are the same radiance as on SDR,
  which SDR squeezed (`softClip()` from 0.85 to 1, or the 8-bit target's cut); in HDR they are let through from white up to a ceiling of `1 + 2 * (headroom - 1)` by the same
  function (knee 1, ceiling from the uniform), and `capHighlights()` does it at the end of every chunk surface's shader, so that one very bright sample (a mirrored sun is 4 to 9
  times white) does not carry a whole pixel with it when the samples of an edge are averaged; the output pass rolls the rest off (a ceiling at twice the room is 96% of the way to
  the peak). Not boosted: white caps, foam and snow (they are albedo under light, not lights). Looked at (RTX 3050 Ti laptop, a monitor with peak 455 nits so headroom 2.24, the
  sea facing the low sun, 2560x1331, `GAME_SHOT_HDR_MAP=1` writes `<screenshot>.hdrmap.png`: gray where the picture is at or under white, from red (just over) through yellow to
  white (the headroom) above it): the disc is at 2.24 x paper white, the glint on the water yellow at 1.5 to 2 with red around it, the air's glow a red band along the horizon; with
  Highlights at 0 the brightest is 1.00 and the picture is the SDR one within what two runs of the same case differ by (8% of the pixels by more than 2 and 0.00% by more than 24,
  the same as the SDR run against the HDR one with the boost off before; the water and the clouds move with the clock); the factory demo at night: the lamps' bulbs and halos are
  above white (0.16% of the picture, brightest 2.23), none with the slider at 0. FSR 1, the built-in temporal upscaler, DLSS (both models), XeSS and FSR 3 all keep the
  highlights in a still picture (the same shares above white, 6.7 to 6.9% in 1 to 1.2 and 0.14 to 0.15% in 2 to 4, brightest 2.22 to 2.24; that was with the three libraries still told
  the picture was LDR: see *Phase 4*). Cost not measured: one uniform (16 bytes) and a few multiplications in the sky, the glow and the models' shaders. *Not done*:
  HDR10/PQ and `VK_EXT_hdr_metadata` are not used (scRGB only), and nothing of this has been looked at on the HDR monitor itself, only as float values and the SDR picture made of them.
  *Phase 4* (2026-10-15; `TemporalBackendInputs::hdr`, `GAME_NO_HDR_INPUT`, `GAME_BENCHMARK_POSE_TURN`): in the HDR mode the libraries are told that the picture is HDR, as it is (linear
  light, 1 at paper white, the lights above it), instead of the gamma encoded LDR picture of the SDR mode: DLSS gets `NVSDK_NGX_DLSS_Feature_Flags_IsHDR`, XeSS is initialised without
  `XESS_INIT_FLAG_LDR_INPUT_COLOR`, FSR 3's context has `FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE` instead of `FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE` and its dispatch no
  `FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB`. The flags are fixed when the feature or context is made, so each library remakes it when `hdr` differs from what it was made with
  (`featureHdr` / `contextHdr`, next to the size). Nothing exposes the picture (pre-exposure and exposure scale are 1, the libraries find the exposure themselves, as before).
  `GAME_NO_HDR_INPUT=1` tells them LDR as before (to compare); `GAME_BENCHMARK_POSE_TURN=<degrees a second>` turns the camera on the spot at a pose, for pictures in motion. Looked at
  (RTX 3050 Ti laptop, the factory demo at night over the sea, lamps lit, 2560x1331, 59% of it, camera turning 3 and 10 degrees a second, DLSS transformer and convolutional, XeSS, FSR 3,
  flags as before against new): the share of the picture above white is the same (2.4 to 2.8% in 1 to 1.2, brightest 2.24 x paper white) and the lamps' bulbs, halos and glints
  look the same in crops; the pictures differ by 9.5 to 15.8% of the pixels by more than 2 and 0.07 to 0.78% by more than 24, where two runs of the *same* build differ by 14.0 to 14.5%
  and 0.44 to 0.50% (the water and the clouds move with the clock), so this cannot tell the flags apart: they are set as the libraries' documentation says, and nothing was
  seen to get better or worse. The sun in motion was looked at too (the same demo by day, the sun 14 degrees up and ahead, the camera turning 6 degrees a second so that the disc
  and its glint cross the picture, one picture 7 s in; DLSS both models, XeSS, FSR 3 and the built-in temporal upscaler, flags as before against new): the shares above white
  are the same (8.6 to 8.7% in 1 to 1.2, 0.73 to 0.74% in 2 to 4), and the disc, its edge against the clouds and the glint's path look the same in the HDR map's crops, with no
  trail or halo around the disc in either; one picture each, a single frame of the turn, not a run of frames. *Not looked at*: anything on the HDR monitor. Validation layers (`build-debug`, Fifo, `GAME_TEST_CHANGES=hdr` with DLSS in HDR and HDR switched off under it; XeSS and FSR 3 started with HDR off and HDR switched on
  under them): only the swap chain messages the old steps give by themselves (a zero-height swap chain and a presentable image used before it was acquired).
  Found with it, older than it and not changed: a camera that stands still after the world loaded keeps a *superset* of the caves' search (`ChunkVisibility::extend()` marks a chunk
  whose regions became known as all reached, "more is drawn for a while", and nothing makes the search again while the frustum stays inside its margin): in one run 0 chunks
  hidden and 735 drawn against 250 hidden and 598 drawn, +45% triangles and about +0.6 ms of GPU time (with HDR's own 0.3 taken off), for as long as the camera does not move; it depends on when the chunks streamed in
  against the first search (HDR's swap chain being made again at the first frame changed that timing), so a still-pose comparison of two builds can differ for that reason alone.
  *Fixed 2026-10-15* (`ChunkVisibility::refinedSince`, `callsSinceWhole`, `REFINE_REDO_AFTER`, `GAME_NO_SEARCH_SETTLE`): a chunk that the search went into and whose regions became known now
  sets `refinedSince`, and the search made for a camera that stays inside its margin is made whole again, once, after 24 calls (a world that is still streaming in refines all the time:
  at most one whole search in 24 frames, 1 to 1.5 ms each); `GAME_NO_SEARCH_SETTLE=1` keeps the superset for ever, to compare. The still overhead pose over the terrain (700 blocks up,
  2560x1331, 8x MSAA, native, rays off, RTX 3050 Ti laptop), search `kept` for ever before: 13430 chunks drawn, 2165 hidden by the search, 5.66 M triangles,
  12.7 ms of GPU time; after: 10660 drawn, 5964 hidden, 4.09 M triangles (-28%), 11.3 ms. Checked: `cpu_check 40 1` ("incremental search: ok", with a new "settled exact after 23 calls": a
  camera that stays still gets exactly what a search made whole gives once refinements have come; the exact searches' hashes are the same), `GAME_CHECK_ITEMS=1` over the benchmark flight at
  half length (0 items differ, 0 chunks reached by a search made now that the kept one lacks, in 12 checks), and frozen pictures with and without it (overhead 0.03% of the pixels by
  more than 2, low 0.18%, 0.01 and 0.02% by more than 24: a few specks).
  *Darker than SDR* (reported by the player on 2026-10-15, with the monitor in HDR mode): the first version put white at the system's SDR level, which is 80 nits on that
  machine (`HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers\MonitorDataStore\<monitor>\SDRWhiteLevel` = 1000, and `DisplayConfigGetDeviceInfo` says the same: it is
  Windows' lowest setting, not a failed query), so everything that is not above white sat at 80 nits and nothing was above it. What was measured: a desktop duplication probe (an
  SDR window of a gray and windows with an FP16 scRGB swap chain of known values, the 8-bit duplication read back; the FP16 duplication is `DXGI_ERROR_UNSUPPORTED` on this
  driver) shows the compositor shows an sRGB value `S` and an scRGB value 1.0 as the same white, and that an 8-bit flip-model swap chain of a program that is not registered
  for Auto HDR is left alone; the game's own pictures, divided by the paper white, have the SDR picture's brightness to 0.5% with FSR 1, the built-in temporal upscaler, bilinear and
  DLSS. So at 80 nits the two modes should be the same, and the SDR mode looking brighter is most likely Windows' Auto HDR (`HKCU\Software\Microsoft\DirectX\UserGpuPreferences`
  has `AutoHDREnable=2097` for `build\Game\Game.exe`, and the global `AutoHDREnable=1`), which expands an SDR game and does not touch an HDR one. That was not verified (it needs the
  game's window on the screen and the setting turned off in Settings > System > Display > Graphics, which was not changed). The automatic paper white is now the brighter of 203
  nits (BT.2408's reference white for HDR graphics, what most games default to) and the system's SDR level, and the Paper white slider still goes down to 80.
- **Graphics settings** (`Game/Src/SettingsWindow.cpp`, F10 or Graphics > Settings...): tabs Display, Controls (the keys), Graphics, Ray tracing and Advanced. Display: the window mode
  (`WindowMode`: windowed, borderless over the monitor, fullscreen; `Window::enterBorderless()`), the resolution, VSync (the present modes), a frame rate limit
  (`Core/Src/FrameLimiter.cpp`: a high resolution waitable timer on Windows, then the clock) and the field of view; a change of window or resolution is staged, applied by a
  button, and then kept or reverted (15 s) in a box. Graphics: a quality preset (Low, Medium, High, Ultra, or Custom when what is set matches none:
  `SettingsWindow::currentPreset()`), anti-aliasing, texture filtering, the render scale, materials, shadows, view distance, plants, water, haze and clouds. All of it takes effect
  while the game runs: what depends on it is made again at the start of the next frame, with the device idle (`Renderer::applyPendingChanges()`): the sample count
  (`Device::setMsaaLimit()`; the scene's and the reflections' images and every pipeline), the shadow map's size (the maps and their descriptors), the anisotropy
  (`Texture::setAnisotropy()`, then the descriptors of every material and model part are written again) and the render scale (`Swapchain::setRenderScale()`: the scene is drawn into
  images of the scaled extent, resolved into `getSceneImage()` and blitted, bilinearly, into the swap chain image, over which the menus are drawn at the window's size; the
  uniforms, the occlusion pass and the reflections follow `getRenderExtent()`). The window reads what it shows from the engine every frame, so a menu or a key that changes a setting
  shows in it. `GAME_SHOW_SETTINGS=Graphics` opens it on a tab at the start (for pictures: with `GAME_SCREENSHOT_UI`; `GAME_SHOW_WINDOWS=inventory,save` opens those windows); `GAME_TEST_CHANGES=1` changes the live settings one after
  the other, a second apart, which is how the remaking is checked with the validation layers (`build-debug`: run it with `display.presentMode = Fifo` in its `settings.ini`;
  with Mailbox, on an NVIDIA card, the newest layers report "semaphore may still be in use by the swapchain" for the render-finished semaphores, which are per swap chain image
  as the guide says: it is the present mode, not the frame, and the same run with Fifo is clean). A whole benchmark flight, a flight with every ray option on, and 64 live
  changes of settings with `GAME_GPU_DRAW_CHECK=1` gave no message and no mismatch of the GPU's commands (2026-10-10, RTX 3050 Ti laptop; also clean on its AMD integrated GPU).
- **Building** (`Game/Src/BuildController.cpp`, `Brush.hpp`): a click changes a brush of blocks, not one: a width (1 to 9, `[` and `]`), a depth (`-` and `=`) and a square or
  round footprint (`Tab`), across the face that is aimed at; the menu and the status line show it, and boxes outline what a break (red) and a place (yellow) would change.
- **Game controller** (2026-10-12; `Core/Src/Gamepad.cpp`, `Engine::pollGamepad()`, `Input::getGamepad()`, the Camera menu's "Use a game controller"; `controller.enabled`,
  `controller.cursorSpeed`, `controller.deadzone`): the whole game plays with a controller (GLFW's gamepad mapping, so any pad it knows is an Xbox one: a PlayStation one's cross is A, circle B,
  square X, triangle Y), by making what a mouse and a keyboard would: `Engine::pollGamepad()` runs right after the window's events (twice a second it looks for a controller, and only a
  window in front plays), gives `Gamepad::update()` the state and applies what comes back: the cursor is moved (`Window::setCursorPosition()`: the window's own cursor, so the GUI follows by its
  callbacks; `Gui::setSoftwareCursor()` draws it in the picture, since a machine without a mouse shows none), clicks go through the window's callbacks (`Window::injectMouseButton()`,
  `injectScroll()`: the same gates as the real ones, a press over a GUI window is the GUI's), the buttons that are keys make *actions* (`Input::onAction()`, the next bullet: they do what the
  keys the player chose do; B is the one key, Escape) and the sticks go to game code through `Input` (the camera's pan is analog). Left stick: pan
  (L3: faster); right stick: the cursor (its push squared, `controller.cursorSpeed` pixels a second at most); A: left click (break, take away, choose in a menu), X: right click (place, open a
  machine); B: Escape; Y: the inventory; Start: the settings window; R3: the brush's shape; LB / RB: turn the view; D-pad up / down: tilt; D-pad left / right:
  `BuildController::cycleChoice()`, the previous / next block and then model; LT / RT: zoom out / in (the wheel, toward the cursor; over a window they scroll its list). Back held is a second layer: LB / RB
  turn the model that is placed, D-pad up / down are the brush's depth, left / right its width. `Tools/gamepad_check.cpp` (`gamepad_check`) runs the mapping on
  made-up states (dead zone, cursor, actions, the Back layer, a mouse that moved the cursor, the triggers, turning it off): 27 checks, no window, no GPU, no controller. Not tried with a real controller yet.
- **Windows of the GUI and the screen's edge** (2026-10-13; `Gui::setViewportsAllowed()`, `Gui::keepWindowsReachable()`, Help > Windows > "Bring all the windows back"): with ImGui's
  multi-viewport a window dragged past the game window's edge becomes a window of the system. In a fullscreen or borderless game window that one is behind the game's, where nothing can
  click it, and `imgui.ini` (`ViewportPos`) put it there again at every start. Now the viewports are allowed only in a windowed game window (`Engine::run()` sets it each frame from
  `Window::getMode()`), and every frame `keepWindowsReachable()` puts a window whose title bar has less than 64 pixels inside the game's window (or, with the viewports on, the screens'
  work areas) back where all of it is inside; the menu entry puts all of them one under another. `Gui::endFrame()` calls `UpdatePlatformWindows()` in every frame, also with the viewports off (it returns at once): a frame with them on after one with them off
  (the window's mode changed) asserted in a debug build that the frame before had not ended its platform windows (found by `GAME_TEST_CHANGES` under the layers). Looked at with `imgui.ini` saying a window is at x=3000 in a borderless run: the old build
  clamped it to a sliver of a system window at the screen's edge, the new one has it inside, and writes the new place.
- **Key bindings** (2026-10-12; `Core/Include/Engine/KeyBindings.hpp`, `Core/Src/KeyBindings.cpp`, `Input::isActionDown()` / `wasActionPressed()`, Settings > Controls, `keys.<id>` in `settings.ini`):
  game code asks for an `Action` (`MoveForward`, `TurnLeft`, `Inventory`, `BrushWider`, `QuickSave`, `Shadows`...: the table in `KeyBindings.cpp` has each one's name in the file, group, label,
  tooltip and default keys), never for a key; each action has two keys (W and the up arrow both move forward), and `Input` holds the `KeyBindings` it reads them with. What is not an action: the
  mouse's buttons, the number keys that choose a block, Escape. The engine's own keys (F1 to F11) are actions too: `Engine::performAction()`, run from the key callback for every action the key is
  bound to, and from the controller's presses. A key does one action: `KeyBindings::assign()` takes it from the one that had it and says which (the Controls tab shows it); a key that can't be
  chosen is Escape (it cancels). The tab: a button for each key ("Press a key..." while it waits: `Input::setKeyCapture()` stops every action and records the key; a right click empties the slot; when the
  window has been dragged out of the game's window its keys come from ImGui, `keyPressedInImGui()`), Reset for an action that is not as it was, Reset all. Saved only for the actions that differ,
  by names that do not depend on the layout (`keys.brushShape = B, none`; `LeftBracket`, `F5`, `RightShift`); a hand edited file with a key given twice keeps it for one, and a name nobody knows
  keeps the default. What a key is called on the screen is the layout's own glyph (`glfwGetKeyName`: the key right of P is "`" on a Spanish keyboard) or our word for it ("Left Shift",
  translated as `key.Left Shift`: the word "Delete" has another meaning in the menus). Every text that names a key (the menus, the help, the brush's sliders, the performance windows) takes
  it from the bindings (`KeyBindings::labelWithKey()`, `describe()`); the windows of the settings, the inventory and the saves have a `###id` so that their place is kept (the
  performance windows' titles carry their key, and are the old text so that a saved layout still finds them: rebinding it makes ImGui forget where they were).
  `Tools/bindings_check.cpp` (`bindings_check`) tests the defaults, the stealing of a key, saving and reading back, a file edited by hand, the controller's actions and the choosing of a key: 38
  checks, no window, no GPU. Not seen on screen yet (the laptop was on battery).
- **Mouse cursor and hints** (2026-10-12; `CursorShape` in `Core/Include/Engine/Gui.hpp`, `Engine::setCursorShape()` / `setCursorHint()`, the Camera menu's "Hints near the cursor",
  `ui.cursorHints`): over the game's own picture (not over a GUI window, which asks for its own) the controllers say what is under the cursor, for that frame only, and
  `Engine::render()` hands it to ImGui once the frame has begun (`Gui::setCursorShape()`, ImGui's `SetMouseCursor`, which its GLFW backend and the software cursor of a controller both
  draw): a hand over a model that can be taken away or opened, a slashed circle over a placement that costs more than the inventory holds, the four arrows while the middle button drags the
  view, and arrows along the window's edge (diagonal in a corner) while the edge scrolls it. `Gui::showCursorHint()` is a small tooltip beside the cursor saying what each button
  would do ("Left click: take away Crate", the pad's A and X when a controller is connected, "costs ...", "needs ...", the ore in reach of a miner).
- **Objectives** (2026-10-13; `Game/Src/Objectives.{hpp,cpp}`, `ObjectivesWindow.{hpp,cpp}`, `Content/goals.ini`, the `depot` key of `models.ini`, the `O` key, World > Objectives, `GOAL`
  save section): something to build toward. A *depot* is a chest with `depot = true` (`MachineSpec::depot`): what comes to its inputs, or is put in by hand (right click), is used up and counted
  (`Factory::setDeliveryHandler()`, by the item's model id; it never fills). `goals.ini` lists objectives done one after the other: `title`, `text`, `deliver = 10 ingot + 5 gear`, `reward = 4 ingot`
  (items must be models with `role = item`; a mistake is a `Content:` line and the objective is left out). The counts are totals since the world began, so what was delivered before an
  objective came up counts; a finished objective adds its reward to what the player carries (it pays for the machines when building is not free) and shows a notice over the picture for
  seven seconds. Saved by the objectives' names and the items' ids (a goals.ini that gains, loses or reorders objectives still loads: the leading ones that are done stay done). The factory
  demo's ingot chest is a depot. `GAME_SHOW_WINDOWS=objectives` opens the window at the start; `GAME_FACTORY_DEMO=60` (with `GAME_SCREENSHOT`) builds the demo that many seconds before the
  picture, and without `GAME_SCREENSHOT` it is built after six seconds (until 2026-10-13 it was built only for a picture, so earlier "factory demo" runs of the benchmark scripts were over the
  terrain). `Tools/objectives_check.cpp` (`objectives_check`): 18 checks of the deliveries, the order, the rewards, saving and a changed file.
- **Languages** (2026-10-12; `Core/Include/Engine/Localization.hpp`, `Core/Src/Localization.cpp`, the Spanish table `Game/Src/Translations.cpp`; `ui.language` = `en` | `es` in `settings.ini`,
  Settings > Display > Language, `GAME_LOG_MISSING_TR=1`): the program's texts are English literals and `tr("...")` returns what the chosen language shows; a text that is not in the table is
  shown as it is. The key is the exact English text, so a translation must keep the format specifiers in the same order (`tr()` results go to `snprintf` and to `ImGui::Text`; a
  `%s` before a `%d` in one and the other way in the other would be a crash) and the line breaks of the original (windows are laid out by them). `"Label##id"` texts are looked up whole
  first, then by the label (the id is put back, so that ImGui's identity of the widget does not depend on the language); one label with two translations ("On": a feature, a list,
  a setting) has a row of its own for the ids that differ. Windows keep a title that does not change with the language, `trWindow("Inventory", "inventory")` (`Inventario###inventory`),
  so that their place is kept. Lists for `ImGui::Combo` go through `Localization::translateItems()`. The default language is the system's (`GetUserDefaultUILanguage()`:
  Spanish whatever the country), the setting wins once the player has chosen. The default ImGui font has all the Spanish letters (á é í ó ú ñ ¿ ¡ ü) but not the ellipsis or the em dash,
  so the table uses three dots and a hyphen. Left in English on purpose: the performance overlay and the log (diagnostics), the names of keys (Alt+F4), console messages.
  Adding a language: an enum value, its code and name in `Localization.cpp`, a table next to `Translations.cpp` and one more `addTable()` call. `Tools/check_translations.py` finds
  the `tr()` literals of the sources and says which have no row, and compares each row's specifiers and line breaks with the English text (`python -I Tools/check_translations.py`);
  `localization_check` (`cmake --build build --target localization_check`) tests the lookup itself. A new text in the code needs its row in `Translations.cpp` (the script says so).

- **`Tools/`**: programs for working on the engine without the game, built only when asked for by name (`add_subdirectory(Tools EXCLUDE_FROM_ALL)`
  in the root `CMakeLists.txt`). Now `cpu_check` (see above), `gamepad_check` (the controller's mapping on made-up states), `localization_check`, `bindings_check` and `check_translations.py` (the translating, see Languages; the keys, see Key bindings) and `visibility_check` (`build/Tools/visibility_check.exe [radius [x y]]`: generates the terrain, takes the chunks the game would draw from five cameras, draws their triangles into a software depth picture of 2560x1331 pixels with 2x4 samples, and counts what became of the triangles: seen, hidden behind nearer surfaces, covering no sample, facing away, off the picture, and what the game's coarse depth test (256x144 parts) would take out of them at chunk or cluster granularity; it is what says how little a finer culling can win here: 3 to 5% of the triangles in the high views, 24 to 36% in the low ones); they compile the world generator's sources of `Game/Src` themselves and link `Core`.

## CMake wiring notes

- `find_package(Vulkan REQUIRED)` is called once, in the root `CMakeLists.txt`, before
  `add_subdirectory(Core)`. The resulting `Vulkan::Vulkan` target is therefore visible in every
  subdirectory added afterwards (`Core`, `Core/Dependencies/imgui-docking`, ...) without repeating
  the call — don't re-add it there.
- `Core/CMakeLists.txt` does `include(Dependencies.cmake)` before defining the `Core` target, so
  the `glfw`/`glm`/`imgui`/`stb`/`tinyobjloader`/`tinygltf`/`zstd` targets exist by the time `Core` links against
  them. Build order is root → `Core` (→ its own dependencies) → `Game`.
- The shaders are compiled with the SPIR-V capabilities `spvRayQueryKHR` and `spvImageQuery` added to the profile; `scene`, `model` and `airmap` are compiled a second time with
  `-DRAY_TRACING` (`add_slang_shader_rt()` in `Game/CMakeLists.txt`) into `<name>_rt.spv`, which only a device with ray queries can load.
- Single-config generator (Ninja) is assumed throughout; there's no `$<CONFIG>`-subdirectory
  handling for multi-config generators (Visual Studio / Ninja Multi-Config) since they aren't used.
- `#define TINYGLTF_IMPLEMENTATION` lives in `Core/Src/GltfLoader.cpp` (which leaves tinygltf's own stb_image out: `TINYGLTF_NO_INCLUDE_STB_IMAGE`, so the pictures are
  decoded by the one stb_image of `Texture.cpp`, and `TINYGLTF_NO_STB_IMAGE_WRITE`: nothing is written).
- `#define STB_IMAGE_IMPLEMENTATION` lives in `Core/Src/Texture.cpp`,
  `#define STB_IMAGE_WRITE_IMPLEMENTATION` in `Core/Src/ImageFile.cpp` and
  `#define TINYOBJLOADER_IMPLEMENTATION` in `Core/Src/ModelLoader.cpp` (which pull in
  `stb_image.h`'s/`stb_image_write.h`'s/`tiny_obj_loader.h`'s actual function bodies, not just declarations) — each is the
  one `.cpp` that calls into its library. Only one TU in the whole program may define each of these,
  so don't add them anywhere else.
- `Core` uses a precompiled header (`target_precompile_headers`): `vulkan_raii.hpp` alone costs ~3 s
  per translation unit. `GLFW_INCLUDE_VULKAN` is a `Core` compile definition (not a `#define` in a
  header) so every include of `<GLFW/glfw3.h>` gets the Vulkan C header and never the OpenGL one.
  `CMAKE_CXX_SCAN_FOR_MODULES` is `OFF` (root `CMakeLists.txt`) since nothing uses modules.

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
