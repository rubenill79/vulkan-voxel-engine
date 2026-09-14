#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Device.hpp"
#include "Window.hpp"

class Swapchain {
public:
  Swapchain() = default;
  explicit Swapchain(Device const &device, vk::raii::SurfaceKHR const &surface,
                     Window const &window);

  vk::SurfaceFormatKHR const &getSurfaceFormat() const {
    return swapChainSurfaceFormat;
  }

private:
  vk::raii::SwapchainKHR swapChain = nullptr;
  std::vector<vk::Image> swapChainImages;
  vk::SurfaceFormatKHR swapChainSurfaceFormat;
  vk::Extent2D swapChainExtent;
  std::vector<vk::raii::ImageView> swapChainImageViews;

  void createSwapChain(Device const &device,
                       vk::raii::SurfaceKHR const &surface,
                       Window const &window);
  void createImageViews(Device const &device);

  static uint32_t chooseSwapMinImageCount(
      vk::SurfaceCapabilitiesKHR const &surfaceCapabilities);
  static vk::SurfaceFormatKHR chooseSwapSurfaceFormat(
      std::vector<vk::SurfaceFormatKHR> const &availableFormats);
  static vk::PresentModeKHR chooseSwapPresentMode(
      std::vector<vk::PresentModeKHR> const &availablePresentModes);
  vk::Extent2D chooseSwapExtent(vk::SurfaceCapabilitiesKHR const &capabilities,
                                Window const &window);
};
