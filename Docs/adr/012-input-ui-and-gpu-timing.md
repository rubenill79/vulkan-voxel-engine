# ADR 012: Input, the debug UI on a frame, GPU timestamps, and the first scene in a window

Status: **proposed 2026-11-07; the four questions for the owner (section "Questions for the owner"), each with a
recommendation first, were taken as answered with the recommendations on 2026-11-14; coded and tested 2026-11-15, with its "Result" at the
end, nothing committed.** Everything below is **[P]**
until the owner's windowed run is in.
It is the fourth piece of phase 2, after ADR 009 (`Render/`: device, memory, frames, retirement, shaders as assets), ADR 010
(descriptors, pipelines, textures and models as assets, a scene drawn offscreen) and ADR 011 (the render graph). Those three left one thing
undone that this record cannot go around: **no window has ever shown a frame of the engine's own scene** (the owner's
`Game --window --frames 12000 --stress` is still the first run of ADR 009's path, and ADR 011's graph is compile-checked there). So this
record is also the one that puts the scene in front of a person, which is spike S1's render half and phase 2's exit criterion.

## Question

What does the engine need so that a window shows a scene you can fly through, from 1 AU to 1 m, with **input that is data and not a
window library's key codes**, a **debug UI that is a pass of the frame graph** and can show the graph, the timings and the console,
**GPU time per pass next to the CPU's zones**, and the shaders, textures and model of that scene **reloading live** while it runs (the first
half of phase 2's exit criterion: "a test scene reloads shader, texture and model live; the frame graph is visible", whose second half
ADR 011 gave as a console command)?

## What the rest of the engine asks of it

1. **Spike S1's picture (A1).** The headless half is measured (ADR 008: offsets under 0.001 pixel from 1 AU to 1 m); what is open is the
   picture: reverse-Z over nine orders of magnitude, no jitter or z-fighting, a camera that moves in `double`, drawn through the graph.
   That needs a window, a camera and input.
2. **Modding is a pillar (plan, section 3).** A mod adds things a player can do, so **what a player can do cannot be a closed enum**:
   `vibe-coded`'s `Action` is 30 values in a header that also includes GLFW's, and a mod cannot add a 31st (its rebinding saves `keys.<id>`
   by a stable id for each of the 30, which is the right idea in the wrong container).
   Here an action is a stable name that the engine, the editor, the game or a mod registers with default bindings, and bindings are data
   (serialization layer, versions, a schema for the editor).
3. **Layers (ADR 009).** `Core` links no GLFW; the plan puts "input actions" in L1 (engine services) and the window in L2. So the state
   of the keyboard and the action map are in `Core` and know nothing of GLFW, and only `Window` does.
4. **The editor is next (phase 3):** an inspector made from reflection, a console, undo, docking, previews. It stands on an ImGui that
   lives in the frame like any other pass, whose textures are the engine's textures (a preview of a generated terrain is an image in a
   window), and whose memory, uploads and barriers are the engine's, counted and checked by the same oracle.
5. **GPU time per pass.** ADR 011 gave every pass a profiler zone, `render.pass.<name>`; **it measures the CPU's time to record the pass**
   (`profiler::now()` before the barriers and after the record function), which says nothing about the GPU. A claim of speed about a pass
   needs the GPU's number, and the plan lists "GPU timestamps" under the profiler since the start.
6. **Tests without a window (ADR 009 G).** The input state and the action map are pure; the conversion of ImGui's draw data is pure;
   the picture of a window of widgets is an offscreen image regression; timestamps are checked on the offscreen device. A scripted run
   (`--stress`, later a recorded input) feeds events through the bus, as the window does.
7. **No stall in a frame, one queue, one owner thread (ADRs 009, 010, 011).** Anything that makes the queue idle in the middle of a frame
   undoes what the timeline semaphore and the per-slot pools were built to give.

## What exists (read or measured, 2026-11-07)

- **`window::Window`** installs GLFW callbacks for the framebuffer size, iconify and close, and nothing else: no key, mouse button, cursor,
  scroll, character or focus callback and no way to capture the cursor. What it publishes (`Resized`, `Iconified`, `CloseRequested`) is
  queued on the bus and delivered at `dispatch()`.
- **`runWindowed` in `Game/Src/main.cpp`** is a 150-line function that makes the window, instance, surface, device, swapchain, frame loop,
  executor and graph and runs the frames; its graph is one clear of the swapchain image. `Game` mounts only `Game/Resources/`, which
  holds no model, no texture and no engine shader: `Render/Resources/shaders/scene.slang` is reached only by the GPU tests, through
  `ENGINE_RENDER_RESOURCES_DIR`. `Application` has no main loop of its own (its "not there yet").
- **ImGui** (`imgui-docking`, v1.93.0-docking) is built as a library with the GLFW and Vulkan backends and **called by no code**.
- **ImGui's own Vulkan backend, read in the submodule** (`imgui_impl_vulkan.cpp`): it supports dynamic rendering and a font atlas that
  grows (`ImGuiBackendFlags_RendererHasTextures`: the renderer is asked to create, update and destroy `ImTextureData`). Its texture upload
  is one function (`ImGui_ImplVulkan_UpdateTexture`, line 800), run from inside `ImGui_ImplVulkan_RenderDrawData` for each texture that is
  new or changed, that **makes its own staging buffer with `vkAllocateMemory`** (not VMA: not in the `gpu.heapN` counts), records its
  own command buffer with its own barriers, **`vkQueueSubmit`s it and calls `vkQueueWaitIdle`, commented `FIXME-OPT: Suboptimal!`**
  (lines 992 to 996). That happens on the first frame and whenever a glyph not seen before is drawn. A user texture is a descriptor set of
  its own pool (`ImGui_ImplVulkan_AddTexture`): a second descriptor model beside the bindless set.
- **GPU timestamps:** `DeviceCaps::timestampPeriod` is read and nothing else is: no query pool, and the queue family's
  `timestampValidBits` is not read. On this machine (`vulkaninfo`, driver Vulkan 1.4.357): `timestampComputeAndGraphics` true,
  `timestampPeriod` 1 ns, **`VK_KHR_calibrated_timestamps` and `VK_EXT_calibrated_timestamps` are both listed**.
- **The profiler** (`Core/Include/Profiler/`) holds CPU zones by thread and frame boundaries; a `Capture` is names, one `ThreadTrack` for
  each thread, and frames; `summarize` and `writeChromeTrace` are functions of a `Capture`. Zone names must live as long as the program
  (the executor interns `render.pass.<name>` in a never-freed set). `profiler::now()` is `std::chrono::steady_clock`, which is the
  Windows performance counter here (ticks of 100 ns, as the profiler's own measurements found).
- **The reference** (`vibe-coded`): `Input.hpp` (a `Key` enum of 44 keys with GLFW's values), `KeyBindings` (the closed `Action` enum, two
  key slots, `settings.ini`), `Gamepad` (GLFW's gamepad mapped onto the actions and a cursor, 132 lines), `CameraController` (a
  city-builder camera, 363 lines) and `DebugOverlay` (482 lines of ImGui windows over its renderer). The gamepad's mapping and the
  dead-zone handling carry over later; the structure does not (closed enum, GLFW in the header).

## The design

### A. Input: events from the window, a state in Core

`Core/Include/Input/` (namespace `input`), no GLFW anywhere in it.
- **`Key`** is an engine-owned enum (`std::uint16_t`, about 110 keys: letters, digits, F1 to F24, arrows, modifiers, punctuation, the
  keypad, the editing keys) with a stable **name** for each (`"W"`, `"LeftShift"`, `"F5"`): `keyName` and `keyFromName`. **The name is what a
  file holds; the number is never saved.** A key is a **physical position** named for the US layout, which is what GLFW's key tokens already
  are, so WASD works on an AZERTY keyboard; the label a player sees is asked of the window at run time (`glfwGetKeyName`). `MouseButton`
  (eight), and later `GamepadButton` and `GamepadAxis`, are the same kind of thing.
- **Events**, plain structs published on the bus by `Window` and delivered at `dispatch()` in the order they happened:
  `KeyEvent{key, KeyAction{Press, Release, Repeat}, modifiers}`, `MouseButtonEvent`, `CursorMoved{dvec2}`, `Scrolled{dvec2}`, `TextInput{char32}`,
  `FocusChanged{bool}` and `CursorCaptureChanged{bool}`. A scripted run and a test publish the same events.
- **`InputState`** subscribes to them and answers, for the frame that `dispatch()` opens: `down(key)`, `pressed(key)` and `released(key)` (the
  edges since the last `beginFrame`: **a press and a release inside one frame are both seen**, which polling `glfwGetKey` would lose), the
  cursor, its movement since the last frame and the wheel. It lets go of everything when the window loses focus (no stuck key).
  Pure: a test builds one and feeds it events.

### B. Actions are names, bindings are data

- **`ActionMap`** (`Input/Actions.hpp`): `registerAction("camera.move_forward", {defaults: [W, Up], name: "action.camera.move_forward"})`
  returns an `ActionId` (an interned index, so a frame's query is an array read); the name is the stable id and the second string is a
  localization key (plan, section 6.7). A **binding** is a key or mouse button with modifiers; an action has any number of them. Queries:
  `pressed(id)`, `down(id)`, `released(id)`, and `axis(negative, positive)` for a movement made of two actions (a stick is an axis later).
- **Bindings are a document** (`<state>/bindings.json`, a described type through the serialization layer: versioned, a schema for the
  editor, written through a temporary file renamed over the old one): only what the player changed, over the registered defaults, as cvar
  layers do. A binding for an action nobody registered (a mod that is not installed) is **kept and written back**, as ADR 003's kept
  components are. A key bound to two actions in the same context is reported (a line on the log, a list the editor will show) and not
  refused.
- **One rule of precedence, two flags.** The UI sets `uiWantsKeyboard` and `uiWantsMouse` each frame from ImGui's `WantCapture*`; while
  they are set the action queries of the game return nothing (typing in the console does not fly the camera). A cursor that is captured
  (the fly camera's mouse look) is the third. That is all of "contexts" in this record; a stack of named contexts with their own maps
  waits for the editor, which is the first thing that has two.
- **Not here:** rebinding UI, chords and sequences, a gamepad, input recording and replay (the event path is what makes them possible),
  text input methods beyond what ImGui's GLFW backend does.

### C. The window publishes them

`Window` gets the key, mouse, cursor, scroll, character and focus callbacks, translating GLFW's codes to `Key` in one table (tested: every
`Key` has a name that parses back, and every GLFW token the table names maps to one `Key`), and `setCursorCaptured(bool)` (GLFW's disabled
cursor with raw motion where the system has it). **ImGui's own platform backend (GLFW) stays** (clipboard, cursor shapes, display scale,
and no input code of ours to maintain): it is installed *after* ours with callback chaining, so it sees the raw events at once and the
engine's events arrive at `dispatch()`; the frame calls `NewFrame` after both.

### D. The UI: ImGui as a graph pass, drawn by our own renderer (question 2)

`Render/Include/UI/` (namespace `ui`). `ui::Context` owns ImGui's context, a layout file in the state folder (`imgui.ini`, loaded and saved
through our own file writes so that it lands next to the settings) and the fonts. `ui::ImGuiRenderer` turns `ImDrawData` into a pass:
- **The pass.** `addUi(graph, target, drawData)`: a raster pass that blends onto the **backbuffer after the present pass** (the UI is drawn
  in display space and is never tone-mapped), declared with the usages the table already has (`ColorBlend` on the target; the vertex and
  index streams as address reads; textures sampled bindlessly). It is the last pass before `Present`. A frame with no UI draws none.
- **Vertices and indices** are copied once per frame into the frame slot's persistently mapped upload ring and **pulled by address** like
  the scene's, with `ImDrawVert` as it is (20 bytes: position, texcoord, a packed colour) and 16-bit indices with `VtxOffset` (ImGui's
  `RendererHasVtxOffset`), so one draw call per `ImDrawCmd`, with the scissor from its clip rectangle scaled to the framebuffer.
- **`ImTextureID` is a bindless slot.** The font atlas and every texture ImGui asks for are made through `GpuTextures` and the `Uploader`
  (so they come under the per-frame upload budget, VMA, `gpu.heapN` and the retirement list, and the backend's `vkQueueWaitIdle` does not
  exist). **Any engine texture can be drawn in a window by passing its slot** and the graph's transients too (`PassContext::textureOf`):
  the render graph window can show an image, and phase 3's generator preview is a slot in a window with no glue.
- **The shader** is `Render/Resources/shaders/ui.slang`, a Slang asset like the others (reloaded live, pipeline rebuilt on a version bump),
  built through `PipelineLibrary`. The swapchain policy prefers an sRGB format (`chooseSurfaceFormat`), whose hardware encodes the shader's
  output, while ImGui's colours are already encoded and meant to be blended as they are: a push-constant flag makes the shader linearize
  them when the target is sRGB (the present pass has the mirror of it), and the few edge pixels of anti-aliased text blend slightly
  differently from ImGui's own backend. The coding measures that difference.
- **Docking on, multi-viewport off.** Panels dock inside the one window. Pulling a panel out into an OS window of its own needs a swapchain
  for each, which is the same pass on another target (the renderer takes draw data and a target), and is **its own record** (the owner
  used extra windows in `vibe-coded`: say so in question 2).
- **Size (an estimate, not a measurement).** About 400 lines for the renderer and the shader, written against a surface that is small and stable (`ImDrawData`,
  `ImTextureData`), against about 60 for the stock backend's glue.

### E. The debug windows

`Render/Include/Debug/` (namespace `debugui`; the editor, L4, is its own record and decides its module's place): three windows, each a
function of data that exists, toggled by an action (`debug.windows`, default F1) and by `--window --debug-ui`:
- **Frame:** frames per second, the CPU's milliseconds for a frame (the executor's total, the application's `tick`), the GPU's (below), the
  last 240 frames as a plot, the present mode, frames in flight, the pool's images and bytes, validation messages so far.
- **Render graph:** the last frame's `Plan` as a table: the passes in order with kind, **GPU milliseconds**, the barriers before each (stage,
  access, layout), and the resources with first and last use, size and whether they are transient; the aliasable bytes. It is the report
  `render graph text` makes, as widgets, and the graph's `dot` stays a console command.
- **Console:** the cvar console of `app::Application` (a line in, a text out, history with the arrow keys) over the log's ring
  (`MemorySink`: 512 lines, a colour for each level, a filter by channel).

The editor's inspector, undo, the asset browser and the cvar page are phase 3. Nothing here is a game's UI (A7).

### F. GPU timestamps

- **`rhi::TimestampPool`** (`RHI/Timestamps.hpp`): a query pool for each frame slot of **2 + (the plan's live passes) boundaries**, made
  with room for 128 passes (a plan with more says so and measures the first 128). The queue family's `timestampValidBits` and the device's
  `timestampPeriod` are read once; **ticks are converted with the valid bits masked and a wrap handled** (a pure function, tested with 36,
  48 and 64 bits).
- **One timestamp at each boundary between passes, not two for each pass.** The executor writes one (`vkCmdWriteTimestamp2` at
  `AllCommands`) before the first pass's barriers, one after each pass's record function and rendering end, and one at the very end. A pass's
  time is the difference of its two boundaries, which **includes the wait of its own barrier**: the time a frame spends is the sum, and a
  pass that stalls on its input says so in its own row. A pass that overlaps the one before it (no barrier between them) is credited the
  time after the earlier pass finished, which is what a timeline shows; the record says so. Half the queries of a pair for each pass.
- **Read back without waiting.** When `FrameLoop::begin` has waited for a slot's previous frame (the timeline passed its value), that slot's
  pool holds a finished frame: `vkGetQueryPoolResults` on the host, no wait, no copy pass. The numbers are `frames in flight` frames old,
  which a number on a screen does not mind. The pool is reset by `vkCmdResetQueryPool` at the start of the slot's next command buffer
  (after the host has read it), which needs no device feature: the host form, `vkResetQueryPool`, would add `hostQueryReset` to the
  features `Device` requires, for nothing.
- **The clock.** A GPU timestamp is in the device's ticks, and a Chrome trace and the profiler's zones are in `profiler::now()`'s time.
  **`VK_KHR_calibrated_timestamps` (the KHR form: it is Vulkan 1.4 core and this record requires 1.3, so it is optional like
  `VK_EXT_memory_budget` would be) gives a device value and a host value at one moment, with the largest deviation**; the host domain is
  the performance counter on Windows and `CLOCK_MONOTONIC` on Linux, which should be what `steady_clock` reads on each (an expectation
  from the headers, not a thing seen). The coding **first checks
  that a calibrated host value, converted to nanoseconds, equals `profiler::now()` to within the deviation** the call reports; if it does
  not, the GPU zones sit on a track of their own aligned at the first frame and the record says "uncalibrated". Without the extension the
  same fallback applies. The offset is taken again once a second, so a drift is visible as a step and not hidden.
- **Into the profiler: a GPU track.** `Capture` gets `gpuTracks` (a name, `ZoneRecord`s in profiler time) beside `threads`; a new
  `profiler::recordGpu(track, name, beginNs, endNs)` takes the readback's zones; `summarize` and `writeChromeTrace` treat them like any
  other (a process and thread of their own in the trace). This is an additive change to the profiler's data and its tests (162 mutants
  held it: they are run again over what changes).
- **The CPU zone is renamed** to say what it measures: `render.pass.<name>` becomes `render.record.<name>`; the GPU zone is
  `gpu.pass.<name>`. The tests that pin the old name change with it.
- **A cvar, `render.gpu_timing`** (live): off writes no timestamps and the pools stay made. Its default follows the measured cost
  (below): on if the scene frame and the empty frame cost less than 1% more.

### G. The windowed frame loop has an owner

`runWindowed` is the code that ADR 011 called per-frame orchestration, and today it is in `Game/main.cpp`; adding input, the UI, the scene,
the timestamps and a second pass of the swapchain's policies would make it the file that knows everything. The architectural principle
(CLAUDE.md: "cross-cutting per-frame orchestration stays in one clearly-designated orchestrator") says it is a class, in the layer that has
what it needs: **`frame::Viewer`** (`Render/Include/Frame/Viewer.hpp`), which owns the window, instance, surface, device, swapchain, frame
loop, executor, the scene pass and the UI context, and runs a frame as: poll, tick the application, `InputState::beginFrame`, `Context::newFrame`,
**a callback that the program gives it to fill the frame's graph** (the scene, the program's windows), the UI pass, submit, present, read back
the timestamps, mark the frame. The callback receives a plain struct (the frame's number and time, the input, the extent, the graph). `Game`'s
`main` becomes: make the application, the assets, a `Viewer` with a callback, run. The offscreen tests build the same callback against an
`OffscreenTarget`, so what the window runs is what the tests run. **The scripted `--stress` stays in `Game`** (it drives the window).

### H. The first scene: the render half of spike S1

`Game --scene` (it implies `--window`): the engine's own resources become a layer (an `engine` layer, trusted, mounted below `base`: from
`Render/Resources/` beside the executable in a Release build and from the source tree in a Debug one, as `RESOURCES_PATH` does for the game);
`Game/Resources/` gets what the scene needs and **no art is borrowed from `vibe-coded`**: a unit cube as a hand-written `.gltf` (about 1 KB,
the buffer inline), a small checkerboard PNG made once and committed, and a `scene.json` that is a frame tree (a star, a planet and a moon on
Kepler orbits from ADR 008's elements, a surface frame on the planet) with cubes placed in several frames. A **fly camera in `Game`**, not
engine code (the editor's camera is the editor's): `double` position in a frame, mouse look with the captured cursor, WASD from the
actions `camera.*`, **speed that scales with the distance to the nearest object** (so 1 AU to 1 m is one flight and not an hour of key
holding), the wheel changing the factor, and a key that takes the camera to each of the staged places. It shows the Frame, Render graph and
Console windows.

What the owner then does with it: flies from the star to a cube on the moon, edits `scene.slang`'s colours, edits the PNG and the glTF, and
watches each reload, with the Render graph window open. That is the exit criterion's first half, done by a person; the chain from an edit to
the reloaded resource is already tested offscreen (ADR 010).

## What is not in this record

- **A gamepad, rebinding UI, chords, input recording and replay, IME beyond ImGui's.** The event path and the named actions are what they
  stand on.
- **Multi-viewport (panels in OS windows of their own)**, a second swapchain and a second window: its own record (question 2).
- **The editor** (inspector, undo, asset browser, cvar page, a camera tool): phase 3. **A game's UI** (A7, RmlUi or other): spike S6.
- **HDR output and the UI's paper-white scale**, **an atmosphere from space**, shadows, sky, a better sun: the scene here is cubes and a
  sun term; the picture's quality is later records'. What this one shows is the numeric model's: no jitter and no z-fighting over nine
  orders of magnitude.
- **Per-pass GPU statistics beyond time** (pipeline statistics, occupancy, vendor counters), **timestamps inside a pass**, and a **GPU
  capture's integration** (RenderDoc markers are cheap and useful: debug-utils labels for each pass are a line in the executor, written with
  the coding as a measured-cost-free addition, not decided here).
- **Parallel recording and the render thread** (A4): the viewer is the seam they will use, as ADR 011 said of the record functions.

## Decisions (all [P])

1. Input is engine-owned `Key`s with stable names, events on the bus, a pure `InputState`; GLFW is only in `Window`. (Question 1)
2. Actions are named, registered by anyone, rebindable data in `bindings.json`; unknown actions are kept; the UI's capture flags block the
   game's queries. (Question 1)
3. ImGui is drawn by our own renderer as the last graph pass, with `ImTextureID` a bindless slot and textures through the `Uploader`; ImGui's
   GLFW platform backend stays, chained; docking on, viewports off. (Question 2)
4. GPU timestamps are one query for each boundary between passes, one pool for each frame slot, read back without waiting, calibrated to
   `profiler::now()` where the extension allows and said to be uncalibrated where it does not; a GPU track in the profiler's `Capture`;
   `render.gpu_timing` live. (Question 3)
5. The windowed frame loop is `frame::Viewer`, with a callback that fills the frame's graph; the tests run the same callback offscreen.
   (Question 4)
6. `Game --scene` is the render half of spike S1: an `engine` resource layer, a hand-written cube and a committed checkerboard, a frame
   tree of a star, a planet and a moon, and a fly camera whose speed follows the distance to the nearest object.

## Questions for the owner

**Answered 2026-11-14 by the owner: "continue with your recommendations".** So: (1) input is engine-owned keys with stable names, named
actions that the engine, the game and mods register, bindings as data, events on the bus; (2) ImGui is drawn by our own renderer as the last
pass of the graph, with textures as bindless slots, the stock GLFW platform backend kept, docking on, **and panels in OS windows of their own
left for a record of their own** (the sub-question of 2, taken the way the recommendation had it); (3) GPU timestamps at the boundaries between
passes, read back when the slot is reused, calibrated where the extension allows, a GPU track in the profiler, on by default only if the
measured cost is under 1%; (4) `frame::Viewer` owns the windowed loop. As in ADR 011 these are the owner's word on the choices; the design
stays **[P]** until the measurements are in. The options are kept below as they were written.

1. **Is input a closed list of keys and actions, or names?** (a) **Engine-owned `Key`s with names, named actions registered by the engine,
   the game and mods, bindings as data, events on the bus** (recommended): mods are a pillar and a mod adds things a player does; `Core`
   stays free of GLFW (ADR 009); the cost is a table of about 110 keys and an action registry where `vibe-coded` had an enum, and the port
   of its 30 actions and its gamepad mapping to names. (b) **Port `vibe-coded`'s closed `Action` enum and GLFW codes**: the least writing now,
   and an enum that a mod cannot extend and a header that drags GLFW into `Core`, both of which the plan has ruled out.
2. **How is the UI drawn?** (a) **Our own renderer for ImGui's draw data as a graph pass, textures as bindless slots, ImGui's GLFW backend
   kept, docking on and OS-window viewports off for now** (recommended): the UI joins the graph, the upload budget, VMA's counts, the
   retirement list and the synchronization oracle; the backend's `vkQueueWaitIdle` on the first frame and on every new glyph does not
   exist; a texture of the engine is a widget by its slot, which is what the editor's previews are; the cost is about 400 lines and a
   shader against about 60, and our own handling of `ImTextureData`. (b) **ImGui's stock Vulkan backend with dynamic rendering**: working
   in an afternoon, multi-viewport available by a flag, and a queue stall and an unaccounted allocation inside the frame, a second
   descriptor model, and every texture preview a descriptor set to manage. (c) **Our renderer now and OS-window viewports in this
   record**: more code, a swapchain for each panel pulled out, the thing a second monitor wants. **Do you want panels in their own OS
   windows (you used them in `vibe-coded`)?** If yes now, (c); the recommendation is later, as its own record, on (a).
3. **What does a GPU number mean, and does it cost?** (a) **A timestamp at each boundary between passes, a pass's time including its
   own barrier's wait, read back when the slot is reused, calibrated to the CPU clock where the extension allows, a GPU track in the
   profiler, on by default if it costs under 1%** (recommended): the sum is the frame, the numbers come free of a stall, the trace shows the
   GPU beside the threads. (b) **A pair of timestamps around each pass** (the pass alone, a stall's wait outside it): twice the queries and a
   truer "this pass's own work", and a pass that overlaps its neighbour would be double-counted against it. (c) **The frame's total only**:
   cheap, and the Render graph window's rows would have no number, which is the point of having the window.
4. **Where does the windowed frame loop live?** (a) **`frame::Viewer` in `Render/`, with a callback that fills the graph, and `Game`'s
   `main` shrinks to starting the application and handing it the callback** (recommended): the one orchestrator the architecture asks for,
   and the offscreen tests run the callback the window runs. (b) **Keep growing `runWindowed`**: no new class now, and a `Game` file that
   every later piece (shadows, an upscaler, the editor's docking space) has to be threaded through.

## What the coding has to show

- **Input, pure:** every `Key` has a name that parses back and a GLFW token the table maps; a press and a release in one frame are both
  seen; focus loss releases everything; the action map's defaults, an override, two actions on one key (reported), a kept unknown action
  that is written back, and the document's round trip and version migration (a committed old file loads); the capture flags blocking a
  query. A **mutation pass** over `Input/`, as every layer has had.
- **The window's path:** a scripted run publishes key, mouse and scroll events through the bus (no window needed for the state; the
  translation table is a pure function) and the owner's windowed run exercises the callbacks.
- **The UI renderer, pure and offscreen:** `ImDrawData` made headless (a context with a display size and a fake font atlas) converts to
  the expected draw ranges, scissors and offsets (a golden of the command list); an offscreen **image regression** of a fixed window of
  widgets against a committed image (tolerance two levels, as the scene's); the atlas growing across frames loses no glyph and **makes no
  queue wait** (a counter: the number of `vkQueueWaitIdle` calls in a UI frame is zero); zero validation and zero synchronization messages
  with the UI pass in the graph; and **the difference of the sRGB path from ImGui's own backend's picture**, as a number in the record.
- **Timestamps, on the offscreen device:** the conversion with 36, 48 and 64 valid bits and a wrap (pure); a frame of passes whose work
  differs tenfold shows times in that order (a wide ratio, never an absolute number); the boundaries sum to the frame's own timestamp pair;
  the calibration's check that the host value converted equals `profiler::now()` within the reported deviation (the number is written);
  **the cost: the empty frame (28.6 microseconds) and the scene frame with timing on and off**, medians of alternating runs (the 30%
  swing of ADR 011 is the reason), which decides the cvar's default; zero validation messages with the query writes in the plan.
- **The profiler change:** `Capture::gpuTracks` through `summarize` and the Chrome trace (a golden), and the mutation pass over what changed.
- **The viewer:** the offscreen run of the same callback gives the scene's picture (0 pixels different from ADR 011's), and a stress of the
  windowed one stays the owner's (`Game --window --scene --frames N --stress`, exit 0 with no validation or synchronization message).
- **The scene:** `Game --scene` loads the committed assets; the frame tree's poses are the golden hashes of ADR 008; and the offscreen
  image regression of the staged places (a cube at 1 m, 1 km, 1,000 km and 1 AU from the camera, now through the viewer's callback).
  **The picture that the owner looks at is the one thing a test cannot judge**, and the record says so.
- **Budgets:** the UI pass's CPU time for the three windows open (the conversion and the copy into the ring), the bytes of ring a frame
  uses, and the GPU time of the UI pass at 2560 x 1440, as numbers in the result.

## Consequences and costs

- **`Core` gains `Input/`** (an estimate: about 600 lines with tests' fixtures: the key table, the events, the state, the action map, the bindings document);
  **`Render` gains `UI/`, `Debug/`, `Frame/`, `RHI/Timestamps` and a shader**; `Game` loses most of `runWindowed` and gains the scene and the
  fly camera. The profiler's data model grows by one list.
- **The UI renderer is ours to keep.** ImGui's backend interface (`ImTextureData`) changed shape once already (1.92); the surface we
  depend on is small and the submodule is pinned, and a version bump is a measured task, not a surprise.
- **A frame's GPU time now costs a few queries.** The coding measures it before it is on by default. A driver that does not give
  timestamps on the graphics queue (`timestampValidBits` 0) gets no GPU numbers and a line on the log.
- **The first thing a person sees of this engine's picture is this record's scene.** If something is wrong with the numeric model's render
  half (jitter at some distance, z-fighting at a depth), this is where it shows, and ADR 008's and ADR 010's claims about it are then
  reopened with the picture in hand.

## Result (2026-11-15): input, the UI, GPU timing, the viewer and the first scene, coded

The coding of this record, in the order of "What the coding has to show". **Nothing is committed, and no window was opened**: the input,
the UI pass, the timestamps and the scene's passes were all run offscreen, and `Game --scene` and the window callbacks were only compiled
and unit-tested (the scene's whole logic, with no window, is `Game --scene-check`). The decisions above stay **[P]** until the owner's
windowed runs (`Game --scene`, then `Game --window --frames 12000 --stress`); what follows says what was built, what the tests and the
measurements showed, and where the code differs from the text above.

**What exists:**

- **Input** (`Core/Include/Input/`, `Core/Src/Input/`): `Key` (an enum with a stable name for each, parsed back), `MouseButton`, `Modifiers`, the
  events (`KeyEvent`, `MouseButtonEvent`, `CursorMoved`, `Scrolled`, `TextInput`, `FocusChanged`, `CursorCaptureChanged`), the pure
  `InputState` (a press and a release in one frame are both seen; losing focus releases everything; the UI's capture flags block the game's
  queries), `ActionMap` with `ActionDesc` and `Binding` (named actions registered by anyone, rebindable, two actions on a key reported, unknown
  actions kept and written back) and the `bindings.json` document with its version. `app::Application` owns the state and the map.
  **`Window`** publishes the events on the bus through `GlfwInput` (the translation table, a pure function; GLFW appears nowhere else).
- **`frame::Viewer`** (`Render/Include/Frame/`): the windowed loop (poll, tick the application, input, the UI's new frame, the program's hooks
  `beforeFrame`, `draw` and `widgets`, the UI pass, submit, present, the timestamps' read-back, the frame mark). `FrameInput` is the plain
  struct the hooks get. The offscreen test builds the same hook against an `OffscreenTarget`.
- **The UI** (`Render/Include/UI/`, `Render/Include/Debug/`, `Render/Resources/shaders/ui.slang`): `Context` (one ImGui context, docking on,
  viewports off, the layout file written and read back, input forwarded to the `InputState`), `ImGuiRenderer` (ImGui's draw data as the last
  pass of the graph; `ImTextureData` served through the `Uploader` and the bindless set, so the atlas growing goes up into the same slot; the
  vertex buffer grows; the sRGB encoding when the target is not sRGB) and `DebugWindows` (Frame with the history of times, Render graph,
  Console; the action `debug.windows` on F1).
- **GPU timestamps** (`Render/Include/RHI/Timestamps.hpp`): `TimestampPool`, one query pool for each frame slot with room for 128 passes, a
  timestamp at each boundary between passes, read back when the slot's frame has completed, `GpuClock` (valid bits, period, a calibrated pair)
  and the pure arithmetic of ticks (`timestampMask`, `elapsedTicks`, `signedElapsedTicks`, right across a wrap at 36, 48 and 64 bits).
  **The profiler** has `Capture::gpuTracks`, `profiler::gpuTrack(name)` (at most 8) and `recordGpu`; `summarize` counts them like threads and marks
  them (`gpu`), and the Chrome trace puts them in a process of their own named "GPU".
- **Frames as data** (`Core/Include/Universe/FrameData.hpp`, `Core/Src/Universe/FrameData.cpp`): `FrameEntry` (a described struct: name, parent,
  position, angle and axis, `Fixed`, `Orbit` or `Spin` with elements in degrees and seconds) and `buildFrames`, which checks every field before
  `FrameTree::add` can reach an `ENGINE_CHECK` (so no file, however wrong, stops the program) and names the frame and the field in each refusal.
  The record had this in `Game`'s scene file; it is `Core`'s because the editor and a mod's data will read the same entries.
- **`Game --scene`** (`Game/Src/Scene{Data,State,View,Check}.cpp`, `Game/Resources/`): `SceneFile` (frames, a sun, objects, places) as a typed JSON
  asset (`.scene.json`) that reloads live and **keeps the last good scene when an edit is wrong**; `SceneState` (the camera, the clock, the
  handover) with no window and no GPU; `SceneView` (the actions `camera.*`, `time.*`, the mouse, the ImGui "Scene" window, the draw);
  `scenes/demo.scene.json` (the Sun, the Earth on its orbit with its body turning and a surface frame, the Moon, cubes of 1, 3 and 10 m, a ground,
  and five places: the star, 1 AU, the planet, the moon's beacon and the ground), `models/cube.gltf` (3,273 bytes: not the ~1 KB the text above guessed, since a cube with flat normals has 24 vertices) and
  `models/checker.png` (198 bytes). `--scene-check` is a CTest entry (`game_scene_check`, registered from the root `CMakeLists.txt`: an
  `add_test` made before `enable_testing()` is dropped without a word) and runs 154 checks.

**Where the code differs from the record:**

1. **The calibration is the device's clock only.** The text asked for the host time domain and a check that it equals `profiler::now()`. The coding
   reads only `eDevice` and brackets the call with `profiler::now()` on both sides (the middle of the narrowest of four readings is the host
   time, the width is the uncertainty, written in the pool's stats): there is no second clock to convert, so nothing to check. Without the
   extension, or when the call fails (the log says so then), the zones are placed by the time their frame was recorded and the lengths are the
   GPU's. It is taken again after a second.
2. **`render.gpu_timing` is off by default, and the viewer turns timing on by itself** while the cvar is on, the profiler is enabled, or the debug
   windows are visible (`Viewer`, each frame): a number nobody is looking at costs nothing. The cost below is why.
3. **`render.pass.<name>` is `render.record.<name>`** (the CPU's time to record a pass) beside `gpu.pass.<name>`, as the record said; ADR 011 and
   `CLAUDE.md` say so.
4. **The scene file is typed data in `Core`** (`FrameData`, above) and in `Game` (`SceneData`), where the record had one `scene.json`.

**Measured** (Release, RTX 3060 Ti, idle GPU, no validation layer, medians of alternating runs, three runs of
`what_the_timestamps_cost_a_frame_is_measured_for_an_empty_one_and_a_busy_one`):

| frame | without | with timestamps | more |
|---|---|---|---|
| empty (one tiny pass) | 26.3 to 27.3 microseconds | 26.7 to 27.9 | **0.45 to 0.67 microseconds, 1.7 to 2.5%** |
| busy (about 0.5 ms of GPU work) | 492.3 to 493.3 | 496.2 to 496.6 | **2.9 to 4.0 microseconds, 0.59 to 0.81%** |

The record's bar was "on by default if under 1%": the empty frame is over it, so **the default is off**. In a frame that does any work the cost is
under 1%, which is why the viewer can afford to turn it on when someone is looking. **Not measured:** the UI pass's CPU time and bytes of ring for a
frame and its GPU time at 2560 x 1440, and the sRGB path's difference from ImGui's own backend (the tests check the colours the hardware path
and ours give for known inputs; the number of pixels that differ from the stock backend was not taken). **No queue wait** is checked by reading and
not by a counter: `vkQueueWaitIdle` is nowhere in `Render/Src/UI/`.

**Tested.** `CoreTests` 1,261 cases (Debug and Release), `RenderTests` 328 (292 before this record: 36 new), `RenderGpuTests` 129 (104 before: 25 new,
every one with the validation layer and its synchronization checks on and zero messages in Debug and in Release), `FmaTests` 182. By area: the
input layer 65 cases, `Application`'s input 9, `GlfwInput` 6, the UI's pure half and the debug windows 20, the UI pass offscreen 12 (a rectangle
where ImGui put it, y down, alpha, a clip, sRGB, text from the atlas as a bindless texture, a bigger font going up into the same slot, any engine
texture as a widget by its slot, a frame with no UI adding no pass, the vertex buffer growing, the renderer going while the context stays, and
the viewer's function giving the same picture offscreen as on a swapchain), the timestamps' arithmetic 10 and their GPU half 13 (each pass has its
time, the boundaries follow the frames one slot at a time, off writes nothing, a frame cut short is counted, a reset slot that was never submitted
is thrown away, the profiler's GPU track in its own time, the GPU frame never longer than the wall clock's), the profiler's GPU track 13,
`FrameData` 17, and the scene's 154 checks (the frame tree and the models through the importers, every refusal of `buildWorld`, the camera's
steering and speed law, the handover with its hysteresis, the clock and its warp ladder, and a flight from 1 AU to the Moon's beacon).
**Mutation testing** (operator mutants in code only, one build and one run of the area's tests for each; a mutant that does not compile is
rewritten and run again): the **input layer 204 mutants, 203 caught, 1 that cannot be told apart here** (`key.lookup_end_check`, the end check of the
lookup of a key by name); **the profiler's GPU track 51 mutants**: 44 caught the first time, 1 did not compile (rewritten, caught), 4 gaps in the tests
closed (a zone with no name is left out, a zone that ends where it began is kept, the trace's track number and sort index of a GPU track), 1 dead
field removed (`GpuRing::clearedUpTo`, which nothing ever set) and 1 equivalent (`count >= capacity` at the edge); **the timestamps' arithmetic 24
mutants**: 18 caught, 2 did not compile (rewritten, caught), 1 redundant mask removed from `GpuClock::toHostNs` (the difference is masked inside
`signedElapsedTicks`) and 3 equivalent (the 64-bit shortcut of `signedElapsedTicks`, which differs from the general path only by a signed
overflow at exactly half the counter that no compiler here turns into a different value, a point that is tested so that UBSan on Linux sees it, and
`host <= 0`); **`FrameData` 84 mutants**: 78 caught, 2 gaps in the tests closed (a number that is not finite in the z of a position or of an axis,
and an axis with an x part: the length of (3, 0, 4) must be 5), 1 dead default (an axis that was never used when the turn is zero, simplified away
with the mutant that it made equivalent) and 2 defences no file can reach (the text's separator for an empty field, and the check that the tree
accepted what `buildFrames` let through); **the scene's code 172 mutants**: 159 caught the first time, 3 did not compile (rewritten, caught), 7
gaps in the tests closed (the wheel compounding from one frame to the next, the speed that follows the distance and the floor under it, the
frame number just past the last, the sun's direction in a turned frame, a scene with no objects at all, the round-off that makes a view
straight up have a z a hair over 1, whose arcsine is not a number) and 3 equivalent (a division by the length of an already unit vector, setting
the warp to the value it has, and a pitch of exactly zero turn). **Not mutation-tested:** `Viewer`, `Context`, `ImGuiRenderer`, `DebugWindows`,
`GlfwInput`'s table, `TimestampPool`'s GPU half (`collect`, `publish`, `calibrate`), `SceneView`, and the GPU half of ADR 011 that was already
owed. **Linux:** all 38 new or changed `.cpp` files pass `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers with `-Werror`,
which found one real difference: Vulkan-Hpp's `getResults` is a struct in the SDK and a `std::pair` in the 1.3.275 headers (a structured binding reads both).

**Findings.**

- **A real bug in my own camera, found by a check and not by looking:** a large pitch in one input, or a place that looks straight down, carried
  the view over the pole and left the camera upside down. The pitch now clamps the view's elevation angle, and the checks fling the mouse by 100
  radians and start from a vertical view. A second one followed from the mutation pass: round-off makes the z of a view straight up a hair over
  1, `asin` of that is not a number, and the orientation went with it; the clamp before the arcsine is what prevents it, and a sweep of 2,000
  small turns about the pole now holds it.
- **A test that passed alone and failed with the rest:** the profiler's GPU-track test asserted that the capture had no thread tracks, which
  is false once other tests have given threads their rings. It now asserts that no thread's track holds the zones.
- **A planet-sized cube cannot be drawn with `float` vertices.** A cube the width of the Earth is exact in `double` placement, but its corners
  are `float` in the object's own space, and at 6.4 million metres a `float` is 0.5 m apart: the surface frame's ground is therefore a cube 4 km
  wide whose top is the surface plane, and the planet's cube is only seen from afar. This is the numeric model's limit made visible, and it is why a
  planet is not a mesh (the far-terrain model of the plan, and the generator, take that job).
- **The camera's speed law works with no tuning for the first flight:** the speed is a fraction of the distance to the nearest object's surface (0.5 a
  second, the wheel multiplying it by 1.25 a notch from 0.01 to 1,000, five times with the boost key, never under 0.5 m a second). The scripted
  flight (`--scene-check`: 60 steps a second, always forward, always looking at the beacon on the Moon) from the place at 1 AU gets within
  100 m of it in under 500 s, **fastest above 10^9 m/s far out and under 100 m/s at the end**, and the camera is handed from the star's frame
  to the planet's body to the Moon, in that order and once each (a hysteresis: an object in another frame has to look a quarter bigger than
  the best in the current one before the camera changes frames). The numbers of that flight are written to the log when it runs.

**Not shown.** A window. The window callbacks with real GLFW events, the cursor capture, text input and the layout file across two runs, the
look of the debug windows, how the camera feels, and **the picture itself** (no jitter and no z-fighting from 1 AU to 1 m is what the numeric model
claims; a test can say the offscreen image is right at four distances, and a person has to say this one looks right). The UI pass's cost
(above). A second run on Linux of anything.

**What the owner does:** `Game.exe --scene` from the build's `Game` folder, flies from the star to a cube on the moon, edits `Shaders/scene.slang`,
the PNG, the glTF and `scenes/demo.scene.json` while it runs and watches each reload with the Render graph window open (F1); then
`Game.exe --window --frames 12000 --stress`, which must exit 0.
- **Not decided here and decided by what the coding finds:** the UI's font and its size on a 1440p display (ImGui's built-in font is
  small), whether the atlas wants an R8 format (the texture formats today are RGBA8 only), and whether the viewer's callback wants the
  application's `tick` inside it or around it.

**Update (2026-11-15, the evening): the viewer and the UI pass have been in a window once.** The owner's first `Game.exe --window --frames 12000
--stress` (Release, the validation layer and its synchronization checks on) ran `frame::Viewer` and, since `--stress` shows the debug windows,
the UI pass: the first frame's graph in the log is `upload`, `clear` and `ui`, and the run drew 12,000 frames (150 skipped) through 25
swapchains at 2.985 ms of CPU a frame, with no crash. It did not exit 0: the 10 validation messages were all the acquire hazard of the
backbuffer's first barrier (ADR 011's amendment of 2026-11-15, not this ADR's code), and none came from the UI pass or the timestamps. What stays
not shown is everything `--scene` does and a person's look at the UI.
