#pragma once

#include <cstdint>

#include <vulkan/vulkan_raii.hpp>

/**
 * @file
 * Image layout transitions with synchronization2, from a table of what work in each layout touches. Deliberately conservative
 * (one stage set per layout, not per use): the render graph of a later phase will say exactly what each pass reads and writes.
 */
namespace rhi {

/** @brief The pipeline stages and memory accesses that work in a layout is made of. */
struct SyncScope {
  vk::PipelineStageFlags2 stage;
  vk::AccessFlags2 access;

  friend bool operator==(SyncScope const &, SyncScope const &) noexcept = default;
};

/**
 * @brief What a transition out of (`source`) or into (`!source`) a layout has to wait for or to make visible to. `Undefined` as a
 * source waits for everything and makes nothing visible (the contents are discarded); `PresentSrcKHR` as a destination is
 * nothing, since the semaphore the presentation waits on does the rest.
 */
SyncScope scopeOf(vk::ImageLayout layout, bool source) noexcept;

/**
 * @brief The barrier of a transition of every mip level and layer of `image`'s `aspect` from one layout to another: the scopes of
 * `scopeOf` for the two layouts, no change of queue family. Pure, so that a test can read each field.
 */
vk::ImageMemoryBarrier2 imageBarrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                     vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor) noexcept;

/** @brief Record `imageBarrier(...)`. */
void transitionImage(vk::raii::CommandBuffer &commands, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                     vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor);

} // namespace rhi
