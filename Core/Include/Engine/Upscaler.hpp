#pragma once

#include <cstdint>
#include <filesystem>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Image.hpp"

/**
 * @brief How the scene is stretched to the window's size when it is drawn smaller (the render scale).
 */
enum class UpscaleMode {
  /** @brief The picture is blitted into the swap chain image with the hardware's bilinear filter. */
  Bilinear = 0,
  /** @brief AMD's FidelityFX Super Resolution 1: edge adaptive upsampling (EASU) and sharpening (RCAS), in two full screen passes. Spatial: needs only the picture. */
  Fsr1 = 1,
};

/**
 * @brief The two full screen passes of the spatial upscaler (upscale.slang): EASU makes a picture of the window's size from the scene's picture, RCAS sharpens it
 * into the swap chain image.
 *
 * Both work on the values as they are on the display, which is why the scene's image (made with the swap chain's sRGB format) is read through a view that does not
 * undo the curve (Swapchain::getSceneGammaView()), and why RCAS makes its output linear again: the swap chain's format does the encoding.
 */
class Upscaler {
public:
  /**
   * @brief Make the pipelines, if the device can (it needs nothing a Vulkan 1.3 device lacks).
   * @param device The device.
   * @param shaderDirectory Where the compiled shaders are: upscale.spv.
   * @param outputFormat The swap chain's format (what RCAS renders into).
   * @param framesInFlight How many frame slots the renderer has.
   */
  Upscaler(Device const &device, std::filesystem::path const &shaderDirectory, vk::Format outputFormat, uint32_t framesInFlight);

  /** @brief Whether the passes can be recorded. */
  bool isSupported() const { return supported; }

  /**
   * @brief Record the upscale, in the middle of a frame's command buffer.
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   * @param input The scene's picture, resolved, in the color attachment layout (a view of its gamma values), and its size.
   * @param inputImage The image it is a view of.
   * @param inputExtent The size of the picture.
   * @param output The swap chain image to write, in the color attachment layout, and a view of it that is of its own (sRGB) format.
   * @param outputView The view.
   * @param outputExtent The size of the window.
   * @param sharpness How much RCAS sharpens, from 0 (not at all) to 1 (as much as it does).
   * @param outputIsSrgb Whether the output's format makes the curve (a UNORM one leaves the values as they are).
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::ImageView input, vk::Image inputImage, vk::Extent2D inputExtent,
              vk::ImageView outputView, vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb);

private:
  struct Slot {
    vk::raii::DescriptorSet easuSet = nullptr;
    vk::raii::DescriptorSet rcasSet = nullptr;
  };

  Device const &device;
  bool supported = false;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Sampler sampler = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr;
  vk::raii::Pipeline easuPipeline = nullptr;
  vk::raii::Pipeline rcasPipeline = nullptr;
  std::vector<Slot> slots;
  // The picture EASU makes, of the window's size (made again when that changes: only with the device idle).
  Image intermediate;
  vk::Extent2D intermediateExtent{0, 0};
  vk::Format intermediateFormat = vk::Format::eR8G8B8A8Unorm;
};
