#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "Engine/BinaryIO.hpp"
#include "Engine/CameraComponent.hpp"
#include "Engine/ChunkStreamer.hpp"
#include "Engine/Context.hpp"
#include "Engine/DebugOverlay.hpp"
#include "Engine/FrameLimiter.hpp"
#include "Engine/FarTerrain.hpp"
#include "Engine/Gamepad.hpp"
#include "Engine/Device.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Gui.hpp"
#include "Engine/Input.hpp"
#include "Engine/PerformanceLog.hpp"
#include "Engine/Ray.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/Settings.hpp"
#include "Engine/Window.hpp"
#include "Engine/World.hpp"

/**
 * @brief Everything needed to start the engine.
 */
struct EngineConfig {
  std::string appName = "Vulkan Voxel Engine";
  /** @brief Picture files of the window's icon, in a few sizes (see Window::setIcon()), relative to the working directory. */
  std::vector<std::filesystem::path> windowIcons;
  uint32_t width = 1280;
  uint32_t height = 720;
  /** @brief Whether the window is shown (hidden, the game still renders: see Renderer::requestScreenshot()). */
  bool windowVisible = true;
  /** @brief Where the compiled shaders (scene.spv, shadow.spv, lines.spv) are, relative to the working directory. */
  std::filesystem::path shaderDirectory = "Shaders";
  /**
   * @brief How many finished chunk meshes the world takes from its worker threads per frame and queues for
   * the GPU (spreads out big changes; meshing itself happens on the workers).
   */
  uint32_t maxChunkMeshesPerFrame = 32;
  /**
   * @brief How many worker threads generate terrain and mesh chunks (one pool for both, so that between them they
   * never take more cores than this); 0 picks a number from the machine's core count. The workers run at a
   * slightly lower priority than the main thread.
   */
  uint32_t workerThreads = 0;
  /**
   * @brief About how many milliseconds of each frame the main thread may spend adding generated chunks and
   * finished meshes to the world (see Engine::setStreamingBudget()).
   */
  float streamingBudgetMs = 2.0f;
  /** @brief How many simulation ticks make up a second of simulated time (see Component::fixedUpdate()). */
  uint32_t ticksPerSecond = 60;
  /** @brief The most ticks run in one frame; if the frame took longer than that, the simulation falls behind. */
  uint32_t maxTicksPerFrame = 5;
  /** @brief The width and height of the sun's shadow maps, in texels; bigger maps give sharper shadows. */
  uint32_t shadowMapSize = 4096;
  /**
   * @brief How far from what the camera looks at, in blocks, the sun casts shadows (see
   * Engine::setShadowDistance()); 0 means without limit.
   */
  float shadowDistance = 768.0f;
  /**
   * @brief The most anti-aliasing samples per pixel (2, 4, 8, ...); 0 means as many as the GPU supports. Fewer
   * samples are cheaper for the GPU and use less memory, but edges are less smooth.
   */
  uint32_t msaaSamples = 0;
  /** @brief Whether to use the GPU's ray tracing (acceleration structures and ray queries) if it has it. */
  bool rayTracing = true;
  /**
   * @brief The name of the GPU to use, as Device::getGpus() lists it. Empty picks the best one that can run the engine (a discrete GPU before an integrated
   * one); so does a name that no suitable GPU of this machine has.
   */
  std::string gpu;
  /**
   * @brief A GPU asked for by the environment (GAME_GPU) for this run only: it wins over `gpu`, and is not kept with the settings (as the settings window's choice is).
   * Empty for none.
   */
  std::string gpuOverride;
  /** @brief How many chunks around the camera's focus the debug chunk borders (F6) are drawn for. */
  int chunkBorderRadius = 3;
  /** @brief Where saves are kept (created when the first one is written), relative to the working directory. */
  std::filesystem::path saveDirectory = "Saves";
  /** @brief Where performance logs (F2) are written, relative to the working directory. */
  std::filesystem::path logDirectory = "Logs";
#ifdef NDEBUG
  bool enableValidation = false;
#else
  bool enableValidation = true;
#endif
};

/**
 * @brief A save file found in the saves directory.
 */
struct SaveInfo {
  /** @brief The name to load it by (the file name without its extension). */
  std::string name;
  /** @brief The file's size, in bytes. */
  uint64_t sizeBytes = 0;
  /** @brief When it was last written. */
  std::time_t modified = 0;
};

/**
 * @brief Top-level orchestrator: owns the subsystems and the entities, and drives the main loop.
 */
class Engine {
public:
  /**
   * @brief Open the window and bring up Vulkan and the renderer.
   * @param config The engine configuration.
   */
  explicit Engine(EngineConfig const &config);

  /**
   * @brief Stop the worker threads, then take everything down.
   */
  ~Engine();

  Engine(Engine const &) = delete;
  Engine &operator=(Engine const &) = delete;

  /**
   * @brief Run the main loop until the window is closed.
   */
  void run();

  /**
   * @brief Create an entity owned by the engine.
   * @param name The entity's name.
   * @return The new entity; valid until destroyEntity() or the engine is destroyed.
   */
  Entity *createEntity(std::string const &name);

  /**
   * @brief Destroy an entity. Deferred to the start of the next frame, so it is safe to call while
   * entities are being updated.
   * @param entity The entity to destroy.
   */
  void destroyEntity(Entity *entity);

  /**
   * @brief Set the camera the scene is rendered from.
   * @param camera The camera component (its entity also needs a TransformComponent).
   */
  void setActiveCamera(CameraComponent *camera) { activeCamera = camera; }

  /**
   * @brief Get the device, e.g. to create meshes and textures.
   * @return The device.
   */
  Device const &getDevice() const { return device; }

  /**
   * @brief Get the renderer, e.g. to create materials.
   * @return The renderer.
   */
  Renderer &getRenderer() { return renderer; }

  /**
   * @brief Get the voxel world, e.g. to add chunks.
   * @return The world.
   */
  World &getWorld() { return world; }

  /**
   * @brief Get the chunk streamer, which keeps the chunks around the camera loaded from a terrain generator.
   * Give it a generator (ChunkStreamer::setGenerator()) to make the world as big as you like.
   * @return The streamer.
   */
  ChunkStreamer &getStreamer() { return streamer; }

  /**
   * @brief Get the far terrain, the coarse tiles that cover the land beyond the chunks. Give it a sampler
   * (FarTerrain::setSampler()) and a material to see it; the engine keeps it centered on what the camera looks at,
   * starting where the streamed chunks end.
   * @return The far terrain.
   */
  FarTerrain &getFarTerrain() { return farTerrain; }

  /**
   * @brief Set how much of each frame the main thread may spend adding generated chunks and finished meshes to
   * the world. A low budget keeps frames even while chunks load (they just appear more slowly); a high one loads
   * faster but can make frames longer. The generating and meshing themselves happen on worker threads either way.
   * @param milliseconds The budget per frame, from 0.25 to 20.
   */
  void setStreamingBudget(float milliseconds) { streamingBudgetMs = std::clamp(milliseconds, 0.25f, 20.0f); }

  /**
   * @brief Get how much of each frame may be spent adding chunks and meshes to the world.
   * @return The budget, in milliseconds.
   */
  float getStreamingBudget() const { return streamingBudgetMs; }

  /**
   * @brief Set how far from what the camera looks at the sun casts shadows. The sun's shadow map only covers what
   * is within this distance, so it is sharper, and the chunks beyond it are not drawn into it at all, which is most
   * of the GPU's shadow work when a lot of world is loaded. Terrain beyond the distance is lit as if in full sun.
   * @param blocks The distance, in blocks; 0 means without limit.
   */
  void setShadowDistance(float blocks) { shadowDistance = std::max(blocks, 0.0f); }

  /**
   * @brief Get how far from what the camera looks at the sun casts shadows.
   * @return The distance in blocks, or 0 for without limit.
   */
  float getShadowDistance() const { return shadowDistance; }

  /**
   * @brief Get the keyboard and mouse state, e.g. for components that react to input.
   * @return The input state; it lives as long as the engine.
   */
  Input const &getInput() const { return input; }

  /**
   * @brief Get the input state for changing what the player's keys do (the bindings, and the choosing of a key): the settings window's use of it. Game code reads the
   * state through getInput().
   */
  Input &getInputForBindings() { return input; }

  /**
   * @brief Get the ray under the mouse cursor, e.g. to find the block the player is pointing at.
   * @return The ray from the active camera through the cursor, or nothing if there is no active camera or
   * the window has no size.
   */
  std::optional<Ray> getCursorRay() const;

  /**
   * @brief Check whether the cursor is over one of the GUI's windows. Mouse clicks and scrolling over
   * them are not passed on to the game, and the game should not act on the cursor's position either.
   * @return True if the GUI has the mouse.
   */
  bool isMouseOverGui() const { return gui.wantsMouse(); }

  /** @brief Put every window of the GUI back inside the game's window (one that was dragged out of reach, or saved there). */
  void bringWindowsBack() { gui.requestBringWindowsBack(); }

  /**
   * @brief Ask for a shape of the cursor over the game's picture, for this frame only (call it every frame it is wanted): the game's controllers say what is under the
   * cursor. It does nothing while the cursor is over a window of the GUI.
   * @param shape The shape.
   */
  void setCursorShape(CursorShape shape) { cursorShape = shape; }

  /**
   * @brief Ask for a note next to the cursor, for this frame only: what a click would do. Shown only while "hints near the cursor" is on.
   * @param text The text, lines separated by newlines.
   */
  void setCursorHint(std::string text) { cursorHint = std::move(text); }

  /** @brief Whether the notes next to the cursor are shown (the Camera menu's switch). */
  bool &showCursorHints() { return cursorHintsShown; }

  /**
   * @brief Get what the player set about the game controller (see Gamepad: it plays the whole game with the sticks and buttons).
   * @return The settings, which the caller may change.
   */
  GamepadSettings &getGamepadSettings() { return gamepadSettings; }

  /**
   * @brief Get the name of the game controller that is in use.
   * @return Its name as the system gives it, or an empty string when none is connected.
   */
  std::string const &getGamepadName() const { return gamepadName; }

  /**
   * @brief Get the window's size in the units the cursor position is given in.
   * @return The width and height, in screen coordinates.
   */
  std::pair<int, int> getWindowSize() const { return window.getSize(); }

  /**
   * @brief Check whether the game covers a whole monitor.
   * @return True in fullscreen.
   */
  bool isFullscreen() const { return window.isFullscreen(); }

  /**
   * @brief Get the size of the picture: in fullscreen the monitor's mode, otherwise the window's size.
   * @return The mode.
   */
  DisplayMode getDisplayMode() const { return window.getDisplayMode(); }

  /**
   * @brief Get the resolutions the monitor the game is on offers, largest first.
   * @return The modes.
   */
  std::vector<DisplayMode> getVideoModes() const { return window.getVideoModes(); }

  /**
   * @brief Get the monitor's own resolution, which fullscreen looks best at.
   * @return The mode.
   */
  DisplayMode getDesktopMode() const { return window.getDesktopMode(); }

  /**
   * @brief Change fullscreen and the resolution. It happens at the start of the next frame, never in the middle of one.
   * @param fullscreen Whether to cover the whole monitor.
   * @param mode The resolution: of the picture in fullscreen, and of the window otherwise. A width of 0 means the
   * window's size from before fullscreen (only when going back to a window).
   */
  void requestDisplay(bool fullscreen, DisplayMode const &mode) {
    pendingDisplay = DisplayRequest{fullscreen ? WindowMode::Fullscreen : WindowMode::Windowed, mode};
  }

  /**
   * @brief Change how the window sits on the screen and the resolution, at the start of the next frame.
   * @param windowMode A window, a borderless window over the whole monitor, or the monitor to itself.
   * @param mode The resolution: of the picture in fullscreen, and of the window when it is a window. Borderless covers the monitor whatever it says. A width of 0
   * means the window's size from before (when going back to a window).
   */
  void requestWindowMode(WindowMode windowMode, DisplayMode const &mode) { pendingDisplay = DisplayRequest{windowMode, mode}; }

  /**
   * @brief Get how the window sits on the screen.
   * @return The mode.
   */
  WindowMode getWindowMode() const { return window.getMode(); }

  /**
   * @brief Get the size the window has (or will have again) on the desktop.
   * @return The width and height, in screen coordinates.
   */
  std::pair<int, int> getWindowedSize() const { return window.getWindowedSize(); }

  /**
   * @brief Hold the game to a number of frames a second (it waits at the end of each frame; the GPU and the CPU idle meanwhile).
   * @param framesPerSecond The limit; 0 for none.
   */
  void setFrameRateLimit(int framesPerSecond) { frameLimiter.setLimit(framesPerSecond); }

  /** @brief Get the frame rate limit (0: none). */
  int getFrameRateLimit() const { return frameLimiter.getLimit(); }

  /**
   * @brief Say whether the game draws few frames (BACKGROUND_FRAME_RATE at most) while its window is not the one in front (another window is, or it is minimized): nobody
   * is looking at it, and a machine that draws a game flat out behind the window being worked in is hot and loud for nothing. The simulation goes on. It starts on.
   * @param on True to slow down.
   */
  void setBackgroundThrottle(bool on) { backgroundThrottle = on; }

  /** @brief Get whether the game slows down in the background. */
  bool isBackgroundThrottle() const { return backgroundThrottle; }

  /**
   * @brief Allow the slowing down in the background at all (not saved): a scripted run that is measured or photographed has to run flat out whichever window is in front.
   * @param allowed False to never slow down.
   */
  void setBackgroundThrottleAllowed(bool allowed) { backgroundThrottleAllowed = allowed; }

  /** @brief How many frames a second the game draws at most in the background. */
  static constexpr int BACKGROUND_FRAME_RATE = 20;

  /**
   * @brief Choose the size of the sun's shadow maps (see Renderer::setShadowMapSize()); the new one is made at the start of the next frame.
   * @param size The width and height, in texels.
   */
  void setShadowMapSize(uint32_t size) {
    shadowMapSize = std::clamp(size, 512u, 8192u);
    renderer.setShadowMapSize(shadowMapSize);
  }

  /** @brief Get the size of the shadow maps, in texels. */
  uint32_t getShadowMapSize() const { return shadowMapSize; }

  /**
   * @brief Choose how big the picture the scene is drawn in is, compared with the window's (see Renderer::setRenderScale()).
   * @param scale From 0.25 to 1.
   */
  void setRenderScale(float scale) { renderer.setRenderScale(scale); }

  /** @brief Get the render scale. */
  float getRenderScale() const { return renderer.getRenderScale(); }

  /**
   * @brief Choose how the scene is stretched to the window's size when it is drawn smaller (see Renderer::setUpscaleMode()).
   * @param mode The upscaler.
   */
  void setUpscaleMode(UpscaleMode mode) { renderer.setUpscaleMode(mode); }

  /** @brief Get the upscaler in use. */
  UpscaleMode getUpscaleMode() const { return renderer.getUpscaleMode(); }

  /** @brief Set how much the upscaler sharpens, from 0 to 1. */
  void setUpscaleSharpness(float sharpness) { renderer.setUpscaleSharpness(sharpness); }

  /** @brief Get how much the upscaler sharpens, from 0 to 1. */
  float getUpscaleSharpness() const { return renderer.getUpscaleSharpness(); }

  /**
   * @brief Switch dynamic resolution on or off: the render scale follows what the GPU can do in the frame time asked for (see setDynamicTargetFps()), within
   * getDynamicMinScale() and 1. A change of the scale makes the pictures of the scene again, which takes a moment, so it is made in steps and not more often than
   * every second or two.
   * @param enabled True to switch it on.
   */
  void setDynamicResolution(bool enabled) {
    dynamicResolution = enabled;
    dynamicSmoothedMs = 0.0f;
    dynamicCooldown = 1.0f;
  }

  /** @brief Whether dynamic resolution is on. */
  bool isDynamicResolution() const { return dynamicResolution; }

  /** @brief Set the frame rate dynamic resolution aims for (the GPU's time in a frame is kept under what that leaves). */
  void setDynamicTargetFps(int fps) { dynamicTargetFps = std::clamp(fps, 20, 360); }

  /** @brief Get the frame rate dynamic resolution aims for. */
  int getDynamicTargetFps() const { return dynamicTargetFps; }

  /** @brief Set the smallest render scale dynamic resolution goes down to (from 0.33 to 1). */
  void setDynamicMinScale(float scale) { dynamicMinScale = std::clamp(scale, 0.33f, 1.0f); }

  /** @brief Get the smallest render scale dynamic resolution goes down to. */
  float getDynamicMinScale() const { return dynamicMinScale; }

  /**
   * @brief Set the largest render scale dynamic resolution goes up to (from 0.33 to 1; the start is 1). With room to spare it spends it on a sharper picture, which keeps
   * the GPU busy and hot: a lower limit leaves the room as idle time.
   */
  void setDynamicMaxScale(float scale) { dynamicMaxScale = std::clamp(scale, 0.33f, 1.0f); }

  /** @brief Get the largest render scale dynamic resolution goes up to. */
  float getDynamicMaxScale() const { return dynamicMaxScale; }

  /**
   * @brief Choose the anisotropic filtering of the textures (see Renderer::setAnisotropy()).
   * @param level 1 for none, up to 16.
   */
  void setAnisotropy(float level) { renderer.setAnisotropy(level); }

  /** @brief Get the anisotropic filtering level. */
  float getAnisotropy() const { return renderer.getAnisotropy(); }

  /**
   * @brief Close the game, as if the window's close button was pressed; the main loop ends after this frame.
   */
  void requestQuit() { window.requestClose(); }

  /**
   * @brief Switch the sun's shadows on or off (F5). They are also off while the sun is down.
   * @param enabled True to have shadows.
   */
  void setShadowsEnabled(bool enabled) { shadowsEnabled = enabled; }

  /**
   * @brief Check whether the sun's shadows are switched on.
   * @return True if they are.
   */
  bool isShadowsEnabled() const { return shadowsEnabled; }

  /**
   * @brief Switch skipping what is outside the camera's view on or off (F4); off draws everything that is loaded.
   * @param enabled True to skip what can't be seen.
   */
  void setCullingEnabled(bool enabled) { cullingEnabled = enabled; }

  /**
   * @brief Switch the chunks dissolving into the far terrain at the edge of the loaded world on or off (it starts on; it needs the
   * far terrain and a streaming world). See ChunkFade.
   * @param enabled True to blend them.
   */
  void setChunkFadeEnabled(bool enabled) { chunkFadeEnabled = enabled; }

  /**
   * @brief Check whether the chunks dissolve into the far terrain.
   * @return True if they do.
   */
  bool isChunkFadeEnabled() const { return chunkFadeEnabled; }

  /**
   * @brief Set how wide the dissolving is, in blocks, from where the chunks start to dissolve to where they are gone.
   * @param blocks The width; zero or less picks one from the view distance.
   */
  void setChunkFadeWidth(float blocks) { chunkFadeWidth = blocks; }

  /**
   * @brief Get the width set by setChunkFadeWidth().
   * @return The width in blocks; zero or less is automatic.
   */
  float getChunkFadeWidth() const { return chunkFadeWidth; }

  /**
   * @brief Check whether what is outside the camera's view is skipped.
   * @return True if it is.
   */
  bool isCullingEnabled() const { return cullingEnabled; }

  /**
   * @brief Choose how the debug chunk borders are drawn (F6).
   * @param mode 0 for none, 1 for lines that the terrain hides, 2 for lines that show through it.
   */
  void setChunkBorderMode(int mode) { chunkBorderMode = std::clamp(mode, 0, 2); }

  /**
   * @brief Get how the debug chunk borders are drawn.
   * @return 0 for none, 1 for hidden by the terrain, 2 for shown through it.
   */
  int getChunkBorderMode() const { return chunkBorderMode; }

  /**
   * @brief Show or hide the performance window: the frame rate, where the CPU and the GPU spend a frame, and the scene's
   * counts. F3 shows or hides it together with the threads window.
   * @param shown True to show it.
   */
  void setPerformanceWindowShown(bool shown) { showPerformanceWindow = shown; }

  /**
   * @brief Check whether the performance window is shown.
   * @return True if it is.
   */
  bool isPerformanceWindowShown() const { return showPerformanceWindow; }

  /**
   * @brief Show or hide the threads window: the worker pool, and what the program's other threads are doing.
   * @param shown True to show it.
   */
  void setThreadsWindowShown(bool shown) { showThreadsWindow = shown; }

  /**
   * @brief Check whether the threads window is shown.
   * @return True if it is.
   */
  bool isThreadsWindowShown() const { return showThreadsWindow; }

  /**
   * @brief Start or stop recording the performance log (F2), at the start of the next frame.
   */
  void requestPerformanceLogToggle() { logToggleRequested = true; }

  /**
   * @brief Get the performance log, to show whether it is recording and how much it has.
   * @return The log.
   */
  PerformanceLog const &getPerformanceLog() const { return performanceLog; }

  /**
   * @brief Get where the performance log is (the current or the last recording).
   * @return The path of its frames file; empty before the first recording.
   */
  std::string const &getPerformanceLogPath() const { return systemReport.logPath; }

  /**
   * @brief Set a function that builds the game's own GUI (ImGui calls), run every frame right after the
   * debug overlay.
   * @param function The function; pass nullptr to remove it.
   */
  void setGuiFunction(std::function<void()> function) { guiFunction = std::move(function); }

  /**
   * @brief A function that advances part of the simulation by one tick.
   * @param tick The number of the tick, counted from 0.
   * @param fixedDeltaTime Seconds one tick lasts.
   */
  using TickFunction = std::function<void(uint64_t tick, float fixedDeltaTime)>;

  /**
   * @brief Add a function run on every simulation tick, before the entities' fixed updates. For simulation
   * that isn't attached to entities (like the state of a factory's belts in the world).
   * @param system The function.
   */
  void addTickSystem(TickFunction system) { tickSystems.push_back(std::move(system)); }

  /**
   * @brief Get how many ticks have run.
   * @return The tick count.
   */
  uint64_t getTickCount() const { return tickCount; }

  /**
   * @brief Get how far the clock is between the last tick and the next one, for drawing things smoothly.
   * @return A number from 0 (just ticked) to 1 (about to tick). Interpolate from an object's previous
   * simulated state to its current one by this much.
   */
  float getTickAlpha() const { return tickAlpha; }

  /**
   * @brief Pause or resume the simulation. Frame updates (camera, input, GUI) keep running.
   * @param shouldPause True to pause.
   */
  void setPaused(bool shouldPause) { paused = shouldPause; }

  /**
   * @brief Check whether the simulation is paused.
   * @return True if it is.
   */
  bool isPaused() const { return paused; }

  /**
   * @brief Set how fast simulated time runs compared to real time.
   * @param scale 1 is real time; 2 runs two ticks for every one in real time.
   */
  void setTimeScale(float scale) { timeScale = scale; }

  /**
   * @brief Get how fast simulated time runs compared to real time.
   * @return The speed factor.
   */
  float getTimeScale() const { return timeScale; }

  /**
   * @brief Writes a part of the game into a save file.
   */
  using SaveFunction = std::function<void(BinaryWriter &out)>;

  /**
   * @brief Restores a part of the game from a save file.
   *
   * It gets the version the section was saved with; if it can't read that version it should throw
   * std::runtime_error. It should read everything before changing anything, so that a damaged section
   * doesn't leave the game half loaded.
   */
  using LoadFunction = std::function<void(BinaryReader &in, uint32_t version)>;

  /**
   * @brief Add a section to what a save file holds. The engine saves the world's chunks and the simulation
   * clock itself; the game adds the rest (camera, settings, buildings...).
   * @param tag Exactly four characters naming the section.
   * @param version The version of the section's own format; raise it when the format changes.
   * @param save Writes the section.
   * @param load Reads it back. A save that has no such section (from before it existed) simply doesn't call it.
   */
  void addSaveSection(std::string tag, uint32_t version, SaveFunction save, LoadFunction load) {
    saveSections.push_back(SaveSection{std::move(tag), version, std::move(save), std::move(load)});
  }

  /**
   * @brief Save the game under a name. It happens at the start of the next frame (never in the middle of one),
   * and replaces a save of the same name. F9 saves as "quicksave".
   * @param name The save's name; characters that can't be in a file name are replaced.
   */
  void requestSave(std::string const &name) { pendingSave = name; }

  /**
   * @brief Load a save. It happens at the start of the next frame. F11 loads "quicksave".
   * @param name The save's name.
   */
  void requestLoad(std::string const &name) { pendingLoad = name; }

  /**
   * @brief Start over with a different world. At the start of the next frame (never in the middle of one) every chunk
   * is thrown away, with any changes made to them, and then `setUp` is called so that the game can put a new
   * generator in place (ChunkStreamer::setGenerator(), FarTerrain::setSampler()) and move whatever depends on where
   * the old world was.
   * @param setUp What to do once the world is empty.
   */
  void requestNewWorld(std::function<void()> setUp) { pendingNewWorld = std::move(setUp); }

  /**
   * @brief List the saves, newest first.
   * @return The saves found in the saves directory.
   */
  std::vector<SaveInfo> listSaves() const;

  /**
   * @brief Delete a save.
   * @param name The save's name.
   * @return True if a file was deleted.
   */
  bool deleteSave(std::string const &name) const;

  /**
   * @brief Get a message about the last save or load: what happened, or why it failed.
   * @return The message; empty before the first one.
   */
  std::string const &getSaveStatus() const { return saveStatus; }

  /**
   * @brief Fill in what can only be chosen when the engine starts (the window's size and the anti-aliasing) from saved
   * settings. Call it before creating the engine; whatever the settings don't have is left as it is.
   * @param in The saved settings.
   * @param config The configuration to change.
   */
  static void applyStartupSettings(Settings const &in, EngineConfig &config);

  /**
   * @brief Put the settings the menus offer for the display, the graphics and the culling into `out`, to be kept in a file
   * (see loadSettings()). It leaves the other settings in `out` alone.
   * @param out Where to put them.
   */
  void saveSettings(Settings &out) const;

  /**
   * @brief Apply saved settings. What they don't have, or have wrongly (an edited file, a monitor or GPU that is gone), is
   * left as it is. Call it before run(): the display is changed at the start of the first frame.
   * @param in The saved settings.
   */
  void loadSettings(Settings const &in);

  /**
   * @brief Get how many anti-aliasing samples were asked for (0: as many as the GPU has). What is in use is Device::getMsaaSamples().
   * @return The samples per pixel.
   */
  uint32_t getRequestedMsaaSamples() const { return requestedMsaaSamples; }

  /**
   * @brief Choose how many anti-aliasing samples to draw with. It takes effect at the start of the next frame (the images the scene is drawn into and the pipelines are
   * made again: a moment's pause), and is kept with the settings.
   * @param samples 0 for as many as the GPU has, else a count from Device::getSupportedSampleCounts().
   */
  void setRequestedMsaaSamples(uint32_t samples) {
    requestedMsaaSamples = samples;
    renderer.setMsaaSamples(samples);
  }

  /**
   * @brief Get which GPU is asked for the next time the game starts (see EngineConfig::gpu). What is in use is Device::getGpus()[Device::getGpuIndex()].
   * @return The GPU's name, or an empty string for the best one.
   */
  std::string const &getRequestedGpu() const { return requestedGpu; }

  /**
   * @brief Get the GPU this run was told to use whatever the settings say (EngineConfig::gpuOverride).
   * @return The GPU's name, or an empty string if the settings choose.
   */
  std::string const &getGpuOverride() const { return gpuOverride; }

  /**
   * @brief Choose the GPU to use from the next start of the game, and keep the choice with the settings. The device is made once, with the window, so this does
   * not move the running game to another GPU.
   * @param name A name from Device::getGpus(), or an empty string for the best one.
   */
  void setRequestedGpu(std::string name) { requestedGpu = std::move(name); }

  /**
   * @brief Whether a reflection of the water draws only the part of its picture that the water on the screen reads (it starts on): the places of the water
   * are found each frame (WaterScreen), and the world is culled and drawn for that rectangle of the picture alone. The picture is the same where it is read.
   * @param enabled True to draw only that.
   */
  void setMirrorCropping(bool enabled) { mirrorCropping = enabled; }
  bool isMirrorCropping() const { return mirrorCropping; }

private:
  /** @brief The main loop itself: run() is this, and says what the driver knows if the device is lost while it goes. */
  void runFrames();
  // Declared in creation order: C++ destroys members in reverse declaration order, so the entities
  // and the world (and the meshes/materials they reference) go before the GUI, the GUI before the
  // renderer, the renderer before the device, the device before the context, and the context
  // (surface) before the window.
  Window window;
  Context context;
  Device device;
  Renderer renderer;
  // The world's and the streamer's jobs run here. Created before them, but stopped first (in ~Engine()), while
  // they still exist, since the jobs use them.
  std::unique_ptr<ThreadPool> workers;
  World world;
  ChunkStreamer streamer;
  FarTerrain farTerrain;
  Input input;
  Gamepad gamepad;
  GamepadSettings gamepadSettings;
  int gamepadId = -1;       // the joystick that is in use (GLFW's id), or -1
  std::string gamepadName;  // its name
  float gamepadSearchTimer = 0.0f;
  CursorShape cursorShape = CursorShape::Default; // asked for this frame (by the game's controllers), applied once the GUI's frame has begun
  std::string cursorHint;
  bool cursorHintsShown = true;
  bool softwareCursor = false; // whether the game draws the cursor (a controller is connected) and the system's is hidden
  Gui gui;
  DebugOverlay debugOverlay;
  ThreadMonitor threadMonitor;
  PerformanceLog performanceLog;
  std::filesystem::path logDirectory;
  bool logToggleRequested = false;
  SystemReport systemReport; // refreshed a few times a second while the overlay is shown
  std::chrono::steady_clock::time_point lastSystemReport;

  mutable std::shared_mutex entitiesMutex;
  std::vector<std::unique_ptr<Entity>> entities;
  std::mutex pendingRemovalsMutex;
  std::vector<Entity *> pendingRemovals;

  CameraComponent *activeCamera = nullptr;
  bool showPerformanceWindow = true;
  bool showThreadsWindow = true;
  std::function<void()> guiFunction;
  bool cullingEnabled = true;
  bool chunkFadeEnabled = true;
  // The world's epoch when the far terrain last forgot which tiles the chunks cover.
  uint32_t farCoverEpoch = 0;
  float chunkFadeWidth = 0.0f;
  bool shadowsEnabled = true;
  uint32_t shadowMapSize = 0;
  float shadowDistance = 0.0f;
  uint32_t requestedMsaaSamples = 0;
  std::string requestedGpu;
  std::string gpuOverride;
  bool mirrorCropping = true;
  // The heights of the water the camera saw in the last frame: which of them get a reflection in this one. The ones that
  // had one in the last frame count for a little more, so that two that are seen about equally don't take turns.
  WaterLevels waterLevels;
  std::array<float, MAX_MIRRORS> lastMirrorHeights{};
  int lastMirrorCount = 0;
  // The fixed-rate simulation: it runs as many ticks per frame as the real time that passed calls for.
  uint32_t ticksPerSecond = 60;
  uint32_t maxTicksPerFrame = 5;
  double tickAccumulator = 0.0; // simulated seconds not yet run as ticks
  uint64_t tickCount = 0;
  float tickAlpha = 0.0f;
  float timeScale = 1.0f;
  bool paused = false;
  uint32_t lastTicksRun = 0;
  float lastTickMs = 0.0f;
  std::vector<TickFunction> tickSystems;

  struct SaveSection {
    std::string tag;
    uint32_t version;
    SaveFunction save;
    LoadFunction load;
  };
  std::vector<SaveSection> saveSections;
  std::filesystem::path saveDirectory;
  std::optional<std::string> pendingSave;
  std::optional<std::string> pendingLoad;
  std::function<void()> pendingNewWorld;
  struct DisplayRequest {
    WindowMode windowMode;
    DisplayMode mode;
  };
  FrameLimiter frameLimiter;
  bool backgroundThrottle = true;
  bool backgroundThrottleAllowed = true;
  std::optional<DisplayRequest> pendingDisplay;
  std::string saveStatus;
  // Debug chunk borders (F6): 0 off, 1 hidden by the terrain, 2 shown through it.
  int chunkBorderMode = 0;
  int chunkBorderRadius = 0;
  SceneCounts lastSceneCounts;
  std::size_t maxChunkMeshesPerFrame = 0;
  float streamingBudgetMs = 2.0f;
  // Rebuilt every frame; kept as a member so its memory is reused.
  std::vector<DrawItem> drawList;
  std::vector<RayItem> rayItems; // the meshes only the rays' structures take (see World::appendDrawItems()), made again every frame
  float lastMeshMs = 0.0f;
  float lastStreamMs = 0.0f;
  // The parts of lastGuiMs: starting the ImGui frame, the thread report, the log's line, the overlay's windows, the
  // game's windows, and finishing the GUI frame.
  float lastGuiBeginMs = 0.0f;
  float lastSystemReportMs = 0.0f;
  float lastLogMs = 0.0f;
  float lastOverlayGuiMs = 0.0f;
  float lastGameGuiMs = 0.0f;
  float lastGuiEndMs = 0.0f;
  float lastBuildMs = 0.0f;
  // The parts of lastBuildMs: the entities' items, fitting the sun's shadow map, and culling the chunks.
  float lastEntityItemsMs = 0.0f;
  float lastShadowFitMs = 0.0f;
  float lastCullMs = 0.0f;
  // Dynamic resolution (see setDynamicResolution()): the GPU's time in a frame smoothed, and the time left before the scale may change again.
  bool dynamicResolution = false;
  int dynamicTargetFps = 60;
  float dynamicMinScale = 0.5f;
  float dynamicMaxScale = 1.0f;
  float dynamicSmoothedMs = 0.0f;
  float dynamicCooldown = 0.0f;
  void updateDynamicResolution(float deltaTime);
  float lastGuiMs = 0.0f;

  void refreshSystemReport();
  void togglePerformanceLog();
  void processPendingRemovals();
  std::vector<Entity *> snapshotEntities() const;
  uint32_t runTicks(float deltaTime);
  void fixedUpdate(float fixedDeltaTime);
  void update(float deltaTime);
  void pollGamepad(float deltaTime);
  void performAction(Action action);
  void handleSaveRequests();
  void handleNewWorldRequest();
  void handleDisplayRequest();
  std::filesystem::path getSavePath(std::string const &name) const;
  void addChunkBorders();
  void render();
};
