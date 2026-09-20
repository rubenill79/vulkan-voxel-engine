#pragma once

#include <cstdint>
#include <filesystem>
#include <span>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief A sampled 2D texture loaded from an image file, with a full mip chain and a sampler.
 */
class Texture {
public:
  /**
   * @brief Load an image file, upload it to the GPU and generate its mipmaps.
   * @param device The device to create the texture on.
   * @param file Path to the image file (anything stb_image can read).
   */
  Texture(Device const &device, std::filesystem::path const &file);

  /**
   * @brief Upload raw pixels to the GPU and generate their mipmaps.
   * @param device The device to create the texture on.
   * @param width The texture width, in pixels.
   * @param height The texture height, in pixels.
   * @param rgbaPixels width * height * 4 bytes of 8-bit RGBA data (sRGB), row by row from the top.
   */
  Texture(Device const &device, uint32_t width, uint32_t height, std::span<uint8_t const> rgbaPixels);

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

  void create(Device const &device, uint32_t width, uint32_t height, void const *rgba);
};
