#include "Engine/Context.hpp"

#include "Engine/Dlss.hpp"
#include "Engine/Xess.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

const std::vector<char const *> validationLayers = {"VK_LAYER_KHRONOS_validation"};

std::atomic<bool> imguiViewportSwapchainWarningMuted = false;

VKAPI_ATTR vk::Bool32 VKAPI_CALL debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                                               vk::DebugUtilsMessageTypeFlagsEXT type,
                                               const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData, void *) {
  if (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError ||
      severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
    // NVIDIA's NGX (DLSS) asks for VK_EXT_buffer_device_address, which the spec does not allow beside the core feature the engine enables for the ray queries; it
    // does not make its features without the extension, and it works. The one message that says so, at device creation, is dropped.
    if (std::strstr(pCallbackData->pMessage, "VUID-VkDeviceCreateInfo-pNext-04748") != nullptr) {
      return vk::False;
    }
    // AMD's FSR 3 library (FidelityFX SDK 1.1.4) makes its luma history image as R16G16B16A16_SFLOAT and reads and writes it in a shader that declares Rgba8: its own
    // mismatch, reported by the layers at every dispatch, and the picture comes out right. Matched on the variable's name, so nothing else is hidden.
    if (std::strstr(pCallbackData->pMessage, "variable \"rw_luma_history\"") != nullptr) {
      return vk::False;
    }
    // Matched on both the mute flag and the message text, so nothing else is ever hidden.
    if (imguiViewportSwapchainWarningMuted &&
        std::strstr(pCallbackData->pMessage, "has not been acquired from VkSwapchainKHR") != nullptr) {
      return vk::False;
    }
    std::cerr << "validation layer: type " << to_string(type) << " msg: " << pCallbackData->pMessage << std::endl;
  }

  return vk::False;
}

} // namespace

void Context::muteImGuiViewportSwapchainWarning(bool mute) {
  imguiViewportSwapchainWarningMuted = mute;
}

Context::Context(Window const &window, std::string const &appName, bool enableValidation) {
  createInstance(appName, enableValidation);
  if (enableValidation) {
    setupDebugMessenger();
  }
  createSurface(window);
}

void Context::createInstance(std::string const &appName, bool enableValidation) {
  vk::ApplicationInfo appInfo{.pApplicationName = appName.c_str(),
                              .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
                              .pEngineName = "Vulkan Voxel Engine",
                              .engineVersion = VK_MAKE_VERSION(1, 0, 0),
                              .apiVersion = vk::ApiVersion14};

  // Get the required layers
  std::vector<char const *> requiredLayers;
  if (enableValidation) {
    requiredLayers.assign(validationLayers.begin(), validationLayers.end());
  }

  // Check if the required layers are supported by the Vulkan implementation.
  auto layerProperties = context.enumerateInstanceLayerProperties();
  auto unsupportedLayerIt = std::ranges::find_if(requiredLayers, [&layerProperties](auto const &requiredLayer) {
    return std::ranges::none_of(layerProperties, [requiredLayer](auto const &layerProperty) {
      return strcmp(layerProperty.layerName, requiredLayer) == 0;
    });
  });

  if (unsupportedLayerIt != requiredLayers.end()) {
    throw std::runtime_error("Required layer not supported: " + std::string(*unsupportedLayerIt));
  }

  // Get the required extensions.
  auto requiredExtensions = Window::getRequiredInstanceExtensions();
  if (enableValidation) {
    requiredExtensions.push_back(vk::EXTDebugUtilsExtensionName);
  }

  // What NVIDIA's NGX asks for (DLSS), added when the instance has it: nothing needs it, so one that is missing is not an error.
  auto extensionProperties = context.enumerateInstanceExtensionProperties();
  std::vector<std::string> dlssInstanceExtensions;
  {
    std::vector<std::string> dlssDeviceExtensions;
    Dlss::getRequiredExtensions(dlssInstanceExtensions, dlssDeviceExtensions);
  }
  {
    // (XeSS's: the instance has to be made for its Vulkan version at least, which it is: 1.4.)
    std::vector<std::string> xessInstanceExtensions;
    uint32_t xessApiVersion = 0;
    Xess::getRequiredInstanceExtensions(xessInstanceExtensions, xessApiVersion);
    for (std::string const &name : xessInstanceExtensions) {
      if (std::ranges::find(dlssInstanceExtensions, name) == dlssInstanceExtensions.end()) {
        dlssInstanceExtensions.push_back(name);
      }
    }
  }
  // The surface's other color spaces (scRGB, HDR10), which the HDR output mode needs the surface to list. Nothing else changes with it: the SDR formats are still there.
  dlssInstanceExtensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
  for (std::string const &name : dlssInstanceExtensions) {
    bool const have = std::ranges::any_of(extensionProperties, [&](auto const &property) { return name == property.extensionName.data(); });
    bool const already = std::ranges::any_of(requiredExtensions, [&](char const *existing) { return name == existing; });
    if (have && !already) {
      requiredExtensions.push_back(name.c_str());
    }
  }

  // Check if the required extensions are supported by the Vulkan implementation.
  auto unsupportedPropertyIt =
      std::ranges::find_if(requiredExtensions, [&extensionProperties](auto const &requiredExtension) {
        return std::ranges::none_of(extensionProperties, [requiredExtension](auto const &extensionProperty) {
          return strcmp(extensionProperty.extensionName, requiredExtension) == 0;
        });
      });
  if (unsupportedPropertyIt != requiredExtensions.end()) {
    throw std::runtime_error("Required extension not supported: " + std::string(*unsupportedPropertyIt));
  }

  vk::InstanceCreateInfo createInfo{.pApplicationInfo = &appInfo,
                                    .enabledLayerCount = static_cast<uint32_t>(requiredLayers.size()),
                                    .ppEnabledLayerNames = requiredLayers.data(),
                                    .enabledExtensionCount = static_cast<uint32_t>(requiredExtensions.size()),
                                    .ppEnabledExtensionNames = requiredExtensions.data()};
  instance = vk::raii::Instance(context, createInfo);
}

void Context::setupDebugMessenger() {
  vk::DebugUtilsMessageSeverityFlagsEXT severityFlags(vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
                                                      vk::DebugUtilsMessageSeverityFlagBitsEXT::eError);
  vk::DebugUtilsMessageTypeFlagsEXT messageTypeFlags(vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
                                                     vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance |
                                                     vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation);
  vk::DebugUtilsMessengerCreateInfoEXT debugUtilsMessengerCreateInfoEXT{
      .messageSeverity = severityFlags, .messageType = messageTypeFlags, .pfnUserCallback = &debugCallback};

  debugMessenger = instance.createDebugUtilsMessengerEXT(debugUtilsMessengerCreateInfoEXT);
}

void Context::createSurface(Window const &window) {
  surface = vk::raii::SurfaceKHR(instance, window.createSurface(*instance));
}
