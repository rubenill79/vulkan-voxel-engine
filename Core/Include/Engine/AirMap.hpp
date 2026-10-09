#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief How much of the air's scattering the sun reaches, worked out once a frame by a compute pass for a coarse grid of rays
 * through the picture and a series of distances along each, so that the scene and the sky can show shafts of light by reading it
 * (two filtered reads for a pixel) instead of every pixel following its own ray through the air, asking at each step whether the
 * clouds and the terrain's shadows let the sun through.
 *
 * The result is an array of pictures, a layer for each distance (see airmap.slang and common.slang); each frame slot has its own.
 */
class AirMap {
public:
  /** @brief How many rays there are across the picture. It must match AIR_MAP_WIDTH in common.slang. */
  static constexpr uint32_t WIDTH = 160;
  /** @brief How many down. It must match AIR_MAP_HEIGHT. */
  static constexpr uint32_t HEIGHT = 90;
  /** @brief How many distances there are along each ray, a layer for each. It must match AIR_MAP_DEPTH. */
  static constexpr uint32_t DEPTH = 48;

  /**
   * @brief Create the compute pipeline and the per-frame pictures.
   * @param device The device to create them on.
   * @param shaderDirectory Where the compiled SPIR-V shaders are: airmap.spv (airMapBakeMain).
   * @param globalSetLayout The layout of the global descriptor set, which the pass reads the frame's uniforms, the shadow map and the
   * clouds' pattern from.
   * @param framesInFlight How many frame slots the renderer has.
   */
  AirMap(Device const &device, std::filesystem::path const &shaderDirectory,
         vk::raii::DescriptorSetLayout const &globalSetLayout, uint32_t framesInFlight);

  /**
   * @brief Get a frame slot's picture, to put in the global descriptor set (as a sampled image, in the General layout).
   * @param frame The frame slot.
   * @return The view.
   */
  vk::ImageView getImageView(uint32_t frame) const { return slots[frame].image.getImageView(); }

  /**
   * @brief Record the pass, after the shadow map is drawn and the clouds' pattern is baked (CloudMap). The picture is in the General
   * layout afterwards, ready to be read by the scene's fragment shaders (also when it was not worked out: it then holds nothing to
   * read).
   * @param commandBuffer The frame's command buffer.
   * @param frame The frame slot.
   * @param globalSet The frame's global descriptor set, with this frame's uniforms.
   * @param bake False if nothing reads the picture this frame (no shafts of light), to skip the work.
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet, bool bake);

  /**
   * @brief Make the compute pipeline again, from the variant of the shader that traces rays (airmap_rt.spv: the sun reaches a point of the air if no ray to it is
   * blocked, instead of what the shadow map says) or the plain one. The device must be idle.
   * @param shaderDirectory Where the compiled SPIR-V shaders are.
   * @param rayTracingShaders Whether to use the variant with ray queries (the device must have them).
   */
  void recreatePipeline(std::filesystem::path const &shaderDirectory, bool rayTracingShaders) { createPipeline(shaderDirectory, rayTracingShaders); }

private:
  struct Slot {
    Image image; // written by the pass as a storage image, read by the scene as a sampled one
    vk::raii::DescriptorSet set = nullptr;
  };

  Device const &device;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline pipeline = nullptr;

  void createPipeline(std::filesystem::path const &shaderDirectory, bool rayTracingShaders);
  vk::raii::DescriptorPool descriptorPool = nullptr; // declared before the sets, which are freed back to it
  std::vector<Slot> slots;
};
