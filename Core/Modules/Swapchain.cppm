module;

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

export module Engine.Swapchain;

import Engine.Context;
import Engine.Device;
import Engine.Image;
import Engine.Window;

namespace {

vk::Format findSupportedFormat(Device const &device, std::vector<vk::Format> const &candidates, vk::ImageTiling tiling,
                               vk::FormatFeatureFlags features) {
  for (const auto format : candidates) {
    vk::FormatProperties props = device.getPhysicalDevice().getFormatProperties(format);

    if (tiling == vk::ImageTiling::eLinear && (props.linearTilingFeatures & features) == features) {
      return format;
    }
    if (tiling == vk::ImageTiling::eOptimal && (props.optimalTilingFeatures & features) == features) {
      return format;
    }
  }

  throw std::runtime_error("failed to find supported format!");
}

vk::Format findDepthFormat(Device const &device) {
  return findSupportedFormat(device,
                             {vk::Format::eD32Sfloat, vk::Format::eD32SfloatS8Uint, vk::Format::eD24UnormS8Uint},
                             vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits::eDepthStencilAttachment);
}

uint32_t chooseSwapMinImageCount(vk::SurfaceCapabilitiesKHR const &surfaceCapabilities) {
  auto minImageCount = std::max(3u, surfaceCapabilities.minImageCount);
  if ((0 < surfaceCapabilities.maxImageCount) && (surfaceCapabilities.maxImageCount < minImageCount)) {
    minImageCount = surfaceCapabilities.maxImageCount;
  }
  return minImageCount;
}

vk::SurfaceFormatKHR chooseSwapSurfaceFormat(std::vector<vk::SurfaceFormatKHR> const &availableFormats) {
  assert(!availableFormats.empty());
  const auto formatIt = std::ranges::find_if(availableFormats, [](const auto &format) {
    return format.format == vk::Format::eB8G8R8A8Srgb && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
  });
  return formatIt != availableFormats.end() ? *formatIt : availableFormats[0];
}

vk::PresentModeKHR chooseSwapPresentMode(std::vector<vk::PresentModeKHR> const &availablePresentModes) {
  assert(std::ranges::any_of(availablePresentModes,
                             [](auto presentMode) { return presentMode == vk::PresentModeKHR::eFifo; }));
  return std::ranges::any_of(availablePresentModes,
                             [](const vk::PresentModeKHR value) { return vk::PresentModeKHR::eMailbox == value; })
             ? vk::PresentModeKHR::eMailbox
             : vk::PresentModeKHR::eFifo;
}

vk::Extent2D chooseSwapExtent(vk::SurfaceCapabilitiesKHR const &capabilities, Window const &window) {
  if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
    return capabilities.currentExtent;
  }
  auto [width, height] = window.getFramebufferSize();

  return {std::clamp<uint32_t>(width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
          std::clamp<uint32_t>(height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height)};
}

} // namespace

/**
 * @brief The swap chain, its image views, and the multisampled color / depth attachments rendered
 * into before resolving to a swap chain image.
 *
 * Owns the attachments because they share the swap chain's extent and resize lifecycle.
 */
export class Swapchain {
public:
  /**
   * @brief Create the swap chain and its attachments.
   * @param device The device to create them on.
   * @param context The context providing the presentation surface.
   * @param window The window whose framebuffer size the swap chain matches.
   */
  Swapchain(Device const &device, Context const &context, Window const &window);

  /**
   * @brief Recreate the swap chain and its attachments, e.g. after a resize.
   *
   * Blocks while the window is minimized (zero-sized framebuffer). Does nothing if the window is
   * closed while waiting.
   * @param device The device to create them on.
   * @param context The context providing the presentation surface.
   * @param window The window whose framebuffer size the swap chain matches.
   */
  void recreate(Device const &device, Context const &context, Window const &window);

  /**
   * @brief Get the swap chain surface format (format and color space).
   * @return The surface format.
   */
  vk::SurfaceFormatKHR const &getSurfaceFormat() const { return swapChainSurfaceFormat; }

  /**
   * @brief Get the swap chain.
   * @return The swap chain.
   */
  vk::raii::SwapchainKHR const &getSwapChain() const { return swapChain; }

  /**
   * @brief Get the swap chain images.
   * @return The images, owned by the swap chain.
   */
  std::vector<vk::Image> const &getImages() const { return swapChainImages; }

  /**
   * @brief Get views of the swap chain images (same order as getImages()).
   * @return The image views.
   */
  std::vector<vk::raii::ImageView> const &getImageViews() const { return swapChainImageViews; }

  /**
   * @brief Get the extent of the swap chain images.
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getExtent() const { return swapChainExtent; }

  /**
   * @brief Get the depth attachment's format.
   * @return The depth format.
   */
  vk::Format getDepthFormat() const { return depthFormat; }

  /**
   * @brief Get the multisampled color attachment that gets resolved into the swap chain image.
   * @return The color attachment.
   */
  Image const &getColorImage() const { return colorImage; }

  /**
   * @brief Get the depth attachment.
   * @return The depth attachment.
   */
  Image const &getDepthImage() const { return depthImage; }

private:
  vk::raii::SwapchainKHR swapChain = nullptr;
  std::vector<vk::Image> swapChainImages;
  vk::SurfaceFormatKHR swapChainSurfaceFormat;
  vk::Extent2D swapChainExtent;
  std::vector<vk::raii::ImageView> swapChainImageViews;

  Image colorImage;
  Image depthImage;
  vk::Format depthFormat = vk::Format::eUndefined;

  void createSwapChain(Device const &device, Context const &context, Window const &window);
  void createImageViews(Device const &device);
  void createColorResources(Device const &device);
  void createDepthResources(Device const &device);
  void cleanupSwapChain();
};

Swapchain::Swapchain(Device const &device, Context const &context, Window const &window) {
  createSwapChain(device, context, window);
  createImageViews(device);
  createColorResources(device);
  createDepthResources(device);
}

void Swapchain::recreate(Device const &device, Context const &context, Window const &window) {
  int width = 0, height = 0;
  while ((width == 0 || height == 0) && !window.shouldClose()) {
    std::tie(width, height) = window.getFramebufferSize();
    Window::waitEvents();
  }
  if (window.shouldClose()) {
    return;
  }

  device.waitIdle();

  cleanupSwapChain();
  createSwapChain(device, context, window);
  createImageViews(device);
  createColorResources(device);
  createDepthResources(device);
}

void Swapchain::createSwapChain(Device const &device, Context const &context, Window const &window) {
  vk::raii::PhysicalDevice const &physicalDevice = device.getPhysicalDevice();
  vk::raii::SurfaceKHR const &surface = context.getSurface();

  vk::SurfaceCapabilitiesKHR surfaceCapabilities = physicalDevice.getSurfaceCapabilitiesKHR(*surface);
  swapChainExtent = chooseSwapExtent(surfaceCapabilities, window);
  uint32_t minImageCount = chooseSwapMinImageCount(surfaceCapabilities);

  std::vector<vk::SurfaceFormatKHR> availableFormats = physicalDevice.getSurfaceFormatsKHR(*surface);
  swapChainSurfaceFormat = chooseSwapSurfaceFormat(availableFormats);

  std::vector<vk::PresentModeKHR> availablePresentModes = physicalDevice.getSurfacePresentModesKHR(*surface);
  vk::PresentModeKHR presentMode = chooseSwapPresentMode(availablePresentModes);

  vk::SwapchainCreateInfoKHR swapChainCreateInfo{.surface = *surface,
                                                 .minImageCount = minImageCount,
                                                 .imageFormat = swapChainSurfaceFormat.format,
                                                 .imageColorSpace = swapChainSurfaceFormat.colorSpace,
                                                 .imageExtent = swapChainExtent,
                                                 .imageArrayLayers = 1,
                                                 .imageUsage = vk::ImageUsageFlagBits::eColorAttachment,
                                                 .imageSharingMode = vk::SharingMode::eExclusive,
                                                 .preTransform = surfaceCapabilities.currentTransform,
                                                 .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
                                                 .presentMode = presentMode,
                                                 .clipped = true};

  swapChain = vk::raii::SwapchainKHR(device.getDevice(), swapChainCreateInfo);
  swapChainImages = swapChain.getImages();
}

void Swapchain::createImageViews(Device const &device) {
  assert(swapChainImageViews.empty());

  swapChainImageViews.reserve(swapChainImages.size());
  for (auto &image : swapChainImages) {
    vk::ImageViewCreateInfo viewInfo{.image = image,
                                     .viewType = vk::ImageViewType::e2D,
                                     .format = swapChainSurfaceFormat.format,
                                     .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                          .baseMipLevel = 0,
                                                          .levelCount = 1,
                                                          .baseArrayLayer = 0,
                                                          .layerCount = 1}};
    swapChainImageViews.emplace_back(device.getDevice(), viewInfo);
  }
}

void Swapchain::createColorResources(Device const &device) {
  colorImage = Image(device, swapChainExtent.width, swapChainExtent.height, 1, device.getMsaaSamples(),
                     swapChainSurfaceFormat.format, vk::ImageTiling::eOptimal,
                     vk::ImageUsageFlagBits::eTransientAttachment | vk::ImageUsageFlagBits::eColorAttachment,
                     vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);
}

void Swapchain::createDepthResources(Device const &device) {
  depthFormat = findDepthFormat(device);

  depthImage = Image(device, swapChainExtent.width, swapChainExtent.height, 1, device.getMsaaSamples(), depthFormat,
                     vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eDepthStencilAttachment,
                     vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eDepth);
}

void Swapchain::cleanupSwapChain() {
  swapChainImageViews.clear();
  swapChain = nullptr;
}
