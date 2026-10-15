#include "Engine/Xess.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>

#ifdef ENGINE_XESS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "xess/xess.h"
#include "xess/xess_vk.h"
#endif

#ifdef ENGINE_XESS

namespace {

std::filesystem::path executableFolder() {
  wchar_t path[MAX_PATH] = {};
  DWORD const length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return std::filesystem::current_path();
  }
  return std::filesystem::path(path).parent_path();
}

/// The library's functions, found by name in libxess.dll when the first of them is asked for (it stays loaded).
struct Library {
  HMODULE module = nullptr;
  decltype(&xessVKGetRequiredInstanceExtensions) getRequiredInstanceExtensions = nullptr;
  decltype(&xessVKGetRequiredDeviceExtensions) getRequiredDeviceExtensions = nullptr;
  decltype(&xessVKCreateContext) createContext = nullptr;
  decltype(&xessVKInit) init = nullptr;
  decltype(&xessVKExecute) execute = nullptr;
  decltype(&xessDestroyContext) destroyContext = nullptr;
  decltype(&xessSetVelocityScale) setVelocityScale = nullptr;
  decltype(&xessGetOptimalInputResolution) getOptimalInputResolution = nullptr;
  decltype(&xessSetLoggingCallback) setLoggingCallback = nullptr;
  decltype(&xessGetVersion) getVersion = nullptr;
};

Library &library() {
  static Library lib = [] {
    Library result;
    std::filesystem::path const path = executableFolder() / "libxess.dll";
    if (!std::filesystem::exists(path)) {
      return result;
    }
    // (The folder's own dependencies come first: the library is loaded from where it is.)
    result.module = LoadLibraryExW(path.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!result.module) {
      return result;
    }
    auto find = [&](char const *name) { return reinterpret_cast<void *>(GetProcAddress(result.module, name)); };
    result.getRequiredInstanceExtensions = reinterpret_cast<decltype(result.getRequiredInstanceExtensions)>(find("xessVKGetRequiredInstanceExtensions"));
    result.getRequiredDeviceExtensions = reinterpret_cast<decltype(result.getRequiredDeviceExtensions)>(find("xessVKGetRequiredDeviceExtensions"));
    result.createContext = reinterpret_cast<decltype(result.createContext)>(find("xessVKCreateContext"));
    result.init = reinterpret_cast<decltype(result.init)>(find("xessVKInit"));
    result.execute = reinterpret_cast<decltype(result.execute)>(find("xessVKExecute"));
    result.destroyContext = reinterpret_cast<decltype(result.destroyContext)>(find("xessDestroyContext"));
    result.setVelocityScale = reinterpret_cast<decltype(result.setVelocityScale)>(find("xessSetVelocityScale"));
    result.getOptimalInputResolution = reinterpret_cast<decltype(result.getOptimalInputResolution)>(find("xessGetOptimalInputResolution"));
    result.setLoggingCallback = reinterpret_cast<decltype(result.setLoggingCallback)>(find("xessSetLoggingCallback"));
    result.getVersion = reinterpret_cast<decltype(result.getVersion)>(find("xessGetVersion"));
    if (!result.getRequiredInstanceExtensions || !result.getRequiredDeviceExtensions || !result.createContext || !result.init || !result.execute ||
        !result.destroyContext || !result.setVelocityScale || !result.getOptimalInputResolution) {
      FreeLibrary(result.module);
      result = Library{};
    }
    return result;
  }();
  return lib;
}

void logCallback(char const *message, xess_logging_level_t level) {
  static bool const everything = std::getenv("GAME_XESS_LOG") != nullptr;
  if (everything || level >= XESS_LOGGING_LEVEL_WARNING) {
    std::cerr << "XeSS: " << message << std::endl;
  }
}

char const *resultName(xess_result_t result) {
  switch (result) {
  case XESS_RESULT_SUCCESS:
    return "success";
  case XESS_RESULT_ERROR_UNSUPPORTED_DEVICE:
    return "unsupported device";
  case XESS_RESULT_ERROR_UNSUPPORTED_DRIVER:
    return "unsupported driver";
  case XESS_RESULT_ERROR_UNINITIALIZED:
    return "uninitialized";
  case XESS_RESULT_ERROR_INVALID_ARGUMENT:
    return "invalid argument";
  case XESS_RESULT_ERROR_DEVICE_OUT_OF_MEMORY:
    return "out of device memory";
  case XESS_RESULT_ERROR_DEVICE:
    return "device error";
  case XESS_RESULT_ERROR_NOT_IMPLEMENTED:
    return "not implemented";
  case XESS_RESULT_ERROR_INVALID_CONTEXT:
    return "invalid context";
  case XESS_RESULT_ERROR_UNSUPPORTED:
    return "unsupported";
  case XESS_RESULT_ERROR_CANT_LOAD_LIBRARY:
    return "cannot load library";
  case XESS_RESULT_ERROR_WRONG_CALL_ORDER:
    return "wrong call order";
  default:
    return "failed";
  }
}

} // namespace

struct Xess::Impl {
  Library const *lib = nullptr;
  xess_context_handle_t context = nullptr;
  bool initialised = false;
  vk::Extent2D featureRender{0, 0};
  vk::Extent2D featureOutput{0, 0};
  bool featureHdr = false;
  xess_quality_settings_t quality = XESS_QUALITY_SETTING_QUALITY;

  void releaseFeature() {
    // (Initialising again, with other sizes, is what XeSS means by it: there is nothing to destroy short of the context.)
    initialised = false;
    featureRender = vk::Extent2D{0, 0};
    featureOutput = vk::Extent2D{0, 0};
    featureHdr = false;
  }

  ~Impl() {
    if (context && lib) {
      lib->destroyContext(context);
    }
  }
};

bool Xess::isCompiledIn() { return true; }

bool Xess::isLibraryPresent() { return std::filesystem::exists(executableFolder() / "libxess.dll"); }

void Xess::getRequiredInstanceExtensions(std::vector<std::string> &instanceExtensions, uint32_t &minApiVersion) {
  minApiVersion = 0;
  Library const &lib = library();
  if (!lib.module) {
    return;
  }
  uint32_t count = 0;
  char const *const *names = nullptr;
  uint32_t api = 0;
  if (lib.getRequiredInstanceExtensions(&count, &names, &api) < 0) {
    return;
  }
  for (uint32_t i = 0; i < count; ++i) {
    instanceExtensions.emplace_back(names[i]);
  }
  minApiVersion = api;
}

std::vector<std::string> Xess::getRequiredDeviceExtensions(vk::Instance instance, vk::PhysicalDevice physicalDevice) {
  std::vector<std::string> result;
  Library const &lib = library();
  if (!lib.module) {
    return result;
  }
  uint32_t count = 0;
  char const *const *names = nullptr;
  if (lib.getRequiredDeviceExtensions(static_cast<VkInstance>(instance), static_cast<VkPhysicalDevice>(physicalDevice), &count, &names) < 0) {
    return result;
  }
  for (uint32_t i = 0; i < count; ++i) {
    result.emplace_back(names[i]);
  }
  return result;
}

std::unique_ptr<Xess> Xess::create(vk::Instance instance, vk::PhysicalDevice physicalDevice, vk::Device device, std::string &problem) {
  Library const &lib = library();
  if (!lib.module) {
    problem = "libxess.dll is not next to the executable";
    return nullptr;
  }
  auto impl = std::make_unique<Impl>();
  impl->lib = &lib;
  xess_result_t const result = lib.createContext(static_cast<VkInstance>(instance), static_cast<VkPhysicalDevice>(physicalDevice), static_cast<VkDevice>(device),
                                                 &impl->context);
  if (result != XESS_RESULT_SUCCESS || !impl->context) {
    impl->context = nullptr;
    problem = std::string("XeSS could not make its context (") + resultName(result) + ")";
    return nullptr;
  }
  if (lib.setLoggingCallback) {
    lib.setLoggingCallback(impl->context, XESS_LOGGING_LEVEL_WARNING, logCallback);
  }
  return std::unique_ptr<Xess>(new Xess(std::move(impl)));
}

Xess::Xess(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Xess::~Xess() = default;

bool Xess::hasFeature() const { return impl->initialised; }

void Xess::releaseFeature() { impl->releaseFeature(); }

bool Xess::evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) {
  Impl &state = *impl;
  Library const &lib = *state.lib;
  bool reset = inputs.reset;
  if (!state.initialised || state.featureRender != inputs.renderExtent || state.featureOutput != inputs.outputExtent || state.featureHdr != inputs.hdr) {
    // The quality setting whose range of input sizes holds the picture's: the ratio of the sizes says which, and XeSS refuses a size outside the range.
    xess_2d_t const output{inputs.outputExtent.width, inputs.outputExtent.height};
    static constexpr xess_quality_settings_t SETTINGS[] = {XESS_QUALITY_SETTING_AA,
                                                           XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS,
                                                           XESS_QUALITY_SETTING_ULTRA_QUALITY,
                                                           XESS_QUALITY_SETTING_QUALITY,
                                                           XESS_QUALITY_SETTING_BALANCED,
                                                           XESS_QUALITY_SETTING_PERFORMANCE,
                                                           XESS_QUALITY_SETTING_ULTRA_PERFORMANCE};
    bool found = false;
    for (xess_quality_settings_t const setting : SETTINGS) {
      xess_2d_t optimal{};
      xess_2d_t low{};
      xess_2d_t high{};
      if (lib.getOptimalInputResolution(state.context, &output, setting, &optimal, &low, &high) != XESS_RESULT_SUCCESS) {
        continue;
      }
      if (inputs.renderExtent.width >= low.x && inputs.renderExtent.width <= high.x && inputs.renderExtent.height >= low.y &&
          inputs.renderExtent.height <= high.y) {
        state.quality = setting;
        found = true;
        break;
      }
    }
    if (!found) {
      std::cerr << "XeSS: no quality setting takes a picture of " << inputs.renderExtent.width << " x " << inputs.renderExtent.height << " for a window of "
                << inputs.outputExtent.width << " x " << inputs.outputExtent.height << std::endl;
      return false;
    }
    xess_vk_init_params_t params{};
    params.outputResolution = output;
    params.qualitySetting = state.quality;
    // The motion vectors are at the scene's size, made without the jitter; the color is what the display shows (LDR), or in the HDR mode linear light (the flag left out: XeSS
    // then works on it as HDR, tonemapping it for its own network). Nothing exposes the picture, so the scale given with it is 1 either way.
    params.initFlags = inputs.hdr ? XESS_INIT_FLAG_NONE : XESS_INIT_FLAG_LDR_INPUT_COLOR;
    params.creationNodeMask = 0;
    params.visibleNodeMask = 0;
    xess_result_t const result = lib.init(state.context, &params);
    if (result != XESS_RESULT_SUCCESS) {
      std::cerr << "XeSS: could not start (" << resultName(result) << ")" << std::endl;
      return false;
    }
    // The vectors are in units of the picture: XeSS wants pixels.
    lib.setVelocityScale(state.context, static_cast<float>(inputs.renderExtent.width), static_cast<float>(inputs.renderExtent.height));
    state.initialised = true;
    state.featureRender = inputs.renderExtent;
    state.featureOutput = inputs.outputExtent;
    state.featureHdr = inputs.hdr;
    reset = true;
  }

  auto info = [](vk::ImageView view, vk::Image image, vk::ImageAspectFlags aspect, vk::Format format, vk::Extent2D extent) {
    xess_vk_image_view_info result{};
    result.imageView = static_cast<VkImageView>(view);
    result.image = static_cast<VkImage>(image);
    result.subresourceRange = {static_cast<VkImageAspectFlags>(aspect), 0, 1, 0, 1};
    result.format = static_cast<VkFormat>(format);
    result.width = extent.width;
    result.height = extent.height;
    return result;
  };
  xess_vk_execute_params_t params{};
  params.colorTexture = info(inputs.color, inputs.colorImage, vk::ImageAspectFlagBits::eColor, inputs.colorFormat, inputs.renderExtent);
  params.velocityTexture = info(inputs.motion, inputs.motionImage, vk::ImageAspectFlagBits::eColor, inputs.motionFormat, inputs.renderExtent);
  params.depthTexture = info(inputs.depth, inputs.depthImage, vk::ImageAspectFlagBits::eDepth, inputs.depthFormat, inputs.renderExtent);
  params.outputTexture = info(inputs.output, inputs.outputImage, vk::ImageAspectFlagBits::eColor, inputs.outputFormat, inputs.outputExtent);
  params.jitterOffsetX = inputs.jitterPixels.x;
  params.jitterOffsetY = inputs.jitterPixels.y;
  params.exposureScale = 1.0f;
  params.resetHistory = reset ? 1u : 0u;
  params.inputWidth = inputs.renderExtent.width;
  params.inputHeight = inputs.renderExtent.height;
  xess_result_t const result = lib.execute(state.context, static_cast<VkCommandBuffer>(commandBuffer), &params);
  if (result < 0) {
    std::cerr << "XeSS: executing failed (" << resultName(result) << ")" << std::endl;
    return false;
  }
  return true;
}

#else // !ENGINE_XESS

struct Xess::Impl {};

bool Xess::isCompiledIn() { return false; }

bool Xess::isLibraryPresent() { return false; }

void Xess::getRequiredInstanceExtensions(std::vector<std::string> &, uint32_t &minApiVersion) { minApiVersion = 0; }

std::vector<std::string> Xess::getRequiredDeviceExtensions(vk::Instance, vk::PhysicalDevice) { return {}; }

std::unique_ptr<Xess> Xess::create(vk::Instance, vk::PhysicalDevice, vk::Device, std::string &problem) {
  problem = "this build has no XeSS";
  return nullptr;
}

Xess::Xess(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Xess::~Xess() = default;

bool Xess::hasFeature() const { return false; }

void Xess::releaseFeature() {}

bool Xess::evaluate(vk::CommandBuffer, TemporalBackendInputs const &) { return false; }

#endif
