#pragma once

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

/**
 * @brief What a temporal upscaler library (DLSS, XeSS, ...) is given for a frame: the pictures it reads and the one it writes, and how the frame was jittered.
 *
 * The views are of whole images (one mip, one layer). The layouts: `color`, `depth` and `motion` as they are for sampling (ShaderReadOnlyOptimal, and
 * DepthStencilReadOnlyOptimal for the depth), `output` General.
 */
struct TemporalBackendInputs {
  /**
   * @brief The scene's picture, resolved; its image and the view's format. In SDR it is the values the display shows (a UNORM view of the sRGB image); in the HDR mode (`hdr`) it is
   * linear light in a float format, where 1 is paper white and what is a light is above it.
   */
  vk::ImageView color;
  vk::Image colorImage;
  vk::Format colorFormat = vk::Format::eUndefined;
  /**
   * @brief True when the color is HDR (linear, values above 1 kept) and the library has to be told so: DLSS's IsHDR, XeSS without its LDR flag, FSR 3's high dynamic range
   * without its non linear color space. It does not change from frame to frame unless the HDR mode is switched, which makes the library's feature again.
   */
  bool hdr = false;
  /** @brief The scene's depth, resolved (0 near, 1 far). */
  vk::ImageView depth;
  vk::Image depthImage;
  vk::Format depthFormat = vk::Format::eUndefined;
  /** @brief The motion vectors: where each pixel's surface was in the last frame's picture minus where it is in this one, in units of the picture (0 to 1 across), x to the right and y down. */
  vk::ImageView motion;
  vk::Image motionImage;
  vk::Format motionFormat = vk::Format::eUndefined;
  /** @brief What the library writes, of the window's size: a storage image. */
  vk::ImageView output;
  vk::Image outputImage;
  vk::Format outputFormat = vk::Format::eUndefined;
  /** @brief The size of the scene's pictures and the window's. */
  vk::Extent2D renderExtent;
  vk::Extent2D outputExtent;
  /** @brief How far the scene's projection was moved this frame, in pixels of the scene's picture (right and down). */
  glm::vec2 jitterPixels{0.0f};
  /** @brief True when there is no history to follow (the first frame, a cut of the camera). */
  bool reset = false;
  /** @brief The camera: the distances of its near and far planes (in blocks) and its vertical field of view (radians), which some libraries take for their depth. */
  float cameraNear = 0.1f;
  float cameraFar = 1000.0f;
  float cameraFovY = 0.8f;
};

/**
 * @brief A vendor's temporal upscaler: the window's picture from the scene's drawn smaller, with the jitter, the depth and the motion vectors that the built-in
 * temporal upscaler takes too (see Upscaler). Dlss and Xess are two.
 */
class TemporalBackend {
public:
  virtual ~TemporalBackend() = default;

  /**
   * @brief Record the upscaler. Its feature (the network and its history) is made, in the same command buffer, the first time and when the sizes change; the device
   * must be idle then (the caller makes the scene's pictures again only with it idle, which is when the sizes change).
   * @param commandBuffer The frame's commands, outside a render pass. Its pipeline, descriptor and push constant state is not what it was afterwards.
   * @param inputs What the frame gives it.
   * @return False if it could not run (the output is not written: the caller must do something else).
   */
  virtual bool evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) = 0;

  /** @brief Whether the library wants the depth in the ShaderReadOnlyOptimal layout (rather than the DepthStencilReadOnlyOptimal one it has been in). */
  virtual bool wantsShaderReadOnlyDepth() const { return false; }

  /** @brief Whether the feature (what holds the network and its history in the GPU's memory) is made. */
  virtual bool hasFeature() const = 0;

  /** @brief Let go of the feature, which is made again by the next evaluate(). The device must be idle. */
  virtual void releaseFeature() = 0;
};
