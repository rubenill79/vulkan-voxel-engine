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
 */
class RenderCvars {
public:
  explicit RenderCvars(cvar::Registry &registry);

  cvar::Cvar<bool> validation;
  cvar::Cvar<std::string> gpu;
  cvar::Cvar<PresentPreference> presentMode;
  cvar::Cvar<std::uint32_t> framesInFlight;
  cvar::Cvar<std::uint32_t> maxTextures;
  cvar::Cvar<float> anisotropy;
  cvar::Cvar<std::uint32_t> uploadBudgetMb;
  cvar::Cvar<std::uint32_t> stagingMb;
};

} // namespace rhi
