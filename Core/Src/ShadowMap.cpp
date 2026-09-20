#include "Engine/ShadowMap.hpp"

#include <stdexcept>

ShadowMap::ShadowMap(Device const &device, uint32_t size) : size(size) {
  vk::FormatFeatureFlags features =
      device.getPhysicalDevice().getFormatProperties(getFormat()).optimalTilingFeatures;
  if (!(features & vk::FormatFeatureFlagBits::eDepthStencilAttachment) ||
      !(features & vk::FormatFeatureFlagBits::eSampledImage)) {
    throw std::runtime_error("the device can't use a 32-bit depth image as a shadow map!");
  }
  // Linear filtering of a comparison sampler averages four comparisons, which softens shadow edges for free.
  vk::Filter filter = (features & vk::FormatFeatureFlagBits::eSampledImageFilterLinear) ? vk::Filter::eLinear
                                                                                           : vk::Filter::eNearest;

  image = Image(device, size, size, 1, vk::SampleCountFlagBits::e1, getFormat(), vk::ImageTiling::eOptimal,
                vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
                vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eDepth);

  // Anything outside the map is treated as far away from the sun, i.e. lit.
  vk::SamplerCreateInfo samplerInfo{.magFilter = filter,
                                    .minFilter = filter,
                                    .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                    .addressModeU = vk::SamplerAddressMode::eClampToBorder,
                                    .addressModeV = vk::SamplerAddressMode::eClampToBorder,
                                    .addressModeW = vk::SamplerAddressMode::eClampToBorder,
                                    .anisotropyEnable = vk::False,
                                    .compareEnable = vk::True,
                                    .compareOp = vk::CompareOp::eLessOrEqual,
                                    .minLod = 0.0f,
                                    .maxLod = 0.0f,
                                    .borderColor = vk::BorderColor::eFloatOpaqueWhite};
  sampler = vk::raii::Sampler(device.getDevice(), samplerInfo);
}
