#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"

/**
 * @brief The HDR mode's last pass (hdr.slang): makes the swap chain's picture (scRGB, 16-bit floats, 1.0 is 80 nits) from the scene's float picture and the menus'.
 *
 * It puts the scene's white (1.0) at the paper white level, keeps what is under 1.0 as it is, rolls what is above it off toward the monitor's peak, and puts the menus
 * over the result at paper white.
 */
class HdrOutput {
public:
  /**
   * @brief Make the pipeline.
   * @param device The device.
   * @param shaderDirectory Where the compiled shaders are (hdr.spv).
   * @param targetFormat The swap chain's format.
   * @param framesInFlight How many frame slots the renderer has.
   */
  HdrOutput(Device const &device, std::filesystem::path const &shaderDirectory, vk::Format targetFormat, uint32_t framesInFlight);

  /** @brief Whether the pass can be recorded (the shader was found). */
  bool isSupported() const { return supported; }

  /**
   * @brief Record the pass, in a frame's command buffer.
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   * @param source A view of the scene's (or the upscaler's) float picture, in the shader read-only layout; it is read with a linear filter, scaled to the target.
   * @param ui A view of the menus' picture (premultiplied, in an sRGB format), in the shader read-only layout, of the target's size.
   * @param target A view of the swap chain image, in the color attachment layout.
   * @param extent The swap chain's size.
   * @param paperScale Paper white in units of 80 nits.
   * @param headroom The monitor's peak over paper white (at least 1).
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::ImageView source, vk::ImageView ui, vk::ImageView target, vk::Extent2D extent,
              float paperScale, float headroom);

private:
  Device const &device;
  bool supported = false;
  vk::raii::Sampler sampler = nullptr;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr;
  vk::raii::Pipeline pipeline = nullptr;
  std::vector<vk::raii::DescriptorSet> sets;
};
