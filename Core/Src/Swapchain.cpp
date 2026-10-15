#include "Engine/Swapchain.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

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
  // The shaders give linear light and the hardware turns it into sRGB when it writes (nothing in them applies a gamma curve), so the format has to be an sRGB one: blue first
  // if there is one, red first if not; only if the surface has neither does the first it offers do, and the picture is then too dark.
  for (vk::Format wanted : {vk::Format::eB8G8R8A8Srgb, vk::Format::eR8G8B8A8Srgb}) {
    const auto formatIt = std::ranges::find_if(availableFormats, [wanted](const auto &format) {
      return format.format == wanted && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
    });
    if (formatIt != availableFormats.end()) {
      return *formatIt;
    }
  }
  return availableFormats[0];
}

// The HDR format: 16-bit float, linear, in the extended sRGB color space (scRGB: the sRGB primaries, 1.0 is 80 nits, values above 1 and below 0 allowed). It is what
// Windows' compositor takes for HDR from a game; the surface lists it (with the instance's VK_EXT_swapchain_colorspace) when the display can.
std::optional<vk::SurfaceFormatKHR> chooseHdrSurfaceFormat(std::vector<vk::SurfaceFormatKHR> const &availableFormats) {
  auto const formatIt = std::ranges::find_if(availableFormats, [](auto const &format) {
    return format.format == vk::Format::eR16G16B16A16Sfloat && format.colorSpace == vk::ColorSpaceKHR::eExtendedSrgbLinearEXT;
  });
  if (formatIt != availableFormats.end()) {
    return *formatIt;
  }
  return std::nullopt;
}

vk::PresentModeKHR chooseSwapPresentMode(std::vector<vk::PresentModeKHR> const &availablePresentModes,
                                         vk::PresentModeKHR preferred) {
  assert(std::ranges::any_of(availablePresentModes,
                             [](auto presentMode) { return presentMode == vk::PresentModeKHR::eFifo; }));
  auto supported = [&](vk::PresentModeKHR mode) { return std::ranges::contains(availablePresentModes, mode); };
  if (supported(preferred)) {
    return preferred;
  }
  return supported(vk::PresentModeKHR::eMailbox) ? vk::PresentModeKHR::eMailbox : vk::PresentModeKHR::eFifo;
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

void Swapchain::setKeepSceneImage(Device const &device, bool keep) {
  if (keepSceneImage == keep) {
    return;
  }
  keepSceneImage = keep;
  createColorResources(device);
  createDepthResources(device);
}

void Swapchain::setRenderScale(Device const &device, float scale) {
  renderScale = std::clamp(scale, 0.25f, 1.0f);
  updateRenderExtent();
  createColorResources(device);
  createDepthResources(device);
}

// The extent the scene is drawn in, from the swap chain's and the scale (the window's own size when the scale is 1, or the images can't be blitted to).
void Swapchain::updateRenderExtent() {
  float const scale = scalingSupported ? renderScale : 1.0f;
  renderExtent = scale >= 0.999f ? swapChainExtent
                                 : vk::Extent2D{std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(swapChainExtent.width) * scale))),
                                                std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(swapChainExtent.height) * scale)))};
}

Swapchain::Swapchain(Device const &device, Context const &context, Window const &window) {
  createSwapChain(device, context, window);
  createImageViews(device);
  createColorResources(device);
  createDepthResources(device);
}

void Swapchain::recreate(Device const &device, Context const &context, Window const &window) {
  // Only a window with no size (minimized) is waited on until it has one; any other doesn't wait for anything.
  int width = 0, height = 0;
  std::tie(width, height) = window.getFramebufferSize();
  while ((width == 0 || height == 0) && !window.shouldClose()) {
    Window::waitEvents();
    std::tie(width, height) = window.getFramebufferSize();
  }
  if (window.shouldClose()) {
    return;
  }

  device.waitIdle();

  // The image views belong to the old swap chain's images. The old swap chain itself stays until the new one exists, and is
  // handed to it (see createSwapChain()): that is how the driver is told this is the same swap chain changing, e.g. to
  // another present mode or size.
  swapChainImageViews.clear();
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
  // The scene can be drawn smaller than the window if the swap chain images can be blitted to, and the picture's format blitted from and to.
  vk::FormatProperties const formatProperties = physicalDevice.getFormatProperties(chooseSwapSurfaceFormat(physicalDevice.getSurfaceFormatsKHR(*surface)).format);
  scalingSupported = (surfaceCapabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eTransferDst) &&
                     (formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eBlitDst) &&
                     (formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eBlitSrc) &&
                     (formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImageFilterLinear);
  updateRenderExtent();
  uint32_t minImageCount = chooseSwapMinImageCount(surfaceCapabilities);

  std::vector<vk::SurfaceFormatKHR> availableFormats = physicalDevice.getSurfaceFormatsKHR(*surface);
  vk::SurfaceFormatKHR const sdrFormat = chooseSwapSurfaceFormat(availableFormats);
  uiFormat = sdrFormat.format;
  // The HDR mode: a float swap chain in scRGB, and the scene drawn in a float format of its own (the same one: its values are linear light, as the shaders make them).
  std::optional<vk::SurfaceFormatKHR> const hdrFormat = chooseHdrSurfaceFormat(availableFormats);
  vk::FormatFeatureFlags const hdrNeeds = vk::FormatFeatureFlagBits::eColorAttachment | vk::FormatFeatureFlagBits::eColorAttachmentBlend |
                                          vk::FormatFeatureFlagBits::eSampledImage | vk::FormatFeatureFlagBits::eSampledImageFilterLinear |
                                          vk::FormatFeatureFlagBits::eTransferSrc;
  hdrSupported = hdrFormat.has_value() && (physicalDevice.getFormatProperties(vk::Format::eR16G16B16A16Sfloat).optimalTilingFeatures & hdrNeeds) == hdrNeeds;
  hdrActive = hdrRequested && hdrSupported;
  swapChainSurfaceFormat = hdrActive ? *hdrFormat : sdrFormat;
  sceneFormat = hdrActive ? vk::Format::eR16G16B16A16Sfloat : sdrFormat.format;

  availablePresentModes = physicalDevice.getSurfacePresentModesKHR(*surface);
  presentMode = chooseSwapPresentMode(availablePresentModes, preferredPresentMode);

  vk::SwapchainCreateInfoKHR swapChainCreateInfo{.surface = *surface,
                                                 .minImageCount = minImageCount,
                                                 .imageFormat = swapChainSurfaceFormat.format,
                                                 .imageColorSpace = swapChainSurfaceFormat.colorSpace,
                                                 .imageExtent = swapChainExtent,
                                                 .imageArrayLayers = 1,
                                                 // (Also copied from, when the surface allows it: for pictures of the game, see Renderer::requestScreenshot(); and
                                                 // blitted to, when the scene is drawn smaller than the window.)
                                                 .imageUsage = vk::ImageUsageFlagBits::eColorAttachment |
                                                               (surfaceCapabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eTransferSrc) |
                                                               (scalingSupported ? vk::ImageUsageFlags(vk::ImageUsageFlagBits::eTransferDst) : vk::ImageUsageFlags{}),
                                                 .imageSharingMode = vk::SharingMode::eExclusive,
                                                 .preTransform = surfaceCapabilities.currentTransform,
                                                 .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
                                                 .presentMode = presentMode,
                                                 .clipped = true,
                                                 .oldSwapchain = *swapChain}; // null the first time

  // Assigning the new swap chain destroys the old one, now that the new one has been made from it.
  swapChain = vk::raii::SwapchainKHR(device.getDevice(), swapChainCreateInfo);
  swapChainImages = swapChain.getImages();
  std::cout << "Swap chain: " << swapChainImages.size() << " images of " << swapChainExtent.width << "x"
            << swapChainExtent.height << ", present mode " << vk::to_string(presentMode) << " (asked for "
            << vk::to_string(preferredPresentMode) << "), " << vk::to_string(swapChainSurfaceFormat.format) << " in "
            << vk::to_string(swapChainSurfaceFormat.colorSpace) << (hdrActive ? " (HDR)" : "") << std::endl;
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
  colorImage = Image(device, renderExtent.width, renderExtent.height, 1, device.getMsaaSamples(),
                     sceneFormat, vk::ImageTiling::eOptimal,
                     vk::ImageUsageFlagBits::eTransientAttachment | vk::ImageUsageFlagBits::eColorAttachment,
                     vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);
  // The HDR mode's pictures of the window's size: what the upscalers make, and the menus.
  if (hdrActive) {
    outputImage = Image(device, swapChainExtent.width, swapChainExtent.height, 1, vk::SampleCountFlagBits::e1, vk::Format::eR16G16B16A16Sfloat,
                        vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                        vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);
    uiImage = Image(device, swapChainExtent.width, swapChainExtent.height, 1, vk::SampleCountFlagBits::e1, uiFormat, vk::ImageTiling::eOptimal,
                    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                    vk::ImageAspectFlagBits::eColor);
  } else {
    outputImage = Image();
    uiImage = Image();
  }
  // Drawn smaller than the window, the scene is resolved into a picture of its own, which is then stretched into the swap chain image. (In the HDR mode it always is.)
  if (hasSceneImage()) {
    // (Also sampled, by the upscaler, through a view in the format without the sRGB curve: the image can be viewed as that other format.)
    sceneImage = Image(device, renderExtent.width, renderExtent.height, 1, vk::SampleCountFlagBits::e1, sceneFormat,
                       vk::ImageTiling::eOptimal,
                       vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled,
                       vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor, 1, vk::ImageViewType::e2D,
                       vk::ImageCreateFlagBits::eMutableFormat);
    vk::Format gamma = sceneFormat;
    if (gamma == vk::Format::eB8G8R8A8Srgb) {
      gamma = vk::Format::eB8G8R8A8Unorm;
    } else if (gamma == vk::Format::eR8G8B8A8Srgb) {
      gamma = vk::Format::eR8G8B8A8Unorm;
    }
    sceneGammaFormat = gamma;
    sceneGammaView = vk::raii::ImageView(device.getDevice(), vk::ImageViewCreateInfo{.image = sceneImage.getImage(),
                                                                                   .viewType = vk::ImageViewType::e2D,
                                                                                   .format = gamma,
                                                                                   .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                                                                        .baseMipLevel = 0,
                                                                                                        .levelCount = 1,
                                                                                                        .baseArrayLayer = 0,
                                                                                                        .layerCount = 1}});
  } else {
    sceneImage = Image();
    sceneGammaView = nullptr;
  }
}

void Swapchain::createDepthResources(Device const &device) {
  depthFormat = findDepthFormat(device);

  depthImage = Image(device, renderExtent.width, renderExtent.height, 1, device.getMsaaSamples(), depthFormat,
                     vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eDepthStencilAttachment,
                     vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eDepth);

  // The depth the scene pass resolves the multisampled one into, so that a compute shader can read it (occlusion
  // culling looks at what was drawn).
  resolvedDepthImage = Image(device, renderExtent.width, renderExtent.height, 1, vk::SampleCountFlagBits::e1,
                             depthFormat, vk::ImageTiling::eOptimal,
                             vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
                             vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eDepth);
}
