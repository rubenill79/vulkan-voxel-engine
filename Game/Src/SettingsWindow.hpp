#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Engine/KeyBindings.hpp"
#include "Engine/Window.hpp"

class CameraController;
class Engine;
class LightingController;

/**
 * @brief The settings window (F10, or Graphics > Settings): the options of the picture the way a game offers them, in tabs.
 *
 * - Display: how the window sits on the screen (a window, a borderless window over the monitor, or fullscreen), the resolution, VSync, a limit to the frame rate, the
 *   field of view. A change of window or resolution is staged and applied with a button, and then has to be kept in a box that reverts it by itself after a few seconds
 *   (the picture could be one the monitor can't show).
 * - Graphics: the graphics card (kept with the settings and used from the next start, since the device is made once), a quality preset (Low to Ultra; "Custom" when what
 *   is set is none of them), anti-aliasing, texture filtering, materials, shadows, how far the world is drawn, water, haze, clouds. Everything but the display and the
 *   graphics card takes effect as it is changed.
 * - Ray tracing: when the GPU can do it (see Device::supportsRayTracing()), the sun's shadows found with rays instead of a shadow map, and how soft and how far.
 * - Advanced: what is skipped when drawing, and how much of a frame goes to loading the world.
 *
 * It only asks the engine and the game's components to change things: what it shows is read from them every frame, so a setting changed elsewhere (a menu, a key) shows up.
 */
class SettingsWindow {
public:
  /**
   * @brief Create the window (hidden).
   * @param engine The engine whose settings it changes (must outlive the window).
   * @param camera The camera controller, for the field of view.
   * @param lighting The lighting controller, which keeps the water's, the air's and the clouds' settings.
   * @param onViewDistanceChanged Called with the new view distance, in chunks, when it is changed.
   */
  SettingsWindow(Engine &engine, CameraController &camera, LightingController &lighting, std::function<void(int)> onViewDistanceChanged);

  /** @brief Whether the window is shown (a flag to bind a menu item to). */
  bool &visible() { return shown; }

  /**
   * @brief Show the window with one of its tabs in front.
   * @param tab "Display", "Controls", "Graphics", "Ray tracing" or "Advanced".
   */
  void showTab(std::string tab) {
    shown = true;
    pendingTab = std::move(tab);
  }

  /**
   * @brief Add the window to the current ImGui frame (when it is shown), and the box that asks whether to keep a new display mode (when there is one).
   */
  void drawGui();

  /** @brief How many quality presets there are (Low, Medium, High, Ultra). */
  static int presetCount();

  /**
   * @brief Get a preset's name.
   * @param index From 0 to presetCount() - 1.
   * @return The name.
   */
  static char const *presetName(int index);

  /**
   * @brief Set what a preset sets: the anti-aliasing, the texture filtering, the shadows, the view distance, the plants, the materials, the water and the air.
   * @param index From 0 to presetCount() - 1.
   */
  void applyPreset(int index);

  /**
   * @brief Find the preset that what is set is the same as.
   * @return Its index, or -1 if none (the settings are "Custom").
   */
  int currentPreset() const;

  /**
   * @brief Add the controls of the "what is skipped when drawing" options (the frustum, the caves, the occlusion, the sun's shadow culling, the order and the faces that
   * look away) to the current menu or window.
   * @param engine The engine.
   */
  static void drawCullingControls(Engine &engine);

private:
  Engine &engine;
  CameraController &camera;
  LightingController &lighting;
  std::function<void(int)> onViewDistanceChanged;
  bool shown = false;
  std::string pendingTab; // the tab to bring to the front the next time the window is drawn

  // The controls tab: the key that is being waited for (an action and which of its keys), what the last change did to another action, and whether the tab was drawn in
  // this frame (a key is not waited for once it is not on show).
  std::optional<std::pair<Action, int>> capturing;
  std::string bindingNotice;
  bool controlsDrawn = false;

  // The display tab works on a copy of how the window sits until Apply is pressed.
  bool staged = false;
  WindowMode stagedMode = WindowMode::Windowed;
  std::vector<DisplayMode> videoModes;
  int stagedModeIndex = 0;
  int stagedWidth = 1280;
  int stagedHeight = 720;
  // After Apply: what to go back to if the new mode is not kept, and when the box asking about it gives up.
  struct Previous {
    WindowMode mode;
    DisplayMode resolution;
    std::pair<int, int> windowSize;
  };
  std::optional<Previous> previous;
  double keepDeadline = 0.0;
  bool askKeep = false;

  void syncStaged();
  void drawDisplayTab();
  void drawControlsTab();
  void stopCapture();
  void drawGraphicsTab();
  void drawGpuControls();
  void drawRayTracingTab();
  void drawAdvancedTab();
  void drawKeepDisplayBox();
};
