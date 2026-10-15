#pragma once

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Context.hpp"
#include "Engine/Device.hpp"
#include "Engine/Image.hpp"
#include "Engine/Window.hpp"

/**
 * @brief The swap chain, its image views, and the multisampled color / depth attachments rendered
 * into before resolving to a swap chain image.
 *
 * Owns the attachments because they share the swap chain's extent and resize lifecycle.
 */
class Swapchain {
public:
  /**
   * @brief Create the swap chain and its attachments.
   * @param device The device to create them on.
   * @param context The context providing the presentation surface.
   * @param window The window whose framebuffer size the swap chain matches.
   */
  Swapchain(Device const &device, Context const &context, Window const &window);

  /**
   * @brief Recreate the swap chain and its attachments, e.g. after a resize.
   *
   * Blocks while the window is minimized (zero-sized framebuffer). Does nothing if the window is
   * closed while waiting.
   * @param device The device to create them on.
   * @param context The context providing the presentation surface.
   * @param window The window whose framebuffer size the swap chain matches.
   */
  void recreate(Device const &device, Context const &context, Window const &window);

  /**
   * @brief Choose the present mode for the next time the swap chain is created (see recreate()). If the surface
   * doesn't support it, mailbox is used when there is one, else FIFO (which every surface supports).
   * @param mode The mode: FIFO waits for the display's refresh (vsync), mailbox shows the newest finished frame
   * at each refresh, immediate shows frames at once (and can tear).
   */
  void setPreferredPresentMode(vk::PresentModeKHR mode) { preferredPresentMode = mode; }

  /**
   * @brief Get the present mode the swap chain was created with.
   * @return The mode.
   */
  vk::PresentModeKHR getPresentMode() const { return presentMode; }

  /**
   * @brief Get the present modes the surface supports.
   * @return The modes.
   */
  std::vector<vk::PresentModeKHR> const &getAvailablePresentModes() const { return availablePresentModes; }

  /**
   * @brief Get the swap chain surface format (format and color space).
   * @return The surface format.
   */
  vk::SurfaceFormatKHR const &getSurfaceFormat() const { return swapChainSurfaceFormat; }

  /**
   * @brief Get the format of the scene's color pictures: the multisampled attachment, the picture it is resolved into (getSceneImage()), and what the pipelines that draw the
   * scene and the water's mirrors have as their color attachment. It is the swap chain's own format while the scene is drawn as it is shown (SDR); in the HDR mode it is a
   * float format of its own (linear light, values above 1 kept), and the scene is never resolved into the swap chain image itself: the output pass (HdrOutput) makes
   * the swap chain's picture from it.
   * @return The format.
   */
  vk::Format getSceneFormat() const { return sceneFormat; }

  /**
   * @brief Get the format the game's menus are drawn in: the SDR swap chain format (an sRGB one), whatever the mode. In the HDR mode they are drawn into a picture of
   * their own (getUiImage()) that the output pass puts over the scene, so the GUI's pipelines are the same in both modes.
   * @return The format.
   */
  vk::Format getUiFormat() const { return uiFormat; }

  /**
   * @brief Ask for the HDR mode (scRGB: a 16-bit float swap chain whose 1.0 is 80 nits) the next time the swap chain is made (recreate()). It is used only if the
   * surface offers that format (isHdrSupported()); otherwise the swap chain stays SDR.
   * @param enabled True for HDR.
   */
  void setHdrRequested(bool enabled) { hdrRequested = enabled; }

  /** @brief Whether HDR was asked for (it may not be what runs: see isHdr()). */
  bool isHdrRequested() const { return hdrRequested; }

  /** @brief Whether the swap chain is the HDR one right now. */
  bool isHdr() const { return hdrActive; }

  /** @brief Whether the surface lists a format the HDR mode can use (a 16-bit float one in the extended sRGB linear color space). Known once the swap chain exists. */
  bool isHdrSupported() const { return hdrSupported; }

  /**
   * @brief Whether the scene is resolved into a picture of its own (getSceneImage()): it is drawn smaller than the window or an upscaler needs it (isScaled()), or the
   * HDR mode is on (the swap chain's picture is made by the output pass then).
   */
  bool hasSceneImage() const { return isScaled() || hdrActive; }

  /**
   * @brief The window sized float picture the upscalers make in the HDR mode, which the output pass reads (nothing in SDR).
   * @return The image.
   */
  Image const &getOutputImage() const { return outputImage; }

  /**
   * @brief The window sized picture the game's menus are drawn into in the HDR mode (nothing in SDR), in getUiFormat(): cleared to nothing at the start of the pass.
   * @return The image.
   */
  Image const &getUiImage() const { return uiImage; }

  /**
   * @brief Get the swap chain.
   * @return The swap chain.
   */
  vk::raii::SwapchainKHR const &getSwapChain() const { return swapChain; }

  /**
   * @brief Get the swap chain images.
   * @return The images, owned by the swap chain.
   */
  std::vector<vk::Image> const &getImages() const { return swapChainImages; }

  /**
   * @brief Get views of the swap chain images (same order as getImages()).
   * @return The image views.
   */
  std::vector<vk::raii::ImageView> const &getImageViews() const { return swapChainImageViews; }

  /**
   * @brief Get the extent of the swap chain images.
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getExtent() const { return swapChainExtent; }

  /**
   * @brief Choose how big the picture the scene is drawn in is, compared with the window's (the render scale): a smaller one is cheaper for the GPU and blurrier, since
   * it is stretched to the window's size by a blit afterwards. The images the scene is drawn into are made again (the GPU must be idle); the swap chain is not.
   * @param device The device.
   * @param scale From 0.25 to 1. Without a surface that can be blitted to the scale is always 1.
   */
  void setRenderScale(Device const &device, float scale);

  /** @brief Get the render scale that is used (1 when the scene is drawn at the window's size, or the surface can't be blitted to). */
  float getRenderScale() const { return scalingSupported ? renderScale : 1.0f; }

  /** @brief Whether the picture can be drawn smaller than the window's: the swap chain images can be the target of a blit. */
  bool supportsScaling() const { return scalingSupported; }

  /**
   * @brief Get the extent the scene is drawn in: the swap chain's, times the render scale.
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getRenderExtent() const { return renderExtent; }

  /** @brief Whether the scene is resolved into a picture of its own (see getSceneImage()): it is drawn smaller than the window, or an upscaler needs it. */
  bool isScaled() const { return renderExtent != swapChainExtent || keepSceneImage; }

  /**
   * @brief Say whether the scene has a picture of its own even when it is drawn at the window's size (the temporal upscaler reads it and makes the window's picture).
   * @param device The device (the pictures are made again: it must be idle).
   * @param keep True to keep it.
   */
  void setKeepSceneImage(Device const &device, bool keep);

  /** @brief Whether the scene has a picture of its own at any size (see setKeepSceneImage()). */
  bool isKeepingSceneImage() const { return keepSceneImage; }

  /**
   * @brief Get the single-sample picture the scene is resolved into when it is drawn smaller than the window, which is then stretched into the swap chain image.
   * @return The image (nothing when the scene is drawn at the window's size: it is resolved into the swap chain image itself).
   */
  Image const &getSceneImage() const { return sceneImage; }

  /**
   * @brief Get a view of the scene's picture (see getSceneImage()) in the format without the sRGB curve: what the picture's values are as they are on the display,
   * which is what an upscaler wants to work on.
   * @return The view (null when the scene is drawn at the window's size).
   */
  vk::ImageView getSceneGammaView() const { return *sceneGammaView; }

  /** @brief Get the format of the view getSceneGammaView() returns. */
  vk::Format getSceneGammaFormat() const { return sceneGammaFormat; }

  /**
   * @brief Get the depth attachment's format.
   * @return The depth format.
   */
  vk::Format getDepthFormat() const { return depthFormat; }

  /**
   * @brief Get the multisampled color attachment that gets resolved into the swap chain image.
   * @return The color attachment.
   */
  Image const &getColorImage() const { return colorImage; }

  /**
   * @brief Get the depth attachment.
   * @return The depth attachment.
   */
  Image const &getDepthImage() const { return depthImage; }

  /**
   * @brief Get the single-sample image the multisampled depth attachment is resolved into, which a shader can read.
   * @return The image (it is also a depth attachment, for the resolve).
   */
  Image const &getResolvedDepthImage() const { return resolvedDepthImage; }

private:
  vk::PresentModeKHR preferredPresentMode = vk::PresentModeKHR::eMailbox;
  vk::PresentModeKHR presentMode = vk::PresentModeKHR::eFifo;
  std::vector<vk::PresentModeKHR> availablePresentModes;
  vk::raii::SwapchainKHR swapChain = nullptr;
  std::vector<vk::Image> swapChainImages;
  vk::SurfaceFormatKHR swapChainSurfaceFormat;
  vk::Format sceneFormat = vk::Format::eUndefined;
  vk::Format uiFormat = vk::Format::eUndefined;
  bool hdrRequested = false;
  bool hdrSupported = false;
  bool hdrActive = false;
  Image outputImage;
  Image uiImage;
  vk::Extent2D swapChainExtent;
  std::vector<vk::raii::ImageView> swapChainImageViews;

  Image colorImage;
  Image depthImage;
  Image resolvedDepthImage;
  Image sceneImage;
  vk::raii::ImageView sceneGammaView = nullptr;
  vk::Format sceneGammaFormat = vk::Format::eUndefined;
  vk::Extent2D renderExtent;
  float renderScale = 1.0f;
  bool keepSceneImage = false;
  bool scalingSupported = false;
  vk::Format depthFormat = vk::Format::eUndefined;

  void createSwapChain(Device const &device, Context const &context, Window const &window);
  void createImageViews(Device const &device);
  void updateRenderExtent();
  void createColorResources(Device const &device);
  void createDepthResources(Device const &device);
};
