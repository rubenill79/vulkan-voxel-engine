#include "Swapchain.hpp"

Swapchain::Swapchain(Device const &device, vk::raii::SurfaceKHR const &surface,
                     Window const &window) {
  createSwapChain(device, surface, window);
  createImageViews(device);
}

void Swapchain::recreateSwapChain(Device const &device,
                                  vk::raii::SurfaceKHR const &surface,
                                  Window const &window) {
  int width = 0, height = 0;
  glfwGetFramebufferSize(window.handle(), &width, &height);
  while ((width == 0 || height == 0) &&
         !glfwWindowShouldClose(window.handle())) {
    glfwGetFramebufferSize(window.handle(), &width, &height);
    glfwWaitEvents();
  }
  if (glfwWindowShouldClose(window.handle())) {
    return;
  }

  device.getDevice().waitIdle();

  cleanupSwapChain();
  createSwapChain(device, surface, window);
  createImageViews(device);
}

void Swapchain::createSwapChain(Device const &device,
                                vk::raii::SurfaceKHR const &surface,
                                Window const &window) {
  vk::raii::PhysicalDevice const &physicalDevice = device.getPhysicalDevice();

  vk::SurfaceCapabilitiesKHR surfaceCapabilities =
      physicalDevice.getSurfaceCapabilitiesKHR(*surface);
  swapChainExtent = chooseSwapExtent(surfaceCapabilities, window);
  uint32_t minImageCount = chooseSwapMinImageCount(surfaceCapabilities);

  std::vector<vk::SurfaceFormatKHR> availableFormats =
      physicalDevice.getSurfaceFormatsKHR(*surface);
  swapChainSurfaceFormat = chooseSwapSurfaceFormat(availableFormats);

  std::vector<vk::PresentModeKHR> availablePresentModes =
      physicalDevice.getSurfacePresentModesKHR(*surface);
  vk::PresentModeKHR presentMode = chooseSwapPresentMode(availablePresentModes);

  vk::SwapchainCreateInfoKHR swapChainCreateInfo{
      .surface = *surface,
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
    swapChainImageViews.emplace_back(
        createImageView(device, image, swapChainSurfaceFormat.format));
  }
}

vk::raii::ImageView Swapchain::createImageView(Device const &device,
                                               vk::Image const &image,
                                               vk::Format format) {
  vk::ImageViewCreateInfo viewInfo{
      .image = image,
      .viewType = vk::ImageViewType::e2D,
      .format = format,
      .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                           .baseMipLevel = 0,
                           .levelCount = 1,
                           .baseArrayLayer = 0,
                           .layerCount = 1}};
  return vk::raii::ImageView(device.getDevice(), viewInfo);
}

void Swapchain::cleanupSwapChain() {
  swapChainImageViews.clear();
  swapChain = nullptr;
}

uint32_t Swapchain::chooseSwapMinImageCount(
    vk::SurfaceCapabilitiesKHR const &surfaceCapabilities) {
  auto minImageCount = std::max(3u, surfaceCapabilities.minImageCount);
  if ((0 < surfaceCapabilities.maxImageCount) &&
      (surfaceCapabilities.maxImageCount < minImageCount)) {
    minImageCount = surfaceCapabilities.maxImageCount;
  }
  return minImageCount;
}

vk::SurfaceFormatKHR Swapchain::chooseSwapSurfaceFormat(
    std::vector<vk::SurfaceFormatKHR> const &availableFormats) {
  assert(!availableFormats.empty());
  const auto formatIt =
      std::ranges::find_if(availableFormats, [](const auto &format) {
        return format.format == vk::Format::eB8G8R8A8Srgb &&
               format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
      });
  return formatIt != availableFormats.end() ? *formatIt : availableFormats[0];
}

vk::PresentModeKHR Swapchain::chooseSwapPresentMode(
    std::vector<vk::PresentModeKHR> const &availablePresentModes) {
  assert(std::ranges::any_of(availablePresentModes, [](auto presentMode) {
    return presentMode == vk::PresentModeKHR::eFifo;
  }));
  return std::ranges::any_of(availablePresentModes,
                             [](const vk::PresentModeKHR value) {
                               return vk::PresentModeKHR::eMailbox == value;
                             })
             ? vk::PresentModeKHR::eMailbox
             : vk::PresentModeKHR::eFifo;
}

vk::Extent2D
Swapchain::chooseSwapExtent(vk::SurfaceCapabilitiesKHR const &capabilities,
                            Window const &window) {
  if (capabilities.currentExtent.width !=
      std::numeric_limits<uint32_t>::max()) {
    return capabilities.currentExtent;
  }
  int width, height;
  glfwGetFramebufferSize(window.handle(), &width, &height);

  return {std::clamp<uint32_t>(width, capabilities.minImageExtent.width,
                               capabilities.maxImageExtent.width),
          std::clamp<uint32_t>(height, capabilities.minImageExtent.height,
                               capabilities.maxImageExtent.height)};
}
