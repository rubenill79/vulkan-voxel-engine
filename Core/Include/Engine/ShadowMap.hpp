#pragma once

#include <cstdint>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief A square depth image the scene is rendered into from the sun's point of view, and the sampler
 * that compares depths against it (the hardware does the "is this point behind what the sun sees" test).
 */
class ShadowMap {
public:
  /**
   * @brief Create the depth image and sampler.
   * @param device The device to create them on.
   * @param size The width and height, in texels.
   */
  ShadowMap(Device const &device, uint32_t size);

  /**
   * @brief Get the depth format shadow maps use.
   * @return The format.
   */
  static vk::Format getFormat() { return vk::Format::eD32Sfloat; }

  /**
   * @brief Get the width and height of the map.
   * @return The size, in texels.
   */
  uint32_t getSize() const { return size; }

  /**
   * @brief Get the depth image.
   * @return The image handle.
   */
  vk::Image getImage() const { return image.getImage(); }

  /**
   * @brief Get the view of the depth image, for rendering into it and sampling from it.
   * @return The image view handle.
   */
  vk::ImageView getImageView() const { return image.getImageView(); }

  /**
   * @brief Get the comparison sampler: returns 1 where a compared depth is not behind the stored one (lit),
   * and 1 too outside the map.
   * @return The sampler handle.
   */
  vk::Sampler getSampler() const { return *sampler; }

private:
  uint32_t size;
  Image image;
  vk::raii::Sampler sampler = nullptr;
};
