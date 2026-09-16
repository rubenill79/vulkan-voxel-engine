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
  vk::Format const &getDepthFormat() const { return depthFormat; }
  vk::raii::Image const &getColorImage() const { return colorImage; }
  vk::raii::ImageView const &getColorImageView() const {
    return colorImageView;
  }
  vk::raii::Image const &getDepthImage() const { return depthImage; }
  vk::raii::ImageView const &getDepthImageView() const {
    return depthImageView;
  }

private:
  vk::raii::SwapchainKHR swapChain = nullptr;
  std::vector<vk::Image> swapChainImages;
  vk::SurfaceFormatKHR swapChainSurfaceFormat;
  vk::Extent2D swapChainExtent;
  std::vector<vk::raii::ImageView> swapChainImageViews;

  vk::raii::Image colorImage = nullptr;
  vk::raii::DeviceMemory colorImageMemory = nullptr;
  vk::raii::ImageView colorImageView = nullptr;

  vk::raii::Image depthImage = nullptr;
  vk::raii::DeviceMemory depthImageMemory = nullptr;
  vk::raii::ImageView depthImageView = nullptr;
  vk::Format depthFormat = vk::Format::eUndefined;

  void createSwapChain(Device const &device,
                       vk::raii::SurfaceKHR const &surface,
                       Window const &window);
  void createImageViews(Device const &device);
  vk::raii::ImageView createImageView(Device const &device,
                                      vk::Image const &image, vk::Format format,
                                      vk::ImageAspectFlags aspectFlags,
                                      uint32_t mipLevels);
  void createColorResources(Device const &device);
  void createDepthResources(Device const &device);
  vk::Format findSupportedFormat(Device const &device,
                                 std::vector<vk::Format> const &candidates,
                                 vk::ImageTiling tiling,
                                 vk::FormatFeatureFlags features);
  vk::Format findDepthFormat(Device const &device);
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
