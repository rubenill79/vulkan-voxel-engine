#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Device.hpp"
#include "Window.hpp"

class Swapchain {
public:
  Swapchain() = default;
  explicit Swapchain(Device const &device, vk::raii::SurfaceKHR const &surface,
                     Window const &window);

  void recreateSwapChain(Device const &device,
                         vk::raii::SurfaceKHR const &surface,
                         Window const &window);

  vk::SurfaceFormatKHR const &getSurfaceFormat() const {
    return swapChainSurfaceFormat;
  }
  vk::raii::SwapchainKHR const &getSwapChain() const { return swapChain; }
  std::vector<vk::Image> const &getImages() const { return swapChainImages; }
  std::vector<vk::raii::ImageView> const &getImageViews() const {
    return swapChainImageViews;
  }
  vk::Extent2D const &getExtent() const { return swapChainExtent; }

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
  vk::raii::ImageView createImageView(Device const &device,
                                      vk::Image const &image,
                                      vk::Format format);
  void cleanupSwapChain();

  static uint32_t chooseSwapMinImageCount(
      vk::SurfaceCapabilitiesKHR const &surfaceCapabilities);
  static vk::SurfaceFormatKHR chooseSwapSurfaceFormat(
      std::vector<vk::SurfaceFormatKHR> const &availableFormats);
  static vk::PresentModeKHR chooseSwapPresentMode(
      std::vector<vk::PresentModeKHR> const &availablePresentModes);
  vk::Extent2D chooseSwapExtent(vk::SurfaceCapabilitiesKHR const &capabilities,
                                Window const &window);
};
