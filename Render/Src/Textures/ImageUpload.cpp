#include "Textures/ImageUpload.hpp"

#include "Assert/Assert.hpp"

namespace textures {

vk::Format vulkanFormat(TextureFormat format) {
  return format == TextureFormat::R8G8B8A8Srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm;
}

std::vector<vk::BufferImageCopy> copyRegions(TextureBinary const &texture) {
  std::vector<vk::BufferImageCopy> regions;
  regions.reserve(texture.mips);
  for (std::uint32_t level = 0; level < texture.mips; ++level) {
    regions.push_back(vk::BufferImageCopy{
        .bufferOffset = levelOffset(texture.width, texture.height, 1, level),
        .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = level, .layerCount = 1},
        .imageExtent = {levelSize(texture.width, level), levelSize(texture.height, level), 1}});
  }
  return regions;
}

std::expected<rhi::Image, std::string> makeImage(rhi::Device &device, TextureBinary const &texture) {
  ENGINE_CHECK(texture.kind == TextureKind::Image2D, "an image made for a texture that is not a single 2D picture");
  if (texture.kind != TextureKind::Image2D) {
    return std::unexpected("not a single 2D picture");
  }
  return rhi::Image::create(device, rhi::ImageInfo{.extent = {texture.width, texture.height},
                                                   .format = vulkanFormat(texture.format),
                                                   .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                                                   .mipLevels = texture.mips});
}

} // namespace textures
