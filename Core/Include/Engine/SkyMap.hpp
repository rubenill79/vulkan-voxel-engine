#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief The colors of the sky in every direction, baked into a small picture by a compute pass once a frame, for the surfaces that mirror it.
 *
 * What a glossy surface (wet ground, a metal ore, a model) mirrors of the sky is the gradient from the horizon to the zenith with the glow of
 * the sun and the twilight in it, which is a dozen powers and exponentials to work out. That cost the world's pixels a good part of their
 * time even where it was hardly used, so the sky is worked out here for the few thousand directions that matter and the pixels read it with
 * one fetch. The sky is the same all round the sun, so the picture has the angle from the sun's azimuth across and the height up (see
 * skyEnvironment() in common.slang). It is for the scene's shaders (binding 5 of the global descriptor set); each frame slot has its own, so that a
 * frame never overwrites what the frame before is still reading.
 */
class SkyMap {
public:
  /** @brief How many texels the picture has across (the angle from the sun) and up (the height). They must match SKY_MAP_WIDTH and SKY_MAP_HEIGHT in common.slang. */
  static constexpr uint32_t WIDTH = 64;
  static constexpr uint32_t HEIGHT = 48;

  /**
   * @brief Create the compute pipeline, the sampler and the per-frame pictures.
   * @param device The device to create them on.
   * @param shaderDirectory Where the compiled SPIR-V shaders are: skymap.spv (skyMapBakeMain).
   * @param globalSetLayout The layout of the global descriptor set, which the baking shader reads the frame's uniforms from.
   * @param framesInFlight How many frame slots the renderer has.
   */
  SkyMap(Device const &device, std::filesystem::path const &shaderDirectory, vk::raii::DescriptorSetLayout const &globalSetLayout,
         uint32_t framesInFlight);

  /**
   * @brief Get a frame slot's picture, to put in the global descriptor set (as a combined image sampler with getSampler(), in the General layout).
   * @param frame The frame slot.
   * @return The view.
   */
  vk::ImageView getImageView(uint32_t frame) const { return slots[frame].image.getImageView(); }

  /**
   * @brief Get the sampler to read the picture with: linear, clamped at the edges.
   * @return The sampler.
   */
  vk::Sampler getSampler() const { return *sampler; }

  /**
   * @brief Record the pass, before the scene is drawn. The picture is in the General layout afterwards, ready to be read by the fragment shaders.
   * @param commandBuffer The frame's command buffer.
   * @param frame The frame slot.
   * @param globalSet The frame's global descriptor set, with this frame's uniforms.
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet);

private:
  struct Slot {
    Image image; // written by the pass as a storage image, read by the scene as a sampled one
    vk::raii::DescriptorSet set = nullptr;
  };

  Device const &device;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline pipeline = nullptr;
  vk::raii::Sampler sampler = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr; // declared before the sets, which are freed back to it
  std::vector<Slot> slots;
};
