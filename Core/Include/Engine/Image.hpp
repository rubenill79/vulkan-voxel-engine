#pragma once

#include <cstdint>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"

/**
 * @brief A 2D Vulkan image (optionally with several array layers), its backing device memory, and a
 * full-range view of it.
 */
class Image {
public:
  Image() = default;

  /**
   * @brief Create an image, allocate/bind memory for it, and create a view over all its mip levels and
   * array layers.
   * @param device The device to create the image on.
   * @param width The image width, in pixels.
   * @param height The image height, in pixels.
   * @param mipLevels The number of mip levels.
   * @param numSamples The sample count.
   * @param format The pixel format.
   * @param tiling The image tiling.
   * @param usage How the image will be used.
   * @param properties The memory properties the backing memory must have.
   * @param aspectFlags Which aspects (color/depth) the view covers.
   * @param arrayLayers The number of array layers.
   * @param viewType The view's type; e2DArray for an image a shader samples as a texture array, even if it has
   * a single layer, eCube for one with six layers (the faces) that is sampled by a direction.
   * @param flags How the image may be used besides its usage: eCubeCompatible for a cube map.
   */
  Image(Device const &device, uint32_t width, uint32_t height, uint32_t mipLevels, vk::SampleCountFlagBits numSamples,
        vk::Format format, vk::ImageTiling tiling, vk::ImageUsageFlags usage, vk::MemoryPropertyFlags properties,
        vk::ImageAspectFlags aspectFlags, uint32_t arrayLayers = 1,
        vk::ImageViewType viewType = vk::ImageViewType::e2D, vk::ImageCreateFlags flags = {});

  /**
   * @brief Get the underlying image handle.
   * @return The image handle.
   */
  vk::Image getImage() const { return *image; }

  /**
   * @brief Get the view covering all of the image's mip levels and array layers.
   * @return The image view handle.
   */
  vk::ImageView getImageView() const { return *view; }

private:
  vk::raii::Image image = nullptr;
  vk::raii::DeviceMemory memory = nullptr;
  vk::raii::ImageView view = nullptr;
};

/**
 * @brief Record a single-mip-level image layout transition (synchronization2).
 * @param commandBuffer The command buffer to record the barrier into.
 * @param image The image to transition.
 * @param old_layout The layout the image is currently in.
 * @param new_layout The layout to transition the image to.
 * @param src_access_mask Memory accesses that must complete before the transition.
 * @param dst_access_mask Memory accesses that must wait for the transition.
 * @param src_stage_mask Pipeline stages that must complete before the transition.
 * @param dst_stage_mask Pipeline stages that must wait for the transition.
 * @param image_aspect_flags Which aspects (color/depth) of the image to transition.
 * @param layer_count How many array layers, from the first, to transition (1 for an image that isn't an array).
 */
void transitionImageLayout(vk::raii::CommandBuffer const &commandBuffer, vk::Image image, vk::ImageLayout old_layout,
                           vk::ImageLayout new_layout, vk::AccessFlags2 src_access_mask,
                           vk::AccessFlags2 dst_access_mask, vk::PipelineStageFlags2 src_stage_mask,
                           vk::PipelineStageFlags2 dst_stage_mask, vk::ImageAspectFlags image_aspect_flags,
                           uint32_t layer_count = 1);
