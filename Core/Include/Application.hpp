#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Device.hpp"
#include "Pipeline.hpp"
#include "Swapchain.hpp"
#include "Window.hpp"

class Application {
public:
  void run();

private:
  Window window;
  Device device;
  Swapchain swapchain;
  Pipeline pipeline;

  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;

  void initVulkan();
  void createInstance();
  void setupDebugMessenger();
  void createSurface();
  void mainLoop();

  std::vector<const char *> getRequiredInstanceExtensions();

  static VKAPI_ATTR vk::Bool32 VKAPI_CALL
  debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                vk::DebugUtilsMessageTypeFlagsEXT type,
                const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData,
                void *pUserData);
};
