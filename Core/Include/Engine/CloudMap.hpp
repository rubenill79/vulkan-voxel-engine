#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief The pattern of the blocky clouds, baked into a picture by a compute pass once a frame: one texel for each square
 * of the clouds' grid around the camera, and in it the density of each sheet (one color channel per sheet).
 *
 * Working out that density is a lot of noise, and it was worked out again by every pixel of a cloud, by every vertex of
 * the ground that the clouds shade, and by every pixel of water that mirrors them. Baked, they all read it with one fetch.
 * The picture is for the scene's shaders (binding 2 of the global descriptor set, see common.slang); each frame slot has its
 * own, so that a frame never overwrites what the frame before is still reading.
 */
class CloudMap {
public:
  /** @brief How many squares the picture holds across and down. It must match CLOUD_MAP_SIZE in common.slang. */
  static constexpr uint32_t SIZE = 512;

  /**
   * @brief Create the compute pipeline and the per-frame pictures.
   * @param device The device to create them on.
   * @param shaderDirectory Where the compiled SPIR-V shaders are: cloudmap.spv (cloudMapBakeMain).
   * @param globalSetLayout The layout of the global descriptor set, which the baking shader reads the frame's uniforms from.
   * @param framesInFlight How many frame slots the renderer has.
   */
  CloudMap(Device const &device, std::filesystem::path const &shaderDirectory,
           vk::raii::DescriptorSetLayout const &globalSetLayout, uint32_t framesInFlight);

  /**
   * @brief Get a frame slot's picture, to put in the global descriptor set (as a sampled image, in the General layout).
   * @param frame The frame slot.
   * @return The view.
   */
  vk::ImageView getImageView(uint32_t frame) const { return slots[frame].image.getImageView(); }

  /**
   * @brief Record the pass, before the scene is drawn. The picture is in the General layout afterwards, ready to be read by
   * the scene's vertex and fragment shaders (also when it was not baked: it then holds nothing to read).
   * @param commandBuffer The frame's command buffer.
   * @param frame The frame slot.
   * @param globalSet The frame's global descriptor set, with this frame's uniforms.
   * @param bake False if nothing reads the picture this frame (blocky clouds are off), to skip the work.
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet, bool bake);

private:
  struct Slot {
    Image image; // written by the pass as a storage image, read by the scene as a sampled one
    vk::raii::DescriptorSet set = nullptr;
  };

  Device const &device;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline pipeline = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr; // declared before the sets, which are freed back to it
  std::vector<Slot> slots;
};
