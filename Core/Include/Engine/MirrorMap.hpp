#pragma once

#include <cstdint>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"
#include "Engine/Mirror.hpp"

/**
 * @brief The pictures the reflections of the water are drawn into: what the water at each mirrored height shows of the world.
 *
 * Each reflection is drawn with the scene's own pipelines, so its attachments have the scene's formats and sample count: one
 * multisampled color and depth pair, which every reflection in turn is drawn into and which is thrown away after each, and
 * for each frame in flight a single-sampled array with a layer for each mirror, which the multisampled color is resolved into
 * and the water reads. The pictures are as big as the screen times a scale, and made again when it changes size.
 */
class MirrorMap {
public:
  /**
   * @brief Create the parts that don't depend on the screen: the sampler, and a small array for the reflections' own
   * descriptor sets, which have to name something although the water there is not drawn.
   * @param device The device to create them on.
   * @param framesInFlight How many frame slots the renderer has.
   */
  MirrorMap(Device const &device, uint32_t framesInFlight);

  /**
   * @brief Make the pictures for a screen size (again, if there were some). The device must be idle.
   * @param screen The size of the screen's picture, in pixels.
   * @param scale How big the pictures are compared with it, from 0.25 to 1.
   * @param colorFormat The color format of the scene's attachments.
   * @param depthFormat Their depth format.
   */
  void create(vk::Extent2D screen, float scale, vk::Format colorFormat, vk::Format depthFormat);

  /**
   * @brief Get how big the pictures are.
   * @return The size, in pixels.
   */
  vk::Extent2D getExtent() const { return extent; }

  /** @brief Get the multisampled color image every reflection is drawn into. */
  Image const &getColorImage() const { return color; }
  /** @brief Get the multisampled depth image every reflection is drawn with. */
  Image const &getDepthImage() const { return depth; }

  /**
   * @brief Get a frame slot's array of single-sampled pictures (a layer for each mirror).
   * @param frame The frame slot.
   * @return The image.
   */
  vk::Image getImage(uint32_t frame) const { return slots[frame].array.getImage(); }

  /**
   * @brief Get a view of one layer of a frame slot's array, to resolve a reflection into.
   * @param frame The frame slot.
   * @param layer The mirror.
   * @return The view.
   */
  vk::ImageView getLayerView(uint32_t frame, int layer) const {
    return *slots[frame].layerViews[static_cast<std::size_t>(layer)];
  }

  /**
   * @brief Get a view of a frame slot's whole array, for the water to read.
   * @param frame The frame slot.
   * @return The view, of an image that is in the ShaderReadOnlyOptimal layout except while the reflections are drawn.
   */
  vk::ImageView getArrayView(uint32_t frame) const { return slots[frame].array.getImageView(); }

  /**
   * @brief Get the small array that stands in for the reflections in the descriptor sets the reflections are drawn with.
   * @return The view, of an image that is always in the ShaderReadOnlyOptimal layout.
   */
  vk::ImageView getStandInView() const { return standIn.getImageView(); }

  /**
   * @brief Get the sampler the water reads the reflections with (linear, clamped at the edges).
   * @return The sampler.
   */
  vk::Sampler getSampler() const { return *sampler; }

private:
  struct Slot {
    Image array;
    std::vector<vk::raii::ImageView> layerViews;
  };

  Device const &device;
  uint32_t framesInFlight;
  vk::raii::Sampler sampler = nullptr;
  Image standIn;
  Image color;
  Image depth;
  vk::Extent2D extent{1, 1};
  std::vector<Slot> slots;

  void makeReadable(vk::Image image, uint32_t layers) const;
};
