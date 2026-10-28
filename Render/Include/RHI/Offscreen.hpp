#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"
#include "RHI/Resources.hpp"

/**
 * @file
 * A colour image that is drawn to like the swapchain's and read back by the CPU: the tests of the renderer that need no window and
 * no presentation (Docs/adr/009-graphics-foundation.md, section G), and the target of a headless render later.
 */
namespace rhi {

class OffscreenTarget {
public:
  /** @param format An 8-bit format with four channels; its pixels are read back as bytes. */
  static std::expected<OffscreenTarget, std::string> create(Device &device, vk::Extent2D extent,
                                                            vk::Format format = vk::Format::eR8G8B8A8Unorm);

  OffscreenTarget(OffscreenTarget &&) noexcept = default;
  OffscreenTarget &operator=(OffscreenTarget &&) noexcept = default;

  vk::Extent2D extent() const noexcept { return color_.extent(); }
  vk::Format format() const noexcept { return color_.format(); }
  Image const &color() const noexcept { return color_; }

  /** @brief Begin dynamic rendering into the image, clearing it to `clear`. The image is moved to the attachment layout from whatever it held. */
  void beginRendering(vk::raii::CommandBuffer &commands, std::array<float, 4> clear = {0.0f, 0.0f, 0.0f, 1.0f});
  void endRendering(vk::raii::CommandBuffer &commands);

  /** @brief Copy the image into the readback buffer, after `endRendering`. */
  void recordReadback(vk::raii::CommandBuffer &commands);

  /**
   * @brief Copy the image into the readback buffer when something else (a render graph that imported the image and leaves it in
   * `TransferSrc`) has already put it in `eTransferSrcOptimal`: no transition, and the host barrier of `recordReadback`.
   */
  void recordCopyOut(vk::raii::CommandBuffer &commands);

  /**
   * @brief The pixels, row by row from the top, four bytes each, once the frame that recorded `recordReadback` has completed
   * (`FrameLoop::waitIdle`, or the timeline having reached it).
   */
  std::span<std::uint8_t const> pixels() const;

private:
  OffscreenTarget(Image color, Buffer readback) : color_(std::move(color)), readback_(std::move(readback)) {}

  Image color_;
  Buffer readback_;
  vk::ImageLayout layout_ = vk::ImageLayout::eUndefined;
};

} // namespace rhi
