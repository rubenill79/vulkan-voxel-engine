#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// GLFW_INCLUDE_VULKAN is defined for the whole project (see Core/CMakeLists.txt), so this also brings
// in the Vulkan C header GLFW's surface functions need.
#include <GLFW/glfw3.h>

/**
 * @brief Owns a GLFW window and pushes its input/resize events out via callbacks.
 *
 * Callers register callbacks once instead of polling a "was it resized" flag.
 */
class Window {
public:
  /**
   * @brief Create and show a window.
   * @param title The window title.
   * @param width The initial window width, in pixels.
   * @param height The initial window height, in pixels.
   */
  Window(std::string const &title, uint32_t width, uint32_t height);

  /**
   * @brief Destroy the window and terminate GLFW.
   */
  ~Window();

  Window(Window const &) = delete;
  Window &operator=(Window const &) = delete;

  /**
   * @brief Get the underlying GLFW window, for libraries that need it directly (e.g. Dear ImGui).
   * @return The GLFW window handle.
   */
  GLFWwindow *getHandle() const { return window; }

  /**
   * @brief Check whether the user has requested the window be closed.
   * @return True if the window should close.
   */
  bool shouldClose() const;

  /**
   * @brief Get the window's size in screen coordinates, the unit the cursor position is reported in.
   * @return The width and height, in screen coordinates (not pixels, on high-DPI displays).
   */
  std::pair<int, int> getSize() const;

  /**
   * @brief Get the current framebuffer size.
   * @return The framebuffer width and height, in pixels.
   */
  std::pair<int, int> getFramebufferSize() const;

  /**
   * @brief Create a Vulkan surface presenting to this window.
   * @param instance The Vulkan instance to create the surface with.
   * @return The created surface; the caller owns it.
   */
  VkSurfaceKHR createSurface(VkInstance instance) const;

  /**
   * @brief Get the instance extensions GLFW needs to present to a window.
   * @return The required extension names.
   */
  static std::vector<char const *> getRequiredInstanceExtensions();

  /**
   * @brief Poll and dispatch pending window/input events for all windows.
   */
  static void pollEvents();

  /**
   * @brief Block until at least one window/input event arrives.
   */
  static void waitEvents();

  /**
   * @brief Set the callback invoked when the framebuffer is resized.
   * @param callback Receives the new width and height, in pixels.
   */
  void setResizeCallback(std::function<void(int, int)> callback);

  /**
   * @brief Set the callback invoked on key press/release (repeats are not reported).
   * @param callback Receives the GLFW key code and whether it was pressed (true) or released (false).
   */
  void setKeyCallback(std::function<void(int, bool)> callback);

  /**
   * @brief Set the callback invoked on mouse button press/release.
   * @param callback Receives the GLFW mouse button and whether it was pressed (true) or released (false).
   */
  void setMouseButtonCallback(std::function<void(int, bool)> callback);

  /**
   * @brief Set the callback invoked when the cursor moves.
   * @param callback Receives the new cursor position, in screen coordinates.
   */
  void setCursorPosCallback(std::function<void(double, double)> callback);

  /**
   * @brief Set the callback invoked on scroll wheel input.
   * @param callback Receives the horizontal and vertical scroll offsets.
   */
  void setScrollCallback(std::function<void(double, double)> callback);

private:
  GLFWwindow *window = nullptr;

  std::function<void(int, int)> resizeCallback;
  std::function<void(int, bool)> keyCallback;
  std::function<void(int, bool)> mouseButtonCallback;
  std::function<void(double, double)> cursorPosCallback;
  std::function<void(double, double)> scrollCallback;

  static void framebufferResizeCallback(GLFWwindow *window, int width, int height);
  static void keyCallbackTrampoline(GLFWwindow *window, int key, int scancode, int action, int mods);
  static void mouseButtonCallbackTrampoline(GLFWwindow *window, int button, int action, int mods);
  static void cursorPosCallbackTrampoline(GLFWwindow *window, double xpos, double ypos);
  static void scrollCallbackTrampoline(GLFWwindow *window, double xoffset, double yoffset);
};
