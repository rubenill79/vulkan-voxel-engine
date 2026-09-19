module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include <glm/glm.hpp>

export module Engine;

export import Engine.Buffer;
export import Engine.CameraComponent;
export import Engine.Context;
export import Engine.Device;
export import Engine.Entity;
export import Engine.Image;
export import Engine.Material;
export import Engine.Mesh;
export import Engine.MeshComponent;
export import Engine.ModelLoader;
export import Engine.Renderer;
export import Engine.Swapchain;
export import Engine.Texture;
export import Engine.TransformComponent;
export import Engine.Window;

/**
 * @brief Everything needed to start the engine.
 */
export struct EngineConfig {
  std::string appName = "Vulkan Voxel Engine";
  uint32_t width = 1280;
  uint32_t height = 720;
  std::filesystem::path shaderPath = "Shaders/slang.spv";
#ifdef NDEBUG
  bool enableValidation = false;
#else
  bool enableValidation = true;
#endif
};

/**
 * @brief Top-level orchestrator: owns the subsystems and the entities, and drives the main loop.
 */
export class Engine {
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

private:
  // Declared in creation order: C++ destroys members in reverse declaration order, so the entities
  // (and the meshes/materials they reference) go before the renderer, the renderer before the
  // device, the device before the context, and the context (surface) before the window.
  Window window;
  Context context;
  Device device;
  Renderer renderer;

  mutable std::shared_mutex entitiesMutex;
  std::vector<std::unique_ptr<Entity>> entities;
  std::mutex pendingRemovalsMutex;
  std::vector<Entity *> pendingRemovals;

  CameraComponent *activeCamera = nullptr;

  void processPendingRemovals();
  std::vector<Entity *> snapshotEntities() const;
  void update(float deltaTime);
  void render();
};

Engine::Engine(EngineConfig const &config)
    : window(config.appName, config.width, config.height), context(window, config.appName, config.enableValidation),
      device(context), renderer(window, context, device, config.shaderPath) {
  window.setResizeCallback([this](int, int) { renderer.notifyResized(); });
}

void Engine::run() {
  auto lastFrameTime = std::chrono::steady_clock::now();

  while (!window.shouldClose()) {
    Window::pollEvents();

    auto currentFrameTime = std::chrono::steady_clock::now();
    float deltaTime = std::chrono::duration<float>(currentFrameTime - lastFrameTime).count();
    lastFrameTime = currentFrameTime;

    processPendingRemovals();
    update(deltaTime);
    render();
  }

  device.waitIdle();
}

Entity *Engine::createEntity(std::string const &name) {
  std::unique_lock lock(entitiesMutex);
  entities.push_back(std::make_unique<Entity>(name));
  return entities.back().get();
}

void Engine::destroyEntity(Entity *entity) {
  std::lock_guard lock(pendingRemovalsMutex);
  pendingRemovals.push_back(entity);
}

void Engine::processPendingRemovals() {
  std::vector<Entity *> removals;
  {
    std::lock_guard lock(pendingRemovalsMutex);
    removals.swap(pendingRemovals);
  }
  if (removals.empty()) {
    return;
  }

  std::unique_lock lock(entitiesMutex);
  std::erase_if(entities, [&removals](std::unique_ptr<Entity> const &entity) {
    return std::ranges::find(removals, entity.get()) != removals.end();
  });
}

std::vector<Entity *> Engine::snapshotEntities() const {
  // Take the list under a short shared lock and release it before touching the entities, so
  // background threads that need to create entities are never starved.
  std::shared_lock lock(entitiesMutex);
  std::vector<Entity *> snapshot;
  snapshot.reserve(entities.size());
  for (auto const &entity : entities) {
    snapshot.push_back(entity.get());
  }
  return snapshot;
}

void Engine::update(float deltaTime) {
  for (Entity *entity : snapshotEntities()) {
    entity->update(deltaTime);
  }
}

void Engine::render() {
  if (!activeCamera) {
    return;
  }

  auto const &extent = renderer.getExtent();
  if (extent.width == 0 || extent.height == 0) {
    return;
  }
  activeCamera->setAspectRatio(static_cast<float>(extent.width) / static_cast<float>(extent.height));

  std::vector<DrawItem> drawList;
  for (Entity *entity : snapshotEntities()) {
    if (!entity->isActive()) {
      continue;
    }
    auto *meshComponent = entity->getComponent<MeshComponent>();
    auto *transform = entity->getComponent<TransformComponent>();
    if (!meshComponent || !transform || !meshComponent->getMesh() || !meshComponent->getMaterial()) {
      continue;
    }
    drawList.push_back(DrawItem{meshComponent->getMesh(), meshComponent->getMaterial(), transform->getModelMatrix()});
  }

  renderer.render(std::move(drawList), activeCamera->getViewMatrix(), activeCamera->getProjectionMatrix());
}
