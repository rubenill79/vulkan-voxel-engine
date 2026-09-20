#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "Engine/CameraComponent.hpp"
#include "Engine/Context.hpp"
#include "Engine/DebugOverlay.hpp"
#include "Engine/Device.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Gui.hpp"
#include "Engine/Input.hpp"
#include "Engine/Ray.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/Window.hpp"
#include "Engine/World.hpp"

/**
 * @brief Everything needed to start the engine.
 */
struct EngineConfig {
  std::string appName = "Vulkan Voxel Engine";
  uint32_t width = 1280;
  uint32_t height = 720;
  /** @brief Where the compiled shaders (scene.spv, shadow.spv, lines.spv) are, relative to the working directory. */
  std::filesystem::path shaderDirectory = "Shaders";
  /**
   * @brief How many finished chunk meshes the world takes from its worker threads per frame and queues for
   * the GPU (spreads out big changes; meshing itself happens on the workers).
   */
  uint32_t maxChunkMeshesPerFrame = 32;
  /** @brief How many threads mesh chunks; 0 picks a number from the machine's core count. */
  uint32_t meshWorkerThreads = 0;
  /** @brief How many simulation ticks make up a second of simulated time (see Component::fixedUpdate()). */
  uint32_t ticksPerSecond = 60;
  /** @brief The most ticks run in one frame; if the frame took longer than that, the simulation falls behind. */
  uint32_t maxTicksPerFrame = 5;
  /** @brief The width and height of the sun's shadow maps, in texels; bigger maps give sharper shadows. */
  uint32_t shadowMapSize = 4096;
  /** @brief How many chunks around the camera's focus the debug chunk borders (F6) are drawn for. */
  int chunkBorderRadius = 3;
#ifdef NDEBUG
  bool enableValidation = false;
#else
  bool enableValidation = true;
#endif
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
   * @brief Get the keyboard and mouse state, e.g. for components that react to input.
   * @return The input state; it lives as long as the engine.
   */
  Input const &getInput() const { return input; }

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

  /**
   * @brief Get the window's size in the units the cursor position is given in.
   * @return The width and height, in screen coordinates.
   */
  std::pair<int, int> getWindowSize() const { return window.getSize(); }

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
private:
  // Declared in creation order: C++ destroys members in reverse declaration order, so the entities
  // and the world (and the meshes/materials they reference) go before the GUI, the GUI before the
  // renderer, the renderer before the device, the device before the context, and the context
  // (surface) before the window.
  Window window;
  Context context;
  Device device;
  Renderer renderer;
  World world;
  Input input;
  Gui gui;
  DebugOverlay debugOverlay;

  mutable std::shared_mutex entitiesMutex;
  std::vector<std::unique_ptr<Entity>> entities;
  std::mutex pendingRemovalsMutex;
  std::vector<Entity *> pendingRemovals;

  CameraComponent *activeCamera = nullptr;
  bool showOverlay = true;
  std::function<void()> guiFunction;
  bool cullingEnabled = true;
  bool shadowsEnabled = true;
  uint32_t shadowMapSize = 0;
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
  // Debug chunk borders (F6): 0 off, 1 hidden by the terrain, 2 shown through it.
  int chunkBorderMode = 0;
  int chunkBorderRadius = 0;
  SceneCounts lastSceneCounts;
  std::size_t maxChunkMeshesPerFrame = 0;
  // Rebuilt every frame; kept as a member so its memory is reused (see Renderer::render()).
  std::vector<DrawItem> drawList;
  float lastMeshMs = 0.0f;
  float lastBuildMs = 0.0f;
  float lastGuiMs = 0.0f;

  void processPendingRemovals();
  std::vector<Entity *> snapshotEntities() const;
  uint32_t runTicks(float deltaTime);
  void fixedUpdate(float fixedDeltaTime);
  void update(float deltaTime);
  void addChunkBorders();
  void render();
};
