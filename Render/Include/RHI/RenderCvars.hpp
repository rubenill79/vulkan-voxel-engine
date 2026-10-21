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
 */
class RenderCvars {
public:
  explicit RenderCvars(cvar::Registry &registry);

  cvar::Cvar<bool> validation;
  cvar::Cvar<std::string> gpu;
  cvar::Cvar<PresentPreference> presentMode;
  cvar::Cvar<std::uint32_t> framesInFlight;
};

} // namespace rhi
