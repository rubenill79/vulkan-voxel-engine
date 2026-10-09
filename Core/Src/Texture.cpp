#include "Engine/Texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "Engine/Buffer.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace {

void generateMipmaps(Device const &device, vk::raii::CommandBuffer &commandBuffer, vk::Image image,
                     vk::Format imageFormat, int32_t texWidth, int32_t texHeight, uint32_t mipLevels,
                     uint32_t layerCount) {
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
                                                         .layerCount = layerCount}};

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
        .srcSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = i - 1, .layerCount = layerCount},
        .srcOffsets = std::array<vk::Offset3D, 2>({{}, {mipWidth, mipHeight, 1}}),
        .dstSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = i, .layerCount = layerCount},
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

Texture::Texture(Device const &device, std::filesystem::path const &file)
    : Texture(device, std::span<std::filesystem::path const>(&file, 1)) {}

Texture::Texture(Device const &device, std::span<std::filesystem::path const> files, vk::Filter magFilter) {
  if (files.empty()) {
    throw std::runtime_error("a texture needs at least one image file!");
  }

  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> pixels;
  for (std::filesystem::path const &file : files) {
    int fileWidth, fileHeight, fileChannels;
    std::unique_ptr<stbi_uc, void (*)(void *)> filePixels(
        stbi_load(file.string().c_str(), &fileWidth, &fileHeight, &fileChannels, STBI_rgb_alpha), stbi_image_free);
    if (!filePixels) {
      throw std::runtime_error("failed to load texture image: " + file.string());
    }
    if (pixels.empty()) {
      width = static_cast<uint32_t>(fileWidth);
      height = static_cast<uint32_t>(fileHeight);
    } else if (static_cast<uint32_t>(fileWidth) != width || static_cast<uint32_t>(fileHeight) != height) {
      throw std::runtime_error("texture image has a different size than the first one: " + file.string());
    }
    stbi_uc const *begin = filePixels.get();
    pixels.insert(pixels.end(), begin, begin + size_t{width} * height * 4);
  }
  create(device, width, height, static_cast<uint32_t>(files.size()), pixels.data(), magFilter);
}

Texture::Texture(Device const &device, uint32_t width, uint32_t height, std::span<uint8_t const> rgbaPixels)
    : Texture(device, width, height, 1, rgbaPixels) {}

Texture::Texture(Device const &device, uint32_t width, uint32_t height, uint32_t layerCount,
                 std::span<uint8_t const> rgbaPixels, vk::Filter magFilter, vk::Format format) {
  if (layerCount == 0 || rgbaPixels.size() != size_t{width} * height * 4 * layerCount) {
    throw std::runtime_error("texture pixel data does not match its dimensions!");
  }
  create(device, width, height, layerCount, rgbaPixels.data(), magFilter, format);
}

void Texture::create(Device const &device, uint32_t width, uint32_t height, uint32_t layerCount, void const *rgba,
                     vk::Filter magFilter, vk::Format format) {
  int texWidth = static_cast<int>(width);
  int texHeight = static_cast<int>(height);
  vk::DeviceSize imageSize = vk::DeviceSize{width} * height * 4 * layerCount;
  uint32_t mipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(texWidth, texHeight)))) + 1;

  Buffer stagingBuffer(device, imageSize, vk::BufferUsageFlagBits::eTransferSrc,
                       vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  stagingBuffer.write(rgba, imageSize);

  image = Image(device, texWidth, texHeight, mipLevels, vk::SampleCountFlagBits::e1, format,
                vk::ImageTiling::eOptimal,
                vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
                    vk::ImageUsageFlagBits::eSampled,
                vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor, layerCount,
                vk::ImageViewType::e2DArray);

  vk::raii::CommandBuffer commandBuffer = device.beginSingleTimeCommands();

  vk::ImageMemoryBarrier toTransferDst{.dstAccessMask = vk::AccessFlagBits::eTransferWrite,
                                       .oldLayout = vk::ImageLayout::eUndefined,
                                       .newLayout = vk::ImageLayout::eTransferDstOptimal,
                                       .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                                       .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                                       .image = image.getImage(),
                                       .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                            .levelCount = mipLevels,
                                                            .layerCount = layerCount}};
  commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer, {}, {}, {},
                                toTransferDst);

  vk::BufferImageCopy region{.bufferOffset = 0,
                             .bufferRowLength = 0,
                             .bufferImageHeight = 0,
                             .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                  .mipLevel = 0,
                                                  .baseArrayLayer = 0,
                                                  .layerCount = layerCount},
                             .imageOffset = {0, 0, 0},
                             .imageExtent = {static_cast<uint32_t>(texWidth), static_cast<uint32_t>(texHeight), 1}};
  commandBuffer.copyBufferToImage(stagingBuffer.getBuffer(), image.getImage(), vk::ImageLayout::eTransferDstOptimal,
                                  region);

  generateMipmaps(device, commandBuffer, image.getImage(), format, texWidth, texHeight, mipLevels,
                  layerCount);
  device.endSingleTimeCommands(std::move(commandBuffer));

  this->magFilter = magFilter;
  sampler = makeSampler(device, device.getPhysicalDevice().getProperties().limits.maxSamplerAnisotropy);
}

vk::raii::Sampler Texture::makeSampler(Device const &device, float anisotropy) const {
  float const limit = device.getPhysicalDevice().getProperties().limits.maxSamplerAnisotropy;
  float const level = std::clamp(anisotropy, 1.0f, limit);
  vk::SamplerCreateInfo samplerInfo{.magFilter = magFilter,
                                    .minFilter = vk::Filter::eLinear,
                                    .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                    .addressModeU = vk::SamplerAddressMode::eRepeat,
                                    .addressModeV = vk::SamplerAddressMode::eRepeat,
                                    .addressModeW = vk::SamplerAddressMode::eRepeat,
                                    .mipLodBias = 0.0f,
                                    .anisotropyEnable = level > 1.0f ? vk::True : vk::False,
                                    .maxAnisotropy = level,
                                    .compareEnable = vk::False,
                                    .compareOp = vk::CompareOp::eAlways,
                                    .minLod = 0.0f,
                                    .maxLod = vk::LodClampNone};
  return vk::raii::Sampler(device.getDevice(), samplerInfo);
}

void Texture::setAnisotropy(Device const &device, float level) const {
  sampler = makeSampler(device, level);
}
