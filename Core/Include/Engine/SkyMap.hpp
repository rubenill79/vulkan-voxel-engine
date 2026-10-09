#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief The sky and the ground in every direction, baked into two small cube maps by a compute pass once a frame, for the surfaces that mirror it and are lit by it.
 *
 * What a glossy surface (wet ground, a metal ore, a model, ice) mirrors of the sky is the gradient from the horizon to the zenith with the glow of the sun and the
 * twilight in it, which is a dozen powers and exponentials to work out, and a rougher surface mirrors a blur of it, which is dozens of those. That cost the world's pixels
 * a good part of their time even where it was hardly used, so it is worked out here for the few thousand directions that matter and the pixels read it with one fetch.
 *  - The sky cube holds the sky as it is (level 0) and as rougher and rougher surfaces mirror it (the levels after it, blurred by the lobe of the GGX shine; see
 *    skyEnvironment() in common.slang), in the world's axes. Binding 5 of the global descriptor set.
 *  - The irradiance cube holds how much light the sky and the ground give a surface that faces each direction, as a share of the average (see skyAmbient()), which gives
 *    the ambient light a direction: blue from above, the horizon's glow from the side at sunset, the dull ground from below. Binding 8.
 * Each frame slot has its own, so that a frame never overwrites what the frame before is still reading.
 */
class SkyMap {
public:
  /** @brief The size of the sky cube's first level, in texels on a face's side, and how many levels it has (each half the size of the one before). They must match SKY_CUBE_SIZE
   * and SKY_CUBE_LEVELS in common.slang. */
  static constexpr uint32_t SIZE = 32;
  static constexpr uint32_t LEVELS = 5;
  /** @brief The size of the irradiance cube, in texels on a face's side. It must match SKY_IRRADIANCE_SIZE in common.slang. */
  static constexpr uint32_t IRRADIANCE_SIZE = 8;

  /**
   * @brief Create the compute pipeline, the sampler and the per-frame cube maps.
   * @param device The device to create them on.
   * @param shaderDirectory Where the compiled SPIR-V shaders are: skymap.spv (skyBakeMain and skyFilterMain).
   * @param globalSetLayout The layout of the global descriptor set, which the baking shader reads the frame's uniforms from.
   * @param framesInFlight How many frame slots the renderer has.
   */
  SkyMap(Device const &device, std::filesystem::path const &shaderDirectory, vk::raii::DescriptorSetLayout const &globalSetLayout,
         uint32_t framesInFlight);

  /**
   * @brief Get a frame slot's sky cube, to put in the global descriptor set (as a combined image sampler with getSampler(), in the General layout).
   * @param frame The frame slot.
   * @return The view (of type cube, with all the levels).
   */
  vk::ImageView getImageView(uint32_t frame) const { return slots[frame].sky.getImageView(); }

  /**
   * @brief Get a frame slot's irradiance cube, to put in the global descriptor set the same way.
   * @param frame The frame slot.
   * @return The view.
   */
  vk::ImageView getIrradianceView(uint32_t frame) const { return slots[frame].irradiance.getImageView(); }

  /**
   * @brief Get the sampler to read the cubes with: linear between texels and between levels, clamped at the edges (a cube map is seamless).
   * @return The sampler.
   */
  vk::Sampler getSampler() const { return *sampler; }

  /**
   * @brief Record the pass, before the scene is drawn. The cubes are in the General layout afterwards, ready to be read by the fragment shaders.
   * @param commandBuffer The frame's command buffer.
   * @param frame The frame slot.
   * @param globalSet The frame's global descriptor set, with this frame's uniforms.
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet);

private:
  struct Slot {
    Image sky;                                          // written by the pass as storage images (one per level), read by the scene as a cube
    Image irradiance;
    std::vector<vk::raii::ImageView> storageViews;      // each level of the sky cube, then the irradiance cube, as arrays of six layers
    vk::raii::DescriptorSet set = nullptr;
  };

  Device const &device;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline pipeline = nullptr;       // the first level of the sky cube
  vk::raii::Pipeline filterPipeline = nullptr; // its other levels, and the irradiance cube
  vk::raii::Sampler sampler = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr; // declared before the sets, which are freed back to it
  std::vector<Slot> slots;
};
