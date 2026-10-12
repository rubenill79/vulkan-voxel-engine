#pragma once

#include <cstdint>
#include <functional>
#include <string>

class BuildController;
class CameraController;
class Engine;
class KeyBindings;
class LightingController;
class WeatherController;
class SaveWindow;
class SettingsWindow;

/**
 * @brief The menu bar along the top of the window, which gathers every option of the game in submenus:
 *
 * - File: quick save and load, the list of saves, quit.
 * - World: start a new world, the seed, how fast chunks load.
 * - Build: which block to place.
 * - Camera: turning toward the sun and the moon, and the camera's settings.
 * - Environment: the time of day, the sun, the moon, the sky, the ambient light, the clouds and the water.
 * - Graphics: the settings window (display, graphics, ray tracing), the quality presets, what is skipped when drawing.
 * - Performance: the frame rate, the windows with the detailed performance and thread numbers, and the performance log.
 * - Debug: wireframe, chunk borders, pausing the simulation and its speed.
 * - Help: the controls.
 *
 * The right end of the bar says what block is chosen and what the cursor points at, and for a few seconds the result of a
 * save or load. It only asks the engine and the game's components to change things, like the windows it replaces did.
 */
class MainMenu {
public:
  /**
   * @brief Create the menu.
   * @param engine The engine whose settings it changes (must outlive the menu).
   * @param seed The seed of the world being generated (must outlive the menu).
   * @param build The build controller, for the "Build" menu.
   * @param camera The camera controller, for the "Camera" menu.
   * @param lighting The lighting controller, for the "Environment" menu.
   * @param weather The weather, for its submenu of the "Environment" menu.
   * @param saves The saves window, which the "Saves..." item opens.
   * @param settings The settings window, which the "Settings..." item of the "Graphics" menu opens.
   * @param onViewDistanceChanged Called with the new view distance, in chunks, when the slider is moved.
   * @param onNewWorld Called when starting a new world is confirmed; it throws the current world away and starts another
   * from a different seed.
   * @param onFactoryDemo Called when the "Factory demo" item is chosen; it builds the demo where the camera looks.
   */
  MainMenu(Engine &engine, uint32_t const &seed, BuildController &build, CameraController &camera,
           LightingController &lighting, WeatherController &weather, SaveWindow &saves, SettingsWindow &settings,
           std::function<void(int)> onViewDistanceChanged, std::function<void()> onNewWorld, std::function<void()> onFactoryDemo);

  /**
   * @brief Add the menu bar to the current ImGui frame.
   */
  void drawGui();

  /** @brief What the "Objectives" item of the World menu does (it shows or hides the objectives' window). */
  void setOnObjectives(std::function<void()> callback) { onObjectives = std::move(callback); }

private:
  KeyBindings const &keys() const;
  Engine &engine;
  uint32_t const &seed;
  BuildController &build;
  CameraController &camera;
  LightingController &lighting;
  WeatherController &weather;
  SaveWindow &saves;
  SettingsWindow &settings;
  std::function<void(int)> onViewDistanceChanged;
  std::function<void()> onNewWorld;
  std::function<void()> onFactoryDemo;
  std::function<void()> onObjectives;

  // Set by the "New world..." item; the confirmation popup is opened from outside the menus.
  bool askNewWorld = false;
  // The last message about a save or load, and when it first showed.
  std::string shownSaveStatus;
  double saveStatusSince = 0.0;

  void drawFileMenu();
  void drawWorldMenu();
  void drawCameraMenu();
  void drawGraphicsMenu();
  void drawPerformanceMenu();
  void drawDebugMenu();
  void drawHelpMenu();
  void drawStatus();
  void drawNewWorldPopup();
};
