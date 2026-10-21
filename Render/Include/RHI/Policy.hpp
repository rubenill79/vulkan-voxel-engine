#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>

#include <vulkan/vulkan.hpp>

/**
 * @file
 * The decisions of the frame loop and the swapchain that need no GPU: which frame to wait for, which slot a frame uses, which
 * present mode, surface format, extent and image count, and what to do about a framebuffer that changed. Small pure functions
 * (Docs/adr/009-graphics-foundation.md, sections D and G), so that a test can try every edge and a mutation of one shows.
 */
namespace rhi {

/** @brief How many frames the CPU may get ahead of the GPU, at most (the cvar `render.frames_in_flight` is 1 to 3). */
inline constexpr std::uint32_t maxFramesInFlight = 3;

/**
 * @brief The frame whose completion has to be seen before frame `frame` may reuse its slot's command pool and per-frame memory.
 * Frames are numbered from 1; the timeline semaphore holds the number of the last frame the GPU finished. 0 means nothing to
 * wait for (the first `framesInFlight` frames).
 */
constexpr std::uint64_t framesToWaitFor(std::uint64_t frame, std::uint32_t framesInFlight) noexcept {
  return frame > framesInFlight ? frame - framesInFlight : 0;
}

/** @brief The slot (0 to `framesInFlight - 1`) of a frame's per-frame resources: frames 1, 2, 3, 4 with two slots use 0, 1, 0, 1. */
constexpr std::uint32_t slotOf(std::uint64_t frame, std::uint32_t framesInFlight) noexcept {
  return static_cast<std::uint32_t>((frame + framesInFlight - 1) % framesInFlight);
}

/** @brief What the player may ask of the swapchain, as the cvar `render.present_mode` spells it. */
enum class PresentPreference : std::uint8_t {
  /** Wait for the display's refresh: no tearing, every driver has it. */
  Fifo,
  /** Present the newest image at the refresh and drop the older: no tearing, the lowest latency that does not tear. */
  Mailbox,
  /** Present at once: tearing, no waiting. */
  Immediate,
};

/** @brief The mode asked for if the surface offers it, otherwise `Fifo`, which every surface offers. */
constexpr vk::PresentModeKHR choosePresentMode(std::span<vk::PresentModeKHR const> available, PresentPreference preferred) noexcept {
  vk::PresentModeKHR wanted = vk::PresentModeKHR::eFifo;
  if (preferred == PresentPreference::Mailbox) {
    wanted = vk::PresentModeKHR::eMailbox;
  } else if (preferred == PresentPreference::Immediate) {
    wanted = vk::PresentModeKHR::eImmediate;
  }
  return std::ranges::find(available, wanted) != available.end() ? wanted : vk::PresentModeKHR::eFifo;
}

/**
 * @brief An 8-bit sRGB format first (blue-red-green-alpha, then red-green-blue-alpha, both in the sRGB color space), else the first
 * the surface lists, else nothing (a surface that lists no format cannot be drawn to).
 */
inline std::optional<vk::SurfaceFormatKHR> chooseSurfaceFormat(std::span<vk::SurfaceFormatKHR const> available) noexcept {
  for (vk::Format const wanted : {vk::Format::eB8G8R8A8Srgb, vk::Format::eR8G8B8A8Srgb}) {
    for (vk::SurfaceFormatKHR const &format : available) {
      if (format.format == wanted && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
        return format;
      }
    }
  }
  if (!available.empty()) {
    return available.front();
  }
  return std::nullopt;
}

/**
 * @brief The size of the swapchain's images: the surface's own when it says (`currentExtent` is not the all-ones marker), else
 * the framebuffer's size held between the surface's limits.
 */
constexpr vk::Extent2D chooseExtent(vk::SurfaceCapabilitiesKHR const &capabilities, std::uint32_t framebufferWidth,
                                    std::uint32_t framebufferHeight) noexcept {
  if (capabilities.currentExtent.width != ~std::uint32_t{0}) {
    return capabilities.currentExtent;
  }
  return {std::clamp(framebufferWidth, capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
          std::clamp(framebufferHeight, capabilities.minImageExtent.height, capabilities.maxImageExtent.height)};
}

/** @brief One more image than the minimum (so the application is not made to wait for the driver), within the maximum (0 is none). */
constexpr std::uint32_t chooseImageCount(vk::SurfaceCapabilitiesKHR const &capabilities) noexcept {
  std::uint32_t count = capabilities.minImageCount + 1;
  if (capabilities.maxImageCount != 0 && count > capabilities.maxImageCount) {
    count = capabilities.maxImageCount;
  }
  return count;
}

/** @brief What to do with the swapchain before drawing a frame. */
enum class SwapchainAction : std::uint8_t {
  /** The window has no area (minimized): draw nothing, and do not consume a frame. */
  Skip,
  /** Make the swapchain again: the window changed size, or the presentation engine said the images are out of date. */
  Recreate,
  /** Draw with what there is. */
  Proceed,
};

/**
 * @param framebufferWidth, framebufferHeight The window's framebuffer now.
 * @param extent The swapchain images' size.
 * @param needsRecreate The last acquire or present said out of date or suboptimal.
 */
constexpr SwapchainAction swapchainAction(std::uint32_t framebufferWidth, std::uint32_t framebufferHeight, vk::Extent2D extent,
                                          bool needsRecreate) noexcept {
  if (framebufferWidth == 0 || framebufferHeight == 0) {
    return SwapchainAction::Skip;
  }
  if (needsRecreate || framebufferWidth != extent.width || framebufferHeight != extent.height) {
    return SwapchainAction::Recreate;
  }
  return SwapchainAction::Proceed;
}

} // namespace rhi
