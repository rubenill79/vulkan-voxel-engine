module;

#include <cstdint>

#include <vulkan/vulkan_raii.hpp>

export module Engine.Image;

import Engine.Device;

/**
 * @brief A 2D Vulkan image, its backing device memory, and a full-range view of it.
 */
export class Image {
public:
  Image() = default;

  /**
   * @brief Create an image, allocate/bind memory for it, and create a view over all its mip levels.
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
   */
  Image(Device const &device, uint32_t width, uint32_t height, uint32_t mipLevels, vk::SampleCountFlagBits numSamples,
        vk::Format format, vk::ImageTiling tiling, vk::ImageUsageFlags usage, vk::MemoryPropertyFlags properties,
        vk::ImageAspectFlags aspectFlags);

  /**
   * @brief Get the underlying image handle.
   * @return The image handle.
   */
  vk::Image getImage() const { return *image; }

  /**
   * @brief Get the view covering all of the image's mip levels.
   * @return The image view handle.
   */
  vk::ImageView getImageView() const { return *view; }

private:
  vk::raii::Image image = nullptr;
  vk::raii::DeviceMemory memory = nullptr;
  vk::raii::ImageView view = nullptr;
};

Image::Image(Device const &device, uint32_t width, uint32_t height, uint32_t mipLevels,
             vk::SampleCountFlagBits numSamples, vk::Format format, vk::ImageTiling tiling, vk::ImageUsageFlags usage,
             vk::MemoryPropertyFlags properties, vk::ImageAspectFlags aspectFlags) {
  vk::ImageCreateInfo imageInfo{.imageType = vk::ImageType::e2D,
                                .format = format,
                                .extent = {width, height, 1},
                                .mipLevels = mipLevels,
                                .arrayLayers = 1,
                                .samples = numSamples,
                                .tiling = tiling,
                                .usage = usage,
                                .sharingMode = vk::SharingMode::eExclusive,
                                .initialLayout = vk::ImageLayout::eUndefined};

  image = vk::raii::Image(device.getDevice(), imageInfo);

  vk::MemoryRequirements memRequirements = image.getMemoryRequirements();
  vk::MemoryAllocateInfo allocInfo{.allocationSize = memRequirements.size,
                                   .memoryTypeIndex = device.findMemoryType(memRequirements.memoryTypeBits, properties)};
  memory = vk::raii::DeviceMemory(device.getDevice(), allocInfo);
  image.bindMemory(memory, 0);

  vk::ImageViewCreateInfo viewInfo{.image = *image,
                                   .viewType = vk::ImageViewType::e2D,
                                   .format = format,
                                   .subresourceRange = {.aspectMask = aspectFlags,
                                                        .baseMipLevel = 0,
                                                        .levelCount = mipLevels,
                                                        .baseArrayLayer = 0,
                                                        .layerCount = 1}};
  view = vk::raii::ImageView(device.getDevice(), viewInfo);
}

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
 */
export void transitionImageLayout(vk::raii::CommandBuffer const &commandBuffer, vk::Image image,
                                  vk::ImageLayout old_layout, vk::ImageLayout new_layout,
                                  vk::AccessFlags2 src_access_mask, vk::AccessFlags2 dst_access_mask,
                                  vk::PipelineStageFlags2 src_stage_mask, vk::PipelineStageFlags2 dst_stage_mask,
                                  vk::ImageAspectFlags image_aspect_flags) {
  vk::ImageMemoryBarrier2 barrier = {.srcStageMask = src_stage_mask,
                                     .srcAccessMask = src_access_mask,
                                     .dstStageMask = dst_stage_mask,
                                     .dstAccessMask = dst_access_mask,
                                     .oldLayout = old_layout,
                                     .newLayout = new_layout,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .image = image,
                                     .subresourceRange = {.aspectMask = image_aspect_flags,
                                                          .baseMipLevel = 0,
                                                          .levelCount = 1,
                                                          .baseArrayLayer = 0,
                                                          .layerCount = 1}};
  vk::DependencyInfo dependency_info = {
      .dependencyFlags = {}, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier};
  commandBuffer.pipelineBarrier2(dependency_info);
}
