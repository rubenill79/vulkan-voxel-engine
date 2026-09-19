module;

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

export module Engine.Context;

import Engine.Window;

namespace {

const std::vector<char const *> validationLayers = {"VK_LAYER_KHRONOS_validation"};

VKAPI_ATTR vk::Bool32 VKAPI_CALL debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                                               vk::DebugUtilsMessageTypeFlagsEXT type,
                                               const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData, void *) {
  if (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError ||
      severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
    std::cerr << "validation layer: type " << to_string(type) << " msg: " << pCallbackData->pMessage << std::endl;
  }

  return vk::False;
}

} // namespace

/**
 * @brief Owns the Vulkan loader, instance, debug messenger and the window's presentation surface.
 */
export class Context {
public:
  /**
   * @brief Create the Vulkan instance and a surface presenting to the given window.
   * @param window The window to create the presentation surface for.
   * @param appName The application name reported to the Vulkan implementation.
   * @param enableValidation Whether to enable the Khronos validation layer and debug messenger.
   */
  Context(Window const &window, std::string const &appName, bool enableValidation);

  /**
   * @brief Get the Vulkan instance.
   * @return The Vulkan instance.
   */
  vk::raii::Instance const &getInstance() const { return instance; }

  /**
   * @brief Get the window's presentation surface.
   * @return The presentation surface.
   */
  vk::raii::SurfaceKHR const &getSurface() const { return surface; }

private:
  // Declared in creation order: C++ destroys members in reverse declaration order, so the surface
  // goes before the debug messenger, which goes before the instance.
  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;

  void createInstance(std::string const &appName, bool enableValidation);
  void setupDebugMessenger();
  void createSurface(Window const &window);
};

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

  // Check if the required extensions are supported by the Vulkan implementation.
  auto extensionProperties = context.enumerateInstanceExtensionProperties();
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
