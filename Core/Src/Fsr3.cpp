#include "Engine/Fsr3.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>

#ifdef ENGINE_FSR3
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "ffx_api/ffx_api.h"
#include "ffx_api/ffx_api_types.h"
#include "ffx_api/ffx_upscale.h"
#include "ffx_api/vk/ffx_api_vk.h"
#endif

#ifdef ENGINE_FSR3

namespace {

std::filesystem::path executableFolder() {
  wchar_t path[MAX_PATH] = {};
  DWORD const length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return std::filesystem::current_path();
  }
  return std::filesystem::path(path).parent_path();
}

/// The library's five functions, found by name in amd_fidelityfx_vk.dll when the first of them is asked for (it stays loaded).
struct Library {
  HMODULE module = nullptr;
  PfnFfxCreateContext createContext = nullptr;
  PfnFfxDestroyContext destroyContext = nullptr;
  PfnFfxDispatch dispatch = nullptr;
};

Library &library() {
  static Library lib = [] {
    Library result;
    std::filesystem::path const path = executableFolder() / "amd_fidelityfx_vk.dll";
    if (!std::filesystem::exists(path)) {
      return result;
    }
    result.module = LoadLibraryExW(path.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!result.module) {
      return result;
    }
    result.createContext = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(result.module, "ffxCreateContext"));
    result.destroyContext = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(result.module, "ffxDestroyContext"));
    result.dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(result.module, "ffxDispatch"));
    if (!result.createContext || !result.destroyContext || !result.dispatch) {
      FreeLibrary(result.module);
      result = Library{};
    }
    return result;
  }();
  return lib;
}

void messageCallback(uint32_t type, wchar_t const *message) {
  std::wcerr << L"FSR 3 " << (type == FFX_API_MESSAGE_TYPE_ERROR ? L"error: " : L"warning: ") << message << std::endl;
}

FfxApiResource resourceFor(vk::Image image, vk::Format format, vk::Extent2D extent, bool storage, uint32_t state) {
  FfxApiResourceDescription description{};
  description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
  description.format = ffxApiGetSurfaceFormatVK(static_cast<VkFormat>(format));
  description.width = extent.width;
  description.height = extent.height;
  description.depth = 1;
  description.mipCount = 1;
  description.flags = FFX_API_RESOURCE_FLAGS_NONE;
  description.usage = FFX_API_RESOURCE_USAGE_READ_ONLY;
  if (storage) {
    description.usage |= FFX_API_RESOURCE_USAGE_UAV;
  }
  if (format == vk::Format::eD32Sfloat || format == vk::Format::eD32SfloatS8Uint || format == vk::Format::eD24UnormS8Uint || format == vk::Format::eD16Unorm) {
    description.usage |= FFX_API_RESOURCE_USAGE_DEPTHTARGET;
  }
  return ffxApiGetResourceVK(reinterpret_cast<void *>(static_cast<VkImage>(image)), description, state);
}

} // namespace

struct Fsr3::Impl {
  Library const *lib = nullptr;
  vk::PhysicalDevice physicalDevice;
  vk::Device device;
  PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
  ffxContext context = nullptr;
  vk::Extent2D contextOutput{0, 0};
  bool contextHdr = false;
  std::chrono::steady_clock::time_point lastFrame{};

  void releaseFeature() {
    if (context) {
      lib->destroyContext(&context, nullptr);
      context = nullptr;
    }
    contextOutput = vk::Extent2D{0, 0};
    contextHdr = false;
  }

  ~Impl() { releaseFeature(); }
};

bool Fsr3::isCompiledIn() { return true; }

bool Fsr3::isLibraryPresent() { return std::filesystem::exists(executableFolder() / "amd_fidelityfx_vk.dll"); }

std::unique_ptr<Fsr3> Fsr3::create(vk::PhysicalDevice physicalDevice, vk::Device device, PFN_vkGetDeviceProcAddr getDeviceProcAddr, std::string &problem) {
  Library const &lib = library();
  if (!lib.module) {
    problem = "amd_fidelityfx_vk.dll is not next to the executable";
    return nullptr;
  }
  auto impl = std::make_unique<Impl>();
  impl->lib = &lib;
  impl->physicalDevice = physicalDevice;
  impl->device = device;
  impl->getDeviceProcAddr = getDeviceProcAddr;
  return std::unique_ptr<Fsr3>(new Fsr3(std::move(impl)));
}

Fsr3::Fsr3(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Fsr3::~Fsr3() = default;

bool Fsr3::hasFeature() const { return impl->context != nullptr; }

void Fsr3::releaseFeature() { impl->releaseFeature(); }

bool Fsr3::evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) {
  Impl &state = *impl;
  Library const &lib = *state.lib;
  bool reset = inputs.reset;
  if (!state.context || state.contextOutput != inputs.outputExtent || state.contextHdr != inputs.hdr) {
    state.releaseFeature();
    // The context is made for the window's size, with dynamic resolution on (the picture it is given may be any smaller size): making it costs a good many pipelines,
    // which a change of the render scale should not.
    static bool const logging = std::getenv("GAME_FSR_LOG") != nullptr;
    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.vkDevice = static_cast<VkDevice>(state.device);
    backend.vkPhysicalDevice = static_cast<VkPhysicalDevice>(state.physicalDevice);
    backend.vkDeviceProcAddr = state.getDeviceProcAddr;
    ffxCreateContextDescUpscale create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    create.header.pNext = &backend.header;
    // The color is what the display shows (gamma encoded), not HDR; in the HDR mode it is linear light (1 at paper white, the lights above it): the high dynamic range flag and
    // no color space one. The exposure is FSR's to find.
    create.flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    create.flags |= inputs.hdr ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
    if (logging) {
      create.flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
      create.fpMessage = messageCallback;
    }
    create.maxRenderSize = {inputs.outputExtent.width, inputs.outputExtent.height};
    create.maxUpscaleSize = {inputs.outputExtent.width, inputs.outputExtent.height};
    ffxReturnCode_t const result = lib.createContext(&state.context, &create.header, nullptr);
    if (result != FFX_API_RETURN_OK || !state.context) {
      state.context = nullptr;
      std::cerr << "FSR 3: could not make its context (" << result << ")" << std::endl;
      return false;
    }
    state.contextOutput = inputs.outputExtent;
    state.contextHdr = inputs.hdr;
    reset = true;
  }

  auto const now = std::chrono::steady_clock::now();
  float frameMs = 16.6f;
  if (state.lastFrame.time_since_epoch().count() != 0) {
    frameMs = std::clamp(std::chrono::duration<float, std::milli>(now - state.lastFrame).count(), 1.0f, 250.0f);
  }
  state.lastFrame = now;

  ffxDispatchDescUpscale dispatch{};
  dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
  dispatch.commandList = reinterpret_cast<void *>(static_cast<VkCommandBuffer>(commandBuffer));
  dispatch.color = resourceFor(inputs.colorImage, inputs.colorFormat, inputs.renderExtent, false, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
  dispatch.depth = resourceFor(inputs.depthImage, inputs.depthFormat, inputs.renderExtent, false, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
  dispatch.motionVectors = resourceFor(inputs.motionImage, inputs.motionFormat, inputs.renderExtent, false, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
  dispatch.output = resourceFor(inputs.outputImage, inputs.outputFormat, inputs.outputExtent, true, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
  dispatch.jitterOffset = {inputs.jitterPixels.x, inputs.jitterPixels.y};
  // The vectors are in units of the picture: FSR wants pixels.
  dispatch.motionVectorScale = {static_cast<float>(inputs.renderExtent.width), static_cast<float>(inputs.renderExtent.height)};
  dispatch.renderSize = {inputs.renderExtent.width, inputs.renderExtent.height};
  dispatch.upscaleSize = {inputs.outputExtent.width, inputs.outputExtent.height};
  dispatch.enableSharpening = false; // (the game's own pass sharpens)
  dispatch.sharpness = 0.0f;
  dispatch.frameTimeDelta = frameMs;
  dispatch.preExposure = 1.0f;
  dispatch.reset = reset;
  dispatch.cameraNear = inputs.cameraNear;
  dispatch.cameraFar = inputs.cameraFar;
  dispatch.cameraFovAngleVertical = inputs.cameraFovY;
  dispatch.viewSpaceToMetersFactor = 1.0f; // (a block is a meter)
  dispatch.flags = inputs.hdr ? 0 : FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
  ffxReturnCode_t const result = lib.dispatch(&state.context, &dispatch.header);
  if (result != FFX_API_RETURN_OK) {
    std::cerr << "FSR 3: the dispatch failed (" << result << ")" << std::endl;
    return false;
  }
  return true;
}

#else // !ENGINE_FSR3

struct Fsr3::Impl {};

bool Fsr3::isCompiledIn() { return false; }

bool Fsr3::isLibraryPresent() { return false; }

std::unique_ptr<Fsr3> Fsr3::create(vk::PhysicalDevice, vk::Device, PFN_vkGetDeviceProcAddr, std::string &problem) {
  problem = "this build has no FSR 3";
  return nullptr;
}

Fsr3::Fsr3(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Fsr3::~Fsr3() = default;

bool Fsr3::hasFeature() const { return false; }

void Fsr3::releaseFeature() {}

bool Fsr3::evaluate(vk::CommandBuffer, TemporalBackendInputs const &) { return false; }

#endif
