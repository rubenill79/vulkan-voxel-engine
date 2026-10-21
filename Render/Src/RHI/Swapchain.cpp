#include "RHI/Swapchain.hpp"

#include <format>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace rhi {

namespace {

logging::Channel const renderChannel{"render"};

} // namespace

/** The Vulkan objects of one swapchain: the swapchain, a view and a render-finished semaphore for each image. */
struct Swapchain::Images {
  // The views and semaphores are destroyed before the swapchain they belong to.
  vk::raii::SwapchainKHR swapchain{nullptr};
  std::vector<vk::raii::ImageView> views;
  std::vector<vk::raii::Semaphore> renderFinished;
};

Swapchain::Swapchain(Device &device, vk::SurfaceKHR surface) : device_(device), surface_(surface) {}

Swapchain::~Swapchain() { device_.waitIdle(); }

std::expected<std::unique_ptr<Swapchain>, std::string> Swapchain::create(Device &device, vk::SurfaceKHR surface, PresentPreference preference,
                                                                         std::uint32_t framebufferWidth, std::uint32_t framebufferHeight) {
  std::unique_ptr<Swapchain> swapchain(new Swapchain(device, surface));
  if (std::expected<void, std::string> built = swapchain->build(preference, framebufferWidth, framebufferHeight); !built) {
    return std::unexpected(std::move(built.error()));
  }
  return swapchain;
}

std::expected<void, std::string> Swapchain::build(PresentPreference preference, std::uint32_t framebufferWidth, std::uint32_t framebufferHeight) {
  try {
    vk::raii::PhysicalDevice &physical = device_.physical();
    vk::SurfaceCapabilitiesKHR const capabilities = physical.getSurfaceCapabilitiesKHR(surface_);
    std::vector<vk::SurfaceFormatKHR> const formats = physical.getSurfaceFormatsKHR(surface_);
    std::vector<vk::PresentModeKHR> const modes = physical.getSurfacePresentModesKHR(surface_);

    std::optional<vk::SurfaceFormatKHR> const format = chooseSurfaceFormat(formats);
    if (!format) {
      return std::unexpected("the surface lists no format");
    }
    vk::Extent2D const extent = chooseExtent(capabilities, framebufferWidth, framebufferHeight);
    if (extent.width == 0 || extent.height == 0) {
      return std::unexpected("the surface has no area");
    }
    vk::PresentModeKHR const mode = choosePresentMode(modes, preference);

    vk::SwapchainCreateInfoKHR info{
        .surface = surface_,
        .minImageCount = chooseImageCount(capabilities),
        .imageFormat = format->format,
        .imageColorSpace = format->colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst,
        .imageSharingMode = vk::SharingMode::eExclusive,
        .preTransform = capabilities.currentTransform,
        .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
        .presentMode = mode,
        .clipped = vk::True,
        .oldSwapchain = current_ ? *current_->swapchain : vk::SwapchainKHR{},
    };

    auto fresh = std::make_unique<Images>();
    fresh->swapchain = vk::raii::SwapchainKHR(device_.vulkan(), info);
    std::vector<vk::Image> const images = fresh->swapchain.getImages();
    std::vector<Target> targets;
    for (std::uint32_t i = 0; i < images.size(); ++i) {
      fresh->views.emplace_back(device_.vulkan(), vk::ImageViewCreateInfo{
                                                      .image = images[i],
                                                      .viewType = vk::ImageViewType::e2D,
                                                      .format = format->format,
                                                      .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor, .baseMipLevel = 0,
                                                                           .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1},
                                                  });
      fresh->renderFinished.emplace_back(device_.vulkan(), vk::SemaphoreCreateInfo{});
      targets.push_back(Target{i, images[i], *fresh->views.back(), *fresh->renderFinished.back()});
    }

    // The old swapchain, its views and semaphores go to the retirer: the frames in flight may still use them.
    if (current_) {
      device_.retirer().retireObject(std::move(current_));
    }
    current_ = std::move(fresh);
    targets_ = std::move(targets);
    extent_ = extent;
    format_ = *format;
    presentMode_ = mode;
    preference_ = preference;
    needsRecreate_ = false;
    ++generation_;
    logging::info(renderChannel, "swapchain {}: {}x{}, {} images, {}, {}", generation_, extent.width, extent.height, targets_.size(),
                  vk::to_string(format->format), vk::to_string(mode));
    return {};
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make the swapchain: {}", error.what()));
  }
}

SwapchainAction Swapchain::prepare(std::uint32_t framebufferWidth, std::uint32_t framebufferHeight, PresentPreference preference) {
  SwapchainAction action = swapchainAction(framebufferWidth, framebufferHeight, extent_, needsRecreate_ || preference != preference_);
  if (action == SwapchainAction::Recreate) {
    // The frames in flight use the old images; waiting is the simple and correct thing, and a resize is rare.
    device_.waitIdle();
    if (std::expected<void, std::string> built = build(preference, framebufferWidth, framebufferHeight); !built) {
      logging::error(renderChannel, "{}", built.error());
      needsRecreate_ = true;
      return SwapchainAction::Skip;
    }
    action = SwapchainAction::Proceed;
  }
  return action;
}

std::optional<Swapchain::Target> Swapchain::acquire(vk::Semaphore signal) {
  ENGINE_ASSERT(current_, "acquire() without a swapchain");
  try {
    // The result may be a success code that has to be read: HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS (Render/CMakeLists.txt).
    auto const [result, index] = current_->swapchain.acquireNextImage(UINT64_MAX, signal, nullptr);
    if (result == vk::Result::eErrorOutOfDateKHR) {
      needsRecreate_ = true;
      return std::nullopt;
    }
    if (result == vk::Result::eSuboptimalKHR) {
      needsRecreate_ = true; // the image is still good: this frame draws, the next one makes the swapchain again
    }
    return targets_[index];
  } catch (vk::OutOfDateKHRError const &) {
    needsRecreate_ = true;
    return std::nullopt;
  }
}

void Swapchain::present(Target const &target) {
  vk::SwapchainKHR const swapchain = *current_->swapchain;
  vk::Semaphore const wait = target.renderFinished;
  vk::PresentInfoKHR const info{
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &wait,
      .swapchainCount = 1,
      .pSwapchains = &swapchain,
      .pImageIndices = &target.index,
  };
  try {
    vk::Result const result = device_.queue().presentKHR(info);
    if (result == vk::Result::eErrorOutOfDateKHR || result == vk::Result::eSuboptimalKHR) {
      needsRecreate_ = true;
    }
  } catch (vk::OutOfDateKHRError const &) {
    needsRecreate_ = true;
  }
}

} // namespace rhi
