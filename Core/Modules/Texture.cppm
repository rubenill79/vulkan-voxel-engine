module;

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <utility>

#include <vulkan/vulkan_raii.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

export module Engine.Texture;

import Engine.Buffer;
import Engine.Device;
import Engine.Image;

namespace {

void generateMipmaps(Device const &device, vk::raii::CommandBuffer &commandBuffer, vk::Image image,
                     vk::Format imageFormat, int32_t texWidth, int32_t texHeight, uint32_t mipLevels) {
  // Check if image format supports linear blitting
  vk::FormatProperties formatProperties = device.getPhysicalDevice().getFormatProperties(imageFormat);
  if (!(formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)) {
    throw std::runtime_error("texture image format does not support linear blitting!");
  }

  vk::ImageMemoryBarrier barrier = {.srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                                    .dstAccessMask = vk::AccessFlagBits::eTransferRead,
                                    .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                                    .newLayout = vk::ImageLayout::eTransferSrcOptimal,
                                    .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                                    .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                                    .image = image,
                                    .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                         .levelCount = 1,
                                                         .layerCount = 1}};

  int32_t mipWidth = texWidth;
  int32_t mipHeight = texHeight;

  for (uint32_t i = 1; i < mipLevels; i++) {
    barrier.subresourceRange.baseMipLevel = i - 1;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eTransferSrcOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;

    commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer, {}, {}, {},
                                  barrier);

    vk::ImageBlit blit = {
        .srcSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = i - 1, .layerCount = 1},
        .srcOffsets = std::array<vk::Offset3D, 2>({{}, {mipWidth, mipHeight, 1}}),
        .dstSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = i, .layerCount = 1},
        .dstOffsets = std::array<vk::Offset3D, 2>(
            {{}, {1 < mipWidth ? mipWidth / 2 : 1, 1 < mipHeight ? mipHeight / 2 : 1, 1}})};

    commandBuffer.blitImage(image, vk::ImageLayout::eTransferSrcOptimal, image, vk::ImageLayout::eTransferDstOptimal,
                            blit, vk::Filter::eLinear);

    barrier.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferRead;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

    commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eFragmentShader, {},
                                  {}, {}, barrier);

    if (1 < mipWidth) {
      mipWidth /= 2;
    }
    if (1 < mipHeight) {
      mipHeight /= 2;
    }
  }

  barrier.subresourceRange.baseMipLevel = mipLevels - 1;
  barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
  barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
  barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
  barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

  commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eFragmentShader, {},
                                {}, {}, barrier);
}

} // namespace

/**
 * @brief A sampled 2D texture loaded from an image file, with a full mip chain and a sampler.
 */
export class Texture {
public:
  /**
   * @brief Load an image file, upload it to the GPU and generate its mipmaps.
   * @param device The device to create the texture on.
   * @param file Path to the image file (anything stb_image can read).
   */
  Texture(Device const &device, std::filesystem::path const &file);

  /**
   * @brief Get the view covering all of the texture's mip levels.
   * @return The image view handle.
   */
  vk::ImageView getImageView() const { return image.getImageView(); }

  /**
   * @brief Get the sampler to sample the texture with.
   * @return The sampler handle.
   */
  vk::Sampler getSampler() const { return *sampler; }

private:
  Image image;
  vk::raii::Sampler sampler = nullptr;
};

Texture::Texture(Device const &device, std::filesystem::path const &file) {
  int texWidth, texHeight, texChannels;
  stbi_uc *pixels = stbi_load(file.string().c_str(), &texWidth, &texHeight, &texChannels, STBI_rgb_alpha);
  if (!pixels) {
    throw std::runtime_error("failed to load texture image: " + file.string());
  }
  vk::DeviceSize imageSize = texWidth * texHeight * 4;
  uint32_t mipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(texWidth, texHeight)))) + 1;

  Buffer stagingBuffer(device, imageSize, vk::BufferUsageFlagBits::eTransferSrc,
                       vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  stagingBuffer.write(pixels, imageSize);

  stbi_image_free(pixels);

  image = Image(device, texWidth, texHeight, mipLevels, vk::SampleCountFlagBits::e1, vk::Format::eR8G8B8A8Srgb,
                vk::ImageTiling::eOptimal,
                vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
                    vk::ImageUsageFlagBits::eSampled,
                vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);

  vk::raii::CommandBuffer commandBuffer = device.beginSingleTimeCommands();

  vk::ImageMemoryBarrier toTransferDst{.dstAccessMask = vk::AccessFlagBits::eTransferWrite,
                                       .oldLayout = vk::ImageLayout::eUndefined,
                                       .newLayout = vk::ImageLayout::eTransferDstOptimal,
                                       .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                                       .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                                       .image = image.getImage(),
                                       .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                            .levelCount = mipLevels,
                                                            .layerCount = 1}};
  commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer, {}, {}, {},
                                toTransferDst);

  vk::BufferImageCopy region{.bufferOffset = 0,
                             .bufferRowLength = 0,
                             .bufferImageHeight = 0,
                             .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                  .mipLevel = 0,
                                                  .baseArrayLayer = 0,
                                                  .layerCount = 1},
                             .imageOffset = {0, 0, 0},
                             .imageExtent = {static_cast<uint32_t>(texWidth), static_cast<uint32_t>(texHeight), 1}};
  commandBuffer.copyBufferToImage(stagingBuffer.getBuffer(), image.getImage(), vk::ImageLayout::eTransferDstOptimal,
                                  region);

  generateMipmaps(device, commandBuffer, image.getImage(), vk::Format::eR8G8B8A8Srgb, texWidth, texHeight, mipLevels);
  device.endSingleTimeCommands(std::move(commandBuffer));

  vk::PhysicalDeviceProperties properties = device.getPhysicalDevice().getProperties();
  vk::SamplerCreateInfo samplerInfo{.magFilter = vk::Filter::eLinear,
                                    .minFilter = vk::Filter::eLinear,
                                    .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                    .addressModeU = vk::SamplerAddressMode::eRepeat,
                                    .addressModeV = vk::SamplerAddressMode::eRepeat,
                                    .addressModeW = vk::SamplerAddressMode::eRepeat,
                                    .mipLodBias = 0.0f,
                                    .anisotropyEnable = vk::True,
                                    .maxAnisotropy = properties.limits.maxSamplerAnisotropy,
                                    .compareEnable = vk::False,
                                    .compareOp = vk::CompareOp::eAlways,
                                    .minLod = 0.0f,
                                    .maxLod = vk::LodClampNone};
  sampler = vk::raii::Sampler(device.getDevice(), samplerInfo);
}
