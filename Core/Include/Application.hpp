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

  vk::raii::PhysicalDevice physicalDevice = nullptr;

  void initVulkan();
  void createInstance();
  void setupDebugMessenger();
  void pickPhysicalDevice();
  void mainLoop();

  std::vector<const char *> getRequiredInstanceExtensions();
  bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice);

  static VKAPI_ATTR vk::Bool32 VKAPI_CALL
  debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                vk::DebugUtilsMessageTypeFlagsEXT type,
                const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData,
                void *pUserData);
};
