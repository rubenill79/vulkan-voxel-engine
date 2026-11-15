#pragma once

#include <cstdint>
#include <string>

#include "Cvar/Cvar.hpp"
#include "RHI/Policy.hpp"
#include "Serialization/Type.hpp"

namespace rhi {

ENGINE_ENUM(PresentPreference, "render.PresentMode", ENGINE_ENUMERATOR(Fifo), ENGINE_ENUMERATOR(Mailbox),
            ENGINE_ENUMERATOR(Immediate))

/**
 * @brief The settings of the graphics layer (Docs/adr/009-graphics-foundation.md), defined on the application's registry the way
 * `cvar::CoreCvars` defines the core's. They are read when the instance, the device and the swapchain are made; none is live
 * except the present mode, which the swapchain looks at when it is next made.
 *
 * - `render.validation`: load the Vulkan validation layer and send what it says to the log, channel `vulkan.validation`. Restart.
 *   On in a Debug build, off in a Release one.
 * - `render.sync_validation`: ask the validation layer for its synchronization validation too (a hazard between two commands is a
 *   message like any other, ADR 011). It slows the run, so it is off by default; the GPU tests and `Game --window --stress` turn it
 *   on. Needs `render.validation`. Restart.
 * - `render.gpu`: the name of the GPU to use, as the log lists it; empty is the best one (a discrete card first). Restart.
 * - `render.present_mode`: `Fifo` (wait for the display), `Mailbox` (the newest image, no tearing) or `Immediate` (tearing). A
 *   mode the surface does not offer is `Fifo`.
 * - `render.frames_in_flight`: how many frames the CPU may get ahead of the GPU, 1 to 3. Restart. More hides a slow frame and
 *   adds a frame of latency; 2 is the default.
 * - `render.max_textures`: the slots of the bindless images array (ADR 010), 16 to 1,048,576, 65,536 by default; the set makes
 *   fewer when the GPU offers fewer (`bindlessTextureCount`). Restart.
 * - `render.anisotropy`: the anisotropic filtering of the linear samplers, 1 (off) to 16; the GPU's own limit applies. Live in the
 *   sense that `BindlessSet::setAnisotropy` remakes the samplers when the owner of the set reads a new value; no texture or
 *   material is touched.
 * - `render.upload_budget_mb`: the most megabytes of copies one frame records (`Uploader`'s budget; the first queued upload always
 *   goes). 16 by default: a 64 MiB copy measured 2.5 ms on the reference GPU, 41% of a 164 Hz frame. Restart.
 * - `render.staging_mb`: the staging ring that the copies pass through, 1 to 4,096 megabytes, 128 by default. Restart.
 * - `render.transient_keep_frames`: the rounds of a frame slot that the render graph keeps a transient image that nothing asked for
 *   (ADR 011), 0 to 60, 3 by default: after that the image is retired and its memory goes back. A resize that settles has its old
 *   images given back after this many frames of each slot. Restart.
 * - `render.gpu_timing`: write a GPU timestamp at each boundary between a frame's passes and read them back (ADR 012, section F): the Frame window's
 *   GPU time and the profiler's GPU track. Live, **off by default** (the measured cost of an empty frame was over the ADR's 1%): `frame::Viewer`
 *   also times the GPU while the debug windows are shown and while the profiler is enabled, so the cvar is for wanting it with neither. The pools
 *   stay made when it is off. Without timestamps on the queue it does nothing.
 */
class RenderCvars {
public:
  explicit RenderCvars(cvar::Registry &registry);

  cvar::Cvar<bool> validation;
  cvar::Cvar<bool> syncValidation;
  cvar::Cvar<std::string> gpu;
  cvar::Cvar<PresentPreference> presentMode;
  cvar::Cvar<std::uint32_t> framesInFlight;
  cvar::Cvar<std::uint32_t> maxTextures;
  cvar::Cvar<float> anisotropy;
  cvar::Cvar<std::uint32_t> uploadBudgetMb;
  cvar::Cvar<std::uint32_t> stagingMb;
  cvar::Cvar<std::uint32_t> transientKeepFrames;
  cvar::Cvar<bool> gpuTiming;
};

} // namespace rhi
