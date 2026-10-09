#pragma once

#include <cstdint>
#include <filesystem>
#include <span>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief A sampled 2D texture array with a full mip chain and a sampler.
 *
 * Every texture is an array, so one shader samples all of them: an ordinary picture is an array with a
 * single layer, and a voxel world keeps all its block tiles in one array with one layer per tile. Mip
 * levels are per layer, so tiles never bleed into each other the way they do in an atlas.
 */
class Texture {
public:
  /**
   * @brief Load an image file into a single-layer texture, upload it to the GPU and generate its mipmaps.
   * @param device The device to create the texture on.
   * @param file Path to the image file (anything stb_image can read).
   */
  Texture(Device const &device, std::filesystem::path const &file);

  /**
   * @brief Load several image files into the layers of one texture, in order.
   * @param device The device to create the texture on.
   * @param files Paths to the image files; they must all have the same width and height.
   * @param magFilter How the texture is filtered when magnified; eNearest keeps pixel art crisp.
   */
  Texture(Device const &device, std::span<std::filesystem::path const> files,
          vk::Filter magFilter = vk::Filter::eLinear);

  /**
   * @brief Upload raw pixels to a single-layer texture and generate their mipmaps.
   * @param device The device to create the texture on.
   * @param width The texture width, in pixels.
   * @param height The texture height, in pixels.
   * @param rgbaPixels width * height * 4 bytes of 8-bit RGBA data (sRGB), row by row from the top.
   */
  Texture(Device const &device, uint32_t width, uint32_t height, std::span<uint8_t const> rgbaPixels);

  /**
   * @brief Upload raw pixels to a texture with several layers and generate their mipmaps.
   * @param device The device to create the texture on.
   * @param width The width of every layer, in pixels.
   * @param height The height of every layer, in pixels.
   * @param layerCount The number of layers.
   * @param rgbaPixels layerCount * width * height * 4 bytes of 8-bit RGBA data (sRGB): the layers one
   * after another, each one row by row from the top.
   * @param magFilter How the texture is filtered when magnified; eNearest keeps pixel art crisp.
   * @param format How the pixels are read: eR8G8B8A8Srgb for colors (the default), eR8G8B8A8Unorm for numbers (the roughness
   * and the normals of a model's material), which are not to be brightened by the sRGB curve.
   */
  Texture(Device const &device, uint32_t width, uint32_t height, uint32_t layerCount,
          std::span<uint8_t const> rgbaPixels, vk::Filter magFilter = vk::Filter::eLinear,
          vk::Format format = vk::Format::eR8G8B8A8Srgb);

  /**
   * @brief Get the array view covering all of the texture's mip levels and layers.
   * @return The image view handle.
   */
  vk::ImageView getImageView() const { return image.getImageView(); }

  /**
   * @brief Get the sampler to sample the texture with.
   * @return The sampler handle.
   */
  vk::Sampler getSampler() const { return *sampler; }

  /**
   * @brief Make the sampler again with another level of anisotropic filtering (how many texels along the stretched side of a pixel's footprint it averages: it keeps
   * a surface seen at a low angle sharp). Whatever descriptor names the sampler has to be written again, and the GPU must not be using it.
   * @param device The device.
   * @param level 1 for none (trilinear), up to the GPU's limit (16 at most is used).
   */
  void setAnisotropy(Device const &device, float level) const;

private:
  Image image;
  mutable vk::raii::Sampler sampler = nullptr; // (the descriptors of what uses the texture are what makes a change to it a matter for the renderer)
  vk::Filter magFilter = vk::Filter::eLinear;

  vk::raii::Sampler makeSampler(Device const &device, float anisotropy) const;

  void create(Device const &device, uint32_t width, uint32_t height, uint32_t layerCount, void const *rgba,
              vk::Filter magFilter, vk::Format format = vk::Format::eR8G8B8A8Srgb);
};
