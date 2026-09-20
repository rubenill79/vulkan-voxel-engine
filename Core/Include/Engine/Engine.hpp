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
  std::filesystem::path shaderPath = "Shaders/slang.spv";
  /** @brief How many changed chunks the world may re-mesh and upload per frame (spreads out big changes). */
  uint32_t maxChunkMeshesPerFrame = 8;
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
  void update(float deltaTime);
  void addChunkBorders();
  void render();
};
