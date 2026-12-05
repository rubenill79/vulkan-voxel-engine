# ADR 010: Drawing a scene: descriptors, pipelines, textures and meshes as assets, and the first two passes

Status: **proposed 2026-10-21; the three owner questions were answered the same day, "all recommended"; coding began 2026-10-22 and
both halves are written, tested and measured: the one that needs no GPU (slots, cooked textures and models, the texture and glTF
importers) and the GPU half (bindless set, uploads, mesh pool, pipelines on jobs, the scene and present passes), see the two "Result"
sections at the end; committed as 435c79b on 2026-10-27. The render graph that replaces its hand-written passes is ADR 011.**
The design is **[P]** until the coding's measurements and the scene have run; the three answers are the owner's word (question 1 keeps
the gate written under it). It is the second piece of
phase 2 (the plan's section 8), after ADR 009 (`Render/`: device, memory, frames, retirement, shaders as assets). ADR 009 stopped
where "the render graph, the descriptor model (bindless), the render thread and everything that draws a scene" begin, because
they "need two real passes to schedule before they can be designed rather than guessed". This record writes those two passes, by
hand, and everything under them: how a texture, a mesh and a pipeline reach the GPU as assets, stay valid across live reloads, and
are found by a shader. The render graph is the next record, designed against the code this one leaves. Input, ImGui and the GPU
profiler are the one after.

## Question

What does the graphics layer need so that a textured, lit glTF model and a ground plane are drawn camera-relative with reverse-Z,
and so that editing the model's file, its texture or its shader changes the picture while the program runs (the first half of
phase 2's exit criterion: "a test scene reloads shader, texture and model live"; the frame graph being visible is the next
records'), without a handle that a reload invalidates, a use-after-free under a frame in flight, a hitch that the frame feels, or
a design that the chunk meshes of phase 5 (tens of thousands of meshes, GPU-driven) cannot use?

## What the rest of the engine asks of it

1. **Bindless is the baseline (A8)**, and the device already requires and enables the features for it (runtime descriptor arrays,
   partially bound, sampled images updatable after binding, non-uniform indexing: `Render/Src/RHI/Device.cpp`). Nothing uses them.
2. **A reload must not change a handle (A10).** A material that names a texture, an entity that names a model, a draw list that
   names a pipeline: after the file is edited and re-imported they must keep working, at the new size, with the new data, with no
   pass over everything that held the old one. The reference renderer had the opposite, and said so: its textures each owned a
   sampler, and changing the anisotropy meant "the descriptors of every material and model part are written again".
3. **Meshes come in the tens of thousands (A3, A15, phase 5).** Chunk meshes and block-entity models share GPU memory in big pages
   (the reference's `MeshPool`: pages of 2^21 vertices and 3 x 2^20 indices, ranges handed out by a best-fit allocator), because a
   buffer and a memory block for each mesh stops at a driver's allocation count. They are made and dropped by jobs while frames are
   in flight (ADR 009 section D).
4. **Two kinds of vertex already exist in the reference and a third will.** The chunk mesher's is 16 bytes (`int16[3]` position
   in 1/positionUnit blocks, a texcoord with flag bits, a normal and an occlusion in four signed bytes, a colour and a texture layer
   in four bytes) and is drawn from pooled pages; the glTF models' is 32 bytes of full-precision floats (`ModelVertex`: position,
   normal, texcoord), drawn by a pipeline of its own from one buffer for each model. Every pass that draws a kind (scene, shadow,
   motion vectors, wireframe) declares its vertex inputs again in its own shader entry (`model.slang` has three input structs that
   repeat the same locations and the same four columns of the per-instance matrix) and has a pipeline of its own. A third format (a
   mod's, the far terrain's tiles) multiplies that again. Whatever fetches vertices should not make a pipeline variant for each.
5. **Imports are asset-database jobs (A10, ADR 005).** `.png`, `.jpg`, `.glb` and `.gltf` get importers like `.slang` has. A cooked
   result must be the same bytes for the same source (the database's "same bytes, same version", which a re-import that changed
   nothing relies on to avoid a reload), so the mips and the meshes are deterministic functions of the file: they use `math::`, not
   `std::pow`.
6. **A mod's files are hostile input (ADR 001).** A glTF with 10^9 vertices, an index past the end, a NaN position, a truncated
   binary chunk or an image of 60,000 pixels a side must be an error with a reason, never a crash or an allocation the memory
   category's limit has to catch after the fact.
7. **The numeric model reaches the GPU here for the first time (ADR 008, A1).** `universe::relative()` is "the only place a `float`
   is made"; the draw data of an object is a rotation and a camera-relative offset made by it, and nothing on the GPU holds a world
   position. This is also the render half of spike S1 in miniature, and the test scene can pin it.
8. **Everything is tested without a window, and a frame that the GPU cannot finish is a test failure** (ADR 009 section G):
   offscreen targets, frozen camera poses, a tolerance, zero validation messages.

## What exists (measured or read, 2026-10-21)

- **This machine's limits** (`vulkaninfoSDK`, RTX 3060 Ti, driver 617.14, Vulkan 1.4.351). Queue families: one with 16 queues that
  does graphics, compute and transfer (the one the device uses), one of 2 transfer-only queues, one of 8 compute-only queues, and
  one each for video decode, video encode and optical flow. Descriptors: 1,048,576 sampled images and 1,048,576 samplers per stage
  and per set with update-after-bind; **`maxSamplerAllocationCount` is 4,000** (a sampler for each texture, as the reference did, hits
  it at its 4,001st texture); push constants 256 bytes; `maxImageArrayLayers` 2,048; `maxImageDimension2D` 32,768. Features:
  non-uniform sampled-image indexing, partially bound, variable descriptor count, runtime arrays, multi-draw indirect, indirect
  draws with a first instance, `shaderInt64` and sampler anisotropy (16) are all on. Memory: a 7.84 GiB device-local heap and a
  15.81 GiB host heap, and **a memory type that is device-local, host-visible and coherent in the 7.84 GiB heap**, which says that
  resizable BAR is on here (without it that type lives in a heap of 256 MiB). That is this machine, not a promise about any other.
- **tinygltf 3.0.1 (the C API, already built and linked privately by `Core`, used by nothing) reads the reference's models.** A probe
  outside the repository (`tg3_parse_file` with `images_as_is`, Release): all 35 `.glb` files of `vibe-coded`'s content parse, none
  fails, in 6.0 ms in all (0.17 ms a model, 3,979 KiB on disk); together 110 primitives, 20,300 vertices, 40,524 indices, 101
  materials and **391 embedded images** (about 11 a model). `tg3_parse_auto` takes the bytes from memory, so the file can come
  from the virtual file system, and external buffers and images go through file-system callbacks, so they can be dependencies
  too. `validate_indices` is on by default, and `max_single_alloc` and `max_external_file_size` exist.
- **stb_image and a mip chain on the CPU** (the same probe): the reference's 1024 x 1024 RGB PNG decodes in 11.4 to 11.8 ms (about
  360 MB/s of RGBA, best of 20), a 16 x 16 tile in 0.036 ms, and a full mip chain built in linear light (sRGB through a table, a
  2 x 2 average in float, back through a 4,096-entry table) takes 4.6 ms and makes 5.33 MiB, 1.33 times the base. The probe used
  `std::pow` for the tables; the code will use `math::pow`.
- **`vibe-coded` (the reference):** `Texture` is always an array with a full mip chain and a sampler of its own; `Pipeline` has
  a per-frame uniform set, a per-material texture-array set, vertex input with a per-instance model matrix, no push constants and one
  pipeline per variant; a model material is a set of five texture arrays and a uniform buffer; `MeshPool` + `RangeAllocator` (two
  ordered trees and a pool resource, 257 lines) with staging regions of 16 MiB serves the chunks, while a glTF model has a vertex
  buffer of its own (the buffer's address is taken only for ray tracing); the shaders are 17 `.slang` files that `ModelRenderer`,
  `GpuDraws` and `Renderer` (2,435 lines in one class) drive.
- **Here already:** `rhi::Buffer` and `Image` that retire themselves, `FrameLoop` and `Retirer`, `OffscreenTarget` with readback,
  `ShaderBinary` (SPIR-V with entry points) from `SlangImporter`, `AssetResources<T>` and the typed decoders, `universe::relative`,
  and a GPU test that draws a triangle with a pipeline built by hand and an empty layout.
- **Not measured, and why:** how long `vkCreateGraphicsPipelines` takes for a real shader, and the copy throughput of the graphics
  queue against the transfer queue. When I went to run them the GPU was at a steady 19 to 26% that was not this session's (it had read 0
  to 7% during the earlier runs of the day), and the owner's rule ("stop the testing, I'm playing") is that a GPU run waits for an
  idle GPU. The
  coding's first step measures both, and section "What the coding has to show" says what each result changes.

## The design

### A. One descriptor layout for everything: a bindless set, a few samplers, buffer addresses

- **One pipeline layout for every pipeline.** Set 0 is the global bindless set; push constants are 128 bytes (of the 256 the
  device offers; the specification guarantees 128). Because every pipeline has the same layout, any pipeline can draw any material,
  no draw has to rebind descriptors, and a pipeline's identity is its shaders and its fixed state and nothing else.
- **Set 0, binding 0: the sampled images**, a runtime array with `PARTIALLY_BOUND` and `UPDATE_AFTER_BIND`, `render.max_textures`
  slots (restart-only, 65,536 by default, clamped to the device's limit; the specification's minimum for a device that offers
  descriptor indexing is 500,000, from memory, not looked up here). **Binding 1: the samplers**, a small table
  (64 slots; the one device here allows 4,000 sampler objects in all) of linear and nearest, clamp and repeat, a shadow comparison
  sampler and the anisotropy levels. A material holds a texture index and a sampler index. Changing `render.anisotropy` rewrites a
  dozen entries of the table and no material. (That samplers may be updated after binding under the same device feature as
  sampled images is from memory; the first GPU test shows it, and the validation layer will say if not.)
- **Everything else is reached by buffer device address**, which the device already enables: the frame's constants, the draw data,
  the vertex and index pages. A push constant block carries the addresses and a few indices, so no storage-buffer descriptor is
  needed and none is bound.
- **`rhi::DescriptorTable`**: a slot allocator over the images array: `acquire()` gives a `Slot{index, generation}`, `write(slot,
  view)` writes the descriptor, `release(slot)` hands the slot back **through the `Retirer`** (a frame that is still reading it must
  finish first) after writing the default texture into it, so that a stale index in a draw list shows a magenta checker and not
  undefined behaviour. The index is a plain `uint32` in shaders. Single owner thread, like the rest of the frame.
- **A slot is stable across a reload.** A re-imported texture makes its new image, writes the *same* slot, and retires the old
  image; a frame still in flight reads either image, both alive, which is what update-after-bind promises. No material, no draw list
  and no entity is told.

### B. Pipelines: built on a job, keyed by shaders and state, kept across runs

- **`rhi::GraphicsPipelineDesc`**: the vertex and fragment entries as `(shader asset path, entry name)`, the attachment formats
  (dynamic rendering: no render pass objects), depth (reverse-Z: `GREATER`, `D32_SFLOAT`, cleared to 0), blend, cull, topology,
  and nothing about vertex input (section D). Its key is an xxHash64 of the description and of the `version()` of each shader
  resource it uses.
- **`rhi::PipelineLibrary`** owns the pipelines by key. `get(desc)` returns the pipeline if it is ready, and otherwise queues its
  build as a Background job and returns "not ready", which the draw loop counts and skips (a counter in the overlay, and one log line
  the first time): a missing pipeline shows as a missing object for a few frames and never as a stalled frame. When a shader's
  `version()` goes up, the library builds the new pipeline on a job, swaps it in at the next frame boundary and **retires the old
  pipeline** (not a shader module: ADR 009 section F). A build that fails (the driver refuses, or the shader no longer matches the
  layout) keeps the last good pipeline and says why on the log channel `render.pipelines`, as a broken `.slang` already keeps the
  last good module.
- **A `VkPipelineCache` on disk** (`<state>/cache/pipelines.bin`, through a temporary file renamed over the old one, like the
  asset manifest; saved when the library has settled after a build and at shutdown; its header carries the driver's own
  identification, and a cache the driver does not accept is dropped and remade, never an error). The reason is that a driver
  compiles a pipeline from SPIR-V on every first creation; how much that costs here is the first measurement of the coding.
- **No pipeline derivatives, no pipeline libraries, no shader objects in this record.** They are optimisations of a cost not yet
  measured. If the build time is long, the first fix is more jobs, not another extension.

### C. Textures as assets

- **The importers.** `.png`, `.jpg`, `.tga` and `.bmp` through the engine's one `stb_image`, decoded to RGBA8, with a **sidecar**
  (`<file>.meta`, already the engine's mechanism): `{"srgb": true, "mips": true, "filter": "linear"}` and the defaults a colour
  picture has (sRGB on; a normal or roughness map says `false`). `.texarray.json` is a list of tile paths that becomes one array
  texture, with a dependency on each tile (`readDependency`), for the block tiles of phase 5; a layer is a tile, mips are made per
  layer so tiles never bleed (what the reference's `Texture` already does).
- **The cooked form** is `TextureBinary`, in the engine's binary format: kind (2D or array), format (`R8G8B8A8_UNORM`,
  `R8G8B8A8_SRGB`; the field is there for the block formats), width, height, layers, mip count and one blob with every level of
  every layer. **The mip chain is made at import**, once, on the import job: 4.6 ms for a 1024 x 1024 picture, 1.33 times the size
  in the cache, and the frame never pays for it (the reference generated mips on the GPU at load). The filter is a 2 x 2 average in
  linear light with `math::pow`-made tables (an sRGB picture) or plain (data), rounded the same way on every machine, so the cooked
  bytes are the same on Windows and Linux and a test pins a hash of them. A level that is odd in one direction clamps its edge.
- **Limits at import**: width and height at most 16,384 and 256 MiB of cooked bytes unless the layer is trusted, checked on the
  header before the decoder allocates (stb's `stbi_info` gives the size first).
- **No GPU texture compression in this record** (question 3). Everything is RGBA8 with mips.
- **On the GPU: `rhi::GpuTextures`.** It listens like `AssetResources` does: for each texture resource a `Slot` and an image; on a
  new `version()` it queues the upload, and when the copy has run (the frame's timeline value says so) it writes the descriptor and
  retires the old image. Until the first upload finishes the slot shows the default texture (a mid-grey, so that a texture that
  is still loading is not magenta). The upload is **recorded into the frame's upload batch** (section G) within a byte budget, so a
  hundred textures imported at once arrive over several frames and none of them makes a frame long. The decoder of the resource is
  the cooked blob kept alive by a shared pointer (no copy).

### D. Meshes as assets, and the pool they live in

- **Vertex pulling, not vertex input** (question 1). A vertex shader reads `vertices[SV_VertexID]` through a buffer address from the
  push constants, with the stride and layout its own, and the index buffer is bound as usual (fixed-function index fetch costs
  nothing and the pool's index pages are plain `uint32` or `uint16`). So there is no vertex input state in a pipeline, a pool page can
  hold the chunk mesher's 16-byte packed vertex and a model's 32-byte full-precision one side by side, and the GPU-driven draw path
  (indirect draws with a first instance: `multiDrawIndirect` and `drawIndirectFirstInstance`, which this device has and the engine
  will require when it uses them) needs nothing different. The cost is unmeasured on the older GPUs of the reference machines, which
  is why question 1 is a question and the coding starts with a measurement on the real chunk vertices.
- **`rhi::MeshPool`**: pages of device-local vertex and index memory (`Buffer`s made with VMA, `SHADER_DEVICE_ADDRESS`, `INDEX_BUFFER`
  and `TRANSFER_DST`), 64 MiB and 48 MiB to start, more pages on demand and a request larger than a page gets a page of its own.
  Ranges inside a page are handed out by **a VMA virtual block** (`VmaVirtualBlock`: the allocator's own free-list bookkeeping, no
  GPU object, offsets and sizes only) and not by a port of the reference's `RangeAllocator`; the coding measures both on the chunk
  churn of spike S3 (8,712 meshes made and dropped) and keeps whichever is no slower, with VMA's the default because it is
  maintained. A `Mesh` is a move-only RAII value `{page, vertexRange, indexRange, counts, bounds}` whose destructor **retires the
  ranges through the `Retirer`**: a range comes back to the allocator only when the frame that may still draw it has finished,
  from any thread, like `Buffer` and `Image`.
- **Upload.** The vertex and index bytes are copied by the frame's upload batch (section G) from a staging ring into the page, in
  the order requested, within a byte budget per frame. A mesh is **ready** when its copy's timeline value has completed; a draw of a
  mesh that is not ready is skipped and counted, like a pipeline that is not built. (On a machine with resizable BAR the CPU could
  write the page directly; that is a measured optimisation behind a capability check, not part of this record.)
- **The glTF importer** (`.glb` and `.gltf`): `tg3_parse_auto` on the file's bytes from the VFS, with file-system callbacks that
  read external buffers and images through `readDependency` (so an edit to a `.bin` or a `.png` the model names imports it again),
  `images_as_is` (stb decodes, so the engine has one image decoder and one set of limits), `validate_indices` on, and the memory and
  external-file limits from the layer's limits. The cooked form is **`ModelBinary`**: the node tree (names, parent index, local
  translation, rotation and scale: an animated part of a block entity is found by the name of its node, A15), the meshes with
  their primitives (a vertex array in the model vertex, a `uint32` or `uint16` index array, a material index, bounds), the materials
  (the metallic-roughness subset: base colour, metallic and roughness, normal, emissive and occlusion textures with their factors,
  alpha mode and cutoff, double-sidedness) and **the embedded images, decoded and mipped like any texture and stored inside the
  model's blob** (question 2); an image that the file names by a path becomes an `AssetRef<TextureBinary>` and a shared texture.
  Normals are made when absent, from the faces and in a fixed order; tangents (a deterministic MikkTSpace-style pass) only for a
  primitive whose material has a normal map. **Refused with a warning and left out:** skins, morph targets, animations, cameras,
  lights, sparse accessors and every extension (a file that *requires* one is an error). The same input gives the same bytes at any thread count; a test pins a hash.
- **On the GPU: `rhi::GpuModels`.** Like `GpuTextures`: a `ModelId` (an asset id) resolves, at the frame's start, to the model's
  current `GpuModel` (its meshes in the pool, its texture slots, its material table in a buffer). A re-import builds the new
  `GpuModel` on the upload path and **swaps it in at a frame boundary**, retiring the old: a draw list that holds a `ModelId`, and so
  an ECS component that holds an `AssetRef<ModelBinary>`, never sees a handle change, and a frame sees either model whole, never a
  half. While the first version is still uploading the model is skipped and counted.

### E. The frame's constants and the camera: where `universe::relative` meets the GPU

- **`FrameConstants`** (one per frame slot, written by the CPU into a persistently mapped upload ring and addressed by an address
  in the push constants): the camera-relative `viewProjection` (the view has **no translation**: the camera is the origin), the camera's
  frame-local fractional offset for effects that need it, reverse-Z with an infinite far plane (`near` only), one directional light
  and ambient colour, the exposure, the time of the frame as an integer-clock phase and the size of the render target.
- **`DrawData`** (one per draw, in a ring buffer addressed by `SV_InstanceID` + the draw's first instance): a 3 x 3 rotation-and-
  scale matrix, the offset **made by `universe::relative()` in `double` and cast to `float` last**, the material index and the
  mesh's vertex-layout flags. Nothing on the GPU holds a world position, and the shaders are "large-world safe" by having none.
- **The C++ structs and the shaders' layouts must agree**, and the coding says how a test knows: the Slang compiler can reflect
  a struct's size and the offset of its fields, so a test compiles the shaders of the test scene and compares them with
  `sizeof` and `offsetof` of the C++ side. (That the reflection API gives these through `libslang` as loaded by `SlangCompiler`
  is **not yet tried**; the test is the first thing the coding checks, and the fallback is a `static_assert` on the C++ side with
  the numbers written next to the shader's struct.)

### F. The first two passes, by hand

Written as plain functions that record into a command buffer with the barriers in front of them, using `imageBarrier`:

1. **The scene pass.** Dynamic rendering into an HDR colour target (`R16G16B16A16_SFLOAT`) and a depth target (`D32_SFLOAT`, reverse-Z),
   one opaque draw list sorted by pipeline and then by material, a ground plane and the models, one directional light with a
   hard-coded sun. No shadows, no sky, no transparency: those are records of their own.
2. **The present pass.** A full-screen triangle that tone-maps the HDR target into the swapchain image (or an offscreen target in
   a test), after an image barrier from colour attachment to shader read.

The targets are plain `Image`s that `FrameLoop`'s owner remakes when the swapchain's generation changes. This is on purpose the
dumbest thing that works: a second record, the **render graph**, replaces the hand-written order and barriers with declared
reads and writes (the model ADR 007 gave the CPU), transient targets that share memory and a view of the graph in the editor.
Doing it by hand first is what lets that record see what the passes really need, which the first draft of ADR 009 said it must.

### G. Uploads: one queue, one batch a frame, a byte budget

- **`rhi::UploadBatch`**: at the start of a frame the owner thread opens a command buffer from the frame's pool and records
  `vkCmdCopyBuffer` and `vkCmdCopyBufferToImage` (and the barriers around them) for as many queued uploads as fit in
  `render.upload_budget_mb` (64 by default; the first upload always goes, so a budget that is spent still makes progress, the
  rule of `jobs::Budget`), then submits it before the frame's own work on the same queue with the same timeline.
- **The staging ring** is a host-visible `Buffer` of `render.staging_mb` (128), written by jobs (the cooked bytes are copied into
  it by the thread that decoded them, so the frame thread never touches pixels) and retired by the frame that read it. A request
  larger than the ring gets a staging buffer of its own, which retires after its copy.
- **One queue.** This device has two transfer-only queues and eight compute-only ones; the engine uses the single universal queue
  of ADR 009. A dedicated transfer queue is the usual answer to "uploads make frames long" and needs queue-family ownership
  transfers and a second timeline value; this record does not take it on without the measurement the coding makes first (a
  64 MiB copy on the graphics queue: its GPU time, and whether a frame that carries it is longer).
- **Mips are not generated on the GPU**: they are in the cooked bytes (section C), so an upload is a copy of every level.

## What is not in this record

- **The render graph** (the next record, from the two passes above), automatic barriers, transient resource aliasing, a render thread
  and frame packets.
- **Input, ImGui, the editor's windows and the GPU profiler** (timestamps per pass, the frame graph's view): the record after.
  The test scene's camera moves on a clock and on frozen poses, not on a keyboard.
- **Shadows, sky and atmosphere, transparency, particles, HDR output and upscalers**, and the **GPU-driven culling and indirect
  draws** of the chunk path (the pool and vertex pulling are chosen with them in mind; the cull shaders are phase 5's).
- **GPU texture compression** (BC7 and friends, KTX2 or Basis Universal as the cooked container), **sparse and virtual textures**,
  **bindless buffers** (everything else is an address), **ray tracing**, **a dedicated transfer queue**, **mesh shaders**.
- **Skins, morph targets, glTF animations and glTF extensions** (the importer refuses them with a reason); **sub-assets** (one file
  that imports as several assets with ids of their own: question 2).
- **Multiple devices, several windows, and any non-Vulkan back end.**

## Decisions (all [P])

1. One pipeline layout for the whole engine: set 0 bindless sampled images and a sampler table, 128 bytes of push constants.
2. Samplers are a table of a few, never one per texture; a texture's descriptor slot is stable across reloads and freed through
   the `Retirer`.
3. Everything but textures is reached by buffer device address; vertices are pulled by the vertex shader (question 1).
4. Pipelines are built on Background jobs, keyed by shaders (with versions) and fixed state, swapped at a frame boundary, never
   awaited, with a persistent `VkPipelineCache`; a draw whose pipeline is not ready is skipped and counted.
5. Textures cook to `TextureBinary` with the mip chain made at import, deterministically (`math::` tables), RGBA8 only.
6. glTF cooks to `ModelBinary` with its embedded images inside (question 2); skins, morphs, animations and extensions are refused.
7. Meshes live in pages of device-local memory with ranges from a VMA virtual block, freed through the `Retirer`, uploaded by a
   byte-budgeted batch on the one queue.
8. Camera-relative everywhere: `FrameConstants` has a view with no translation, `DrawData` has the offset from `universe::relative()`.
9. The two passes (scene, present) are written by hand; the render graph is the next record.

## Questions for the owner

**Answered 2026-10-21 by the owner: "all recommended".** So: (1) vertices are pulled from buffer addresses, with the gate below (a
measured loss of more than 5% in the scene pass turns it into "both" and the question is asked again with the number); (2) a
model's embedded images stay inside its cooked blob, with no sub-assets; (3) no GPU texture compression in this record.

Each has a recommendation first. The first is the one that is expensive to reverse (every shader and every pool page depends on
it); the others can change later at a known cost.

1. **How does a vertex shader get its vertices?** (a) **Pulled from a buffer address, one pipeline layout and no vertex input state**
   (recommended): chunk vertices (16 bytes, packed) and model vertices (32 bytes, full precision) share the pool and the
   pipelines, and the GPU-driven path needs nothing new; the cost is that it is unmeasured on older GPUs and that a shader writes
   the unpacking itself. (b) **Fixed-function vertex input, as the reference does**: the hardware's fetch, and a pipeline and a
   shader input struct for each vertex format and each pass (the reference shipped and measured it, with the 16-byte chunk vertex
   and the 32-byte model vertex in separate pipelines). (c) Both: pulling for the pool, fixed-function for a handful of special passes (debug lines): more code now, no change later.
   If the coding's first measurement (the real chunk vertices, pulled against fetched, on this GPU) shows pulling more than 5%
   slower in the scene pass, the recommendation turns into (c) and this question is asked again with the number.
2. **Where do the images embedded in a `.glb` live?** (a) **Inside the model's cooked blob, with no sub-assets** (recommended): a
   model owns its images, a texture a model shares is one that its file names by a path, and the asset database is unchanged.
   (b) **Sub-assets**: the database learns imports with several outputs (listed as not there yet in `CLAUDE.md`), each image has an
   id like `models/belt.glb#image3`, the editor can show and replace one, and two models can share one; that is a change to the
   database's tables, its manifest and its events, for a feature nothing needs yet.
3. **GPU texture compression, now or later?** (a) **None in this record** (recommended): RGBA8 with a mip chain, the cooked format
   has a `format` field for the block formats, and 1.33 times the size is what an uncompressed chain costs; for 16 x 16 block
   tiles and a handful of model textures VRAM is not the constraint. (b) **BC7 (and BC5 for normals) from an offline encoder**
   (`bc7enc` or ISPC Texture Compressor as a new submodule, an import that takes a second a picture): 4 times smaller. (c) **KTX2
   with Basis Universal** as the cooked container, transcoded to the GPU's own format on load. The deciding numbers arrive with
   phase 4's planet textures, which are what will fill VRAM.

## What the coding has to show

- **The two measurements first**, on an idle GPU: `vkCreateGraphicsPipelines` for a real fragment shader (the reference's
  `scene.slang` through `SlangCompiler`), cold and with a pipeline cache; and a 64 MiB buffer copy and a 4096 x 4096 texture copy
  (mips included) on the graphics queue, against the same on a transfer-only queue. If a pipeline takes over 100 ms the library
  gets more jobs and a visible "building" state at once; if the transfer queue makes frames more than 10% shorter under a
  64 MiB upload, section G changes before anything is written.
- **Pulled against fetched vertices** on the chunk mesher's output (question 1).
- **`DescriptorTable`** (pure, no GPU for the allocator: slots, generations, the default texture written on release, deferred reuse
  after completion, a stale generation refused) and 10,000 textures made and dropped across 1,000 frames in a GPU test with the
  slot count flat and zero validation messages; **a slot rewritten while a frame that reads it is pending** is clean in the
  validation layer, which is what sections A and C rest on.
- **`MeshPool`** (pure over the virtual block, plus a GPU test): ranges never overlap, a freed range is reusable only after the
  frame completes, all of it comes back, from 8 threads at once; against the reference's `RangeAllocator` on S3's churn.
- **The cooked formats**: `TextureBinary` and `ModelBinary` round-trip; the same source gives the same bytes at 0, 1, 4 and 16
  workers and the hash is pinned and equal on Linux; mip edges (1 x N, odd sizes, 1 x 1, a layer of an array), an sRGB mip against a
  double-double reference.
- **The glTF importer against hostile files**: a truncated `.glb`, an index past the end, a count of 10^9, a NaN and an infinity in a
  position, a missing buffer, an image of 60,000 pixels, a node cycle, a required extension: each an error with a file and a
  reason, none a crash, none an allocation beyond the layer's limit. A tiny `.glb` made by the test itself (a triangle and a
  2 x 2 image) pins a hash.
- **The C++ structs against the shaders' layouts** through Slang's reflection, or the `static_assert` fallback (section E).
- **Image regression, offscreen, frozen poses, a tolerance** (the first of the kind CLAUDE.md asks for): a textured quad; a lit model;
  the same object at 1 m, 1 km, 1,000 km and 1 AU with a scale that keeps its apparent size, which must give the same picture
  within the tolerance at all four (camera-relative on the GPU, the render half of S1 in miniature, and the proof that no world
  position reaches a shader).
- **Live reload, on the GPU, with zero validation messages**: an edited texture changes the picture and keeps its slot; an edited
  model changes the picture and keeps its `ModelId`; an edited shader rebuilds the pipeline, the picture changes and the old
  pipeline retires; a broken shader, a broken `.glb` and a broken `.png` each keep the last good picture and say why.
- **Budgets**: 200 textures and 50 models imported in one frame arrive over several frames, none of which spends more than the upload
  budget (+ one upload); no frame's CPU time grows by more than a few hundred microseconds; the counters (not ready, skipped,
  uploaded bytes) are in the `memory`/`render` command's status.
- **Mutation testing**, as for every piece, and the Linux syntax check; the windowed scene is the owner's run, as in ADR 009.

## Consequences and costs

- **A pipeline is a job and a texture is a budgeted upload**, so a scene that has just loaded is briefly missing objects instead of
  stalling. The overlay has to say so (counters), or a missing object looks like a bug; the planned frame graph's view shows it.
- **One pipeline layout** means a shader that needs a descriptor of another kind (a storage image for a compute pass, an
  acceleration structure) does not fit it: compute and ray passes get their own layouts later, and this record's rule is for the
  graphics pipelines.
- **Bindless trades validation for flexibility**: an index past the table, or a freed slot, is not caught by the layer the way a
  missing binding is. The default-texture-on-release rule and the generation in the slot are what make a mistake visible.
- **The cooked cache grows** by 1.33 times the base of every texture and by the decoded embedded images of every model (the
  reference's 35 models carry 391 images). The cache is garbage-collected by hand today; a cap is listed as not there yet in
  ADR 005 and becomes more pressing here.
- **Vertex pulling moves a vertex format's definition into the shader**, so the packed chunk vertex's layout is written twice (the
  mesher's C++ and the shader's unpacking): the reflection test of section E covers the structs, and a golden image of a chunk
  covers the unpacking.
- **Two decoders of images are avoided on purpose** (stb for everything, `images_as_is` in glTF), at the price of decoding a
  model's images on the import job and storing them decoded: bigger cooked files, no work at load.
- **Everything here is single-owner-thread on the frame side** (the descriptor table, the library's swap, the batch), with jobs
  doing decode, mips, cooking, pipeline builds and staging copies. A render thread fed by frame packets (A4) is later and changes who
  the owner thread is, not what the owner does.


## Result (2026-10-22): the cooked formats and the importers

This is the first half of the coding: everything that needs no GPU. The descriptor table's Vulkan half, the mesh pool, the upload
batch, the GPU-side textures and models, the pipeline library and the two passes are not written yet, and the measurements this
record asked for first (pipeline creation, graphics against transfer queue, pulled against fetched vertices) have not been taken:
the GPU was at 35 to 49% from the desktop and its background processes when the coding began, and a timing taken like that would
be noise. They come with the GPU half.

**What exists** (`Render/`, namespaces `rhi`, `textures`, `models`; nothing is committed):

- `rhi::SlotTable` (`RHI/SlotTable.hpp`): the CPU side of the bindless set's slots. A slot is an index and a generation; `release`
  parks it and `reclaim(completedFrame)` hands it out again only after the frame that may still read it has completed; a stale
  generation is refused. One mutex (slots are made and dropped from the import and frame threads); 7 tests.
- `textures::TextureBinary` (`Textures/TextureBinary.hpp`): kind (`Image2D`, `Array2D`), format (`R8G8B8A8Unorm`, `R8G8B8A8Srgb`),
  width, height, layers, mip count, a filter and one blob with every level of every layer, in the engine's binary format. `validate`
  checks every size against the others before anyone allocates from it, `textureDecoder()` is the `AssetResources` decoder. Limits:
  16,384 on a side, 2,048 layers, 256 MiB cooked.
- `textures::TextureImporter` (`.png`, `.jpg`, `.jpeg`, `.tga`, `.bmp`; the engine's one `stb_image`, defined in
  `TextureImporter.cpp`, with only those four formats compiled in) with the sidecar `{"srgb": true, "mips": true, "filter":
  "linear"}`, and `TextureArrayImporter` (`.texarray.json`: `{"tiles": [...], "srgb": ..., "mips": ..., "filter": ...}`, a dependency
  on each tile, every tile the same size). `decodeImage(bytes, name, CookShape{layers, mips})` reads the size with `stbi_info` and
  refuses the **whole texture's** cooked size (layers times levels, from the header) before any pixel is allocated.
- `textures::buildLevels` (`Textures/Mips.hpp`): the mip chain at import, a 2 x 2 average in integers for data and in linear light
  for sRGB (the tables are made with `math::pow`, so they are the same bits on every machine), the edge of an odd level clamped, one
  chain for each layer so tiles never bleed.
- `models::ModelBinary` (`Models/ModelBinary.hpp`): the node tree (names, parent index with parents first, translation, rotation and
  scale), meshes of primitives (32-byte vertices `position, normal, texcoord` and `uint32` indices as blobs, a material, bounds),
  the metallic-roughness subset of materials with its five textures and their wrap and filter, and the images, decoded and mipped
  like any texture, inside the same blob (owner answer 2). `validate` is the one place that knows what a consistent model is.
- `models::GltfImporter` (`.glb`, `.gltf`; tinygltf version 3): see the deviations below. Skins, morph targets, animations, points
  and lines are left out and counted in one warning; a sparse accessor, a required extension other than `KHR_mesh_quantization`,
  a path that leaves the folder and a node reached twice are errors; a primitive with no normals gets flat ones.
- All of them are registered by `Game`'s `main`.

**Tested** (`RenderTests`: 161 cases and 80,004 assertions, the same in Debug and Release; Debug takes 13.7 s, 10 s of it the one test that
reads a model file of exactly 128 MiB, and Release 1.2 s; 118 cases are new):

- The pure parts: slots; levels (1 x N, odd sizes, 1 x 1, a layer of an array, an sRGB level against a hand calculation); the cooked
  formats' every refusal with its message and every limit at its edge; round trips through the binary format; golden hashes of two
  cooked pictures (`0x3373a5815b0e926a` sRGB, `0x087e670581f70e82` linear) and of a cooked model (`0xd9c774be54cd08ef`).
- The importers against hostile input, none a crash and each with the file name in its reason: a truncated PNG, a BMP whose height is
  negative (every BMP the tests build is top-down), a picture 20,000 pixels wide, a header-only PNG of 8192 x 8192 (exactly the byte
  limit with no chain, over it with one, and over it as two layers of an array), a sidecar that is not JSON, an array with a missing
  tile or a tile of another size in only one side, 2,048 tiles (the most); for glTF a GLB cut at every seventh offset, a GLB with any
  one byte changed, 100,000 levels of JSON nesting, a node cycle and a node reached twice, an index past the vertices, a count of
  10^9, NaN and infinity in a position, a missing buffer, a buffer shorter than it says, sparse accessors, a required extension, a path
  that leaves the folder (`..`, a drive, `%2e%2e`), and a table of hostile accessor and buffer-view documents. What the mutation
  passes asked for came later: where an accessor lies (its own offset, the view's offset and the two together, an accessor that ends
  exactly where its view ends, a stride longer than an element and one shorter), strips and fans corner by corner, a matrix whose
  last row is off by a millionth and by a little more, a matrix taken apart for all 48 signed permutations of the axes (24 turns
  and 24 mirrors) and for 240 random ones with a mirror on each axis in turn, a rotation with one part exactly zero and one with
  parts of 1e-11, a quaternion at the shortest length, a child of the first node in a file with no scenes, a file a model names that
  is exactly 128 MiB and one byte more, the text of a broken percent escape and of a data URI that is not base64.
- The chain the application runs, with no GPU (`ImportedAssetsTests.cpp`): an edit to a picture, its sidecar, a tile, a model's
  buffer or its picture reloads the resource in place (its `version()` goes up, a `Ref` keeps working); a broken edit keeps the last
  good data and says why; a fix brings it back.
- Real files: the 35 `.glb` models of the reference branch (`vibe-coded`) all cook, in 115 ms in Debug together (20,300 vertices,
  379 images, 26.61 MiB of payload; the images are nearly all of it). That was a throwaway test and is not kept.
- The Linux syntax check (`clang -fsyntax-only` against Ubuntu 24.04's headers) is clean for the new files and their tests.

**Mutation testing** (an automated harness of operator mutants: `==` for `!=`, `<` for `<=`, `&&` for `||`, `+` for `-`, a number
plus or minus one, `true` for `false`, a negated `if`, a removed statement and a removed check, in code only and never in a string or
a comment; each mutant builds `RenderTests` and runs the whole suite under a memory limit). First pass over the texture, model-format
and slot files: 554 mutants, 365 caught, 120 survived, 69 did not compile. About 30 of the survivors were **gaps in the tests**, now
closed: the edges of every limit (2,048 layers, a side of 16,384, a chain of exactly 256 MiB, exactly the most nodes, meshes,
materials, images and primitives), a texture of nothing, a row or column of one pixel in a mip level, the reasons of the model
validator (a material, mesh, image or index when there are none, a NaN in the third coordinate of a position or normal, a
coordinate's second part), a second sidecar problem on its own line, an array file's warning, and a handle one past the table. Two
pieces of **dead code were removed** (the pins of the sRGB curve's ends, which the formula already gives, and two clamps in the mip
average), and the survivors **led to a design change**: `decodeImage` checked the size of one picture, so a tile of an array passed
the header check while the array as a whole was over the limit, and the check after the decode is gone; the header now says the whole
texture's size. The second pass (the survivors and every site of the two changed files, 311 runs) caught 257 and left 38 (16 did not
compile); two new tests then caught 4 of those, leaving 34, **none of them a gap that a reasonable test can close**: a value that is
zero-initialised and then overwritten (table sizes of 257 and 65,537, loop starts at 1, an `int width = 0` that `stbi_info` sets, a
sum's start), a guard that cannot be reached (`c <= 0.04045f`, since no byte equals it; `height < 0` against `<= 0`, since minus
zero is zero; `width <= 0`, since stb refuses a zero size first; a clamp that never clamps), an expression that gives the same
answer (`levelSize` at 31 and 32 bits, `width >= height` for a square), a boundary that needs an unreasonable input (a file of 2 GiB,
a payload of 512 MiB, the length of a quaternion at 0.99 and 1.01 to the last float), a leak (`stbi_image_free` removed: the
LeakSanitizer job of CI is the check) and the preconditions of `buildLevels` (an `ENGINE_CHECK` removed lets the code go on into a
buffer overrun, so it cannot be told apart without crashing the test program).

The glTF importer (`GltfImporter.cpp`) had 1,201 mutants. The first pass caught 641, 452 survived and 108 did not compile. Three more
passes over the survivors, with tests written for each gap that was real, left **132 that survive, all of them equivalent or out of
reach: 961 of the 1,093 that built are caught**. The 132:

- **37 that tinygltf's own checks refuse first.** Version 3 of the library validates, before the importer sees the model, that an
  accessor's byte range is inside its buffer view, the strides, the counts and the component types, that every index is inside the
  vertices, and that a number is finite (a `1e999` is a parse error: "Failed to parse GLB JSON chunk"); the importer's own checks
  of the same things (`locate`, `inRange`, the count limits, the finite tests of a node) are **defence in depth that no file can
  reach**. They stay, since they are what holds if the library changes, and the tests pin the refusal that a file does get.
- **27 that touch memory only**: a `reserve`, the size of an array that is not filled, the bookkeeping that frees a file once the
  library is done with it, and the two `tg3_*_free` calls (a leak, which the LeakSanitizer job of CI is there to see).
- **25 of tinygltf's options and of its warnings**: the options the importer sets (`images_as_is`, `validate_indices`,
  `skip_extras_values`, the memory budget, the single allocation and the external file size) are each backed by a check of the
  importer's own or by one of the library's, so removing either leaves the other; version 3.0.1 never emits a warning, so the loop
  that forwards them cannot run.
- **16 choices of branch in the matrix's rotation** (`trace > 0`, which diagonal is the largest). Every branch gives the same
  quaternion; the choice only keeps the divisor away from zero, and a wrong one loses digits of a part that is itself tiny, which
  the normalization then hides: a sweep of quaternions with parts of 0, 1e-11, 1e-6, a half and one, each part compared on its
  own against a float's precision, killed none of them.
- **15 values that are set again before they are read** (`double x = 0` in every branch of that function, a `Located` that is
  overwritten, the slot sentinels `-1` and `-2` where only "less than" matters, `nodesOutsideTheScene = 0` that is assigned once the
  scene is walked).
- **11 edges that need about 256 MiB of input**: the cooked-size limit counted against the vertices, indices and images together
  (the payload's start, its additions, the comparison at the limit). A test would hold two pictures of 5,100 x 5,100 or four
  primitives of 64 MiB; not written, for the time they take.
- **1 edge no `double` holds**: the last row's `m[15] - 1.0` against 1e-6 (a `double` near 1 has no value whose distance from 1 is
  exactly 1e-6).

The survivors also found **gaps in the tests**, closed: the accessor's own offset and the sum with the view's, strips and fans (the
winding of a strip turns back with each triangle), the `||` of the matrix's last row, a mirror on each axis (the sign of the
determinant), the shortest quaternion, the children of the first node in a file with no scenes, the exact size of a model file, and
the messages of the refusals of a data URI and a percent escape. One test is 10 s of Debug (a model file of 128 MiB, four times);
the harness leaves it out and a second run with the whole suite shows that it kills the four mutants of the file limit.

**What differs from the design above, and why:**

- **A texture a model names by a path is embedded, not an `AssetRef<TextureBinary>`.** The importer reads it as a dependency, decodes
  it and cooks it into the model like an embedded one. Sharing needs the model to hold references to other assets, which the
  database does not track as dependencies on another asset's cooked result (ADR 005, "not there yet"); until then a picture used by
  two models is stored twice. Cost: the cache is larger for models that share textures; nothing else.
- **Indices are `uint32` only** (the index type is not a field yet): a 16-bit index would halve a model's index bytes and the pool
  does not exist to ask for it.
- **No tangents.** No pass reads a normal map yet; the importer will make them, deterministically, with the pass that uses them.
- **`KHR_mesh_quantization` is accepted** where the design said every required extension is an error: it only changes the storage
  type of attributes, the accessor reader handles the normalized integers, and the reference's models use it.
- **tinygltf version 3 gives less than the design assumed.** It parses the document and loads the buffers (GLB chunk, data URI,
  external file through a callback), but it decodes no image (`tg3_image` is a URI or a buffer view and a MIME type) and has no
  accessor reader, so the importer decodes images with `stb_image` through the one set of limits and reads accessors itself, with
  its own bounds checks, over tinygltf's byte-range validation. An external path that is too long yields an empty buffer and no
  error from the library, so the importer's file callback refuses the path (`vfs::pathProblem`) and reads through `readDependency`.
- **stb fills the missing rows of a truncated BMP with zeros and says nothing**; a truncated PNG is an error. A truncated BMP
  therefore cooks, into a picture with a black lower part. Left as it is: the file is the author's.
- `Core` still links tinygltf privately (the line ADR 009 left there for a loader that was to be in `Core`); nothing in `Core`
  includes it any more, `Render` links it, and removing the line is a scaffold change for the owner's call.

**Not shown:** anything on a GPU, the three measurements, and a Linux build (only the syntax check, `clang -fsyntax-only` against
Ubuntu 24.04's headers, which is clean for the 13 new or changed `.cpp` files and the tests).

## Result (2026-10-22, later): the GPU half

The second half of the coding: the descriptor set, the upload path, the textures and models on the GPU, the pipeline library and the
first two passes, with their tests on a real GPU. **Nothing here is committed, and no window was opened**: every picture was drawn
into an offscreen image and read back, which is what `RenderGpuTests` do; the windowed run of ADR 009 is still the owner's. The
decisions A to G above are all [P] and stay so until the owner has seen a picture; what follows says what was built, what the tests
and the measurements showed, and where the code differs from the text above.

**What exists** (`Render/`, namespaces `rhi`, `textures`, `models`, `scene`):

- `rhi::BindlessSet` (`RHI/Bindless.hpp`): the one descriptor layout of section A: set 0, binding 0 a runtime array of sampled
  images (`render.max_textures`, 65,536 by default, lowered to what the GPU offers by the pure `bindlessTextureCount`), binding 1 a
  table of 64 samplers of which four kinds are made (`LinearRepeat`, `LinearClamp`, `NearestRepeat`, `NearestClamp`; the rest repeat
  the first), 128 bytes of push constants for the vertex, fragment and compute stages. Slot 0 is the *missing* image (a magenta and
  black checker) and slot 1 the *loading* image (a mid grey); `acquire` gives a slot that shows the loading image, `release` makes it
  show the missing one and gives the index back through the `Retirer` once the frame in progress has completed, so a slot a pending
  frame still reads is never reused under it. `setAnisotropy` remakes the linear samplers without touching a texture or a material.
- `rhi::RingAllocator` (`RHI/Ring.hpp`): the CPU-side bookkeeping of a ring of bytes with tickets, released in any order and given back
  in order, with alignment and wrap-around (pure, tested against a plain model).
- `rhi::Uploader` (`RHI/Upload.hpp`): the staging ring of section G. Any thread copies bytes into the ring and queues a buffer or an
  image copy (`StagingFull` when the ring has no room now, a staging buffer of its own for a request larger than the ring); the frame
  thread's `record(frame)` appends as many copies to the frame's commands as `render.upload_budget_mb` allows (the first queued upload
  always goes) and `collect(completedFrame)` runs each upload's completion once the frame that carried it has finished.
- `textures::GpuTextures` and `textures/ImageUpload` (`Textures/`): a texture asset to a slot of the set. `acquire(path)` gives the
  slot at once (showing the loading image), `update(stageBudget)` stages what has a new cooked version, the slot is written when the
  copy has completed, a reload keeps the slot and the image changes under it, a texture that fails or is an array shows the missing
  image, and a completion that arrives after its texture was let go is ignored (a serial and a weak flag).
- `rhi::RangeAllocator` and `rhi::MeshPool` / `rhi::Mesh` (`RHI/`): device-local pages of vertex and index buffers (64 MiB and 48 MiB
  by default; a mesh larger than a page gets a page of its own), whose byte ranges come from a VMA virtual block. A `Mesh` is
  move-only, knows its vertex address and its first index, is `ready()` when both copies have completed, and retires its ranges
  through the `Retirer` when it is dropped, so a mesh released by a job cannot be reused under a frame that draws it.
- `models::GpuModels` / `GpuModel` (`Models/`): a model asset to meshes in the pool and pictures in slots, as one value. A frame finds a
  model with `find(path)` only when everything of it has arrived; a new cooked version is built beside the old and swapped in whole,
  and a broken edit (a build that fails, a file that does not import) keeps the last good model.
- `rhi::PipelineLibrary` (`RHI/Pipelines.hpp`): section B. `get(desc)` gives a `vk::Pipeline` or a null handle while it is built,
  which a pass reads as "skip the draws". The first `get` of a description queues a Background job that holds a copy of the SPIR-V and
  makes the pipeline from the bindless layout and a shared `VkPipelineCache`; `update()` installs what finished, starts a rebuild when
  the shader resource's `version()` moved (the old pipeline goes to the `Retirer`, so a frame in flight keeps it) and writes the
  cache file, atomically, once everything has settled. A failed rebuild keeps the last good pipeline and is not tried again until the
  shader changes. A cache file written by another driver or device, cut short or damaged is dropped and replaced
  (`pipelineCacheMatches` reads the header: length, version 1, vendor, device and the 16 bytes of the driver's UUID).
- `scene::` (`Scene/`, `Render/Resources/shaders/scene.slang`): sections E and F. `Camera`, `Placement` and `Sun`;
  `placeNodes` puts every node of a model where the camera sees it, with **`FrameTree::relative` as the only place a position
  becomes a `float`** (the object's origin from the camera, made in `double`) and `relativePose` and `universe::multiply` for the
  turn between the two frames; `SceneList` makes one `DrawData` and one indexed draw for every primitive of every node with a mesh;
  `ScenePass` writes the frame's `FrameConstants` and the draws into the frame slot's upload buffer, draws into an HDR image
  (`R16G16B16A16Sfloat`) and a reverse-Z depth image (`D32Sfloat`, cleared to 0, compared with `GREATER`, infinite far plane), and
  ends with the HDR image readable; `recordPresent` is the full-screen triangle with exposure, Reinhard and, for a target that is
  not sRGB, the sRGB encoding. The view matrix has no translation. Vertices are **pulled by address** from the pool (eight floats each,
  read as floats so the layout does not depend on how a compiler packs a `float3`), and the constants and the draws are read through
  pointers, so the only descriptor set is the bindless one.
- Four cvars (`RHI/RenderCvars.hpp`): `render.max_textures`, `render.upload_budget_mb` (16) and `render.staging_mb` (128), restart,
  and `render.anisotropy` (1 to 16).

**Tested** (202 cases and 209,960 assertions in `RenderTests`, 12.2 s in Debug and 1.1 s in Release; 85 cases and 46,717 assertions in
`RenderGpuTests`, 14.8 s in Debug and 14.7 s in Release, most of it waiting for frames; every GPU test ends by asking the validation layer's
channel whether it said anything, and none did; the rest of the suite, 1,363 CTest entries without the `gpu` label, passes in Release too):

- The slot table and the bindless set: sampling through the table (all four sampler kinds), a slot showing the loading and the missing
  image, deferred reuse of an index, a descriptor rewritten while a frame that reads the old one is pending, and 10,000 textures made
  and dropped over 1,000 frames with the slot count back where it started.
- The ring against a plain model (random requests, out-of-order release, wrap-around, a request as large as the ring), the uploader
  (the budget's edge, the first upload always going, an image copy per level, a request larger than the ring, eight threads queueing)
  and textures and models on the GPU (a picture drawn through its slot, a reload under the same slot, a half-built model never found,
  a build interrupted by an edit, a ring too full to take a picture and the mesh together, the stage budget's edges, five materials of
  mixed samplers).
- The pool: ranges that come back, a page whose index range does not fit, a mesh larger than a page, readiness after exactly two
  copies, a mesh dropped while a frame that draws it is recording.
- The pipeline library (6 pure and 16 GPU tests): built on a job and drawing, built once while in flight, an edit rebuilds beside the
  old one and retires it behind a recording frame, a failed rebuild keeping the last good one, a first-build failure for a fragment and for
  a vertex entry, a shader file that appears later, six descriptions at once, the cache written once on settling and read back by the next
  library, a foreign, cut and garbage cache dropped, culling, winding, topology and blending reaching the pipeline, renamed entry points,
  an edit made while a rebuild is in flight, and a library destroyed with a build in flight; the pinned key
  `descriptionKey(base) == 0xbd8c488aa8a8227a` (this machine's output, a golden and not a proof).
- **The scene (11 pure and 17 GPU tests): image regression with a tolerance of two levels.** A textured quad in four quadrants and the
  background around it, Lambert shading at an angle, behind the surface and with an ambient term, a coloured sun and a tint, exposure,
  the encoding flag, the straight part of the sRGB curve, a turned quad lit by the turn of its normal (and a scaled one lit the same),
  a back-facing quad culled and a turned one drawn, the nearer of two quads winning from either drawing order, a repeating and a
  clamping sampler, a node above a mesh and a primitive with no material, two models in one pool each drawn from its own index
  range, a wide target keeping its proportions, a clear colour, a pipeline that is not built yet drawing nothing and saying so, an edited
  picture, model and shader changing the picture and a broken one keeping the last good, draws past the frame's buffer left out and
  counted, targets made again at other sizes with the slot given back, and the targets' moves. **The same object at 1 m, 1 km,
  1,000 km and 1 AU, scaled with its distance and named in a frame 3.6 x 10^11 m from the camera's, gives one picture to within one
  level of a channel** (a `float` position in the root frame would have been off by tens of thousands of metres): the render half of
  spike S1, with the whole chain of files, GPU and shaders in it.

**Mutation testing** (hand-made breakages, one build and the tests of the file for each; 295 of them, **290 caught, 4 that cannot be told
apart here and 1 that was redundant code, removed**): `Bindless.cpp` 8 of 8, `Ring.cpp` 9 of 9, `Upload.cpp` 12 of 13 (the one left, a flush
that coherent memory makes unnecessary), `GpuTextures.cpp` 18 of 19 (the one left is a policy: skip or stop when the ring is full),
`RangeAllocator.cpp` 12 of 12, `MeshPool.cpp` and its header 21 of 22 (the one left: every size is a multiple of the index alignment),
`GpuModels.cpp` 32 of 33 (an unsigned wrap that gives the same bits), `Pipelines.cpp` 69 of 70 (the first pass of 69 caught 58, 8 did not
compile under `-Werror` and were rewritten, and 3 survived: one was **dead code** and is gone, `PipelineLibrary` checked that a shader was
ready before `queueBuild` checked that it had a module, and two were gaps; a mutant added for the gap was caught), and the scene, 109
of 109: `SceneTypes.cpp` 40, `ScenePass.cpp` 46 and `scene.slang` 23. The scene's first pass caught 101, 6 did not compile (an unused
parameter, rewritten with a cast to `void`) and **2 survived, both gaps**: the order in which a frame's turn and an object's own turn are
composed (every test turned about one axis, and turns about one axis commute; a quarter about +x and a quarter about +z do not) and a model
that is not `ready()` (nothing built one; a test now makes a `GpuModel` with a mesh that was never filled). The passes found the other gaps
along the way, now closed: the budget's edges, a late completion for a texture let go, a model replaced while it was being built, the
destructor of the pipeline library waiting for its jobs, a rebuild started while one is in flight, a mesh's own range of indices, the
sampler of a draw, a non-square target and its aspect, the clear colour, repeating against clamping addressing, a node above a mesh, a
primitive with no material, the exposure and the encoding flag with both values, and the moves of the scene targets.

**Measured** (Release, RTX 3060 Ti, the GPU idle, GPU timestamps, 7 runs with a spread of 0.001 ms):

- **Uploads.** A 64 MiB buffer copy from a staging buffer in host memory to device-local memory takes **2.505 ms** (26.8 GB/s, bound by
  PCIe); a 4096 x 4096 RGBA8 texture with its 13 mip levels (85.3 MiB) takes **3.338 ms** (25.5 GB/s). At the ADR's 64 MiB a frame,
  uploads would be 41% of a 164 Hz frame (6.1 ms), so **the default is 16 MiB a frame (0.63 ms)**, a cvar.
- **Pipeline creation** (`vkCreateGraphicsPipelines` for the real `scene.slang`, vertex and fragment, dynamic rendering; six modules that
  differ in a constant, so that no cache of the driver's has seen one, on a salt that changes each run; two runs): **a pipeline nobody has
  built takes 9.4 ms at best, 9.7 to 10.4 ms at the median and 19 to 20 ms at the worst** (the shader module from the SPIR-V 0.6 ms);
  made again from the same `VkPipelineCache` **0.10 ms**, and from a cache blob read back into a new cache (the next run of the game, 27 KB
  for this shader) **0.08 ms**. The gate was 100 ms; it is ten times under it, so one Background job for each pipeline is enough and the
  library needs no more jobs and no "building" state beyond the null handle that `get` returns. (A pipeline with a bigger shader or more
  variants takes longer; the cache is what keeps a second run flat, and `PipelineLibrary` writes it.)
- **Pulled against fetched vertices** (the gate: more than 5% slower turns the answer into "both"): 12 x 12 columns of spike S3's terrain
  meshed with **the real chunk mesher** (`Spikes/S3/Reference/ChunkMesher.cpp`: 1,152 chunks, 1,578 draws, 1,648,524 vertices of 16 bytes,
  824,262 triangles, one `vkCmdDrawIndexed` for each chunk or region part), drawn with a vertex shader that reads the vertex by address
  against one with fixed-function vertex input (`R16G16B16A16_SINT`, `R8G8B8A8_SNORM`, `R8G8B8A8_UNORM`); GPU timestamps, the median of 120
  frames, five rounds alternating the two. **The two pictures are identical (0 of 3,686,400 pixels differ), and the times are the same:
  1.7418 ms pulled against 1.7428 ms fetched at 2560 x 1440 (-0.06%), 0.2796 against 0.2796 ms at 640 x 360 (0.00%)** (a second run
  gave the same). The recommendation of question 1 (pulled, one pipeline layout, no vertex input state) stands with its gate passed, on
  this GPU: the probe's vertex shader is only the unpacking, a matrix and one dot product, there is no culling and no texture, the
  32-byte model vertex was not compared (it is read as eight floats in the shipped shader), and an older GPU was not tried.
  **Found on the way:** the first run of the probe made the pulled draws read from the wrong place, with 2.5% of the pixels different and
  **the pulled variant 34% faster**: Slang's `SV_VertexID` leaves out the draw's base vertex (as `SV_InstanceID` leaves out the base
  instance); `SV_VulkanVertexID` is Vulkan's `VertexIndex` and includes it. The comparison of the two pictures caught it, the timing
  alone would have recorded a win. The shipped shader draws with a base vertex of 0 and a vertex address for each mesh, so it is not
  affected, and says so in a comment.
- **A copy beside a frame's work, on the graphics queue against a transfer-only queue** (the gate: if a transfer queue makes frames more
  than 10% shorter under a 64 MiB upload, section G changes): the GPU has 6 queue families, the graphics one (family 0) and a
  transfer-only one (family 5); a second logical device with a queue of each, a compute dispatch of about 3 ms as the frame's work (a
  stand-in for the GPU being busy, not a draw), the copy from host memory to device-local, wall clock from before the first submit,
  median of 50. Work alone 2.94 ms. **With 16 MiB: the work is done at 3.57 ms with the copy before it on the graphics queue (the copy's
  own 0.63 ms, one after the other), and at 3.95 ms with the copy on the transfer queue (10.7% longer); with 64 MiB: 5.44 ms against 6.68
  ms (22.7% longer).** The copy on the transfer queue is done at the same instant as the work (3.97 ms for a copy that takes 0.63 ms alone),
  so on this machine (Windows, RTX 3060 Ti) the two queues did not run side by side: they delayed each other. Submitting the copy before or
  after the work made no difference, a barrier between the copy and the work made none on the graphics queue, and a `vkQueueSubmit` costs
  0.01 to 0.03 ms. **The gate is not met in the other direction, and section G stands: one queue, one batch a frame.** One machine, one
  operating system and a compute stand-in: a transfer queue is not ruled out for a GPU or a driver that overlaps, and it stays in "not in
  this record".

**What differs from the design above, and why:**

- **Uploads are recorded into the frame's own command buffer**, before the frame's work, not as a separate batch submitted before it:
  with one queue and one timeline the order is the same, a submit is saved, and the "frame that carried the copy" is the frame whose
  completion `collect` waits for. The default budget is 16 MiB, not 64 (measured, above).
- **`GpuTextures` and `GpuModels` copy the cooked bytes into the staging ring on the owner thread, under a stage budget**
  (`update(stageBudgetBytes)`), and not on the job that decoded them: the cooked bytes are already in memory when `update` runs, so
  the copy is a `memcpy` of a budgeted size, and the ring is then touched by one thread. The `Uploader` itself still takes bytes from any
  thread (tested with eight).
- **Array textures are refused by the bindless set for now** and shown as the missing image: `Image` has 2D single-layer views only. They
  come with the first pass that samples one (tiles of a block atlas).
- **The material is a CPU-side struct with bindless indices** (`GpuMaterial`: a base colour factor, a base colour texture and a sampler),
  not a material table on the GPU, and **only the base colour texture is sampled**: no pass reads a metallic-roughness, normal, occlusion
  or emissive texture yet, though the model keeps them. Mirrored wrapping maps to repeat (there are four kinds of sampler).
- **`FrameConstants` has no fractional camera offset, exposure, time or target size**: the pass has no use for them yet. The exposure and
  the flags go in the present pass's push constants; the constants and the draws share one persistently mapped buffer for each frame
  slot (the constants at offset 0, the draws at the next multiple of 256), not a ring that the frame addresses by an offset.
- **Pool pages are never freed** until the pool's state is (a mesh frees its ranges, not its page).
- **The shaders' layouts are held by `static_assert`s on the C++ side and by the pixel tests**, not by the reflection comparison that
  section E proposed; whether `libslang`'s reflection gives a struct's offsets was not tried.
- **The engine's own shaders live in `Render/Resources/shaders/`**, a folder meant to be mounted as a virtual file system layer of its
  own (the tests mount it as `shaders/scene.slang`). `Game` does not mount it yet.
- **Two findings that the tests made and no reading would have**: Slang's `SV_InstanceID` leaves the draw's first instance out, so every
  draw read the first draw's data (the two-quad test drew the first one twice), and the shader now reads **`SV_VulkanInstanceID`**,
  which is Vulkan's `InstanceIndex`; and **the winding is counter-clockwise**, not clockwise as the first draft of `ScenePass` had it:
  the projection's y flip is what makes the picture upright in Vulkan's y-down framebuffer, and Vulkan measures the winding as it looks
  on the screen, so glTF's counter-clockwise faces stay counter-clockwise (the culling tests drew nothing until this was changed).

**Not shown:** a window, and with it `Game --scene` (a fly camera needs input, which is ADR 012; nothing renders to a swapchain yet:
the scene and present passes are drawn into offscreen images and read back); array textures; the metallic-roughness and normal maps;
the cost of the real scene shader on a big scene; the Linux half beyond the syntax check (all 39 new or changed `.cpp` pass
`clang -fsyntax-only` for x86_64 Linux against Ubuntu 24.04's headers, `-Werror`, but nothing was run there, so the pinned
`descriptionKey` golden is this machine's own output); the render graph, the mesh and texture streaming budget, and GPU timestamps in the
profiler. The three measurements were taken with a throwaway program (not in the repository) on the idle GPU, once the code existed:
the ADR asked for them first, and they were not taken first (the GPU was busy then), so nothing was built on a number that was not there.

## Amendment (2026-12-05): top-down BMPs

stb_image 2.33 and 2.34 compare a BMP's height without its sign and refuse every top-down file as a bad size. With 2.34 checked out over the recorded 2.32 (2.34 has been the recorded one since later that day), ten texture cases of `RenderTests` failed (first noted in ADR 019's verification). Upstream had fixed it on stb's `dev` branch ("stb_image: BMP dimension fix again, sigh", 461b3b8) and not on `master`.

`textures::decodeImage` hands such a file to stb as a bottom-up one, a copy with the height negated, and reverses the rows of what comes out. That gives the same pixels with either version. A height past the 16,384 limit is left as it is, to be refused. The handling can go once the stb the engine records takes top-down files itself.

Tested by 2 new cases (both row orders at heights 1 to 5; a top-down picture of 16,384 rows and one of 16,385) and 7 deliberate breakages, all caught with 2.34. Verified: `RenderTests` 357 cases pass with 2.34 and with 2.32; the whole suite without the GPU label is 2,342 entries in Release and 2,344 in Debug under `-Werror`, all green (with 2.34); the 2 changed `.cpp` syntax-checked for x86_64 Linux.
