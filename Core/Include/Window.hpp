#pragma once

#define GLFW_INCLUDE_VULKAN // REQUIRED only for GLFW CreateWindowSurface.
#include <GLFW/glfw3.h>

class Window {
public:
  Window();
  ~Window();

  Window(const Window &) = delete;
  Window &operator=(const Window &) = delete;

  GLFWwindow *handle() const { return window; }

  bool wasFramebufferResized() const { return framebufferResized; }
  void resetFramebufferResized() { framebufferResized = false; }

private:
  static constexpr uint32_t WIDTH = 800;
  static constexpr uint32_t HEIGHT = 600;

  GLFWwindow *window = nullptr;
  bool framebufferResized = false;

  static void framebufferResizeCallback(GLFWwindow *window, int width,
                                        int height);
};
