#include "Engine/Engine.hpp"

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

#include "Engine/MeshComponent.hpp"
#include "Engine/TransformComponent.hpp"

Engine::Engine(EngineConfig const &config)
    : window(config.appName, config.width, config.height), context(window, config.appName, config.enableValidation),
      device(context), renderer(window, context, device, config.shaderPath), world(renderer.getMeshPool()),
      gui(window, context, device, renderer) {
  maxChunkMeshesPerFrame = config.maxChunkMeshesPerFrame;
  renderer.setOverlay([this](auto commandBuffer) { gui.render(commandBuffer); });

  window.setResizeCallback([this](int, int) { renderer.notifyResized(); });
  window.setKeyCallback([this](int key, bool pressed) {
    if (pressed && key == static_cast<int>(Key::F3)) {
      showOverlay = !showOverlay;
    }
    if (pressed && key == static_cast<int>(Key::F4)) {
      cullingEnabled = !cullingEnabled;
    }
    input.onKey(key, pressed);
  });
  // Presses over an ImGui window belong to the GUI, not the game. Releases always go through so no
  // button is left stuck down.
  window.setMouseButtonCallback([this](int button, bool pressed) {
    if (!pressed || !gui.wantsMouse()) {
      input.onMouseButton(button, pressed);
    }
  });
  window.setCursorPosCallback([this](double x, double y) { input.onCursorPos(x, y); });
  window.setScrollCallback([this](double xOffset, double yOffset) {
    if (!gui.wantsMouse()) {
      input.onScroll(xOffset, yOffset);
    }
  });
}

void Engine::run() {
  auto lastFrameTime = std::chrono::steady_clock::now();

  while (!window.shouldClose()) {
    Window::pollEvents();

    auto currentFrameTime = std::chrono::steady_clock::now();
    float deltaTime = std::chrono::duration<float>(currentFrameTime - lastFrameTime).count();
    lastFrameTime = currentFrameTime;

    processPendingRemovals();

    auto updateStart = std::chrono::steady_clock::now();
    update(deltaTime);
    float updateMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - updateStart).count();
    input.endFrame();

    // The GUI's time includes rendering and presenting any windows dragged out of the game window, so
    // the overlay shows the previous frame's value, like the renderer's stats.
    auto guiStart = std::chrono::steady_clock::now();
    gui.beginFrame();
    if (showOverlay) {
      debugOverlay.draw(FrameTimings{deltaTime * 1000.0f, updateMs, lastMeshMs, lastBuildMs, lastGuiMs},
                        renderer.getStats(), lastSceneCounts);
    }
    if (guiFunction) {
      guiFunction();
    }
    gui.endFrame();
    lastGuiMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - guiStart).count();

    render();
  }

  device.waitIdle();
}

std::optional<Ray> Engine::getCursorRay() const {
  auto [width, height] = window.getSize();
  if (!activeCamera || width <= 0 || height <= 0) {
    return std::nullopt;
  }
  // The cursor is in screen coordinates from the window's top-left corner; normalized device coordinates
  // run from the bottom-left (-1, -1) to the top-right (1, 1).
  glm::dvec2 const &cursor = input.getCursorPosition();
  glm::vec2 ndc(static_cast<float>(2.0 * cursor.x / width - 1.0), static_cast<float>(1.0 - 2.0 * cursor.y / height));
  return activeCamera->getRay(ndc);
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

  auto meshStart = std::chrono::steady_clock::now();
  world.update(maxChunkMeshesPerFrame);
  lastMeshMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - meshStart).count();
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

  auto buildStart = std::chrono::steady_clock::now();
  // The same vector every frame: the renderer hands back its memory, so nothing is allocated here.
  drawList.clear();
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

  glm::mat4 view = activeCamera->getViewMatrix();
  glm::mat4 projection = activeCamera->getProjectionMatrix();
  Frustum frustum(projection * view);
  std::size_t chunksDrawn = world.appendDrawItems(drawList, cullingEnabled ? &frustum : nullptr);
  lastSceneCounts = SceneCounts{.world = world.getStats(),
                                .chunksDrawn = static_cast<uint32_t>(chunksDrawn),
                                .pool = renderer.getMeshPool().getStats(),
                                .culling = cullingEnabled};
  lastBuildMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - buildStart).count();

  renderer.render(drawList, view, projection);
}
