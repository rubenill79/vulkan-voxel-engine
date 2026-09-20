#include "Engine/Window.hpp"

#include <stdexcept>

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

std::pair<int, int> Window::getSize() const {
  int width = 0, height = 0;
  glfwGetWindowSize(window, &width, &height);
  return {width, height};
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
