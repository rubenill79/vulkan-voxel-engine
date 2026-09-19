module;

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define GLFW_INCLUDE_VULKAN // REQUIRED only for GLFW CreateWindowSurface.
#include <GLFW/glfw3.h>

export module Engine.Window;

/**
 * @brief Owns a GLFW window and pushes its input/resize events out via callbacks.
 *
 * Callers register callbacks once instead of polling a "was it resized" flag.
 */
export class Window {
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
   * @brief Check whether the user has requested the window be closed.
   * @return True if the window should close.
   */
  bool shouldClose() const;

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

Window::Window(std::string const &title, uint32_t width, uint32_t height) {
  glfwInit();

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  window = glfwCreateWindow(static_cast<int>(width), static_cast<int>(height), title.c_str(), nullptr, nullptr);
  if (!window) {
    throw std::runtime_error("failed to create window!");
  }
  glfwSetWindowUserPointer(window, this);
  glfwSetFramebufferSizeCallback(window, framebufferResizeCallback);
  glfwSetKeyCallback(window, keyCallbackTrampoline);
  glfwSetMouseButtonCallback(window, mouseButtonCallbackTrampoline);
  glfwSetCursorPosCallback(window, cursorPosCallbackTrampoline);
  glfwSetScrollCallback(window, scrollCallbackTrampoline);
}

Window::~Window() {
  glfwDestroyWindow(window);
  glfwTerminate();
}

bool Window::shouldClose() const {
  return glfwWindowShouldClose(window);
}

std::pair<int, int> Window::getFramebufferSize() const {
  int width = 0, height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  return {width, height};
}

VkSurfaceKHR Window::createSurface(VkInstance instance) const {
  VkSurfaceKHR surface;
  if (glfwCreateWindowSurface(instance, window, nullptr, &surface) != 0) {
    throw std::runtime_error("failed to create window surface!");
  }
  return surface;
}

std::vector<char const *> Window::getRequiredInstanceExtensions() {
  uint32_t glfwExtensionCount = 0;
  auto glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwExtensionCount);
  return std::vector<char const *>(glfwExtensions, glfwExtensions + glfwExtensionCount);
}

void Window::pollEvents() {
  glfwPollEvents();
}

void Window::waitEvents() {
  glfwWaitEvents();
}

void Window::setResizeCallback(std::function<void(int, int)> callback) {
  resizeCallback = std::move(callback);
}

void Window::setKeyCallback(std::function<void(int, bool)> callback) {
  keyCallback = std::move(callback);
}

void Window::setMouseButtonCallback(std::function<void(int, bool)> callback) {
  mouseButtonCallback = std::move(callback);
}

void Window::setCursorPosCallback(std::function<void(double, double)> callback) {
  cursorPosCallback = std::move(callback);
}

void Window::setScrollCallback(std::function<void(double, double)> callback) {
  scrollCallback = std::move(callback);
}

void Window::framebufferResizeCallback(GLFWwindow *window, int width, int height) {
  auto *self = static_cast<Window *>(glfwGetWindowUserPointer(window));
  if (self->resizeCallback) {
    self->resizeCallback(width, height);
  }
}

void Window::keyCallbackTrampoline(GLFWwindow *window, int key, int, int action, int) {
  auto *self = static_cast<Window *>(glfwGetWindowUserPointer(window));
  if (self->keyCallback && action != GLFW_REPEAT) {
    self->keyCallback(key, action == GLFW_PRESS);
  }
}

void Window::mouseButtonCallbackTrampoline(GLFWwindow *window, int button, int action, int) {
  auto *self = static_cast<Window *>(glfwGetWindowUserPointer(window));
  if (self->mouseButtonCallback) {
    self->mouseButtonCallback(button, action == GLFW_PRESS);
  }
}

void Window::cursorPosCallbackTrampoline(GLFWwindow *window, double xpos, double ypos) {
  auto *self = static_cast<Window *>(glfwGetWindowUserPointer(window));
  if (self->cursorPosCallback) {
    self->cursorPosCallback(xpos, ypos);
  }
}

void Window::scrollCallbackTrampoline(GLFWwindow *window, double xoffset, double yoffset) {
  auto *self = static_cast<Window *>(glfwGetWindowUserPointer(window));
  if (self->scrollCallback) {
    self->scrollCallback(xoffset, yoffset);
  }
}
