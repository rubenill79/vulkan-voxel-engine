#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "Blocks.hpp"
#include "BuildController.hpp"
#include "CameraController.hpp"
#include "Engine/CameraComponent.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Input.hpp"
#include "Engine/MeshComponent.hpp"
#include "Engine/Texture.hpp"
#include "Engine/TransformComponent.hpp"
#include "Engine/World.hpp"
#include "LightingController.hpp"
#include "WorldGenerator.hpp"

namespace {

/**
 * @brief How big a world to build, set from the command line so the engine can be pushed to its limits:
 * `Game.exe [chunksPerSide [layers [meshesPerFrame [seed]]]]`.
 */
struct WorldConfig {
  /** @brief The world is chunksPerSide x chunksPerSide chunks on the ground plane. */
  int chunksPerSide = 64;
  /** @brief How many chunks tall it is; the terrain gets taller with it. */
  int layers = 2;
  /** @brief How many changed chunks the engine may mesh per frame. */
  uint32_t meshesPerFrame = 64;
  /** @brief Which world to generate. */
  uint32_t seed = 1337;

  int sizeInBlocks() const { return chunksPerSide * CHUNK_SIZE; }
  int heightInBlocks() const { return layers * CHUNK_SIZE; }
};

WorldConfig parseWorldConfig(int argc, char **argv) {
  auto argument = [&](int index, int fallback, int minimum, int maximum) {
    return index < argc ? std::clamp(std::atoi(argv[index]), minimum, maximum) : fallback;
  };
  WorldConfig config;
  config.chunksPerSide = argument(1, config.chunksPerSide, 1, 512);
  config.layers = argument(2, config.layers, 1, 16);
  config.meshesPerFrame = static_cast<uint32_t>(argument(3, static_cast<int>(config.meshesPerFrame), 1, 4096));
  config.seed = static_cast<uint32_t>(argument(4, static_cast<int>(config.seed), 0, INT_MAX));
  return config;
}

// Run work(i) for every i from 0 to count - 1, spread over all of the machine's cores.
template <typename Function> void parallelFor(std::size_t count, Function work) {
  std::atomic<std::size_t> next{0};
  auto worker = [&] {
    for (std::size_t i = next++; i < count; i = next++) {
      work(i);
    }
  };
  std::vector<std::thread> threads;
  unsigned threadCount = std::max(1u, std::thread::hardware_concurrency());
  for (unsigned i = 1; i < threadCount; ++i) {
    threads.emplace_back(worker);
  }
  worker();
  for (std::thread &thread : threads) {
    thread.join();
  }
}

} // namespace

int main(int argc, char **argv) {
  try {
    WorldConfig worldConfig = parseWorldConfig(argc, argv);
    std::cout << "World: " << worldConfig.chunksPerSide << " x " << worldConfig.chunksPerSide << " chunks, "
              << worldConfig.layers << " tall (" << worldConfig.sizeInBlocks() << " x " << worldConfig.sizeInBlocks()
              << " x " << worldConfig.heightInBlocks() << " blocks), seed " << worldConfig.seed << ", meshing "
              << worldConfig.meshesPerFrame << " chunks per frame\n";

    EngineConfig engineConfig;
    engineConfig.maxChunkMeshesPerFrame = worldConfig.meshesPerFrame;
    Engine engine(engineConfig);

    // Nearest magnification keeps the pixel art crisp when zoomed in; mipmaps smooth it when far away.
    auto tiles = makeBlockTiles();
    auto texture = std::make_shared<Texture const>(engine.getDevice(), TILE_SIZE, TILE_SIZE, TILE_COUNT, tiles,
                                                   vk::Filter::eNearest);

    World &world = engine.getWorld();
    world.setBlockTypes(makeBlockTypes());
    auto material = engine.getRenderer().createMaterial(texture);
    world.setMaterial(material);

    // Generate the terrain a column of chunks at a time, all the columns at once on every core, then hand the
    // chunks to the world (which meshes a few per frame, so the terrain fills in over a while).
    auto generationStart = std::chrono::steady_clock::now();
    WorldGenerator generator(worldConfig.seed, worldConfig.heightInBlocks());
    std::size_t side = static_cast<std::size_t>(worldConfig.chunksPerSide);
    std::vector<std::vector<std::optional<Chunk>>> columns(side * side);
    parallelFor(columns.size(), [&](std::size_t i) {
      columns[i] = generator.generateColumn({static_cast<int>(i % side), static_cast<int>(i / side)},
                                            worldConfig.layers);
    });
    for (std::size_t i = 0; i < columns.size(); ++i) {
      for (int layer = 0; layer < worldConfig.layers; ++layer) {
        if (columns[i][static_cast<std::size_t>(layer)]) {
          glm::ivec3 chunkCoord{static_cast<int>(i % side), static_cast<int>(i / side), layer};
          world.setChunk(chunkCoord, std::move(*columns[i][static_cast<std::size_t>(layer)]));
        }
      }
    }
    std::cout << "Generated the terrain in "
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - generationStart).count()
              << " ms\n";

    // Overhead view: starts above and in front of the world, looking down at its centre; the
    // controller then moves it from keyboard and scroll input. It can zoom out far enough to see the
    // whole world, and the far plane reaches past that (the near plane grows with it to keep depth
    // precision).
    float worldSize = static_cast<float>(worldConfig.sizeInBlocks());
    float maxDistance = std::max(200.0f, worldSize * 1.2f);
    float farPlane = maxDistance * 3.0f;
    Entity *cameraEntity = engine.createEntity("Camera");
    cameraEntity->addComponent<TransformComponent>();
    auto *camera = cameraEntity->addComponent<CameraComponent>();
    camera->setUp({0.0f, 0.0f, 1.0f});
    camera->setClipPlanes(std::clamp(farPlane / 3000.0f, 0.5f, 2.0f), farPlane);
    auto *cameraController = cameraEntity->addComponent<CameraController>(
        engine, glm::vec3(worldSize / 2.0f, worldSize / 2.0f, static_cast<float>(generator.getSeaLevel())),
        std::min(maxDistance, worldSize * 0.7f), maxDistance, farPlane);
    engine.setActiveCamera(camera);

    // Breaking and placing blocks. The outline is an ordinary entity that the controller shows around the
    // block under the cursor.
    Entity *outline = engine.createEntity("Block outline");
    outline->addComponent<TransformComponent>();
    outline->addComponent<MeshComponent>(engine.getRenderer().createMesh(makeBlockOutline(TILE_OUTLINE)), material);
    outline->getComponent<MeshComponent>()->setCastsShadow(false);
    outline->setActive(false);

    Entity *builder = engine.createEntity("Builder");
    auto *buildController = builder->addComponent<BuildController>(
        engine, outline,
        std::vector<BuildController::Choice>{
            {STONE, "Stone"}, {DIRT, "Dirt"}, {GRASS, "Grass"}, {SAND, "Sand"}, {GLASS, "Glass"}, {WATER, "Water"}},
        farPlane);

    // The sun, ambient light and sky follow a time of day that can be set by hand or left to cycle.
    Entity *sky = engine.createEntity("Lighting");
    auto *lightingController = sky->addComponent<LightingController>(engine.getRenderer());

    engine.setGuiFunction([buildController, lightingController, cameraController] {
      buildController->drawGui();
      lightingController->drawGui();
      cameraController->drawGui();
    });

    engine.run();
  } catch (std::exception const &e) {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
