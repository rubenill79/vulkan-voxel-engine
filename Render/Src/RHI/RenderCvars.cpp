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
  syncValidation = registry.define<bool>(
      "render.sync_validation", false,
      Meta("Also ask the validation layer for synchronization validation (needs render.validation); it slows the run down.").restartOnly());
  gpu = registry.define<std::string>(
      "render.gpu", std::string{}, Meta("The GPU to use, by the name the log lists; empty is the best one.").restartOnly());
  presentMode = registry.define<PresentPreference>(
      "render.present_mode", PresentPreference::Fifo,
      Meta("Fifo waits for the display, Mailbox shows the newest image without tearing, Immediate tears. Fifo if the surface "
           "lacks the one asked for."));
  framesInFlight = registry.define<std::uint32_t>(
      "render.frames_in_flight", 2u,
      Meta("How many frames the CPU may get ahead of the GPU.").withRange(1, maxFramesInFlight).restartOnly());
  maxTextures = registry.define<std::uint32_t>(
      "render.max_textures", 65536u,
      Meta("Slots of the bindless images array; the GPU's own limit lowers it.").withRange(16, 1048576).restartOnly());
  anisotropy = registry.define<float>(
      "render.anisotropy", 1.0f, Meta("Anisotropic filtering of the linear samplers, 1 is off; the GPU's limit applies.").withRange(1, 16));
  uploadBudgetMb = registry.define<std::uint32_t>(
      "render.upload_budget_mb", 16u,
      Meta("The most megabytes of copies a frame records (the first queued upload always goes).").withUnit("MiB").withRange(1, 1024).restartOnly());
  stagingMb = registry.define<std::uint32_t>(
      "render.staging_mb", 128u, Meta("The staging ring that copies pass through.").withUnit("MiB").withRange(1, 4096).restartOnly());
  transientKeepFrames = registry.define<std::uint32_t>(
      "render.transient_keep_frames", 3u,
      Meta("Rounds of a frame slot the render graph keeps a transient image nothing asked for, before it is given back.").withRange(0, 60).restartOnly());
  gpuTiming = registry.define<bool>(
      "render.gpu_timing", false,
      Meta("Write a GPU timestamp between a frame's passes and read them back, always. Off, the timestamps are still written while the debug windows "
           "are shown or the profiler is on (ADR 012: about 1 to 2 microseconds a frame and 0.4 to 0.6% of a frame of half a millisecond)."));
}

} // namespace rhi
