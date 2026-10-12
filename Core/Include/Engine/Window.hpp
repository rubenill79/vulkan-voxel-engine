#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// GLFW_INCLUDE_VULKAN is defined for the whole project (see Core/CMakeLists.txt), so this also brings
// in the Vulkan C header GLFW's surface functions need.
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

/**
 * @brief How the game's window sits on the screen.
 */
enum class WindowMode {
  /** @brief A window on the desktop, with its title bar and borders. */
  Windowed,
  /** @brief A window without borders that covers a whole monitor at the desktop's resolution: it is switched to and from quickly, and other windows can sit over it. */
  Borderless,
  /** @brief The window has the monitor to itself, at a resolution the monitor offers. */
  Fullscreen,
};

/**
 * @brief A size of the picture the display shows, as the monitor offers it.
 */
struct DisplayMode {
  /** @brief The width, in pixels. */
  int width = 0;
  /** @brief The height, in pixels. */
  int height = 0;
  /** @brief How many times a second the monitor shows a new picture; 0 if it doesn't matter or isn't known. */
  int refreshRate = 0;

  bool operator==(DisplayMode const &other) const { return width == other.width && height == other.height; }
};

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
   * @param visible False to make it without showing it (it is still rendered to: for taking pictures of the game without a window on the screen).
   */
  Window(std::string const &title, uint32_t width, uint32_t height, bool visible = true);

  /**
   * @brief Destroy the window and terminate GLFW.
   */
  ~Window();

  Window(Window const &) = delete;
  Window &operator=(Window const &) = delete;

  /**
   * @brief Set the window's icon (what the title bar and the taskbar show) from picture files, in the sizes offered so that the
   * system can pick the one that fits. A file that can't be read is skipped; with none, the icon is the default one.
   * @param files The pictures (PNG, or anything stb_image reads), for instance 16, 32, 48 and 256 pixels square.
   */
  void setIcon(std::vector<std::filesystem::path> const &files);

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
   * @brief Ask for the window to close, as if its close button was pressed.
   */
  void requestClose();

  /**
   * @brief Check whether the window covers a whole monitor (as opposed to being a window on the desktop).
   * @return True in fullscreen.
   */
  bool isFullscreen() const;

  /**
   * @brief Get the resolutions the monitor the window is on can show, largest first. Modes that differ only in refresh
   * rate or color depth are one, with the highest refresh rate.
   * @return The modes.
   */
  std::vector<DisplayMode> getVideoModes() const;

  /**
   * @brief Get the mode the monitor the window is on is using for the desktop: its own resolution, which is what
   * fullscreen looks best at.
   * @return The mode.
   */
  DisplayMode getDesktopMode() const;

  /**
   * @brief Get the size of what the window shows: in fullscreen the monitor's mode, otherwise the size of the window.
   * @return The mode (its refresh rate is 0 in a window).
   */
  DisplayMode getDisplayMode() const;

  /**
   * @brief Cover the whole monitor the window is on, showing the picture at a resolution of the monitor's. Called while
   * already in fullscreen, it changes the resolution. The window's own place and size are remembered for
   * leaveFullscreen().
   * @param mode The resolution (one of getVideoModes()).
   */
  void enterFullscreen(DisplayMode const &mode);

  /**
   * @brief Get how the window sits on the screen.
   * @return The mode.
   */
  WindowMode getMode() const;

  /**
   * @brief Take away the window's borders and make it cover the monitor it is on, at the desktop's resolution (leaving fullscreen first if it is in it). The place and
   * the size the window had are remembered for leaveBorderless() and leaveFullscreen().
   */
  void enterBorderless();

  /**
   * @brief Give the window its borders back, and its place and size from before (or the size asked for).
   * @param width The window's width; 0 for what it was before.
   * @param height The window's height; 0 for what it was before.
   */
  void leaveBorderless(int width, int height);

  /**
   * @brief Get the size the window has on the desktop: what it is now if it is a window, and what it was before if it covers the monitor.
   * @return The width and height, in screen coordinates.
   */
  std::pair<int, int> getWindowedSize() const;

  /**
   * @brief Go back from fullscreen to a window on the desktop.
   * @param width The window's width; 0 for what it was before fullscreen.
   * @param height The window's height; 0 for what it was before fullscreen.
   */
  void leaveFullscreen(int width, int height);

  /**
   * @brief Resize the window (which must not be in fullscreen).
   * @param width The new width, in screen coordinates.
   * @param height The new height, in screen coordinates.
   */
  void setWindowedSize(int width, int height);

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

  /**
   * @brief Whether the window has the keyboard focus (it is the one in front, the one a game controller should play).
   * @return True if it does.
   */
  bool isFocused() const { return glfwGetWindowAttrib(window, GLFW_FOCUSED) == GLFW_TRUE; }

  /**
   * @brief Get the size of the window's client area, in screen coordinates (the cursor's units).
   * @return The width and the height.
   */
  glm::ivec2 getClientSize() const {
    int width = 0;
    int height = 0;
    glfwGetWindowSize(window, &width, &height);
    return {width, height};
  }

  /**
   * @brief Move the cursor, as a mouse would (the window and the system see it move).
   * @param x The new position, in screen coordinates relative to the window's top-left corner.
   * @param y The new position.
   */
  void setCursorPosition(double x, double y) { glfwSetCursorPos(window, x, y); }

  /**
   * @brief Hide the system's cursor over the window (or show it again), for when the game draws one of its own.
   * @param hidden True to hide it.
   */
  void setCursorHidden(bool hidden) { glfwSetInputMode(window, GLFW_CURSOR, hidden ? GLFW_CURSOR_HIDDEN : GLFW_CURSOR_NORMAL); }

  /**
   * @brief Give the window's callbacks a key press or release that did not come from the keyboard (a game controller's button), as if it had.
   * @param key The GLFW key code.
   * @param pressed True on press.
   */
  void injectKey(int key, bool pressed) {
    if (keyCallback) {
      keyCallback(key, pressed);
    }
  }

  /**
   * @brief Give the callbacks a mouse button press or release that did not come from a mouse.
   * @param button The GLFW mouse button code.
   * @param pressed True on press.
   */
  void injectMouseButton(int button, bool pressed) {
    if (mouseButtonCallback) {
      mouseButtonCallback(button, pressed);
    }
  }

  /**
   * @brief Give the callbacks a turn of the wheel that did not come from one.
   * @param yOffset The notches (positive: away from the user, scrolling up).
   */
  void injectScroll(double yOffset) {
    if (scrollCallback) {
      scrollCallback(0.0, yOffset);
    }
  }

private:
  GLFWwindow *window = nullptr;
  // Where the window was and how big before it went fullscreen, to go back to.
  int windowedX = 100;
  int windowedY = 100;
  int windowedWidth = 1280;
  int windowedHeight = 720;
  bool borderless = false;

  GLFWmonitor *currentMonitor() const;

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
