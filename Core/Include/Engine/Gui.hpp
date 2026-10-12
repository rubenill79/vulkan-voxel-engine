#pragma once

#include <cstdint>
#include <string>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Context.hpp"
#include "Engine/Device.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/Window.hpp"

/**
 * @brief The shapes the mouse cursor can take over the game's own picture (not over a window of the GUI, which asks for its own: a text field's I-beam, the edge of a window).
 */
enum class CursorShape {
  Default,
  /** @brief A pointing hand: what is under the cursor can be used (a machine's window opens, a model is taken away). */
  Hand,
  /** @brief Arrows in four directions: the view is being dragged. */
  Move,
  /** @brief A slashed circle: a click would not do what it looks like (a model that costs more than there is). */
  NotAllowed,
  /** @brief The window's edge scrolls the view (left and right, up and down, and the corners). */
  ResizeHorizontal,
  ResizeVertical,
  ResizeDiagonalNESW,
  ResizeDiagonalNWSE,
};

/**
 * @brief Owns the Dear ImGui context and its GLFW / Vulkan backends.
 *
 * Docking and multi-viewport are enabled: windows can be docked to the edges of the game window
 * (the empty middle stays see-through, so the scene shows behind it) or dragged out into their own
 * OS windows. The layout is saved to imgui.ini in the working directory.
 *
 * Per frame: beginFrame(), build the UI with ImGui calls, endFrame() (which also renders and
 * presents any windows dragged out of the game window); the renderer's overlay pass then calls
 * render() to draw the part inside the game window onto the swap chain image.
 */
class Gui {
public:
  /**
   * @brief Initialize ImGui for the window and for drawing into the renderer's swap chain images.
   * @param window The window to take input from.
   * @param context The Vulkan instance.
   * @param device The device ImGui creates its GPU resources on (must outlive the Gui).
   * @param renderer The renderer whose overlay pass the Gui draws in (supplies the target format).
   */
  Gui(Window const &window, Context const &context, Device const &device, Renderer const &renderer);

  /**
   * @brief Wait for the GPU to go idle, then shut ImGui down.
   */
  ~Gui();

  Gui(Gui const &) = delete;
  Gui &operator=(Gui const &) = delete;

  /**
   * @brief Start a new ImGui frame; ImGui calls that build windows are valid until endFrame().
   */
  void beginFrame();

  /**
   * @brief Finish the ImGui frame, prepare its draw data, and render + present any extra OS windows.
   */
  void endFrame();

  /**
   * @brief Record the prepared draw data. Call inside an active rendering pass (the renderer's overlay).
   * @param commandBuffer The command buffer to record into.
   */
  void render(vk::CommandBuffer commandBuffer) const;

  /**
   * @brief Check whether ImGui wants the mouse (the cursor is over one of its windows).
   * @return True if mouse input should not reach the game.
   */
  bool wantsMouse() const;

  /**
   * @brief Tell ImGui that a mouse button went down or up that no mouse pressed (a game controller's A button: see Gamepad).
   * @param button The GLFW mouse button code.
   * @param pressed True on press.
   */
  void addMouseButton(int button, bool pressed);

  /**
   * @brief Tell ImGui the wheel turned (a controller's triggers), for the list of the window under the cursor.
   * @param notches The turn; positive scrolls up.
   */
  void addMouseWheel(float notches);

  /**
   * @brief Draw the mouse cursor in the picture (ImGui's own arrow), and hide the system's. A game controller moves the cursor, and on a machine without a mouse the system
   * shows none.
   * @param on True to draw it.
   */
  void setSoftwareCursor(bool on);

  /**
   * @brief Allow windows of the GUI to be dragged out of the game's window and become windows of the system (the docking branch's viewports). Not in a fullscreen or
   * borderless window: the game's window covers the screen there, a window that left it would be behind it, out of reach, and be put back there by the saved layout
   * the next time too. Windows that are outside the game's window when this is turned off are brought back into it (keepWindowsReachable()).
   * @param allowed True to allow it (the start).
   */
  void setViewportsAllowed(bool allowed);

  /**
   * @brief Ask for every window of the GUI to be put back where it is in reach, in the next frame (a window that was dragged where it can't be clicked).
   */
  void requestBringWindowsBack() { bringAllBack = true; }

  /**
   * @brief Choose the shape of the cursor for this frame (ImGui asks again every frame, and a window of the GUI under the cursor sets its own after this).
   * @param shape The shape.
   */
  void setCursorShape(CursorShape shape);

  /**
   * @brief Show a small note next to the cursor for this frame (what a click would do).
   * @param text The text; lines are separated by newlines.
   */
  void showCursorHint(std::string const &text);

  /**
   * @brief Check whether ImGui wants the keyboard (e.g. a text field has focus).
   * @return True if keyboard input should not reach the game.
   */
  bool wantsKeyboard() const;

  /**
   * @brief Check whether a text field of ImGui is being typed into: the keys are letters for it, not commands for the game.
   * @return True if key presses should not reach the game.
   */
  bool wantsTextInput() const;

private:
  bool bringAllBack = false;
  // Put the windows whose title bar is not in reach (outside the game's window, or the screens) back inside it; all of them, one under another, when asked to.
  void keepWindowsReachable();

  Device const &device;
  // The pipeline rendering info handed to ImGui points at this, so it must stay put.
  vk::Format colorFormat;
};
