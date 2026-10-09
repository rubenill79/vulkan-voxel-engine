#include "Engine/Image.hpp"

Image::Image(Device const &device, uint32_t width, uint32_t height, uint32_t mipLevels,
             vk::SampleCountFlagBits numSamples, vk::Format format, vk::ImageTiling tiling, vk::ImageUsageFlags usage,
             vk::MemoryPropertyFlags properties, vk::ImageAspectFlags aspectFlags, uint32_t arrayLayers,
             vk::ImageViewType viewType, vk::ImageCreateFlags flags) {
  vk::ImageCreateInfo imageInfo{.flags = flags,
                                .imageType = vk::ImageType::e2D,
                                .format = format,
                                .extent = {width, height, 1},
                                .mipLevels = mipLevels,
                                .arrayLayers = arrayLayers,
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
                                   .viewType = viewType,
                                   .format = format,
                                   .subresourceRange = {.aspectMask = aspectFlags,
                                                        .baseMipLevel = 0,
                                                        .levelCount = mipLevels,
                                                        .baseArrayLayer = 0,
                                                        .layerCount = arrayLayers}};
  view = vk::raii::ImageView(device.getDevice(), viewInfo);
}

void transitionImageLayout(vk::raii::CommandBuffer const &commandBuffer, vk::Image image, vk::ImageLayout old_layout,
                           vk::ImageLayout new_layout, vk::AccessFlags2 src_access_mask,
                           vk::AccessFlags2 dst_access_mask, vk::PipelineStageFlags2 src_stage_mask,
                           vk::PipelineStageFlags2 dst_stage_mask, vk::ImageAspectFlags image_aspect_flags,
                           uint32_t layer_count) {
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
                                                          .layerCount = layer_count}};
  vk::DependencyInfo dependency_info = {
      .dependencyFlags = {}, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier};
  commandBuffer.pipelineBarrier2(dependency_info);
}
