#include "Window/Window.hpp"

#include <format>
#include <mutex>
#include <optional>

#include <GLFW/glfw3.h>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Window/GlfwInput.hpp"

namespace window {

namespace {

logging::Channel const windowChannel{"window"};

/** GLFW is started by the first window and stopped by the last. Main thread only, like GLFW itself. */
int liveWindows = 0;

void onGlfwError(int code, char const *description) { logging::error(windowChannel, "GLFW error {}: {}", code, description); }

Window *ownerOf(GLFWwindow *handle) { return static_cast<Window *>(glfwGetWindowUserPointer(handle)); }

} // namespace

Window::Window(GLFWwindow *window, events::EventBus *bus) : window_(window), bus_(bus) {}

Window::~Window() {
  glfwDestroyWindow(window_);
  if (--liveWindows == 0) {
    glfwTerminate();
  }
}

std::expected<std::unique_ptr<Window>, std::string> Window::create(WindowOptions const &options, events::EventBus *bus) {
  glfwSetErrorCallback(onGlfwError);
  if (liveWindows == 0 && glfwInit() != GLFW_TRUE) {
    return std::unexpected("GLFW did not start");
  }
  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, options.resizable ? GLFW_TRUE : GLFW_FALSE);
  GLFWwindow *handle = glfwCreateWindow(static_cast<int>(options.width), static_cast<int>(options.height), options.title.c_str(), nullptr, nullptr);
  if (handle == nullptr) {
    if (liveWindows == 0) {
      glfwTerminate();
    }
    return std::unexpected("GLFW could not make the window");
  }
  ++liveWindows;

  std::unique_ptr<Window> result(new Window(handle, bus));
  glfwSetWindowUserPointer(handle, result.get());
  glfwSetFramebufferSizeCallback(handle, [](GLFWwindow *w, int width, int height) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(Resized{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)});
    }
  });
  glfwSetWindowIconifyCallback(handle, [](GLFWwindow *w, int iconified) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(Iconified{iconified == GLFW_TRUE});
    }
  });
  glfwSetWindowCloseCallback(handle, [](GLFWwindow *w) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(CloseRequested{});
    }
  });

  // The keyboard and the mouse, as the engine's own events (ADR 012, section C). ImGui's platform backend installs its callbacks after
  // these and calls them in turn (its `install_callbacks` chains to what was there), so both see every event.
  glfwSetKeyCallback(handle, [](GLFWwindow *w, int token, int /*scancode*/, int action, int mods) {
    Window *const self = ownerOf(w);
    if (self == nullptr || self->bus_ == nullptr) {
      return;
    }
    input::Key const key = keyFromGlfw(token);
    std::optional<input::ButtonAction> const what = actionFromGlfw(action);
    if (key != input::Key::None && what) {
      self->bus_->publish(input::KeyEvent{key, *what, modifiersFromGlfw(mods)});
    }
  });
  glfwSetMouseButtonCallback(handle, [](GLFWwindow *w, int button, int action, int mods) {
    Window *const self = ownerOf(w);
    if (self == nullptr || self->bus_ == nullptr) {
      return;
    }
    std::optional<input::MouseButton> const which = mouseButtonFromGlfw(button);
    std::optional<input::ButtonAction> const what = actionFromGlfw(action);
    if (which && what) {
      self->bus_->publish(input::MouseButtonEvent{*which, *what, modifiersFromGlfw(mods)});
    }
  });
  glfwSetCursorPosCallback(handle, [](GLFWwindow *w, double x, double y) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(input::CursorMoved{{x, y}});
    }
  });
  glfwSetScrollCallback(handle, [](GLFWwindow *w, double x, double y) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(input::Scrolled{{x, y}});
    }
  });
  glfwSetCharCallback(handle, [](GLFWwindow *w, unsigned int codepoint) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(input::TextInput{static_cast<char32_t>(codepoint)});
    }
  });
  glfwSetWindowFocusCallback(handle, [](GLFWwindow *w, int focused) {
    if (Window *const self = ownerOf(w); self != nullptr && self->bus_ != nullptr) {
      self->bus_->publish(input::FocusChanged{focused == GLFW_TRUE});
    }
  });
  return result;
}

std::vector<char const *> Window::requiredInstanceExtensions() {
  // GLFW has to be started to answer; a program with no window yet starts it for this and the first window keeps it.
  bool const started = liveWindows > 0 || glfwInit() == GLFW_TRUE;
  std::vector<char const *> result;
  if (started && glfwVulkanSupported() == GLFW_TRUE) {
    std::uint32_t count = 0;
    char const **const names = glfwGetRequiredInstanceExtensions(&count);
    if (names != nullptr) {
      result.assign(names, names + count);
    }
  }
  return result;
}

std::expected<vk::raii::SurfaceKHR, std::string> Window::createSurface(rhi::Instance &instance) {
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkResult const created = glfwCreateWindowSurface(static_cast<VkInstance>(*instance.vulkan()), window_, nullptr, &surface);
  if (created != VK_SUCCESS) {
    return std::unexpected(std::format("cannot make the window's surface: {}", vk::to_string(static_cast<vk::Result>(created))));
  }
  return vk::raii::SurfaceKHR(instance.vulkan(), surface);
}

void Window::pollEvents() { glfwPollEvents(); }

void Window::waitEvents(double seconds) { glfwWaitEventsTimeout(seconds); }

bool Window::shouldClose() const { return glfwWindowShouldClose(window_) == GLFW_TRUE; }

void Window::requestClose() { glfwSetWindowShouldClose(window_, GLFW_TRUE); }

void Window::setCursorCaptured(bool captured) {
  if (captured == cursorCaptured_) {
    return;
  }
  cursorCaptured_ = captured;
  glfwSetInputMode(window_, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
  if (glfwRawMouseMotionSupported() == GLFW_TRUE) {
    glfwSetInputMode(window_, GLFW_RAW_MOUSE_MOTION, captured ? GLFW_TRUE : GLFW_FALSE);
  }
  if (bus_ != nullptr) {
    bus_->publish(input::CursorCaptureChanged{captured});
  }
}

bool Window::focused() const { return glfwGetWindowAttrib(window_, GLFW_FOCUSED) == GLFW_TRUE; }

std::string Window::keyLabel(input::Key key) const {
  int const token = glfwKeyOf(key);
  if (token == GLFW_KEY_UNKNOWN) {
    return {};
  }
  char const *const name = glfwGetKeyName(token, 0);
  return name != nullptr ? std::string(name) : std::string();
}

std::pair<std::uint32_t, std::uint32_t> Window::framebufferSize() const {
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(window_, &width, &height);
  return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

bool Window::iconified() const { return glfwGetWindowAttrib(window_, GLFW_ICONIFIED) == GLFW_TRUE; }

void Window::setSize(std::uint32_t width, std::uint32_t height) { glfwSetWindowSize(window_, static_cast<int>(width), static_cast<int>(height)); }

void Window::iconify() { glfwIconifyWindow(window_); }

void Window::restore() { glfwRestoreWindow(window_); }

} // namespace window
