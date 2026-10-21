#include "RHI/RenderCvars.hpp"

namespace rhi {

RenderCvars::RenderCvars(cvar::Registry &registry) {
  using cvar::Meta;
#ifdef NDEBUG
  constexpr bool validationDefault = false;
#else
  constexpr bool validationDefault = true;
#endif
  validation = registry.define<bool>(
      "render.validation", validationDefault,
      Meta("Load the Vulkan validation layer and write what it says to the log (channel vulkan.validation).").restartOnly());
  gpu = registry.define<std::string>(
      "render.gpu", std::string{}, Meta("The GPU to use, by the name the log lists; empty is the best one.").restartOnly());
  presentMode = registry.define<PresentPreference>(
      "render.present_mode", PresentPreference::Fifo,
      Meta("Fifo waits for the display, Mailbox shows the newest image without tearing, Immediate tears. Fifo if the surface "
           "lacks the one asked for."));
  framesInFlight = registry.define<std::uint32_t>(
      "render.frames_in_flight", 2u,
      Meta("How many frames the CPU may get ahead of the GPU.").withRange(1, maxFramesInFlight).restartOnly());
}

} // namespace rhi
