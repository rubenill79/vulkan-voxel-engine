#pragma once

#include <expected>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"
#include "RHI/Resources.hpp"
#include "Textures/TextureBinary.hpp"

/**
 * @file
 * What every user of a cooked texture on the GPU needs the same way (`GpuTextures`, and the images inside a cooked model): the Vulkan
 * format of its pixels, the image made for it with all its mips, and the copy regions that put each level where it belongs.
 */
namespace textures {

/** @brief The format an image of this texture is made in. */
vk::Format vulkanFormat(TextureFormat format);

/** @brief One copy region for each mip level of the texture's one layer, `bufferOffset` counted from the start of `TextureBinary::bytes`. */
std::vector<vk::BufferImageCopy> copyRegions(TextureBinary const &texture);

/** @brief A sampled, transfer-destination image of the texture's size, format and number of levels (a 2D texture only). The reason is a sentence. */
std::expected<rhi::Image, std::string> makeImage(rhi::Device &device, TextureBinary const &texture);

} // namespace textures
