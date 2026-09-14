#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Window.hpp"
#include "Device.hpp"

class Swapchain {
public:
  Swapchain() = default;
  explicit Swapchain(Device const &device, vk::raii::SurfaceKHR const &surface,
                     Window const &window);

private:
  vk::raii::SwapchainKHR swapChain = nullptr;
  std::vector<vk::Image> swapChainImages;
  vk::SurfaceFormatKHR swapChainSurfaceFormat;
  vk::Extent2D swapChainExtent;

  void createSwapChain(Device const &device,
                       vk::raii::SurfaceKHR const &surface,
                       Window const &window);

  static uint32_t chooseSwapMinImageCount(
      vk::SurfaceCapabilitiesKHR const &surfaceCapabilities);
  static vk::SurfaceFormatKHR chooseSwapSurfaceFormat(
      std::vector<vk::SurfaceFormatKHR> const &availableFormats);
  static vk::PresentModeKHR chooseSwapPresentMode(
      std::vector<vk::PresentModeKHR> const &availablePresentModes);
  vk::Extent2D chooseSwapExtent(vk::SurfaceCapabilitiesKHR const &capabilities,
                                Window const &window);
};
