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
  // Declared in creation order: C++ destroys members in reverse declaration
  // order, and that reverse order must match the dependency chain (image
  // views before swap chain, swap chain before surface, surface before
  // instance, everything device-allocated before device, device before
  // instance) or teardown hits use-after-free/validation errors.
  Window window;

  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;

  Device device;
  Swapchain swapchain;
  Pipeline pipeline;

  std::vector<vk::raii::Semaphore> presentCompleteSemaphores;
  std::vector<vk::raii::Semaphore> renderFinishedSemaphores;
  std::vector<vk::raii::Fence> inFlightFences;
  uint32_t frameIndex = 0;

  void initVulkan();
  void createInstance();
  void setupDebugMessenger();
  void createSurface();
  void createSyncObjects();
  void mainLoop();
  void drawFrame();
  void updateUniformBuffer(uint32_t currentImage);
  void recordCommandBuffer(uint32_t imageIndex);
  void transition_image_layout(vk::Image image, vk::ImageLayout old_layout,
                               vk::ImageLayout new_layout,
                               vk::AccessFlags2 src_access_mask,
                               vk::AccessFlags2 dst_access_mask,
                               vk::PipelineStageFlags2 src_stage_mask,
                               vk::PipelineStageFlags2 dst_stage_mask,
                               vk::ImageAspectFlags image_aspect_flags);

  std::vector<const char *> getRequiredInstanceExtensions();

  static VKAPI_ATTR vk::Bool32 VKAPI_CALL
  debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                vk::DebugUtilsMessageTypeFlagsEXT type,
                const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData,
                void *pUserData);
};
