#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Device.hpp"
#include "Swapchain.hpp"
#include "Window.hpp"

class Application {
public:
  void run();

private:
  Window window;
  Device device;
  Swapchain swapchain;

  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline graphicsPipeline = nullptr;

  void initVulkan();
  void createInstance();
  void setupDebugMessenger();
  void createSurface();
  void createGraphicsPipeline();
  void mainLoop();

  std::vector<const char *> getRequiredInstanceExtensions();

  [[nodiscard]] vk::raii::ShaderModule
  createShaderModule(const std::vector<char> &code) const;

  static std::vector<char> readFile(const std::string &filename);

  static VKAPI_ATTR vk::Bool32 VKAPI_CALL
  debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                vk::DebugUtilsMessageTypeFlagsEXT type,
                const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData,
                void *pUserData);
};
