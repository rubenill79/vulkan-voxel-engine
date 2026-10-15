#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/TemporalBackend.hpp"
#include "Engine/Image.hpp"

/**
 * @brief How the scene is stretched to the window's size when it is drawn smaller (the render scale).
 */
enum class UpscaleMode {
  /** @brief The picture is blitted into the swap chain image with the hardware's bilinear filter. */
  Bilinear = 0,
  /** @brief AMD's FidelityFX Super Resolution 1: edge adaptive upsampling (EASU) and sharpening (RCAS), in two full screen passes. Spatial: needs only the picture. */
  Fsr1 = 1,
  /**
   * @brief The built-in temporal upscaler: the scene is drawn with its projection moved by a sub-pixel jitter that changes every frame, a motion vector is made for each
   * pixel from the depth and the cameras, and the window's picture is made from this frame's samples and the last frames' (see temporal.slang). It also anti-aliases.
   */
  Taau = 2,
  /**
   * @brief NVIDIA DLSS Super Resolution (Dlss): the same inputs as the built-in temporal upscaler (the jitter, the motion vectors, the depth), and a network instead of
   * its blend. NVIDIA RTX GPUs only.
   */
  Dlss = 3,
  /** @brief Intel XeSS Super Resolution (Xess): the same inputs, for any GPU (matrix units on Arc, integer dot products elsewhere). */
  Xess = 4,
  /** @brief AMD FidelityFX Super Resolution 3 (Fsr3): the same inputs, for any GPU. */
  Fsr3 = 5,
};

/** @brief Whether a mode draws the scene with a jitter and keeps a history (the built-in temporal upscaler, DLSS and XeSS). */
inline bool usesTemporalHistory(UpscaleMode mode) {
  return mode == UpscaleMode::Taau || mode == UpscaleMode::Dlss || mode == UpscaleMode::Xess || mode == UpscaleMode::Fsr3;
}

/** @brief What the temporal upscaler is given of a frame (see Upscaler::recordTemporal()). */
struct TemporalInputs {
  /** @brief The scene's picture, resolved, in the color attachment layout: a view of its gamma values, and the image. */
  vk::ImageView color;
  vk::Image colorImage;
  /** @brief The scene's depth, resolved, in the DepthStencilReadOnlyOptimal layout: a view, the image and its format. */
  vk::ImageView depth;
  vk::Image depthImage;
  vk::Format depthFormat = vk::Format::eUndefined;
  /** @brief The format of the `color` view. */
  vk::Format colorFormat = vk::Format::eUndefined;
  /** @brief The size of the scene's picture. */
  vk::Extent2D renderExtent;
  /** @brief This frame's jittered clip space (with depth) to the last frame's clip space (without its jitter). */
  glm::mat4 reproject{1.0f};
  /** @brief How far the picture was moved this frame, in pixels of the scene's picture (right and down), and in clip space (x right, y up). */
  glm::vec2 jitterPixels{0.0f};
  glm::vec2 jitterNdc{0.0f};
  /** @brief True when the history is not to be used (the first frame, a cut of the camera, a change of size). */
  bool reset = false;
  /** @brief The camera's near and far planes (blocks) and vertical field of view (radians), for the libraries that take them. */
  float cameraNear = 0.1f;
  float cameraFar = 1000.0f;
  float cameraFovY = 0.8f;
  /**
   * @brief Called after the camera's motion vectors are made, with the picture of vectors in the color attachment layout (a view of it): the place to draw the vectors
   * of what moves by itself over them (ModelRenderer::recordMotion()). May be empty.
   */
  std::function<void(vk::raii::CommandBuffer const &, vk::ImageView)> drawObjectMotion;
};

/**
 * @brief The passes that make the window's picture from the scene's: the spatial ones of AMD's FSR 1 (upscale.slang: EASU makes a picture of the window's size from the
 * scene's, RCAS sharpens it into the swap chain image) and the built-in temporal one (temporal.slang).
 *
 * All of them work on the values as they are on the display, which is why the scene's image (made with the swap chain's sRGB format) is read through a view that
 * does not undo the curve (Swapchain::getSceneGammaView()), and why the last pass makes its output linear again: the swap chain's format does the encoding.
 */
class Upscaler {
public:
  /**
   * @brief Make the pipelines, if the device can (it needs nothing a Vulkan 1.3 device lacks).
   * @param device The device.
   * @param shaderDirectory Where the compiled shaders are: upscale.spv, temporal.spv.
   * @param outputFormat The format of what the last pass renders into: the swap chain's, or the HDR mode's float picture.
   * @param framesInFlight How many frame slots the renderer has.
   * @param linearScene True in the HDR mode: the scene's picture is linear light in a float format (values above 1 kept) instead of the display's sRGB values, so the
   * passes' own pictures are float too and the curve is applied to what they read of it.
   */
  Upscaler(Device const &device, std::filesystem::path const &shaderDirectory, vk::Format outputFormat, uint32_t framesInFlight, bool linearScene = false);

  /** @brief Whether the FSR 1 passes can be recorded. */
  bool isSupported() const { return supported; }

  /** @brief Whether the temporal passes can be recorded. */
  bool isTemporalSupported() const { return temporalSupported; }

  /**
   * @brief Record FSR 1, in the middle of a frame's command buffer.
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   * @param input A view of the scene's picture (its gamma values), in the color attachment layout, and the image.
   * @param inputImage The image it is a view of.
   * @param inputExtent The size of the picture.
   * @param outputView A view of the swap chain image (in the color attachment layout) in its own (sRGB) format.
   * @param outputExtent The size of the window.
   * @param sharpness How much RCAS sharpens, from 0 (not at all) to 1 (as much as it does).
   * @param outputIsSrgb Whether the output's format makes the curve (a UNORM one leaves the values as they are).
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::ImageView input, vk::Image inputImage, vk::Extent2D inputExtent,
              vk::ImageView outputView, vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb);

  /**
   * @brief Record the temporal upscaler: the motion vectors, the history's blend, and the sharpening pass into the swap chain image.
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   * @param inputs What the frame gives it.
   * @param outputView A view of the swap chain image (in the color attachment layout) in its own (sRGB) format.
   * @param outputExtent The size of the window.
   * @param sharpness How much RCAS sharpens, from 0 to 1.
   * @param outputIsSrgb Whether the output's format makes the curve.
   * @return Whether the history was started again in this frame (the picture was just this frame's), which a change of size does.
   */
  bool recordTemporal(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, TemporalInputs const &inputs, vk::ImageView outputView,
                      vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb);

  /**
   * @brief Record a vendor's temporal upscaler (DLSS, XeSS) in place of the built-in temporal blend: the motion vectors are made by the same pass, the library makes
   * the window's picture from them, and the sharpening pass puts it in the swap chain image.
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   * @param inputs What the frame gives it.
   * @param backend The library.
   * @param outputView A view of the swap chain image (in the color attachment layout) in its own (sRGB) format.
   * @param outputExtent The size of the window.
   * @param sharpness How much RCAS sharpens, from 0 to 1.
   * @param outputIsSrgb Whether the output's format makes the curve.
   * @return False if the library failed: the swap chain image was not written, and the caller should use another upscaler from now on.
   */
  bool recordBackend(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, TemporalInputs const &inputs, TemporalBackend &backend,
                     vk::ImageView outputView, vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb);

private:
  struct Slot {
    vk::raii::DescriptorSet easuSet = nullptr;
    vk::raii::DescriptorSet rcasSet = nullptr;
    vk::raii::DescriptorSet temporalSet = nullptr;
  };

  bool ensureMotionImage(vk::Extent2D renderExtent);
  void recordMotion(vk::raii::CommandBuffer const &commandBuffer, Slot &slot, TemporalInputs const &inputs, void const *params, uint32_t paramsSize);
  void drawFullscreen(vk::raii::CommandBuffer const &commandBuffer, vk::ImageView target, vk::Extent2D extent, vk::Pipeline pipeline,
                      vk::PipelineLayout layout, vk::DescriptorSet set, void const *constants, uint32_t constantSize, vk::ShaderStageFlags constantStages);

  Device const &device;
  bool supported = false;
  bool temporalSupported = false;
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
  bool linearScene = false;

  // The temporal passes.
  vk::raii::DescriptorSetLayout temporalSetLayout = nullptr;
  vk::raii::PipelineLayout temporalPipelineLayout = nullptr;
  vk::raii::Pipeline motionPipeline = nullptr;
  vk::raii::Pipeline temporalPipeline = nullptr;
  Image motion;
  Image history[2];
  vk::Extent2D motionExtent{0, 0};
  vk::Extent2D historyExtent{0, 0};
  uint32_t historyIndex = 0;
  // A vendor's upscaler: the picture it makes, of the window's size (a storage image), and which of the temporal upscalers made the last frame's picture (a
  // change starts the history again).
  Image backendOutput;
  vk::Extent2D backendOutputExtent{0, 0};
  void const *lastTemporalPath = nullptr; // null: none yet; this object: the built in one; a backend: that one
  bool historyFresh = true; // the images were just made: their contents are nothing
  vk::Format historyFormat = vk::Format::eR16G16B16A16Sfloat;
  vk::Format motionFormat = vk::Format::eR16G16Sfloat;
};
