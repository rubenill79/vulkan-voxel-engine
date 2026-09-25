#include "Engine/MirrorMap.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

MirrorMap::MirrorMap(Device const &device, uint32_t framesInFlight) : device(device), framesInFlight(framesInFlight) {
  vk::SamplerCreateInfo samplerInfo{.magFilter = vk::Filter::eLinear,
                                    .minFilter = vk::Filter::eLinear,
                                    .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                    .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                    .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                    .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                    .maxLod = 0.0f};
  sampler = vk::raii::Sampler(device.getDevice(), samplerInfo);

  standIn = Image(device, 1, 1, 1, vk::SampleCountFlagBits::e1, vk::Format::eR8G8B8A8Unorm, vk::ImageTiling::eOptimal,
                  vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                  vk::ImageAspectFlagBits::eColor, MAX_MIRRORS, vk::ImageViewType::e2DArray);
  makeReadable(standIn.getImage(), MAX_MIRRORS);
}

void MirrorMap::create(vk::Extent2D screen, float scale, vk::Format colorFormat, vk::Format depthFormat) {
  scale = std::clamp(scale, 0.25f, 1.0f);
  extent = vk::Extent2D{std::max(1u, static_cast<uint32_t>(std::lround(static_cast<float>(screen.width) * scale))),
                        std::max(1u, static_cast<uint32_t>(std::lround(static_cast<float>(screen.height) * scale)))};

  // What every reflection is drawn into in turn; the scene's pipelines need the same sample count and formats.
  color = Image(device, extent.width, extent.height, 1, device.getMsaaSamples(), colorFormat, vk::ImageTiling::eOptimal,
                vk::ImageUsageFlagBits::eTransientAttachment | vk::ImageUsageFlagBits::eColorAttachment,
                vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);
  depth = Image(device, extent.width, extent.height, 1, device.getMsaaSamples(), depthFormat, vk::ImageTiling::eOptimal,
                vk::ImageUsageFlagBits::eDepthStencilAttachment, vk::MemoryPropertyFlagBits::eDeviceLocal,
                vk::ImageAspectFlagBits::eDepth);

  slots.clear();
  for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
    Slot slot;
    slot.array = Image(device, extent.width, extent.height, 1, vk::SampleCountFlagBits::e1, colorFormat,
                       vk::ImageTiling::eOptimal,
                       vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                       vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor, MAX_MIRRORS,
                       vk::ImageViewType::e2DArray);
    for (uint32_t layer = 0; layer < MAX_MIRRORS; ++layer) {
      vk::ImageViewCreateInfo viewInfo{.image = slot.array.getImage(),
                                       .viewType = vk::ImageViewType::e2D,
                                       .format = colorFormat,
                                       .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                            .baseMipLevel = 0,
                                                            .levelCount = 1,
                                                            .baseArrayLayer = layer,
                                                            .layerCount = 1}};
      slot.layerViews.emplace_back(device.getDevice(), viewInfo);
    }
    // The water's descriptors say the array is in this layout; it is put back in it after each frame's reflections, and it
    // starts there so that a frame with no reflections finds it right too.
    makeReadable(slot.array.getImage(), MAX_MIRRORS);
    slots.push_back(std::move(slot));
  }
}

void MirrorMap::makeReadable(vk::Image image, uint32_t layers) const {
  vk::raii::CommandBuffer commandBuffer = device.beginSingleTimeCommands();
  transitionImageLayout(commandBuffer, image, vk::ImageLayout::eUndefined, vk::ImageLayout::eShaderReadOnlyOptimal, {},
                        vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eTopOfPipe,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor, layers);
  device.endSingleTimeCommands(std::move(commandBuffer));
}
