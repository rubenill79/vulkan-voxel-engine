# ADR 009: The graphics foundation: library, device, memory, frames and shaders

Status: **proposed and coded 2026-10-21** (the three owner questions were taken as answered with the recommendations when the
owner said "code it"; the code is uncommitted and the section "Result" says what it showed and what it did not). Everything below is
still **[P]** until the windowed run (`Game --window --frames 12000 --stress`) has been done by the owner. It is the first piece of
phase 2 (the plan's section 8): a window, a Vulkan device, a swapchain, a frame loop with the retirement of resources, and the
shader pipeline, up to a window that clears and presents with zero validation messages and an offscreen path that a test can
read back. The render graph, the descriptor model (bindless), the render thread and everything that draws a scene are **not**
in this record (section "What is not in this record"): they need two real passes to schedule before they can be designed
rather than guessed.

## Question

What is the smallest base of the graphics layer (L2) that the rest of phase 2 can stand on without being rewritten: where does
it live in the build, how does it choose and create a device, where does GPU memory come from and how is it counted, how do
frames in flight share resources without a use-after-free, how does a shader reach the GPU and reload live, and how is any of
it tested on a machine, and in a CI, that may have no GPU?

## What the rest of the engine asks of it

1. **Layers hold** (plan section 4). L2 depends on L0 and L1 and nothing depends on L2 but the editor and the game. Today `Core`
   links `glfw`, `imgui`, `Vulkan::Vulkan` and carries Vulkan-Hpp's compile definitions, though no line of it uses them: every
   one of the 1,157 tests and every rebuild of `Core` pays for a graphics stack it does not touch.
2. **Validation is a test, not a habit.** `vibe-coded`'s CLAUDE.md ends nearly every entry with "a debug build under the
   validation layers: clean", by hand. Here the layer's messages go to `logging::write` on the channel `vulkan.validation`
   (already the design in CLAUDE.md) and a scripted run ends by asking the channel's counts.
3. **Resources that frames in flight still use must not be destroyed under them**, from any thread (a job that drops a mesh
   while the GPU draws it). ADR 004 listed "per-frame generations (phase 2)" as not there yet; this is it.
4. **The GPU's memory is counted like the CPU's** (ADR 004): the `memory` command shows it, a budget warns. The reference
   renderer called `vkAllocateMemory` for each buffer and image, which stops at the driver's allocation limit (4,096 on most
   desktop drivers) once a streamed world has thousands of meshes.
5. **Shaders are assets** (A10): edited live, recompiled by the asset database, a broken edit keeps the last good module.
   `Game/CMakeLists.txt` compiles one shader at build time today, skipped because its input does not exist; the plan says the
   asset pipeline replaces it.
6. **Testable without a window** (CLAUDE.md: image regression with a tolerance, "no mocks of Vulkan"). A device that can only
   be made for a surface cannot be tested on a machine that has none.
7. **The numeric model reaches the GPU in one place** (ADR 008): `universe::relative()` makes the `float` offsets, and the
   renderer takes a camera and offsets, never a world position. Nothing in this piece touches it; it is the reason the
   uniform data of a frame is built on the CPU from `double` poses.

## What exists (measured or read, 2026-10-21)

- **This machine:** Vulkan SDK 1.4.357, `slangc` 2026.13.1, an NVIDIA GeForce RTX 3060 Ti (discrete, driver 617.14) reporting
  Vulkan 1.4.351. MSYS2 has `vulkan-memory-allocator` 3.4.0 (the SDK's `Include/` does not ship VMA).
- **`slangc -depfile <path>`** writes the source dependencies in Makefile syntax: an importer can learn a shader's `import`s and
  `#include`s from the compiler itself and hand them to `ImportContext::readDependency`, so that editing `common.slang` reimports
  every shader that uses it. (Read from `slangc -h`; not yet run on `vibe-coded`'s shaders.)
- **`vibe-coded`** (the reference, `git show vibe-coded:<path>`): `Device.cpp` 458 lines, `Swapchain.cpp` 286, `Window.cpp` 287,
  `Pipeline.cpp` 608, `Renderer.cpp` 2,435 (one class that does everything), `MeshPool.cpp` 257 (suballocates meshes in big
  buffers, which is why it survived without a general allocator). It requires a surface to create the device, uses two frames in
  flight with per-frame fences, loads `.spv` files from a folder, and ends its validation notes with "only the known swap chain
  semaphore messages". Its window, swapchain and device code is the part worth porting; `Renderer.cpp` is the part not to copy.
- **Not found, not exhaustive:** a software Vulkan driver for MSYS2 under the names `vulkan-swrast` and `swiftshader`. On the
  Linux runner, Mesa's lavapipe is an `apt` package (from memory, not tried).

## The design

### A. A `Render` library, beside `Core` (question 1)

`Render/` is a static library (`Render/Include/<Subsystem>/`, `Render/Src/<Subsystem>/`, the same layout as `Core`), linking
`Core` and owning everything that touches the window or the GPU: `Window/` (GLFW), `RHI/` (namespace `rhi`) and, later,
`RenderGraph/`, `Shaders/`. The links to `glfw`, `imgui`, `Vulkan::Vulkan` and Vulkan-Hpp's definitions
(`DISPATCH_LOADER_DYNAMIC`, `NO_STRUCT_CONSTRUCTORS`, `HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS`) move from `Core` to `Render`; the
submodules stay in `Core/Dependencies/` (no churn in `.gitmodules`), and `tinygltf` follows its loader when that is written.
`Game` links both. The build then enforces the layer rule: `Core` cannot include a Vulkan header because its target cannot see
one. `CoreTests` stays free of the graphics stack; `RenderTests` is its own executable (the way `FmaTests` is), under
`Tests/Render/`, excluded from `CoreTests`'s glob.

### B. Instance and device

- `rhi::Instance`: the dynamic loader, `VK_LAYER_KHRONOS_validation` when the cvar `render.validation` is on (on in Debug), the
  debug messenger writing each message through `logging::write` (level from the severity, text untouched, any thread).
- `rhi::Device`: a physical device chosen by score (discrete before integrated, then device-local memory; the cvar
  `render.gpu` names one), from the candidates that have **Vulkan 1.3 with the features of A8** (dynamic rendering,
  synchronization2, timeline semaphores, buffer device address, descriptor indexing) and, **only if there is a surface**, a
  queue family that presents to it. Ray queries, acceleration structures and mesh shaders are *optional* and recorded in a
  `DeviceCaps` value, never asked for unless present (a device made with a feature it lacks fails). A refused GPU is listed on
  the log with the first thing it lacks.
- One graphics-and-compute queue family to begin with. A separate transfer queue is added when a measurement of streaming
  uploads asks for it.
- **The surface is optional**: with none the device is for offscreen work, which is what the tests and the tools use.

### C. Memory: VMA, counted (question 2)

Images, buffers and every allocation that is not a mesh arena go through the Vulkan Memory Allocator, as a new submodule with
`add_subdirectory(... SYSTEM)` like the others. Its `VkDeviceMemoryCallbacks` report each `vkAllocateMemory` and free, and
`VK_EXT_memory_budget` gives the heap budgets. ADR 004's `Category` is a `pmr` resource, which a GPU heap is not, so the
tracker gets a **counting-only form** (`note(bytes)` and `unnote(bytes)` with the same exact limit and soft budget, no upstream):
the `gpu.<heap>` categories then appear in the `memory` command beside the CPU's. The mesh arenas of phase 5 (big buffers
suballocated by the world) sit on top as one VMA allocation each. VMA's own pools are not used until a measurement asks.

### D. Frames in flight and the retirement of resources

- **Two frames in flight** to begin with (the reference's number; two against three is a measurement of latency against
  throughput, later and with the cvar `render.frames_in_flight`, 1 to 3).
- **One timeline semaphore for the queue**: the value is the frame number. The CPU waits for `frame - N` before it reuses that
  frame's command pool, uniform memory and staging. Binary semaphores are used only where the swapchain needs them, and the
  semaphore the present waits on is **one for each swapchain image**, not for each frame in flight (what the validation layer's
  rule on reuse asks, and very probably the "known swap chain semaphore messages" of the reference; to be shown, not assumed).
- **`rhi::Retire`**: `retire(resource)` from any thread puts the owning handle in a list under the frame number that last
  recorded it; the frame loop frees what the timeline has passed. ~~Each thread appends to its own list and the loop merges them
  at the start of a frame~~ **Coded as one lock-free stack** (a Treiber stack: one compare-and-swap on a head, the loop takes the
  whole stack with one exchange at the start of a frame and frees oldest first), so a job that drops a mesh takes no lock; see
  "Result" for what a thread pays. RAII owners call `retire` in their destructors, so the
  common mistake (destroying a buffer a pending frame reads) cannot be written by accident.
- **Swapchain:** recreated on out-of-date, suboptimal and a resize, skipped while minimized (a framebuffer of 0 by 0); present
  mode from the cvar `render.present_mode` (Mailbox, Fifo, Immediate; Fifo is the fallback every driver has); an 8-bit sRGB
  format first. HDR output is ported later, behind the same type.
  `HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS` means a result is a *success* that must still be read: the swapchain code checks it.

### E. The frame loop (no render thread yet)

`Game`'s `main` composes `app::Application` (which stays headless, for tests, tools and a dedicated server), a `Window` and an
`rhi::Device`, and runs: poll the window, `application.tick()`, record, submit, present. Window events that other systems care
about (resized, closed, focus) are published on the `events::EventBus`; raw input is a separate step of this phase. Command
buffers are recorded on the main thread at first; the shape that leaves room is one command pool for each (frame, thread), so
that recording in jobs is an addition and not a rewrite. Whether a render thread fed by immutable frame packets (A4) is worth
its cost is for a measurement of the CPU frame once a scene exists: the reference's was 3.8 to 5.3 ms at its overhead pose.

### F. Shaders as assets (the probe decided: libslang in the process)

A `.slang` importer in the asset database compiles to SPIR-V; the includes are asked of the virtual file system through
`ImportContext::readDependency`, so the dependencies are exact (editing `common.slang` imports again every shader that includes
it; `dependentsOf` says which) and need no `-depfile`. A failed compile is a `Failed` asset with the compiler's text, and the last
good module stays in use. **The compiler is `libslang` in the process**, loaded by name at the first compile (`LoadLibrary` of
`slang.dll`, from `$VULKAN_SDK\Bin` first; `dlopen` of `libslang.so`), so that a machine without the SDK still builds and runs
everything but the shader importer; only `slang.h` is needed at build time, and without it the importer says that no compiler is
available. **The probe** (`vibe-coded`'s `scene.slang`, four entry points, this machine): `slangc` as a process 490 ms for each
compile; in the process, 8.8 ms to load the library, 116 ms for the global session (once), then about 320 ms for each compile. The
SPIR-V is not byte-identical to `slangc`'s (the same text always gives the same bytes, which a test holds). Two facts the probe
did not give and the code found: a diagnostic reads `error[E20001]: unexpected token` and, on the next line, ` --> shaders/broken.slang:3:16`
(rustc's form, not `file:line:col:` first; the importer's error keeps it whole and a test holds the `file:line:` part), and **an edit
to a comment changes the SPIR-V** (line information is in it), so a shader's version goes up on any edit to its text.

**What a shader is as a resource** (a deviation from the first text of this section): `ShaderBinary`, the SPIR-V and the list of
entry points with their stages, in the engine's binary format as the cooked result, decoded by `shaderDecoder()` with the
trusted limits and a check of the magic number and of the size in words. It holds **no `VkShaderModule`**: a module is only needed
while a pipeline is made (`createShaderModule`), and the Vulkan 1.3 driver keeps what it needs. The owner of a pipeline watches
`version()` of its shader resource and, when it goes up, makes the new pipeline and **retires the old pipeline** through D (the
GPU test does exactly this); what is retired is the pipeline and never the module. `AssetResources<ShaderBinary>` and the
`assets::Updated` events do the rest, as for any other resource.

### G. Tests (question 3)

- **Pure parts, in `RenderTests`, everywhere:** the retirement list (frame numbers, from many threads, nothing freed early or
  twice), the device scoring and the feature check on fake property structures, the present-mode and format choices, the
  swapchain's resize/minimize decisions, the counting categories. These are the ones a mutation pass can run on.
- **Label `gpu`, opt-in** (`ctest -L gpu`, as CLAUDE.md says): a device without a surface; a clear and a readback that must be
  exact; a triangle drawn offscreen and compared with a frozen picture with a tolerance (a GPU is not bit-identical across
  vendors, A16: the picture is a preview, never a golden hash); 1,000 offscreen frames with **zero** validation messages, every
  retired resource freed and the `gpu.*` categories back to zero at the end; a shader edited and reloaded between frames.
- **A scripted windowed run** (`Game --frames N`, with resize and minimize steps injected) that ends by asking
  `Channel::count` of `vulkan.validation` for errors and warnings and exits non-zero on any. Run by hand and by the owner, since
  a window is needed. It is the "zero validation errors in a scripted run" of the testing section.

## What is not in this record

- **The render graph** (automatic barriers, transient resources, the frame graph made visible): the next record, once there are
  two passes (the clear and a test scene) that need ordering.
- **The descriptor model** (bindless textures, buffer device addresses, push constants): with the render graph, since passes and
  their bindings are designed together. The reference's "push constants + global UBO" is the thing it replaces.
- **A render thread and frame packets**, **GPU-driven culling**, **upscalers and HDR**, **ImGui in the frame** (the debug UI is the
  second step of phase 2), **input actions**, **GPU timestamps** (the profiler's GPU half) and **the model and texture
  importers**: later steps of the phase, each on top of this base.
- **Software Vulkan in CI**: see question 3.

## Decisions (all [P])

1. **A `Render` library beside `Core`**, with the graphics links and definitions moved out of `Core`.
2. **The device is made with or without a surface**; Vulkan 1.3 and the features of A8 are required, the rest optional.
3. **VMA for allocations, counted by the memory tracker** through a counting-only form of `Category`.
4. **One timeline semaphore, two frames in flight, `rhi::Retire` for anything a frame may still use**, a present semaphore
   for each swapchain image.
5. **Validation messages are log lines**, and a scripted run fails on any error or warning.
6. **Shaders are assets**: an importer, dependencies from the compiler, a broken edit keeps the last good module.
7. **`app::Application` stays headless**; the window and the device are composed beside it by `Game`.

## Questions for the owner

All three were taken as answered with the recommendations when the owner said "code it" (2026-10-21).

1. **A `Render` library beside `Core` (recommended), or the graphics code inside `Core`?** One library is the status quo and no
   CMake work; the cost is that everything rebuilds and every test links a graphics stack, and a lower layer can include a
   Vulkan header without the build noticing. The plan says "one `Core` or several is not decided yet": this is the moment it
   starts to matter, and the split is cheapest before there is code on both sides.
2. **VMA as a new submodule (recommended), a sub-allocator of our own, or one `vkAllocateMemory` for each resource as the
   reference did?** VMA is MIT, header-only, maintained by AMD and in every serious Vulkan codebase; it costs one more
   dependency and a counting hook. Our own allocator is more code to get right and test for no gain; the per-resource way
   stops at the driver's allocation limit in a streamed world.
3. **GPU tests: opt-in on the owner's machine only for now (recommended), or software Vulkan in CI as well?** CI has no GPU, so
   a `gpu` test could run there only on Mesa's lavapipe, probably on the Linux job only (there seemed to be nothing for MSYS2).
   It would cost a few more minutes of a run that is limited (CI runs only on a push to `master`), and a software rasterizer
   differs from a real GPU in ways that make a picture comparison need its own tolerance. I would leave it until the offscreen
   tests exist and a probe on a throwaway branch shows the price.

## What the coding has to show

- **A window** that opens, clears, presents, resizes, minimizes and restores, and closes, with **zero** validation errors or
  warnings over a scripted run of at least 10,000 frames that includes 20 resizes, 5 minimize cycles and a present-mode
  change; and the same offscreen with no window at all.
- **The retirement list under load:** 8 threads retiring 100,000 resources while frames advance, none freed before the
  timeline passes its frame, none twice, all freed at the end (live counters, not trust).
- **Numbers, Release, on this machine:** device creation, swapchain recreation, an empty frame's CPU time (record, submit,
  present) at 2 and 3 frames in flight, the time to compile `scene.slang` both ways (the probe of F), the cost of a `retire`
  and of a counting category's `note`.
- **Reload:** an edit to a shader and to the shader it includes changes the next frame's picture, a syntax error keeps the old
  picture and the compiler's line in the log, and the validation count stays zero throughout.
- **A pass of deliberate breakages** on the pure parts (the retirement frame comparison, the scoring, the feature check, the
  minimize rule), as for every piece; on the GPU parts, one thing broken on purpose per kind of resource to show the
  validation count or a readback fails.
- **Not claimed without evidence:** Linux (the syntax check of the new files only, until a Linux machine or CI runs it), other
  vendors' GPUs (this machine is NVIDIA only), HDR and multi-monitor behaviour.

## Consequences and costs

- One more library, one more test executable and one more submodule. In return, `Core` and its tests stop paying for Vulkan.
- `Core/CMakeLists.txt` and `Tests/CMakeLists.txt` change in the same commit as the code that needs it (not scaffolding on its
  own: it is tied to this piece), and the CI workflow adds the new target to the builds it already does.
- The plan's A8 and A4 rows and section 6.3 get their first lines of "written" when this is coded, and the memory layer's
  entry in CLAUDE.md gets the counting form.

## Result (2026-10-21)

Coded on the owner's "code it", **uncommitted**. The three questions were taken as answered with the recommendations: a `Render`
library beside `Core`, VMA as a submodule (v3.4.0, `Core/Dependencies/vma`), GPU tests opt-in with no software Vulkan in CI.

**What exists.**
- `Render/` (namespace `rhi` for `RHI/`, `window` for `Window/`, `shaders` for `Shaders/`): `RHI/Policy.hpp` (which frame to wait
  for, the slot of a frame, present mode, surface format, extent, image count and what to do about a framebuffer: pure),
  `RHI/DeviceSelection` (the candidates, the required features, the score and the choice: pure), `RHI/Retire` (`Retirer`),
  `RHI/Validation` (the layer's messages as log lines on `vulkan.validation`, and their counts), `RHI/Instance`, `RHI/Device` (made
  with or without a surface, VMA, a counting `gpu.heapN` category for each memory heap of the GPU), `RHI/Barriers` (`scopeOf`,
  `imageBarrier`, `transitionImage` with synchronization2), `RHI/Resources` (`Buffer` and `Image`, retired by their destructors),
  `RHI/Frames` (`FrameLoop`: the timeline semaphore, one command pool and acquire semaphore for each slot, `skip`),
  `RHI/Swapchain` (a render-finished semaphore for each image, recreation, minimize), `RHI/Offscreen` (a target that clears,
  draws and reads back), `RHI/RenderCvars` (`render.validation`, `render.gpu`, `render.present_mode`, `render.frames_in_flight`),
  `Window/Window` (GLFW; resized, iconified and close requests published on the event bus), `Shaders/ShaderBinary`,
  `Shaders/SlangCompiler` and `Shaders/SlangImporter`.
- `Core` no longer links GLFW, ImGui, stb or Vulkan and no longer carries Vulkan-Hpp's definitions. Two small additions to it:
  `memory::Category::note` and `unnote` (the counting form of C, for a category without a limit: an `ENGINE_ASSERT` says so), and
  `app::Options::defineCvars`, a function the application calls right after the core's cvars are defined and before any layer is
  read, so that a restart cvar of the graphics layer takes its value from the settings file, the environment or the command line
  like the core's (a cvar defined after `create` would not).
- `Game --window [--frames N] [--stress]`: Application + Window + Instance + Device + Swapchain + FrameLoop, clearing the window to a
  colour that moves. `--stress` resizes the window every 500 frames, minimizes it every 2,000 (and restores it a few dozen skipped
  frames later), changes `render.present_mode` every 3,000, and **exits 1 if the validation channel counted any warning or error**. It
  **turns the validation layer on whatever `render.validation` says** (a Release build has it off, and a pass with no layer would mean
  nothing; found when the owner's first run was of a Release build) and **fails at once if the layer cannot be loaded**. Without
  `--window` it is the headless program it was.

**Deviations from the design above, each found by the coding.**
1. `Retirer` is one lock-free stack, not a list for each thread (section D).
2. A shader resource holds SPIR-V, not a module (section F).
3. **`shaderDrawParameters` is a required feature.** Slang's `SV_VertexID` is zero-based, as in HLSL, and its SPIR-V declares the
   `DrawParameters` capability; the validation layer said so on the first triangle (`VUID-VkShaderModuleCreateInfo-pCode-08740`).
   It is core in Vulkan 1.1, so no GPU that has 1.3 lacks it.
4. An `Image` made only for transfers has no view (the view's rules forbid one); the others have one of all their levels.
5. `gpu.heapN` categories count; they have **no budget yet**. `VK_EXT_memory_budget` is the follow-up that sets them, and a cap on a
   GPU heap belongs in the allocator's own options. The allocator keeps an empty block for the next allocation, so a heap's count
   returns to zero when the device is destroyed and not when the last resource is freed (the tests say so).
6. The validation callback is declared with the C types and cast to whichever type the headers in use ask for: Ubuntu 24.04's
   Vulkan-Hpp (1.3.275) and the SDK's (1.4.357) disagree about it (found by the syntax check against Ubuntu's headers).

**Measured** (Release, this machine: RTX 3060 Ti, driver 617.14, the GPU not idle, 3 to 7%, so the last digits are noise).
- Instance, 92 ms the first time in a process, without the validation layer (the loader loads), and 17 ms the next time, with it;
  device, 38 and 32 ms.
- An **empty frame** (begin, a clear of a 1280 by 720 offscreen image, submit; 20,000 in a row): 54.5 microseconds a frame with one
  frame in flight, **28.6 with two and 29.1 with three** (`begin()`, the wait on the timeline and the pool reset, is 43.6, 18.9 and
  16.8 of them). With the validation layer on: 120, 92 and 83. A third frame in flight buys nothing on an empty frame; its worth is for
  a measurement of a real scene, with the cvar.
- `retire`: **36 ns** one thread (an allocation and a compare-and-swap), 37 ns to free each; 208 ns from 8 threads at once and 484 from
  16, the slowest thread's average (one head, contended). At the rate of drops that a frame makes this is nothing; a mesh pool that
  drops thousands of meshes in a frame from a dozen threads should retire a batch at a time (one `retire` of a vector).
- `Category::note` plus `unnote`: **7.3 ns** a pair with one thread and 10.6 with 16, against 30 and 69 ns for an `allocate` and
  `deallocate` of 4 KiB through the same category: counting a block someone else allocated is cheaper than allocating it.
- Not measured: swapchain recreation and a frame that presents (they need a window; the `--stress` run prints the frames, the time
  of the CPU in each, the swapchains made and the validation count when it ends).

**Tests.** `RenderTests` 43 cases (the policies on every edge, the scoring and the feature check on made-up devices, the retirement
list with 8 threads retiring 100,000 things while frames advance and `collect` runs, the validation text and counts, the barriers
field by field, the shader binary, the cvars, and, where the SDK's `slang.dll` is found, the compiler, the importer and the reload of a
shader through the asset database; **without the SDK the compiler's tests say `skipped` and return**: run `RenderTests -s`), and
`RenderGpuTests`, 10 cases that open no window and run only with `-DENGINE_GPU_TESTS=ON` (`ctest -L gpu`): the device made for no
surface, a clear read back exactly, a skipped frame, 1,000 frames at two and at three in flight that make and drop a buffer and an
image each (every retired thing freed, the `gpu.heapN` counts back to zero, zero validation messages), a triangle compiled from
Slang and drawn offscreen, a shader and the file it includes edited (the picture changes, a syntax error keeps the old picture, the fix
brings the new one) and a module that is not SPIR-V refused. With the tests of `Category::note` (3) and of `defineCvars` (1): **1,214
CTest entries pass in Debug and in Release under `-Werror`**, 10 of them the `gpu` ones.

**Deliberate breakages: 165 that compiled, 160 caught and 5 that cannot be told apart** (13 more did not compile under `-Werror`, an
unused parameter or variable, and were rewritten). The first pass (144) caught 119 and found **15 gaps in the tests**, and the GPU pass a sixteenth, all now closed: the
surface format in the wrong color space listed before the right one, the height of the extent clamped with the minimum of the width,
the highest level of the validation channel not counted, the fields of the barrier that `transitionImage` records (seven; the barrier
is now `imageBarrier`, a pure function the test reads), a header of four words accepted as SPIR-V, the trusted limits of the decoder
(a module over 16 MiB), the check in `createShaderModule` (now a GPU test), the restart-only mark of `render.frames_in_flight` and of
`render.gpu` and, found by the GPU pass, **a `skip` that did not signal the timeline** (a later frame's value hid it; the test now
ends on a skipped frame, and the broken code hangs until the test's time limit). The GPU pass broke on purpose one thing in each kind
of resource: a buffer and an image destroyed at once and not retired, the wait for the timeline removed, the stamp of the retirer
removed, the pool reset removed, `collect` removed from `waitIdle`, the layout of the readback changed, the heap's `unnote` removed and
its `note` wrong; all caught, by the validation layer or by a count. **The 5 left cannot be told apart:** `>=` for `>` where frame and
frames in flight are equal (both give 0), `(frame - 1) % n` for `(frame + n - 1) % n` (the same for every frame from 1), the
all-ones marker of the extent read from the height and not the width (the specification makes them one), `count = min` for
`count = max` where `min + 1 > max` (they are equal), and the NDEBUG default of `render.validation` in a Debug build (the Release
build holds it: caught there).

**Linux:** the syntax check, as in the plan's earlier pieces, of the 29 new `.cpp` files and the changed `Application.cpp`,
`Category.cpp` and `Game/Src/main.cpp` for x86_64 Linux against Ubuntu 24.04's libc, libstdc++ 14 and `libvulkan-dev` 1.3.275, without `slang.h` (as CI
has it): clean, after the callback of deviation 6. CI itself has not run on this code; its jobs need nothing new (the Vulkan headers
and the loader are already installed, VMA is a submodule, and `RenderTests` is one more executable that CTest finds).

**Not shown.**
- **The windowed run.** Nothing here opened a window. The scripted run is the owner's: from the build folder,
  `Game.exe --window --frames 12000 --stress` (23 resizes, 5 minimize and restore cycles, 3 present-mode changes; it exits 0 only if
  the validation layer said nothing). Until it has been done the swapchain, the per-image semaphores and the surface path of the
  device are code that compiles and is read, not code that ran. The "known swap chain semaphore messages" of the reference are
  predicted to be gone, not shown.
- Synchronization validation is not enabled, so a missing barrier that is only a hazard (the host barrier of the readback, a read
  after a write in another stage) is not seen by the tests; the readback is checked by its bytes, and the barriers are the table's.
- Other vendors' GPUs, Linux at run time, HDR, several monitors, a device with no Vulkan 1.3 (the refusal is tested on made-up
  devices only), and a `Game --window` on a machine with the validation layer missing (the instance warns and runs without).
- Software Vulkan in CI (question 3): not tried, as agreed.
