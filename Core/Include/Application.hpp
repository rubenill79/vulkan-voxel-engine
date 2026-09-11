#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Window.hpp"

class Application {
public:
  void run();

private:
  Window window;

  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;

  void initVulkan();
  void createInstance();
  void setupDebugMessenger();
  std::vector<const char *> getRequiredInstanceExtensions();
  void mainLoop();

  static VKAPI_ATTR vk::Bool32 VKAPI_CALL
  debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                vk::DebugUtilsMessageTypeFlagsEXT type,
                const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData,
                void *pUserData);
};
