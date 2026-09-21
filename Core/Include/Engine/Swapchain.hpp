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
  vk::Extent2D swapChainExtent;
  std::vector<vk::raii::ImageView> swapChainImageViews;

  Image colorImage;
  Image depthImage;
  Image resolvedDepthImage;
  vk::Format depthFormat = vk::Format::eUndefined;

  void createSwapChain(Device const &device, Context const &context, Window const &window);
  void createImageViews(Device const &device);
  void createColorResources(Device const &device);
  void createDepthResources(Device const &device);
  void cleanupSwapChain();
};
