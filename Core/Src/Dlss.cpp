#include "Engine/Dlss.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>

#ifdef ENGINE_DLSS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_vk.h"
#endif

#ifdef ENGINE_DLSS

namespace {

/// NGX's own log is written to a file in its data folder; what comes through here is printed only if it is an error, or all of it with GAME_DLSS_LOG=1.
void NVSDK_CONV logCallback(char const *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
  static bool const everything = std::getenv("GAME_DLSS_LOG") != nullptr;
  // (NGX looks for its core library next to the executable first and says it could not load it when it is in the driver's folder, as it always is.)
  bool const expected = std::strstr(message, "failed to load NGXCore") != nullptr || std::strstr(message, "failed to load nvngx") != nullptr;
  if (everything || (std::strstr(message, "error") != nullptr && !expected)) {
    std::cerr << "NGX: " << message;
    if (std::strchr(message, '\n') == nullptr) {
      std::cerr << '\n';
    }
  }
}

std::filesystem::path executableFolder() {
  wchar_t path[MAX_PATH] = {};
  DWORD const length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return std::filesystem::current_path();
  }
  return std::filesystem::path(path).parent_path();
}

NVSDK_NGX_PerfQuality_Value qualityFor(vk::Extent2D render, vk::Extent2D output) {
  float const ratio = static_cast<float>(render.width) / static_cast<float>(std::max(output.width, 1u));
  if (ratio >= 0.99f) {
    return NVSDK_NGX_PerfQuality_Value_DLAA;
  }
  // (UltraQuality is refused as a parameter: FAIL_UnsupportedParameter. DLSS takes any size from a third to the whole of the window's; this only picks its preset.)
  if (ratio >= 0.62f) {
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
  }
  if (ratio >= 0.54f) {
    return NVSDK_NGX_PerfQuality_Value_Balanced;
  }
  if (ratio >= 0.42f) {
    return NVSDK_NGX_PerfQuality_Value_MaxPerf;
  }
  return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
}

} // namespace

struct Dlss::Impl {
  vk::Device device;
  NVSDK_NGX_Parameter *capabilities = nullptr;
  NVSDK_NGX_Parameter *parameters = nullptr;
  NVSDK_NGX_Handle *feature = nullptr;
  vk::Extent2D featureRender{0, 0};
  vk::Extent2D featureOutput{0, 0};
  bool featureHdr = false;
  bool initialised = false;
  int preset = 0;

  void releaseFeature() {
    if (feature) {
      NVSDK_NGX_VULKAN_ReleaseFeature(feature);
      feature = nullptr;
    }
    featureRender = vk::Extent2D{0, 0};
    featureOutput = vk::Extent2D{0, 0};
    featureHdr = false;
  }

  ~Impl() {
    releaseFeature();
    if (parameters) {
      NVSDK_NGX_VULKAN_DestroyParameters(parameters);
    }
    if (capabilities) {
      NVSDK_NGX_VULKAN_DestroyParameters(capabilities);
    }
    if (initialised) {
      NVSDK_NGX_VULKAN_Shutdown1(static_cast<VkDevice>(device));
    }
  }
};

bool Dlss::isCompiledIn() { return true; }

bool Dlss::isLibraryPresent() { return std::filesystem::exists(executableFolder() / "nvngx_dlss.dll"); }

void Dlss::getRequiredExtensions(std::vector<std::string> &instanceExtensions, std::vector<std::string> &deviceExtensions) {
  unsigned int instanceCount = 0;
  unsigned int deviceCount = 0;
  char const **instanceNames = nullptr;
  char const **deviceNames = nullptr;
  if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_RequiredExtensions(&instanceCount, &instanceNames, &deviceCount, &deviceNames))) {
    return;
  }
  for (unsigned int i = 0; i < instanceCount; ++i) {
    instanceExtensions.emplace_back(instanceNames[i]);
  }
  for (unsigned int i = 0; i < deviceCount; ++i) {
    deviceExtensions.emplace_back(deviceNames[i]);
  }
}

std::unique_ptr<Dlss> Dlss::create(vk::Instance instance, vk::PhysicalDevice physicalDevice, vk::Device device, PFN_vkGetInstanceProcAddr getInstanceProcAddr,
                                   PFN_vkGetDeviceProcAddr getDeviceProcAddr, std::string &problem) {
  std::filesystem::path const folder = executableFolder();
  if (!std::filesystem::exists(folder / "nvngx_dlss.dll")) {
    problem = "nvngx_dlss.dll is not next to the executable";
    return nullptr;
  }
  // NGX keeps its log and caches in a folder of its own.
  std::filesystem::path dataFolder = std::filesystem::current_path() / "ngx";
  std::error_code error;
  std::filesystem::create_directories(dataFolder, error);

  // Where the feature library is looked for: next to the executable.
  std::wstring const library = folder.wstring();
  wchar_t const *libraryFolders[] = {library.c_str()};
  NVSDK_NGX_FeatureCommonInfo info{};
  info.PathListInfo.Path = libraryFolders;
  info.PathListInfo.Length = 1;
  info.LoggingInfo.LoggingCallback = logCallback;
  info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
  info.LoggingInfo.DisableOtherLoggingSinks = false;

  auto impl = std::make_unique<Impl>();
  impl->device = device;
  std::wstring const data = dataFolder.wstring();
  NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
      "5a3c6f7e-9b2d-4e18-8c47-1f0a6d52b3e9", NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", data.c_str(), static_cast<VkInstance>(instance),
      static_cast<VkPhysicalDevice>(physicalDevice), static_cast<VkDevice>(device), getInstanceProcAddr, getDeviceProcAddr, &info, NVSDK_NGX_Version_API);
  if (NVSDK_NGX_FAILED(result)) {
    problem = "NGX did not start (0x" + std::to_string(static_cast<unsigned>(result)) + ")";
    return nullptr;
  }
  impl->initialised = true;

  result = NVSDK_NGX_VULKAN_GetCapabilityParameters(&impl->capabilities);
  if (NVSDK_NGX_FAILED(result) || !impl->capabilities) {
    problem = "NGX has no capability parameters";
    return nullptr;
  }
  int available = 0;
  int needsDriver = 0;
  impl->capabilities->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
  impl->capabilities->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
  if (needsDriver) {
    problem = "DLSS needs a newer graphics driver";
    return nullptr;
  }
  if (!available) {
    problem = "DLSS is not available on this GPU";
    return nullptr;
  }
  result = NVSDK_NGX_VULKAN_AllocateParameters(&impl->parameters);
  if (NVSDK_NGX_FAILED(result) || !impl->parameters) {
    problem = "NGX could not make its parameters";
    return nullptr;
  }
  return std::unique_ptr<Dlss>(new Dlss(std::move(impl)));
}

Dlss::Dlss(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Dlss::~Dlss() = default;

void Dlss::setPreset(int preset) { impl->preset = preset; }

int Dlss::getPreset() const { return impl->preset; }

bool Dlss::hasFeature() const { return impl->feature != nullptr; }

void Dlss::releaseFeature() { impl->releaseFeature(); }

bool Dlss::evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) {
  Impl &state = *impl;
  lastReset = inputs.reset;
  if (!state.feature || state.featureRender != inputs.renderExtent || state.featureOutput != inputs.outputExtent || state.featureHdr != inputs.hdr) {
    state.releaseFeature();
    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature.InWidth = inputs.renderExtent.width;
    create.Feature.InHeight = inputs.renderExtent.height;
    create.Feature.InTargetWidth = inputs.outputExtent.width;
    create.Feature.InTargetHeight = inputs.outputExtent.height;
    create.Feature.InPerfQualityValue = qualityFor(inputs.renderExtent, inputs.outputExtent);
    // The motion vectors are at the scene's size, made without the jitter; the color is what the display shows (not HDR), or in the HDR mode linear light with 1 at paper white
    // and the lights above it (IsHDR); the exposure is NGX's to find (and the picture is not exposed by anything: the pre-exposure below is 1).
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    if (inputs.hdr) {
      create.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
    }
    create.InEnableOutputSubrects = false;
    // The network: the same for every quality level (the render scale is the player's, and picks the level from its ratio).
    for (char const *key : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                            NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                            NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality}) {
      NVSDK_NGX_Parameter_SetUI(state.parameters, key, static_cast<unsigned int>(state.preset));
    }
    NVSDK_NGX_Result const result = NGX_VULKAN_CREATE_DLSS_EXT1(static_cast<VkDevice>(state.device), static_cast<VkCommandBuffer>(commandBuffer), 1, 1,
                                                                 &state.feature, state.parameters, &create);
    if (NVSDK_NGX_FAILED(result)) {
      std::cerr << "DLSS: the feature could not be made (0x" << std::hex << static_cast<unsigned>(result) << std::dec << ")" << std::endl;
      state.feature = nullptr;
      return false;
    }
    state.featureRender = inputs.renderExtent;
    state.featureOutput = inputs.outputExtent;
    state.featureHdr = inputs.hdr;
    lastReset = true;
  }

  auto const range = [](vk::ImageAspectFlags aspect) {
    return VkImageSubresourceRange{static_cast<VkImageAspectFlags>(aspect), 0, 1, 0, 1};
  };
  NVSDK_NGX_Resource_VK color = NVSDK_NGX_Create_ImageView_Resource_VK(static_cast<VkImageView>(inputs.color), static_cast<VkImage>(inputs.colorImage),
                                                                       range(vk::ImageAspectFlagBits::eColor), static_cast<VkFormat>(inputs.colorFormat),
                                                                       inputs.renderExtent.width, inputs.renderExtent.height, false);
  NVSDK_NGX_Resource_VK depth = NVSDK_NGX_Create_ImageView_Resource_VK(static_cast<VkImageView>(inputs.depth), static_cast<VkImage>(inputs.depthImage),
                                                                       range(vk::ImageAspectFlagBits::eDepth), static_cast<VkFormat>(inputs.depthFormat),
                                                                       inputs.renderExtent.width, inputs.renderExtent.height, false);
  NVSDK_NGX_Resource_VK motion = NVSDK_NGX_Create_ImageView_Resource_VK(static_cast<VkImageView>(inputs.motion), static_cast<VkImage>(inputs.motionImage),
                                                                        range(vk::ImageAspectFlagBits::eColor), static_cast<VkFormat>(inputs.motionFormat),
                                                                        inputs.renderExtent.width, inputs.renderExtent.height, false);
  NVSDK_NGX_Resource_VK output = NVSDK_NGX_Create_ImageView_Resource_VK(static_cast<VkImageView>(inputs.output), static_cast<VkImage>(inputs.outputImage),
                                                                        range(vk::ImageAspectFlagBits::eColor), static_cast<VkFormat>(inputs.outputFormat),
                                                                        inputs.outputExtent.width, inputs.outputExtent.height, true);
  NVSDK_NGX_VK_DLSS_Eval_Params eval{};
  eval.Feature.pInColor = &color;
  eval.Feature.pInOutput = &output;
  eval.Feature.InSharpness = 0.0f; // (the game's own pass sharpens)
  eval.pInDepth = &depth;
  eval.pInMotionVectors = &motion;
  eval.InJitterOffsetX = inputs.jitterPixels.x;
  eval.InJitterOffsetY = inputs.jitterPixels.y;
  eval.InRenderSubrectDimensions = {inputs.renderExtent.width, inputs.renderExtent.height};
  eval.InReset = lastReset ? 1 : 0;
  // The vectors are in units of the picture: NGX scales them to pixels.
  eval.InMVScaleX = static_cast<float>(inputs.renderExtent.width);
  eval.InMVScaleY = static_cast<float>(inputs.renderExtent.height);
  eval.InPreExposure = 1.0f;
  eval.InExposureScale = 1.0f;
  NVSDK_NGX_Result const result = NGX_VULKAN_EVALUATE_DLSS_EXT(static_cast<VkCommandBuffer>(commandBuffer), state.feature, state.parameters, &eval);
  if (NVSDK_NGX_FAILED(result)) {
    std::cerr << "DLSS: evaluating failed (0x" << std::hex << static_cast<unsigned>(result) << std::dec << ")" << std::endl;
    return false;
  }
  return true;
}

#else // !ENGINE_DLSS

struct Dlss::Impl {};

bool Dlss::isCompiledIn() { return false; }

bool Dlss::isLibraryPresent() { return false; }

void Dlss::getRequiredExtensions(std::vector<std::string> &, std::vector<std::string> &) {}

std::unique_ptr<Dlss> Dlss::create(vk::Instance, vk::PhysicalDevice, vk::Device, PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr, std::string &problem) {
  problem = "this build has no DLSS";
  return nullptr;
}

Dlss::Dlss(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Dlss::~Dlss() = default;

bool Dlss::hasFeature() const { return false; }

void Dlss::releaseFeature() {}

void Dlss::setPreset(int) {}

int Dlss::getPreset() const { return 0; }

bool Dlss::evaluate(vk::CommandBuffer, TemporalBackendInputs const &) { return false; }

#endif
