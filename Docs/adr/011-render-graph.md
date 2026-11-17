# ADR 011: The render graph: declared passes, barriers derived from usage, transient images, and a graph you can see

Status: **proposed 2026-10-27; the three questions for the owner were answered the same day, "all recommended" (section "Questions for
the owner"); coded the same day, committed as 2d54d1d (section "Result", at the end); question 2 was settled by the owner on 2026-11-07 after reading the overlap number: a pool for each frame slot stays, **[D]**.**
The design is **[P]** until the coding's measurements and the scene have run through it; the three answers are the owner's word (question 2
keeps its measurement written under it, in "What the coding has to show"). It is the third piece of phase 2, after ADR 009
(`Render/`: device, memory, frames, retirement, shaders as assets) and ADR 010 (descriptors, pipelines, textures and models as assets, the
first two passes written by hand). ADR 010 stopped where the render graph, automatic barriers, transient resource aliasing, a render
thread and frame packets begin, because the graph is "designed against the code this one leaves". That code exists now: two passes
(`scene::ScenePass::record` and `recordPresent`), an upload batch, a swapchain image and 13 places that record a barrier. This record
replaces the hand-written order and the hand-written barriers with declared reads and writes, in the model ADR 007 gave the CPU. Input,
ImGui, the editor's windows and the GPU timestamps are the one after (ADR 012); the graph is what they hang on.

## Question

What does the engine need so that a frame is a list of passes that say what they read and write, and the layouts, barriers, attachment
load and store operations and the images that live for one frame all follow from that: with no barrier written by hand, no pass that
depends on another's leftovers, a swapchain resize that touches nothing but the images' sizes, and the whole frame (passes, resources,
barriers, lifetimes) visible as data that a console command, a test and later the editor can read (the second half of phase 2's exit
criterion: "the frame graph is visible")?

## What the rest of the engine asks of it

1. **The frame graph is visible (phase 2's exit criterion).** Not a drawing made by hand: a report that comes from what ran.
2. **Barriers are derived, never written by passes (A8).** The reference had 18 `pipelineBarrier` calls in 8 files and 8
   `beginRendering` in 4 (5 of them in the 2,435-line `Renderer.cpp`), each a statement of what some pass left behind. Here there are
   already 13 places that record a barrier (`transitionImage` and `pipelineBarrier2`) in 5 files for two passes, an upload batch, an
   offscreen target and the swapchain, and every new pass (shadows, the sky's two compute bakes, a resolve, an upscaler, the UI)
   multiplies them. A pass states its usages; the graph states the barriers.
3. **The model of ADR 007.** Passes are added in an order and **the order of addition is the reference**: the result is what running
   them one after another gives. Edges (here: barriers) come from declared reads and writes. A pass that lies about what it touches is a
   race that something other than the graph has to see (ADR 007's lying node; here, the synchronization validation layer, below).
4. **The passes the reference had to express** (its notes, `vibe-coded:CLAUDE.md`): cascaded shadow maps, the sky's two compute bakes,
   the main pass with 8x multisampling and its resolve, planar mirror passes, ray-structure builds, an upscaler (DLSS, XeSS and FSR3
   record their own commands from their SDKs and want to be told what they read and write), tone mapping and HDR output, and a UI. So four
   kinds of pass: **raster**, **compute**, **transfer** and **external** (opaque commands with declared usages). Nothing in this record
   uses all four; the first coding uses raster and transfer, the model has room for the others.
5. **A resize touches sizes only.** A swapchain recreated at another size, a minimize and a render scale change the extent of the images
   the passes make; no pass is written again and nothing that a frame in flight still reads is freed (the `Retirer`'s job, ADR 009).
6. **Frames in flight overlap on the GPU** (ADR 009: 1 to 3, 2 by default). Today they do not, for a reason found in this record's
   reading (below); a design that leaves it that way throws away what the timeline semaphore paid for.
7. **Everything is tested without a window** (ADR 009 section G): pure tests for the derivation, offscreen runs with a read-back for the
   pictures, zero validation messages, and now **zero synchronization-validation messages** too.
8. **Room for a render thread (A4).** The graph is built, compiled and recorded by one owner thread; a pass records from immutable data
   (a frame packet, later) and never from the world. This record does not make that thread.

## What exists (measured or read, 2026-10-27)

- **Two passes, written by hand** (`Render/Src/Scene/ScenePass.cpp`): `record` transitions the HDR image and the depth image out of
  `Undefined`, begins dynamic rendering with `loadOp` clear on both and `storeOp` store on the colour and don't-care on the depth, draws,
  ends, and transitions the HDR image to shader-read; `recordPresent` samples it into whatever the caller has begun rendering to. The
  caller (`Game/Src/main.cpp` and the tests) transitions the swapchain image in and out of presentation by itself. `SceneTargets` keeps
  the layout in a field (`colorLayout_`) that `recordPresent` asserts on: the hand-written form of state tracking.
- **`rhi::scopeOf` is a table from a layout to one stage set and one access set** (`Render/Src/RHI/Barriers.cpp`), "deliberately
  conservative (one stage set per layout, not per use)", in its header's words. `Undefined` as a source is `{AllCommands, None}`. The upload batch has its own
  barriers (a transition into and out of transfer-destination for each image, and one `Copy` to `AllCommands` memory barrier after all the
  buffer copies).
- **A barrier's first scope includes every command that came earlier in the queue, in earlier submits too.** So the scene pass's
  `Undefined` to attachment transition, with `AllCommands` as its source, **waits for the whole of the previous frame**: today's frames in
  flight overlap on the CPU and not on the GPU, and the graph must not keep that. (Read from the code and the specification; the cost
  is not measured: the GPU is nearly saturated by one frame, and the gain would show where a frame's tail, the tone map and the present,
  leaves the GPU idle.) What makes it safe to start a frame with no dependency on the one before is that **the images are the frame
  slot's own**: the previous user of that image was the frame `framesInFlight` before, which `FrameLoop::begin` has already waited for.
- **The first run of the synchronization validation layer on the existing GPU tests** (`VK_LAYER_VALIDATE_SYNC=1`, the layer of Vulkan SDK
  1.4.357.0, Release, `RenderGpuTests`, 15.8 s against 14.7 s without it; the older spelling `VK_LAYER_ENABLES=...SYNCHRONIZATION_
  VALIDATION_EXT` still works and the layer itself says it is deprecated): **83 of 85 cases clean, 2 fail, with 12 messages, every one
  `SYNC-HAZARD-WRITE-AFTER-WRITE` on `vkCmdCopyBuffer`.** The clean ones include the scene's image regressions (the scene pass, the present
  pass, the offscreen read-back), the texture and model uploads, the bindless set and the pipelines: the hand-written barriers of ADR
  010's two passes pass an oracle that none of the tests had. The two that fail are `a_mesh_dropped_before_its_copy_is_recorded_leaves_the_
  next_mesh_in_its_range_with_its_own_bytes` (`Tests/RenderGpu/MeshPoolTests.cpp:224`, 2 messages) and `eight_threads_making_and_dropping_
  meshes_while_frames_run_leave_every_range_free_and_every_copy_intact` (`:337`, 10), and they are **a real bug in the upload batch, not a
  test's artefact**: a mesh dropped while its copies still wait in the queue has its range given back when the frame in progress
  completes, a new mesh takes the range, and `Uploader::record` then records the stale copy and the new one into the same range of one
  command buffer with nothing between them, "the stale one first, so the range ends up with the new bytes" (the test's own comment).
  Two transfer writes to overlapping memory with no barrier have no defined order; this GPU keeps them in recording order, so the test
  passes, and another driver, or a longer queue, may not. With the 16 MiB budget a backlog of queued meshes (a chunk made and dropped in
  the same frame, its copy deferred by the budget) is the ordinary case of phase 5. It is fixed by the coding's first step (section
  "What the coding has to show"), not by this record, and it is the first thing the layer found, which is the argument for the layer.
- **What the 1440p targets cost** (arithmetic): the HDR image is 2560 x 1440 x 8 bytes, 28.1 MiB, and the `D32Sfloat` depth 14.1 MiB:
  42.2 MiB for a slot, 84.4 MiB at two frames in flight, 126.6 MiB at three. A multisampled main pass (the reference used 8x) would multiply
  both by the sample count.
- **Here already, and used as it is:** `rhi::Image` and `Buffer` that retire themselves, `FrameLoop` with its slots and timeline, `Retirer`,
  `BindlessSet` (an image reaches a shader through a slot, so the graph never writes a descriptor), `Swapchain::Target`, `OffscreenTarget`,
  `jobs::TaskGraph` (the CPU-side model this record copies: declared reads and writes, order of addition, a compile that makes the plan
  once), `profiler::` zones, the console and the cvars.

## The design

### A. Logical resources and usages

- **A resource is a handle to something the graph knows by name**: an `ImageId` or a `MemoryId`. **Images** are tracked as a whole (one
  state for all mips and layers: the cooked textures carry their mips, and a pass that makes mips on the GPU is not planned; a per-mip state
  is added when one is). **Memory** is a *logical* buffer: "the mesh pool", "the frame's constants", "the draw data": one key for
  everything reached through the same set of addresses, because a `VkMemoryBarrier2` is global anyway and a pool of 64 pages has no use for
  64 barriers. A buffer that is one object (an indirect-draw buffer, a read-back buffer) is a `MemoryId` of its own.
- **Three origins.** *Transient*: made by the graph for a frame (section D). *Imported*: owned by someone else, with the state it is in
  when the graph starts and the state it must be left in (the swapchain image: `Undefined` in, `PresentSrcKHR` out; a history image of a
  temporal pass: the layout it ended the last frame in, in and out). *Persistent memory*: imported, with a usage the graph assumes when it
  starts (the mesh pool is `Idle`: written by the upload pass, read by the scene pass).
- **A usage is a name from a closed table**, and the table is what replaces `scopeOf`: each usage is **(stage, access, layout)**, exact
  where `scopeOf` was conservative. `ColorAttachmentWrite`, `ColorAttachmentRead`, `DepthAttachmentWrite`, `DepthAttachmentRead`,
  `SampledFragment`, `SampledCompute`, `StorageRead`, `StorageWrite` (compute), `TransferSrc`, `TransferDst`, `VertexRead`, `IndexRead`,
  `IndirectRead`, `UniformRead`, `AddressRead` (a pointer in a shader: what vertex pulling and the draw data are), `Present`. The table is
  open: ray structures and the video queue add rows, and every row is a line of a pure test.

### B. Passes: declared once, recorded in order

- A pass is a **name**, a **kind** and **two functions**: a *setup* that declares usages through a `PassBuilder` and returns a *record*
  that is called with a `PassContext` (the command buffer, and the image views, addresses and extents of what the pass declared). Setup
  runs every frame (it is cheap and it is what lets a pass be present or not, and a size follow a cvar); a pass records nothing in setup
  and declares nothing in record.

  ```cpp
  rhi::graph::Graph graph(device, frame);                                  // one for each frame, over the slot's transients
  auto hdr   = graph.createImage("scene.hdr",   {scene::hdrFormat,   extent});
  auto depth = graph.createImage("scene.depth", {scene::depthFormat, extent});
  auto back  = graph.importImage("backbuffer", target.image, {.initial = Undefined, .final = PresentSrc});
  graph.addPass("upload", PassKind::Transfer, [&](PassBuilder &b) {
    b.writeMemory(meshPool, Usage::TransferDst);  b.keep();                // a pass with a side effect is kept
    return [&](PassContext &c) { uploader.record(c.frame); };
  });
  graph.addPass("scene", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(hdr, Clear{0, 0, 0, 1});  b.depthOutput(depth, ClearDepth{0});   // reverse-Z: cleared to 0
    b.readMemory(meshPool, Usage::AddressRead);  b.readMemory(frameData, Usage::AddressRead);
    return [&](PassContext &c) { /* binds, pushes, draws: no barrier, no beginRendering */ };
  });
  graph.addPass("present", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(hdr, Stage::Fragment);  b.colorOutput(back);
    return [&](PassContext &c) { /* the full-screen triangle */ };
  });
  graph.execute(*frame.commands);                                           // compile, then record in order
  ```

- **The graph begins and ends the rendering of a raster pass** (dynamic rendering, ADR 009): the attachments come from the declarations,
  and so do the operations. **A first use that is a write with a clear value is `loadOp` clear; a first use that is a write with no clear
  and a first use of a transient is don't-care; a later use that reads, or an import that must be kept, is store; a last use of a transient
  is don't-care.** Today the depth's `storeOp` is chosen by hand ("don't care": nothing reads it later); the graph chooses it from the
  fact that nothing does, and a shadow map that the main pass samples gets store without anyone remembering to say it. A pass that needs
  several rendering scopes, or a render area of its own, is *external*.
- **Order is declaration order** (question 1). There is no scheduler: no reordering, no async compute, no queue assignment. A pass that
  reads what a later pass writes is not an error the graph can find by itself (the declarations are only a reference order), but one the
  checks below catch: a read of a transient that no earlier pass wrote is an `ENGINE_CHECK`.

### C. Compile: cull, track, derive

Once a frame, on the owner thread, after every setup has run; a graph of tens of passes (gate below).

1. **Cull.** Starting from the *outputs* (imports with a final state, passes marked `keep`), walk back through the writers each pass reads,
   with the last writer of a resource before the reader (declaration order again). A pass that no output reaches does not record, and
   its transients are not made: a debug view that is switched off costs its setup. The report lists it as culled.
2. **Lifetimes.** For each transient, the first and last pass that use it (the numbers in the report, and what section D uses).
3. **State and barriers.** Each resource carries **its last write (stage, access, layout) and the reads since**. The next usage gives
   the barrier, with the rules every Vulkan synchronization reference gives:
   - a read after a write whose stage and access the read is *already* covered by (a barrier made it visible to that stage) and in the
     same layout: **nothing**; two reads in a row with no layout change are never a barrier;
   - a read after a write: a **memory dependency** from the write's stage and access to the read's, and the layout transition if the
     layouts differ, merged into the same barrier;
   - a write after reads: an **execution dependency** only (source stages are the reads since the last write, no source access),
     since a read leaves nothing to make visible; after a write: the full memory dependency;
   - the first use of a transient (`Undefined`, contents discarded): **a transition with no source stage**, so no wait at all (section D
     says why that is safe);
   - an imported resource starts in the state it was imported with and ends in the one it must be left in, with a last barrier after
     the final pass when they differ.
   All the barriers a pass needs go in **one `vkCmdPipelineBarrier2` before it**, never one for each resource: this is what
   `imageBarrier` and `scopeOf` become, as the pure function `barrierBetween(previous, next)` that a test reads field by field.
4. **Checks (`ENGINE_CHECK`, once at compile, a message with the pass and the resource):** a read of a transient that nothing before it
   wrote; a transient written and never read nor kept (a culling candidate: a warning, not an error); two usages of one resource in one
   pass that disagree (read and write in different layouts: a pass that samples an image it also renders to is refused with both names); a
   usage whose kind the pass's kind cannot do (a transfer in a raster pass); an import used after its final state was reached.

### D. Transient images: per slot, pooled, not aliased yet

- A transient is made from a **description** (format, extent, usage flags, sample count) and comes from a **pool** keyed by the description:
  the same description in the next frame is the same image, so a steady frame allocates nothing. **One pool for each frame slot** (the
  `FrameLoop`'s `slot`): the image a frame writes is not the one the previous frame is still reading, so its first transition needs no
  source stage (section C), and what the scene pass's `Undefined` transition waits for today is no longer anyone. The price is memory times
  the frames in flight (84.4 MiB for the two targets at 1440p and two slots, above).
- **A different description retires the old image** through the `Retirer` and makes a new one: a resize, a render scale change and a
  change of format are the same event, and `SceneTargets`' hand-made owner of the images and of their bindless slot goes. An image that
  was not asked for for `N` frames (a cvar, 3 by default) is retired too: a debug pass that is switched off gives its memory back.
- **No aliasing in this record** (question 2). What the compile gives is what aliasing needs: each transient's size and lifetime in pass
  numbers. The report prints **the aliasable bytes** (the sum of the sizes, against the peak of the sizes alive at once), so the decision
  to alias, with `vmaCreateAliasingImage`, is made on a number the day the shadow maps and the post chain exist and not on a guess today;
  with two targets alive from the first pass to the present the figure is zero, and the report must say so.
- An image that a shader reads through the bindless set (the HDR image, for the present pass) takes **a slot from the `BindlessSet` for as
  long as the image lives in the pool**, written once when the image is made and given back through the `Retirer` when it is retired: the
  pass asks `PassContext::slotOf(image)` and the graph's pool owns the slot, as `SceneTargets` does today.

### E. Imports, and the swapchain

- **The swapchain image** is imported by the frame's owner after `acquire`: `Undefined` in, `PresentSrcKHR` out. The graph reports the
  stage of its first use, so the submit's wait on the acquire semaphore (`SubmitSync::waitStage`, today its default,
  `ColorAttachmentOutput`) is the *earliest stage that touches it* and not a guess: a first use by a compute pass would otherwise
  read an image the presentation engine has not released.
- **A persistent image** (a history buffer, the sky cube, a shadow atlas that outlives a frame) is imported with the layout it ends in; the
  owner keeps it between frames and the graph checks that the state it was left in is the state the next frame says it starts in.
- **Memory**: the mesh pool, the frame's constants and the draw data are `MemoryId`s imported once, with the usage they idle in.

### F. The upload batch is a pass

`rhi::Uploader::record` becomes the first pass of every frame, a transfer pass that writes the pool, the bindless textures and the ring
and is `keep`. The frame graph then shows **what a frame uploaded and how many bytes of the budget it spent**, which ADR 010 listed as the
counters a missing object needs ("not ready"), and the barrier between an upload and the draw that reads it is derived. Its own
transitions (`Undefined` to transfer-destination to shader-read, per image) stay inside the pass: they are the pass's private state, since
the image is not a resource of the graph (a texture lives in the bindless set, not in a frame). **What the coding must also do here is the
bug above**: an upload whose destination was let go before it was recorded is dropped by the batch (the destination's owner says so; the
completion is still ignored), and, as a belt, two requests of one batch whose destination ranges overlap get a copy-to-copy barrier
between them (a check by range in the batch, once for each pair that overlaps: none, in a healthy run).

### G. The graph you can see

- `Graph::report()` returns **plain data**: the passes in order (name, kind, culled or not, the usages it declared), the resources (name,
  kind, origin, description, size in bytes, first and last pass, the slot's pool), and **the barriers before each pass** (resource, from
  usage, to usage, layout change). The same data is what the tests read.
- **`render graph [text | dot]`** is a console command (like `profile` and `assets`): the text lists the passes with the barriers between
  them and the transients with their lifetimes and the aliasable bytes; `dot` writes Graphviz that draws passes and resources and the
  barriers on the edges. The editor's panel (ADR 012) draws the same data live.
- **Each pass is a zone of the profiler** (`render.pass.<name>`, the CPU's time to record it; **ADR 012 renamed it `render.record.<name>`** and added the
  GPU's, `gpu.pass.<name>`, from a timestamp at each boundary between passes, read back when the frame slot comes round).

### H. Synchronization validation as the oracle

- The Khronos layer's synchronization validation is the graph's judge, the way the golden hash is the task graph's: a pass that uses what it
  did not declare produces a hazard message with the two commands. **`Instance` enables it through `VK_EXT_layer_settings`
  (`validate_sync`) when the new cvar `render.sync_validation` is on** (restart-only, **off by default**: the layer costs time), and the
  GPU tests and `Game --window --stress` set it. The count of its messages is the count of validation messages that every GPU test
  already checks to be zero. Its cost, measured above: the suite took 15.8 s against 14.7 s.
- **A control, as always**: a test with a pass that does not declare a read of an image another pass wrote must produce a hazard message, or
  the oracle does not tell anything (the existing finding is already one control: it fails on the unfixed uploader).

## What is not in this record

- **Reordering passes, async compute, a second queue and queue-family ownership transfers** (ADR 010 chose one queue on a measurement: a
  copy beside a frame finished 10.7% to 22.7% later on the transfer queue). Passes run in the order declared, on the one queue.
- **Aliasing transient memory** (the report is what decides it) and **sub-resource state** (mips and layers as separate states).
- **Split barriers** (`vkCmdSetEvent2`): one barrier before a pass is what the numbers will be compared against; events are for when a
  measurement shows a stall that an earlier release would remove.
- **Parallel recording** (secondary command buffers, one per pass or per range of draws, recorded by jobs), a **render thread** and
  **frame packets** (A4): the record functions are the seam, they take what they read as arguments.
- **GPU timestamps, the editor's panel, input and ImGui on a frame** (ADR 012), **shadows, sky, upscalers, transparency, GPU-driven draws**
  (their own records; the graph is what they are written on).
- **Ray tracing and video usages**, **mesh shaders**, **multiple windows**: rows of the usage table when something needs them.

## Decisions (all [P])

1. A frame is a graph of passes declared in an order that is the reference; there is no scheduler.
2. A pass declares usages from a closed table of (stage, access, layout); barriers, layouts and attachment load and store operations are
   derived, and no pass writes one.
3. Resources are logical (`ImageId`, `MemoryId`); a pool of 64 pages is one `MemoryId`.
4. Barriers before a pass are one `vkCmdPipelineBarrier2`, made by a pure function that a test reads; read after read with no layout
   change is no barrier; a write after reads is an execution dependency only.
5. Transients are pooled by description, one pool for each frame slot, so the first transition of a frame has no source stage; no aliasing
   yet, and the report gives the aliasable bytes.
6. The graph owns the begin and end of a raster pass's rendering; a pass that needs its own is external.
7. The upload batch is the first pass of every frame.
8. The report is plain data; `render graph` is a console command; the passes are zones of the profiler.
9. The synchronization validation layer is on in every GPU test and in the stress run, through a cvar, and the uploader's stale copy is
   fixed first.

## Questions for the owner

**Answered 2026-10-27 by the owner: "all recommended".** So: (1) the passes run in the order they are declared, with no scheduler; (2) a
transient image comes from a pool for each frame slot, pooled by description, with no aliasing and the aliasable bytes reported (the
overlap measurement below is read before this is final: if frames do not overlap any better on the GPU, the question is asked again with
the number; **read, 2026-10-27: a pool for each slot overlaps better by 1.2 to 4.2% on a chain of dependent passes, so the answer stands, and
the number is in the Result for the owner; **the owner read it on 2026-11-07 and said "keep it": a pool for each slot is decided, [D]**); (3) synchronization validation is a cvar, off by default, on in every GPU test and in `--window --stress`.

Each has a recommendation first. The second is the one that costs memory; the others can change later at a known cost.

1. **Who decides the order of the passes?** (a) **Declaration order, no scheduler** (recommended): the result is what the sequence gives,
   as in ADR 007, a test can say exactly which barrier lies between two passes, and with one queue and no async compute a scheduler has
   nothing to gain that the declaration order does not give. (b) **A scheduler that reorders passes for overlap and groups barriers**: more
   code now, for a gain that needs a second queue or a long chain of independent passes; the report would also stop being a list in the
   order the code was written.
2. **Where do transient images live between frames?** (a) **One pool for each frame slot, pooled by description, no aliasing, and the
   aliasable bytes reported** (recommended): the next frame's first transition has no wait, frames overlap on the GPU, and what aliasing
   would save is a number in the report before anyone writes it; the cost is the images times the frames in flight (84.4 MiB for today's two
   targets at 1440p and two slots). (b) **One pool shared by every slot and a full barrier at the start of each frame**: half the memory,
   and the frames serialize on the GPU exactly as they do today. (c) **Aliasing now**: it saves nothing with two targets alive from the
   first pass to the last, and it is the one choice that is hard to take back once passes depend on a layout of memory.
3. **Synchronization validation, and when is it on?** (a) **A cvar, off by default, on in every GPU test and in `--window --stress`**
   (recommended): the oracle the graph rests on, with the cost (a layer that is slower; 1.1 s on the suite) paid where it matters, and no
   change to what a player's build does. (b) **On whenever the validation layer is on** (every debug run of the editor pays for it).
   (c) **Never**: the graph's correctness then rests on the pictures matching, which is what the uploader's bug passed. The uploader's
   stale copy is fixed in any case, as the coding's first step; it is not a question.

## What the coding has to show

- **First, before the graph: the stale upload.** A test that drops a mesh with its copy queued and reuses the range in a later frame
  fails on the synchronization layer today; the batch is changed (section F), the two `MeshPoolTests` cases above pass with
  `render.sync_validation` on, and the whole GPU suite does. The layer's settings are made through `VK_EXT_layer_settings` and not the
  environment, so a test needs no environment.
- **`barrierBetween` and the usage table**, pure: every row of the table against the stage, access and layout it names (a `scopeOf` that
  is now exact), and every pair of usages (reads, writes, a layout change, a first use, a final state) against the barrier it must give.
  **A model-based test**: random graphs (up to 12 passes over 6 resources with random usages and kinds, some culled) are compiled, and a
  second, simple implementation written apart from the graph (a hazard simulator that follows Vulkan's rules for what a barrier covers)
  plays the barriers back and must find **no hazard**, and no barrier that covers nothing; the usual control: break the derivation on
  purpose (drop the execution dependency of a write after a read) and see it fail.
- **The compile** (pure, no GPU): culling (an unreached pass and its transients are gone; a `keep` stays; a chain of three is reached from
  its output), lifetimes, the checks (each refusal with its message), the load and store operations of each first and last use, a pool
  that returns the same image for the same description and retires it for another (a stub that counts, as `Retirer`'s tests do), the report's
  numbers and the aliasable bytes (zero for two targets alive together, the sum less the peak for two that are not).
- **The scene through the graph**: ADR 010's image regressions (a textured quad, a lit model, the same object at 1 m, 1 km, 1,000 km and
  1 AU) drawn by the graph must equal the hand-written pass's pictures (the tolerance is two levels; the expectation is zero pixels
  different, since the shaders are the same), with **no validation message and no synchronization message**; the number of barriers a frame
  records is not more than the hand-written frame's, and the number is in the test.
- **The control that the oracle can fail**: a pass that reads an image another pass wrote and does not declare it produces a
  `SYNC-HAZARD-READ-AFTER-WRITE` message, and the test says so by the difference of the counts.
- **A resize and a render-scale change** with frames in flight (a loop of 200 frames that changes the extent every 7): no validation
  message, the pool holds at most the images two sizes need, and what was retired is freed once its frame completes.
- **Overlap**: the two-slot, `Undefined`-with-no-source-stage form against the one-pool form on a frame loop of 2,000 frames, GPU time for
  the loop (a timestamp pair around it), by the pure-offscreen test, on an idle GPU: the figure the owner reads before question 2 is final,
  with the honest possibility that the difference is nothing at this size of frame.
- **Budgets**: compile, derive and cull for **20 passes and 30 resources in under 50 microseconds** in Release (the gate: a frame is 6,000
  microseconds at 164 Hz), and the same for 200 passes and 300 resources, measured, and the numbers written in the ADR's result; the empty
  frame of ADR 009 (28.6 microseconds) stays within a few microseconds when it goes through a graph of no passes.
- **`render graph`** prints the scene's graph (golden text, since the order and the barriers are deterministic), and `dot` is checked to
  parse (a small parser in the test, or `dot` when the SDK has it).
- **Mutation testing**, as for every piece, and the Linux syntax check; the windowed run stays the owner's.

## Consequences and costs

- **A pass that lies is a hazard that only the layer sees.** The declarations are the contract and nothing in C++ checks that a record
  function touches only what its setup said, exactly as ADR 007 says of a task graph's node. The synchronization validation in every GPU
  test is the mitigation; a pass nobody exercises in a test is not covered.
- **One more level between a draw and the GPU**: a pass is two functions, and a debugger shows a lambda. The report (names, usages, the barrier
  before each pass) is what makes up for it.
- **Per-slot transients cost memory times the frames in flight** (84.4 MiB for today's two targets at two slots and 1440p; more with
  each target a later pass adds). Aliasing, when the report shows a saving, takes some of it back.
- **The usage table is a place a mistake hides**: a row with a stage too narrow is a hazard the layer finds only if a test uses it. Each row
  has a test, and the model-based test plays every pair.
- **`SceneTargets`, `ScenePass::record`'s own transitions, `OffscreenTarget`'s and the swapchain's transitions in `Game/Src/main.cpp`
  go**, and with them the layout fields kept by hand (`colorLayout_`): five places that each had to be right become one that is tested.
  `ScenePass` stops owning the order it is called in; it becomes a function that adds its passes to a graph.
- **The graph is rebuilt every frame**, with the cost measured above; if the number is wrong at a size of scene that matters, a cached plan
  keyed by the declared shape (the way `TaskGraph::compile` keeps its plan until a node is added) is the known follow-up, and the setup
  functions are what make it possible (they run every frame and produce the key).

## Result (2026-10-27): the render graph, coded

The coding of this record, in the order of "What the coding has to show": the stale upload, the usage table and `barrierBetween`, the
compile, the pool and the executor on a GPU, the scene and the window clear drawn through the graph, the console command, the budgets and
the overlap. **Nothing is committed, and no window was opened**: every picture was drawn into an offscreen image and read back, and
`Game --window` was only compiled (its clear is a graph now: the owner's `--window --frames 12000 --stress` run is still the first time it
meets a swapchain). The decisions above are all [P] and stay so until that run; what follows says what was built, what the tests and the
measurements showed, and where the code differs from the text above.

**What exists** (`Render/Include/Graph/`, `Render/Src/Graph/`, namespace `rhi::graph`; the scene's half in `scene::`):

- **The upload fix** (the first step): `BufferTarget` has a `CancelToken` (`std::shared_ptr<std::atomic<bool> const>`), which a mesh's
  `Pending` block (`MeshPool.hpp`: the count of copies still to complete and a `cancelled` flag, one allocation as before) sets in
  `Mesh::retire` **before** its ranges go to the `Retirer`; `Uploader::record` drops a queued copy whose token is set (its staging is
  freed at once, its completion destroyed without being called, no budget spent, `UploadStats::cancelled` counts it). The two `MeshPoolTests`
  cases that produced the 12 `SYNC-HAZARD-WRITE-AFTER-WRITE` messages fail on the old code and pass now, with the layer on. **The belt of
  section F, a copy-to-copy barrier between two requests whose ranges overlap, was not written**: with the drop no two requests of a batch
  can overlap (a range is taken only after the frame that held it has completed, and a request for a range let go is dropped), the layer
  is the check that this stays true, and it says nothing in the whole suite.
- **`render.sync_validation`** (`Instance`: `VK_EXT_layer_settings` with `validate_sync`; restart, off by default; **on in `GpuSupport`'s
  instance and in `Game --stress`**, which now also forces it on, besides the validation layer). Its control is the test of a pass that
  reads a memory another pass wrote without declaring it: the layer says so, and the same graph with the declaration is silent.
- **`Usage.hpp` / `Usage.cpp`**: the closed table, 19 rows (`ColorWrite`, `ColorBlend`, `DepthWrite`, `DepthRead`, the sampled, storage, transfer,
  vertex, index, indirect, uniform and address reads, `HostRead` and `Present`), each with its stage, access, layout, whether it writes, the
  usage flag an image needs for it and the kinds of pass that may declare it; `merge` and `compatible` for two uses in one pass;
  `barrierBetween(previous, next)`, **the one pure function every barrier comes from**. One row was added to the record's table by the
  coding: **`GeometryRead`**, exactly `AddressRead` and `IndexRead` together (stage the shaders and `eIndexInput`, access storage read and
  index read, raster passes only), because a mesh pool that a raster pass reads by address *and* as an index buffer has to idle in one state
  that names both; with two states the pool would have a barrier out of and back into itself on every frame.
- **`Graph.hpp` / `Graph.cpp`** (`Graph`, `PassBuilder`, `Plan`; nothing touches a GPU): `createImage`, `importImage`, `importMemory` and
  `addPass(name, kind, setup)` where `setup` declares through the builder (`colorOutput`, `depthOutput`, `depthTest`, `sampled`, `readImage`,
  `writeImage`, `readMemory`, `writeMemory`, `keep`) and returns the record function; `compile()` culls (a pass is live when something
  that must be kept is reached from it; a write that is wholly overwritten before anyone reads it is dead, a blend or a memory write never
  is), finds the first and last live pass of each resource and the stage of its first use, derives the barriers (one list before each pass,
  and the imports' final ones), the load and store operations of each attachment (`dontCare`, `clear`, `load`; stored only when a later
  pass or the owner wants the contents), the flags each transient image needs, the totals (**transient, peak and aliasable bytes**, the peak by
  a sweep over lifetimes) and the problems and warnings; a problem is an `ENGINE_CHECK` that names the pass and the resource (22 kinds,
  each with a test: a read of what nothing wrote, a blend or a load as the first use of an image with no contents, a usage the pass's kind
  cannot do, an image usage on a memory and the reverse, sampling what the pass also draws into, a depth attachment on a colour format,
  attachments of different sizes, a depth test that neither clears nor loads, an import used without a flag it needs, a pass that returns no
  function, a pass inside a setup, an empty description...). `formatText` and `formatDot` (`Report.cpp`) write the plan; the dot escapes
  quotes, backslashes and control bytes in a name (found by a test with an odd name: the first version wrote them as they were).
- **`Execute.hpp` / `Execute.cpp`**: `TransientPool` (one pool for each frame slot, an image found by description and the usage flags the live
  passes need, kept `render.transient_keep_frames` rounds of its slot (3 by default, 0 to 60, restart) after the last that asked for it and
  then retired through its own destructor; a bindless slot for a transient that a shader samples, made at the first ask and given back with
  the image) and `Executor::run` (compile if needed, an image for each live transient, then for each live pass in order **one
  `vkCmdPipelineBarrier2`**, the begin of the dynamic rendering of a raster pass with the planned attachments and a viewport and scissor of
  its area, the record function, the end of the rendering, then the barriers that leave the imports in their final states; a graph with a
  problem records nothing and says `recorded = false`, and the frame can still be submitted or skipped). **Each recorded pass is a zone of the
  profiler, `render.pass.<name>`** (since ADR 012 `render.record.<name>`; a test names them and shows that a culled pass has none).
- **The scene through the graph** (`scene::addScene`, `scene::addPresent`): `addScene` makes the transients `scene.hdr` (`R16G16B16A16Sfloat`)
  and `scene.depth` (`D32Sfloat`), declares `colorOutput(clear)`, `depthOutput(clearDepth(0))` and `readMemory(meshes, GeometryRead)` and returns
  the HDR image; `addPresent` samples it into any destination. **`SceneTargets`, the old `ScenePass::record` and `recordPresent` and every
  hand-written transition of the scene are gone**; a frame is `Graph::clear`, the mesh pool imported with no bytes and `GeometryRead` in and
  out, an `upload` transfer pass (`writeMemory(TransferDst)`, `keep`, calling `Uploader::record`) **only when the uploader has something
  queued**, the scene, the present, and `OffscreenTarget::recordCopyOut` (new: the copy and the host barrier with no transition, since the
  graph put the image in `TransferSrc`).
- **`Game --window`**: the colour clear is a graph of one raster pass over the swapchain image imported with no contents and `Present` out, and
  the submit's wait on the acquire semaphore names `plan().resources[back].firstStage`, which is the earliest stage that touches the image
  and no longer a guess (`ColorAttachmentOutput` today, the same). The `render` command and the log's first-frame text exist only there (the
  headless `--console` has no frame).
- **`render graph [text | dot]`** (`GraphCommand.hpp`, `renderUsage` and `renderCommand`; added to the console by `Game`): the plan of the last
  frame as text or Graphviz, "no render graph has been compiled yet" before one exists, and a failure for another word.

**Tested** (RenderTests 292 cases and 367,055 assertions, Debug 13.7 s and Release 1.3 s; RenderGpuTests 104
cases and 47,284 assertions, Debug 24.0 s and Release 25.1 s; the graph's own are 89 cases of `RenderTests` and 14 of `RenderGpuTests`; every GPU test
runs with the synchronization layer on and ends by asking that the validation channel said nothing):

- **Every row of the table** against the stage, access, layout, flags and kinds it names; `scopeOf` is exact (`GeometryRead` is the union of
  its two parts, and a barrier from it into a transfer write includes `eIndexInput` where one from `AddressRead` does not).
- **`barrierBetween` for every pair of usages** (reads after writes, a write after reads is an execution dependency and nothing to make
  visible, a write after a write, a layout change between two reads, a first use with no source stage, the swapchain image handed over and
  back, a later reader in a stage the barrier already covered), and **a model-based test**: a hazard simulator written apart from the graph
  (what a barrier covers in Vulkan: its first scope is the stages at or before the source stage in a pass-ordered chain of commands, its second
  scope the stages at or after the destination, and an access is visible to a use only when a barrier names it and the stages line up) plays
  the barriers of 12 random runs of the table and of random graphs (up to 12 passes over 6 resources, some culled) and finds **no hazard and no
  barrier that covers nothing**; its **control** takes any one barrier out of a random plan and the model must find the hazard (it does, for
  every barrier of every plan tried), and a second control compiles the graph without the culled passes and finds the same plan.
- **The compile**, pure: the order of the passes, culling (a dead end, a chain reached from its output, a kept pass and what it reads, a
  write wholly overwritten, a blend, two writers of one pool, an import with and without a state to end in), lifetimes, first stage, the flags
  of a transient, the load and store operation of each attachment (cleared, kept, blended, depth sampled afterwards, depth only tested), the
  imports' final barriers, **each of the 22 refusals with its message**, the aliasable bytes (zero for the scene's two targets, which live
  from the first pass to the present, and the sum less the peak for two that never overlap), the text of the scene frame as a **golden**
  (the whole text is pinned) and a `dot` that parses as the Graphviz subset it writes, with a checker that is itself shown to refuse what is
  not (a missing brace, an unquoted odd name, an edge to a node that is not declared).
- **On a GPU** (`GraphGpuTests`): a cleared transient copied out by a later pass and read back with every barrier of the plan recorded; a
  culled pass not recorded and its transient not made; a graph with a problem recording nothing; an image of one description being the same
  image in a slot and another in the next, three frames in flight giving three, two transients of one description in a frame giving two that
  both come back; an image no longer asked for kept for the rounds it is told and then retired; **a size that changes every seven frames for
  200 frames keeping at most two sizes and freeing what it gives back**; an imported image left in its final state; a colour and a depth
  attachment cleared and read back; the control for the oracle; a sampled transient with a bindless slot that goes back with it; the pass zones;
  the empty graph and the barrier structures field by field.
- **The scene** (`SceneTests`): the image regressions of ADR 010 (the textured quad, the lit model, the same object at 1 m, 1 km, 1,000 km and
  1 AU), now drawn by the graph, equal the old pictures within the tolerance of two levels and **no synchronization message was said**. The
  one-off comparison with the hand-written passes (kept in the working copy only until the old code was deleted), on four scenes of
  4 x 32 x 32 x 4 bytes: **0 pixels differ**. The frame's barriers are pinned by a test: 5 barriers in 3 calls for a steady frame and 7 in 4 for
  a frame that uploads.

**Measured** (Release, RTX 3060 Ti, an idle GPU; the throwaway probes are not in the repository unless said):

- **The compile** (a chain of raster passes, each sampling the one before and reading a memory, in the test `compiling_twenty_passes_...`):
  **20 passes and 30 resources: 4.1 microseconds to `compile()`, 7.5 to declare the whole graph again and compile it** (the gate was 50);
  **200 passes and 300 resources: 68.6 and 116.9 microseconds**, 17 times the small one for 10 times the size. The first version of the large
  case took 104 and 152: the peak of the transients was an O(passes x resources) scan, and the test that compares the two sizes found it;
  a sweep over the lifetimes replaced it. The tests hold both gates in Release (50 and 500 microseconds) and a proportion bound in every build.
- **The empty frame** (ADR 009's baseline, 28.6 microseconds at two frames in flight; 20,000 frames, three rounds, microseconds a frame):
  no graph 26.4, 27.8, 27.8; **an empty graph 26.1, 27.9, 28.8** (0 to 1 over nothing: the gate was "a few microseconds"); a clear written by hand
  27.0, 31.0, 30.9 and **the same clear through a graph 31.1, 35.3, 33.5**, so **a pass costs 3 to 5 microseconds more than the hand-written one**
  (where it goes was not separated: the compile, the pool's round and the barrier structures; 0.07% of a 164 Hz frame). With the validation layers on the
  figures are 38 to 51 for nothing and for an empty graph and 61 to 76 for a clear through the graph (noisy).
- **Barriers against the hand-written frame**, on the scene: a steady frame **5 barriers in 3 `vkCmdPipelineBarrier2` calls against 5 in 5**; a
  frame that uploads **7 in 4 against 6 in 6** (five image transitions and the uploader's own buffer barrier by hand). So the gate "not more
  than the hand-written frame" **holds by calls and in the steady state, and not by entries on an upload frame (one more)**: the graph adds the
  mesh pool's barriers into the upload pass's `TransferDst` and back into `GeometryRead`, and the uploader's own buffer barrier (copy to
  everything, recorded at the end of `Uploader::record`) stays on top of them: for the mesh pool it is now redundant with the graph's second
  one, and it stays because the uploader also serves buffers that are not resources of any graph. Moving the textures' transitions and that
  barrier into the graph is the way to the hand-written count, and it is not done.
- **Overlap, question 2** (`frames_of_a_pool_for_each_slot_overlap_at_least_as_well_...`, kept as a test): a frame of ten dependent passes (a
  clear and nine image copies), 1,000 frames (500 at 1440p) with two frames in flight, a pool for each slot against one pool and the full
  barrier a reused image needs at the start of each frame, **the median of three runs of each, alternating**: at 160 x 90 **47.4 against 49.4
  microseconds (+4.2%)**, at 1280 x 720 **182.3 against 187.0 (+2.6%)**, at 2560 x 1440 **632.9 against 640.4 (+1.2%)**. So frames do overlap
  better with a pool for each slot, **by 1 to 4% on a frame made of nothing but a dependent chain, which is the best case for it**; the saving
  is small because the GPU already had little idle time between two such frames at these sizes. This is not "no gain", so question 2's
  answer stands; it is also not a number that pays for 84.4 MiB at 1440p by itself, so the owner was asked: **on 2026-11-07 the owner read it and kept the answer
  (a pool for each slot, [D])**. The recommendation that went with it: reopen the question only if a real heap budget says that memory is the constraint (4K with three frames in flight and a large mesh pool, say), and try aliasing within a frame, whose bytes the report already counts, before sharing a pool. Also found: the same frames ran in **141 and in 182 microseconds at 1280 x 720 depending on what was allocated and freed
  before them** (the images land in different memory), a 30% swing that has nothing to do with overlap, which is why the test alternates
  the two forms and takes medians, and why a bound tighter than "the pool for each slot is not slower by more than 25%" would test the allocator.
- **Synchronization validation**: the cost on the GPU suite was 15.8 s against 14.7 s when measured before the coding; every GPU test runs
  with it now and the suite takes 25.1 s.

**Where the code differs from the text above:**

1. **The belt of section F was not written** (above): the drop makes the overlap impossible and the layer would see it if it happened.
2. **`GeometryRead`** is a row the table of section A did not have (above).
3. **The upload pass is added only when the uploader has something queued.** A graph that always had it would carry an empty transfer pass
   and the pool's barriers into and out of `TransferDst` on frames that upload nothing; the pass is `keep` so that it runs when it is there.
4. **The uploader's own transitions and barrier stay outside the graph**: a texture is not a resource of a frame (it lives in the bindless set), and
   `Uploader::record` still records its image transitions and a buffer barrier inside the upload pass; the pass declares `TransferDst` on the
   mesh pool and the graph's barriers surround it. So **the graph does not yet own every barrier of a frame**, and a bindless texture's first use
   is the one place a hazard could hide from the graph (the synchronization layer would see it, and has not).
5. **`rhi::Image::create` makes images of one sample only**, so `ImageDesc::samples` is in the key and the report but a multisampled
   transient cannot be made yet.
6. **The pool counts retention in the slot's own rounds** (`keepFrames`, 3 by default): an image is retired after three rounds of its slot with
   no ask, not after three frames. After a frame the pool has at most two sizes of an image resident; **inside a round there can briefly be
   three** (the new size is made before the old one's rounds have run out), which the 200-frame test allows for and says.
7. **A frame that cannot be recorded must still be submitted** when the acquire's semaphore is already signalled (`Game --window` has no skip
   path there: `ENGINE_CHECK(run.recorded)`).
8. **`SceneTargets` and the order the scene is called in are gone** as the record said they would be; `ScenePass` is two functions that add
   passes to a graph.

**Found on the way:**

- A single `RenderGpuTests` case run with doctest's `-s` crashes in `UploadTests.cpp` (a dangling string in the stringified expression of a
  `CHECK`); it runs fine without `-s` and in the whole suite. Older than this work (it is in the file as committed), not fixed here.
- `formatDot` wrote the name of a pass as it was (a quote in a name made invalid Graphviz): found by the odd-name test, fixed.
- The peak of the transients was quadratic (above): found by the large budget test, fixed.
- **Two hazards of a long mutation run on this machine** (the GPU-half pass): the PC's sleep counts toward a build's timeout, so a night's sleep killed a run
  and a timed-out build must be retried once and then left unjudged, never counted as a catch; and merging the survivors of three logs by their text lost a
  trailing space (the harness cuts a line at 80 characters after stripping it), so **one site was silently skipped** until the keys of what had run were
  compared with the keys of what should have. A run's last act is to compare what it did with what it was meant to do.

**Mutation testing** (operator mutants by line, as for every piece, each file restored after its mutant):
**The pure code** (`Graph.cpp`, `Usage.cpp`, `Report.cpp`, `GraphCommand.cpp`, `Usage.hpp`, `Graph.hpp`: 645 mutants, one build of `RenderTests` and a run of the
graph's cases for each, about 8 seconds a mutant): **86 did not compile** under `-Werror`, **493 were caught and 66 survived**. The survivors were
**five lines of redundant code** in `Graph::clear` (five `plan_.x.clear()` calls in front of `plan_ = Plan{}`: removed) and **gaps in the tests, now
closed by 15 new cases**: the "written and never read" warning for a transient that only a storage write or a copy writes, the size of a compressed
format, a width or a height of zero and not a size of one, `compiled()` after each kind of declaration and after `clear`, a `clear` that forgets the
plan, its totals, its warnings and its problems, a resource one past the end, a record function one past the end, attachments of one size and two
sample counts, the listing of problems in the message of the failed check, the `store` of an import nobody asked to have kept, the handles of an
import in the plan, the description of a memory with a size and without, a `dot` with no edge for a resource nobody wrote, and the defaults of the
ids and the attachment operations. A second run over the survivors' sites (68, since sites with the same text match together) caught 43 and left
**25 that cannot be told apart here** (so of the 559 mutants that compile, 529 are caught, 25 cannot be told apart and 5 were redundant lines): the defaults that are always overwritten before they are read (`kind`, `origin`, `bytes`, `store`, `readOnly`,
`kept`, `onImage`, `onMemory`, `passKinds`, and the initial 0 of the culling's `needed`), flags where 1 and 2 are both "true" and `-1` and `-2`
both negative (`live`, `needed`, `touched`, the dot's `writer`) and the sweep's one spare slot, two `reserve` calls, `inPass_ = false` in `clear`
(observable only by clearing from inside a setup), the Raster bit of the pass-kind mask (`1 << 0` is `1 >> 0`), `eHostWrite & eMemoryWrite` in the
mask of writing accesses (no usage writes with a host access, and a layout transition's `eMemoryWrite` is set without the mask), the pass-kind bits
of the two state-only rows (`allowedIn` refuses those first) and the compile-time check of the table's order (row 0, and a check that holds: a
table out of order is caught by the test that every usage has a row with its own name). **The GPU half** (`Execute.cpp`, `Execute.hpp`, the scene's `ScenePass.cpp` and `OffscreenTarget`'s read-back) **was mutation-tested afterwards, on
2026-11-16 and 17: 320 mutants**, each built and run against `RenderGpuTests` in a copy of the source tree (never in the owner's), about 45 seconds a mutant,
with the one wall-clock test (`frames_of_a_pool_for_each_slot_overlap`) left out of the runs because a noisy minute could fail it for no fault.
**19 did not compile** under `-Werror` (5 are the harness's own artifacts: a declaration, the second line of a call, a signature; **14 are refused for a reason
that is not the mutation itself** (`&&` to `||` without parentheses, a removed statement that leaves a variable unused), **were written by hand** (`(void)x;`
and the parenthesized forms) **and all 14 were caught**). Of the 301 that compile **225 were caught at once and 76 survived**. The survivors gave **15 new
cases** (10 in `GraphGpuTests.cpp`, 5 in `SceneTests.cpp`) and a little fixture (`StageOptions::executorSlots`, `SceneStage::runSlot`, `presentClear` and
`lastUploadPlan`). Each new test was then proved the way every test here is, by breakages it must fail (some 65 by hand, all caught in the end; three needed a
test extended or added first, which is what they are for), and the survivors were run again: **44 of the 76 were caught and 32 are left, each judged below.
Over the 320: 283 caught, 32 that cannot be told apart here, 5 artifacts, and one line of redundant code removed.** `RenderGpuTests` is now **145 cases and 101,116 assertions** (Debug 35.4 s, Release 34.5 s), every one with
the validation layer and its synchronization checks on and zero messages.

**The gaps the survivors showed, now closed:**

- **The executor's refused runs.** A frame with no command buffer or a slot past the executor's, an imported image with no handle, a transient the pool cannot
  make: each is a failed check, records nothing and leaves the frame submittable, and `lastStats()` says so (the exact number of failed checks tells `<=` from
  `<`, and `||` crashes on the frame with no commands); the zero defaults of `ExecuteStats` and `TransientPoolStats`; a graph whose walk stops at the image it
  could not resolve (a transient *after* the import, which the pool must never be asked for).
- **The pool.** The two warnings of a transient asked for as a texture (no bindless set, no free slot), `clear()` (every image of every slot given back with
  its bindless slot), the bounds of `PassContext::image`, `view`, `extentOf` and `textureOf`, a multisampled transient refused with a message that names the
  samples, and **the idle rounds**: an image asked for again starts counting from zero and goes after more than `keepFrames` idle rounds in a row. That test
  showed that **the two resets of the count, at the reuse and at the end of the round, covered for each other** (either alone survived): the one in
  `endRound` is removed.
- **The scene pass.** A frame slot past its buffers (a failed check, nothing drawn, and the last slot it has still draws: the stage needed an executor with more
  slots than the pass has buffers), the present pass's clear colour **in all four channels** (every other test cleared to magenta, whose blue and alpha are
  both 1, so a swap of those two went unseen), the warning that counts the draws that did not fit the frame's buffer (and silence when they all fit), a model that is
  found while its shader never compiles (no pipeline is bound), and **the mesh pool's barrier before the scene pass**: the one survivor that **no count could
  see**. With the scene pass's `readMemory` taken out the plan has the same number of barriers (the pool's second one moves to the end of the frame, after the
  draws that read it) and the validation layer cannot follow vertices read by address, so the stage now keeps the plan of its last upload frame and the test
  reads where each memory barrier is. Counting barriers cannot tell a barrier that moved.

**The 32 that cannot be told apart here**, each with its reason:

- **4 of hardware**: the frame's host-visible buffer and the read-back buffer are coherent on this GPU, so `buffer.flush()`, `readback_.invalidate()` and the
  host-read barrier's range and count are no-ops here, and the validation layer does not model host reads. They are needed on a device with non-coherent host
  memory and stay.
- **4 in `alignUp`**: three are equivalent at its one call site (`sizeof(FrameConstants)` is not a multiple of 256); **`/` to `*` is not equivalent but
  unobservable**: `drawsOffset_` is private and only a base address for the draws (the buffer would be about 24 MB), so the picture is the same. A `drawsOffset()`
  getter would pin it, which is an API change made for a test: **left to the owner**.
- **4 restatements of a pipeline default** (`depthCompare`, `depthWrite`, `frontFace` and the present pass's `cull`), kept as the lines that state the scene's
  reverse-Z and winding contract.
- **10 values that nothing reads or that change no pixel**: the HDR image's clear alpha (two: the present pass reads `.rgb`), `begin` while the profiler is
  off, the present triangle's fourth vertex, second instance, first vertex and first instance (the shader reads `SV_VertexID`, which leaves out the base),
  `drawIndexed`'s base vertex, the cached index buffer (bound again at every call) and `count >= 0` (saves recorded commands only).
- **5 defaults that every constructor overwrites**: `ExecutorOptions::framesInFlight` and `keepFrames` (two mutants each) and `Entry::used`.
- **3 resets in `TransientPool::stats`** (images, bytes, textures): a pair with the defaults of `TransientPoolStats`. A default of 1 is caught and so is a default
  of 1 with the reset removed, but each half alone is covered by the other, so both stay.
- **2 defensive**: `entry.slot && bindless_ != nullptr` as `||` (a disengaged optional reads as zeros, and index 0 is a reserved slot that
  `BindlessSet::release` refuses) and `entry.slot.reset()` (a dropped entry is destroyed next).

What the pass does **not** cover: `Viewer`, `Context`, `ImGuiRenderer`, `DebugWindows` and the GPU half of `TimestampPool`, which ADR 012 lists as not
mutation-tested.

**Not shown:**

- **A window.** The swapchain path of the graph (the imported backbuffer, the wait stage, the clear through the executor in a loop with
  resizes and minimizes) is code that compiles and that the offscreen tests exercise in everything but the swapchain; the owner's
  `Game.exe --window --frames 12000 --stress` is its test. **It was run on 2026-11-15 and found a fault: see the amendment at the end.**
- **Linux beyond the syntax check**: all 20 changed or new `.cpp` files pass `clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers
  under `-Werror` (`Game/Src/main.cpp` and `SceneTests.cpp` with the two macros CMake defines supplied).
- **A cached plan** (the known follow-up if the number grows), **aliasing** (the report says zero for the scene), **async compute**, **compute and
  transfer-only passes in a real frame** (the tests use them; the engine's own frame has raster and one transfer pass), **sub-resource state**,
  **GPU timestamps** (the zone is the CPU's), **the editor's panel**, **multisampled images**, and a **bindless texture's first use as a
  graph usage**.
- **Parallel recording** and **frame packets**: the record functions take what they read as arguments and are the seam, nothing more.

## Amendment (2026-11-15): the acquire is an access of the image, found by the first windowed run

The owner's first `Game.exe --window --frames 12000 --stress` (Release, validation and synchronization validation on) drew its 12,000 frames
through 25 swapchains and ended with **10 validation messages, all `SYNC-HAZARD-WRITE-AFTER-READ`**: the `vkCmdPipelineBarrier2` that makes the
backbuffer's first transition (`Undefined` to `ColorAttachmentOptimal`) "writes to VkImage ..., which was previously accessed by
`vkAcquireNextImageKHR`", and "layout transition does not synchronize with these stages". The layer reports a message id 10 times and then
stops (`duplicate_message_limit`), so **how many frames had it is not known, and a second hazard with the same id would be hidden behind it.**

**The fault.** Section E says the submit waits on the acquire semaphore at the stage of the image's first use, and `Viewer` does
(`SubmitSync::waitStage = Recorded::backbufferFirstStage`). That is half of the contract: a semaphore wait orders what comes after it **at the
waited stage**, and the transition out of `Undefined` is a write that a barrier orders after the wait **only if the barrier's first scope has that
stage in it**. The plan gave the first barrier of an image with no contents "no source stage" (the rule for a transient, whose pool slot is idle
by the time the frame comes round), so nothing chained the transition to the semaphore: `{ None } -> { ColorAttachmentOutput }`.

**Why nothing saw it.** The tests' hazard model took "imported with no contents" for "nothing happened before", and the offscreen tests have no
acquire. The model and the offscreen runs agreed with the plan; the plan was wrong about the one thing that only a swapchain does.

**The change.** In `Graph::compile`, **the first barrier of an image that is imported with no contents gets the stage of the image's first use
(`PlannedResource::firstStage`) as its source stage**, with no source access: the stage the submit's wait must name and the stage the barrier
starts from are one value, and `ImageImport::startsIn`'s comment says so. A transient keeps no source stage. Where an image is not acquired (a
test's offscreen target) the source costs nothing: what it waits for is already over. `barrierBetween` is unchanged (it is a function of two
usages and knows nothing of an acquire); the golden text of the scene frame now reads `{ ColorAttachmentOutput } None -> { ColorAttachmentOutput }
{ ColorAttachmentWrite }` for the backbuffer.

**Tests.** The model's `hazardIn` now hands an image imported with no contents over as **an access at its first stage** (the acquire), so
the 1,500 random graphs of `random_graphs_compile_without_a_problem_...` see a transition that is not ordered after it (without the change that
test fails; the whole run fails 6 cases and 1,760 assertions, all of them cases that this change touches); a control (`an_acquired_image_whose_first_barrier_has_no_source_stage_is_a_hazard_the_model_sees`) takes the source out of
a plan and expects the model to say so, and that the same change to a transient's barrier is no hazard; three cases pin the plan (the scene
frame's backbuffer: source stage, no source access, destination; an import with contents keeps the source of the use it was left in; a compute
pass that first uses the image gives `ComputeShader` to the source and to the wait), and a fourth that a *later* barrier of an acquired image does
not gain the first stage (the three-pass chain: compute, draw, sample); the viewer's half of the contract is pinned through `recordFrame` in
`RenderGpuTests` (the stage the submit waits at is the source stage of the backbuffer's one first barrier). With the change disabled the new cases,
the random-graph test, the golden text and the scene-frame test fail (tried), and so does the `recordFrame` check, on exactly that comparison.

**Mutation pass over the new lines** (`Graph.cpp`, the condition and the one statement; run in a copy of the source tree, never in the owner's):
the generic operators gave 7 mutants, 4 caught and 3 that did not compile (`&&` to `||` without parentheses, under `-Werror`), and 15 more were
written by hand (each conjunct dropped, the `||` forms with their parentheses, the stage replaced by all commands, a fixed colour output and top
of pipe, a source access added, the whole condition disabled): **12 caught and 3 that cannot be told apart**: `|=` for `=` (an image with no contents
starts with an empty source, so both give the same stage), the destination widened with the first stage (the first barrier's destination already is
the first use's stage), and the dropped `isImage` (a memory import with no contents never gets a first barrier). The first pass of the hand-written
set found **one gap**: with `!touched` dropped, every later barrier of an acquired image also started from the first use's stage, which no test
saw (over-synchronization, not a hazard, so the model could not see it); the chain case above closes it.

**Verified.** `RenderTests` 333 cases and 368,329 assertions in Release (368,328 in Debug), the `RenderGpuTests` case that holds the new check passes
(24 assertions, validation layer and synchronization checks saying nothing), 1,757 CTest entries in Release and 1,756 in Debug (no GPU label) pass,
and the two changed test files pass the Linux syntax check. The whole GPU suite was last run in full before the `recordFrame` check was added
(129 cases, 100,847 assertions, clean).

**Not shown, and one thing the log only suggests.** That the windowed run is now clean: **the owner's rerun of `--window --frames 12000 --stress`
is the test** (it exits 1 on any message). The first reports named a wider set of stages than the later ones. The layer's text gives that set as "the
destination stage mask" that the current synchronization defines (its hint says to put them in the barrier's `srcStageMask`): `ColorAttachmentOutput` alone in
the later frames, and in the first ones also `AllTransfer`'s group (`Copy`, `Resolve`, `Blit`, `Clear`, `AccelerationStructureCopy`),
`FragmentShader`, `ComputeShader` and `LateFragmentTests`, which are the destination stages of the barriers of a frame with an upload pass (the
first frame's graph, as logged). **That reading is an inference from the text, not something shown**: the submit's wait is the same
`ColorAttachmentOutput` in every frame, and that stage is in both sets, so a source of `ColorAttachmentOutput` is the one the layer's own hint
asks for in all of them; if the first frames still complain after the rerun, the new log is the evidence. A GPU test cannot reproduce the fault: the
tests make a device for no surface, so there is no acquire.
