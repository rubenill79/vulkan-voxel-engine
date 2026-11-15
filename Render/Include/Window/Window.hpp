#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Events/EventBus.hpp"
#include "Input/Events.hpp"
#include "Input/Key.hpp"
#include "RHI/Instance.hpp"

struct GLFWwindow;

/**
 * @file
 * The window (GLFW), with what happens to it published as events on the bus (Docs/adr/009-graphics-foundation.md, section E). Since
 * ADR 012 (section C) that includes the keyboard and the mouse, as the engine's own `input::` events (`Input/Events.hpp`): GLFW's tokens
 * are translated in `GlfwInput.hpp` and go no further than this class.
 * Everything here belongs to the main thread: GLFW requires it, and the events are published from `pollEvents`.
 */
namespace window {

/** @brief The framebuffer changed size (in pixels, which differs from the window's size on a scaled display). 0 by 0 is a minimized window. */
struct Resized {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

/** @brief The window was minimized or restored. */
struct Iconified {
  bool iconified = false;
};

/** @brief The user asked to close the window (the button, or alt-F4). Nothing is closed by this. */
struct CloseRequested {};

struct WindowOptions {
  std::string title = "engine";
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  bool resizable = true;
};

class Window {
public:
  /** @brief Make the window with no graphics API of its own (Vulkan draws to it). `bus` may be null: nothing is published. */
  static std::expected<std::unique_ptr<Window>, std::string> create(WindowOptions const &options, events::EventBus *bus);

  ~Window();
  Window(Window const &) = delete;
  Window &operator=(Window const &) = delete;

  /** @brief The instance extensions the window system needs (`InstanceOptions::extensions`); empty if GLFW found no Vulkan. */
  static std::vector<char const *> requiredInstanceExtensions();

  /** @brief The surface to present to. It must be destroyed before the instance and after the swapchain made for it. */
  std::expected<vk::raii::SurfaceKHR, std::string> createSurface(rhi::Instance &instance);

  /** @brief Handle the system's events: the events published to the bus are queued for its next `dispatch()`. */
  void pollEvents();
  /** @brief Sleep until there is an event, or `seconds` have passed. For a minimized window, which draws nothing. */
  void waitEvents(double seconds);

  bool shouldClose() const;
  void requestClose();

  /**
   * @brief Capture the cursor for a mouse look (hidden, unbounded, with raw motion where the system has it) or give it back. Publishes
   * `input::CursorCaptureChanged` when this changes anything. While the window is not focused the system lets go of the cursor and takes
   * it again when the focus returns (`cursorCaptured()` stays true: the mode is the window's, the loss is the system's).
   */
  void setCursorCaptured(bool captured);
  bool cursorCaptured() const noexcept { return cursorCaptured_; }
  /** @brief Whether the window has the keyboard focus. */
  bool focused() const;
  /** @brief What a key says on the player's own keyboard (`"W"`, or `"Z"` where that position is Z), for a bindings screen; empty when the system has no name for it. */
  std::string keyLabel(input::Key key) const;

  /** @brief The framebuffer's size in pixels. */
  std::pair<std::uint32_t, std::uint32_t> framebufferSize() const;
  bool iconified() const;

  /** @name Driving the window by program, for a scripted run (the resizes and minimizes of the exit check).  @{ */
  void setSize(std::uint32_t width, std::uint32_t height);
  void iconify();
  void restore();
  /** @} */

  GLFWwindow *handle() const noexcept { return window_; }

private:
  Window(GLFWwindow *window, events::EventBus *bus);

  GLFWwindow *window_;
  events::EventBus *bus_;
  bool cursorCaptured_ = false;
};

} // namespace window
