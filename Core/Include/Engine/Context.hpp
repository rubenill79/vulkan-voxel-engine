#pragma once

#include <string>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Window.hpp"

/**
 * @brief Owns the Vulkan loader, instance, debug messenger and the window's presentation surface.
 */
class Context {
public:
  /**
   * @brief Create the Vulkan instance and a surface presenting to the given window.
   * @param window The window to create the presentation surface for.
   * @param appName The application name reported to the Vulkan implementation.
   * @param enableValidation Whether to enable the Khronos validation layer and debug messenger.
   */
  Context(Window const &window, std::string const &appName, bool enableValidation);

  /**
   * @brief Get the Vulkan instance.
   * @return The Vulkan instance.
   */
  vk::raii::Instance const &getInstance() const { return instance; }

  /**
   * @brief Get the window's presentation surface.
   * @return The presentation surface.
   */
  vk::raii::SurfaceKHR const &getSurface() const { return surface; }

  /**
   * @brief Silence one specific validation warning that is not ours: while an extra ImGui OS window
   * is being created, ImGui's Vulkan backend transitions the new swap chain's images before any
   * has been acquired, which the validation layer reports.
   * @param mute True to drop that one warning, false to print it again.
   */
  static void muteImGuiViewportSwapchainWarning(bool mute);

private:
  // Declared in creation order: C++ destroys members in reverse declaration order, so the surface
  // goes before the debug messenger, which goes before the instance.
  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;

  void createInstance(std::string const &appName, bool enableValidation);
  void setupDebugMessenger();
  void createSurface(Window const &window);
};
