#include "Engine/Window.hpp"

#include <algorithm>
#include <stdexcept>

#include <stb_image.h>

Window::Window(std::string const &title, uint32_t width, uint32_t height, bool visible) {
  glfwInit();

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
  glfwWindowHint(GLFW_VISIBLE, visible ? GLFW_TRUE : GLFW_FALSE);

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

void Window::setIcon(std::vector<std::filesystem::path> const &files) {
  std::vector<GLFWimage> images;
  for (std::filesystem::path const &file : files) {
    int width = 0, height = 0, channels = 0;
    unsigned char *pixels = stbi_load(file.string().c_str(), &width, &height, &channels, 4);
    if (pixels) {
      images.push_back(GLFWimage{.width = width, .height = height, .pixels = pixels});
    }
  }
  if (!images.empty()) {
    glfwSetWindowIcon(window, static_cast<int>(images.size()), images.data());
  }
  for (GLFWimage const &image : images) {
    stbi_image_free(image.pixels);
  }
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

void Window::requestClose() {
  glfwSetWindowShouldClose(window, GLFW_TRUE);
}

bool Window::isFullscreen() const {
  return glfwGetWindowMonitor(window) != nullptr;
}

GLFWmonitor *Window::currentMonitor() const {
  if (GLFWmonitor *monitor = glfwGetWindowMonitor(window)) {
    return monitor;
  }
  // On the desktop: the monitor that has most of the window on it.
  int windowX = 0, windowY = 0, windowWidth = 0, windowHeight = 0;
  glfwGetWindowPos(window, &windowX, &windowY);
  glfwGetWindowSize(window, &windowWidth, &windowHeight);
  GLFWmonitor *best = glfwGetPrimaryMonitor();
  long bestOverlap = -1;
  int count = 0;
  GLFWmonitor **monitors = glfwGetMonitors(&count);
  for (int i = 0; i < count; ++i) {
    GLFWvidmode const *mode = glfwGetVideoMode(monitors[i]);
    if (!mode) {
      continue;
    }
    int monitorX = 0, monitorY = 0;
    glfwGetMonitorPos(monitors[i], &monitorX, &monitorY);
    long overlapX = std::max(0, std::min(windowX + windowWidth, monitorX + mode->width) - std::max(windowX, monitorX));
    long overlapY = std::max(0, std::min(windowY + windowHeight, monitorY + mode->height) - std::max(windowY, monitorY));
    if (overlapX * overlapY > bestOverlap) {
      bestOverlap = overlapX * overlapY;
      best = monitors[i];
    }
  }
  return best;
}

std::vector<DisplayMode> Window::getVideoModes() const {
  GLFWmonitor *monitor = currentMonitor();
  GLFWvidmode const *desktop = glfwGetVideoMode(monitor);
  int count = 0;
  GLFWvidmode const *modes = glfwGetVideoModes(monitor, &count);

  // One entry per resolution, at the desktop's color depth, with the highest refresh rate it comes with.
  std::vector<DisplayMode> result;
  for (int i = 0; i < count; ++i) {
    if (desktop && modes[i].redBits != desktop->redBits) {
      continue;
    }
    auto same = std::ranges::find_if(result, [&](DisplayMode const &mode) {
      return mode.width == modes[i].width && mode.height == modes[i].height;
    });
    if (same == result.end()) {
      result.push_back(DisplayMode{modes[i].width, modes[i].height, modes[i].refreshRate});
    } else {
      same->refreshRate = std::max(same->refreshRate, modes[i].refreshRate);
    }
  }
  std::ranges::sort(result, [](DisplayMode const &a, DisplayMode const &b) {
    return a.width != b.width ? a.width > b.width : a.height > b.height;
  });
  return result;
}

DisplayMode Window::getDesktopMode() const {
  GLFWvidmode const *mode = glfwGetVideoMode(currentMonitor());
  return mode ? DisplayMode{mode->width, mode->height, mode->refreshRate} : DisplayMode{};
}

DisplayMode Window::getDisplayMode() const {
  if (isFullscreen()) {
    return getDesktopMode(); // the monitor is running the mode the window asked for
  }
  auto [width, height] = getSize();
  return DisplayMode{width, height, 0};
}

WindowMode Window::getMode() const {
  return isFullscreen() ? WindowMode::Fullscreen : (borderless ? WindowMode::Borderless : WindowMode::Windowed);
}

std::pair<int, int> Window::getWindowedSize() const {
  if (isFullscreen() || borderless) {
    return {windowedWidth, windowedHeight};
  }
  return getSize();
}

void Window::enterBorderless() {
  if (isFullscreen()) {
    leaveFullscreen(0, 0);
  }
  GLFWmonitor *monitor = currentMonitor();
  GLFWvidmode const *mode = glfwGetVideoMode(monitor);
  if (!mode) {
    return;
  }
  if (!borderless) {
    glfwGetWindowPos(window, &windowedX, &windowedY);
    glfwGetWindowSize(window, &windowedWidth, &windowedHeight);
  }
  int monitorX = 0, monitorY = 0;
  glfwGetMonitorPos(monitor, &monitorX, &monitorY);
  glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
  glfwSetWindowPos(window, monitorX, monitorY);
  glfwSetWindowSize(window, mode->width, mode->height);
  borderless = true;
}

void Window::leaveBorderless(int width, int height) {
  if (!borderless) {
    return;
  }
  glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_TRUE);
  glfwSetWindowPos(window, windowedX, windowedY);
  glfwSetWindowSize(window, width > 0 ? width : windowedWidth, height > 0 ? height : windowedHeight);
  borderless = false;
}

void Window::enterFullscreen(DisplayMode const &mode) {
  if (borderless) {
    leaveBorderless(0, 0); // (the place and size the window had come back, and are what fullscreen remembers)
  }
  GLFWmonitor *monitor = glfwGetWindowMonitor(window);
  if (!monitor) {
    glfwGetWindowPos(window, &windowedX, &windowedY);
    glfwGetWindowSize(window, &windowedWidth, &windowedHeight);
    monitor = currentMonitor();
  }
  glfwSetWindowMonitor(window, monitor, 0, 0, mode.width, mode.height,
                       mode.refreshRate > 0 ? mode.refreshRate : GLFW_DONT_CARE);
}

void Window::leaveFullscreen(int width, int height) {
  if (!isFullscreen()) {
    return;
  }
  glfwSetWindowMonitor(window, nullptr, windowedX, windowedY, width > 0 ? width : windowedWidth,
                       height > 0 ? height : windowedHeight, GLFW_DONT_CARE);
}

void Window::setWindowedSize(int width, int height) {
  if (!isFullscreen()) {
    glfwSetWindowSize(window, width, height);
  }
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
