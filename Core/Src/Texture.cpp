#include "Engine/Texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

#include "Engine/Buffer.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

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

Texture::Texture(Device const &device, std::filesystem::path const &file) {
  int texWidth, texHeight, texChannels;
  std::unique_ptr<stbi_uc, void (*)(void *)> pixels(
      stbi_load(file.string().c_str(), &texWidth, &texHeight, &texChannels, STBI_rgb_alpha), stbi_image_free);
  if (!pixels) {
    throw std::runtime_error("failed to load texture image: " + file.string());
  }
  create(device, static_cast<uint32_t>(texWidth), static_cast<uint32_t>(texHeight), pixels.get());
}

Texture::Texture(Device const &device, uint32_t width, uint32_t height, std::span<uint8_t const> rgbaPixels) {
  if (rgbaPixels.size() != size_t{width} * height * 4) {
    throw std::runtime_error("texture pixel data does not match its dimensions!");
  }
  create(device, width, height, rgbaPixels.data());
}

void Texture::create(Device const &device, uint32_t width, uint32_t height, void const *rgba) {
  int texWidth = static_cast<int>(width);
  int texHeight = static_cast<int>(height);
  vk::DeviceSize imageSize = vk::DeviceSize{width} * height * 4;
  uint32_t mipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(texWidth, texHeight)))) + 1;

  Buffer stagingBuffer(device, imageSize, vk::BufferUsageFlagBits::eTransferSrc,
                       vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  stagingBuffer.write(rgba, imageSize);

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
