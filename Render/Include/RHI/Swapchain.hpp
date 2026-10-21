#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"
#include "RHI/Policy.hpp"

/**
 * @file
 * The swapchain of a window's surface, and what to do when the window changes under it (Docs/adr/009-graphics-foundation.md,
 * section D). The decisions are `Policy.hpp`'s; this file applies them.
 */
namespace rhi {

class Swapchain {
public:
  /** @brief One image to draw to this frame. */
  struct Target {
    std::uint32_t index = 0;
    vk::Image image{};
    vk::ImageView view{};
    /** The binary semaphore the submit signals and the presentation waits on: one for each image, since the presentation engine may hold it long after the frame is done. */
    vk::Semaphore renderFinished{};
  };

  /**
   * @param surface The window's surface, the one the device was made for.
   * @param framebuffer The window's framebuffer size now.
   */
  static std::expected<std::unique_ptr<Swapchain>, std::string> create(Device &device, vk::SurfaceKHR surface, PresentPreference preference,
                                                                       std::uint32_t framebufferWidth, std::uint32_t framebufferHeight);

  ~Swapchain();
  Swapchain(Swapchain const &) = delete;
  Swapchain &operator=(Swapchain const &) = delete;

  /**
   * @brief Decide what to do before a frame, and do it: `Skip` when the window has no area (no frame is begun), otherwise
   * `Proceed`, after making the swapchain again if the framebuffer's size or the preference changed or the last acquire or
   * present said it was out of date. The old swapchain goes to the retirer. A failed recreation is logged and is a `Skip`.
   */
  SwapchainAction prepare(std::uint32_t framebufferWidth, std::uint32_t framebufferHeight, PresentPreference preference);

  /**
   * @brief Take the next image, with `signal` (a binary semaphore) signalled when it is ready. Nothing if the swapchain is out of
   * date: the caller skips the frame, and `prepare` makes it again at the next one.
   */
  std::optional<Target> acquire(vk::Semaphore signal);

  /** @brief Show the image once `target.renderFinished` is signalled. An out-of-date or suboptimal result is kept for `prepare`. */
  void present(Target const &target);

  vk::Extent2D extent() const noexcept { return extent_; }
  vk::Format format() const noexcept { return format_.format; }
  vk::PresentModeKHR presentMode() const noexcept { return presentMode_; }
  std::uint32_t imageCount() const noexcept { return static_cast<std::uint32_t>(targets_.size()); }
  /** @brief How many times it was made, the first included. */
  std::uint64_t generation() const noexcept { return generation_; }

private:
  struct Images;

  Swapchain(Device &device, vk::SurfaceKHR surface);
  std::expected<void, std::string> build(PresentPreference preference, std::uint32_t framebufferWidth, std::uint32_t framebufferHeight);

  Device &device_;
  vk::SurfaceKHR surface_;
  vk::Extent2D extent_{};
  vk::SurfaceFormatKHR format_{};
  vk::PresentModeKHR presentMode_ = vk::PresentModeKHR::eFifo;
  PresentPreference preference_ = PresentPreference::Fifo;
  bool needsRecreate_ = false;
  std::uint64_t generation_ = 0;

  // Everything that belongs to one swapchain, so that the old one is retired as a whole.
  std::unique_ptr<Images> current_;
  std::vector<Target> targets_;
};

} // namespace rhi
