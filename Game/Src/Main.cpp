#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "BuildController.hpp"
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

namespace {

constexpr BlockId STONE = 1;
constexpr BlockId DIRT = 2;
constexpr BlockId GRASS = 3;

// The block tiles are the layers of one texture array; block types refer to them by these indices.
constexpr uint32_t TILE_SIZE = 16;
constexpr uint32_t TILE_STONE = 0;
constexpr uint32_t TILE_DIRT = 1;
constexpr uint32_t TILE_GRASS_TOP = 2;
constexpr uint32_t TILE_GRASS_SIDE = 3;
constexpr uint32_t TILE_OUTLINE = 4; // plain white, for the outline around the targeted block
constexpr uint32_t TILE_COUNT = 5;

// A well-mixed hash of a pixel position, so that each seed gives a different noise pattern.
uint32_t hashPixel(uint32_t x, uint32_t y, uint32_t seed) {
  uint32_t hash = (x * 73856093u) ^ (y * 19349663u) ^ (seed * 83492791u);
  hash ^= hash >> 13;
  hash *= 0x5bd1e995u;
  hash ^= hash >> 15;
  return hash;
}

// The hash as a number in [0, 1).
float noise(uint32_t x, uint32_t y, uint32_t seed) {
  return static_cast<float>(hashPixel(x, y, seed) & 0xFFFF) / 65536.0f;
}

// The color of one pixel of a tile: a base color with some grain, plus a few details per tile.
glm::vec3 tileColor(uint32_t tile, uint32_t x, uint32_t y) {
  float grain = 0.8f + 0.4f * noise(x, y, tile);
  switch (tile) {
  case TILE_STONE: {
    glm::vec3 color = glm::vec3(0.50f, 0.50f, 0.53f) * grain;
    return noise(x, y, 100) > 0.9f ? color * 0.7f : color; // dark specks
  }
  case TILE_DIRT: {
    glm::vec3 color = glm::vec3(0.45f, 0.30f, 0.18f) * grain;
    return noise(x, y, 101) > 0.92f ? color * 0.7f : color; // dark clumps
  }
  case TILE_GRASS_TOP:
    return glm::vec3(0.30f, 0.62f, 0.22f) * grain;
  case TILE_GRASS_SIDE: {
    // Dirt with a ragged strip of grass hanging from the top edge.
    uint32_t grassDepth = 3 + hashPixel(x, 0, 102) % 3;
    return y < grassDepth ? tileColor(TILE_GRASS_TOP, x, y) : tileColor(TILE_DIRT, x, y);
  }
  case TILE_OUTLINE:
    return {1.0f, 1.0f, 1.0f};
  }
  return {1.0f, 0.0f, 1.0f};
}

// Placeholder pixel art for every tile, drawn in code: the layers back to back, each row by row from the top.
// Every tile gets a slightly darker rim so the block grid stays readable.
std::vector<uint8_t> makeBlockTiles() {
  std::vector<uint8_t> pixels(size_t{TILE_COUNT} * TILE_SIZE * TILE_SIZE * 4);
  for (uint32_t tile = 0; tile < TILE_COUNT; ++tile) {
    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
      for (uint32_t x = 0; x < TILE_SIZE; ++x) {
        glm::vec3 color = tileColor(tile, x, y);
        if (x == 0 || y == 0 || x == TILE_SIZE - 1 || y == TILE_SIZE - 1) {
          color *= 0.85f;
        }
        uint8_t *pixel = &pixels[((size_t{tile} * TILE_SIZE + y) * TILE_SIZE + x) * 4];
        for (int channel = 0; channel < 3; ++channel) {
          pixel[channel] = static_cast<uint8_t>(glm::clamp(color[channel], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
        pixel[3] = 255;
      }
    }
  }
  return pixels;
}

/**
 * @brief How big a world to build, set from the command line so the engine can be pushed to its limits:
 * `Game.exe [chunksPerSide [layers [meshesPerFrame]]]`.
 */
struct WorldConfig {
  /** @brief The world is chunksPerSide x chunksPerSide chunks on the ground plane. */
  int chunksPerSide = 64;
  /** @brief How many chunks tall it is; the terrain gets taller with it. */
  int layers = 2;
  /** @brief How many changed chunks the engine may mesh per frame. */
  uint32_t meshesPerFrame = 16;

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
  return config;
}

// Rolling hills from a few overlapping sine waves, plus bigger ones when the world is taller than one
// chunk. It takes world coordinates (not chunk-local ones), so the terrain is continuous across chunk
// borders.
int terrainHeight(int worldX, int worldY, int maxHeight) {
  double x = worldX;
  double y = worldY;
  double bigHills = 0.3 * (maxHeight - CHUNK_SIZE) * std::sin(x * 0.02 + 1.3) * std::cos(y * 0.017);
  double height = 0.5 * maxHeight + bigHills + 3.0 * std::sin(x * 0.07) * std::cos(y * 0.05) +
                  2.0 * std::sin(x * 0.19 + y * 0.13) + 1.0 * std::cos(x * 0.31 - y * 0.27);
  return std::clamp(static_cast<int>(std::lround(height)), 1, maxHeight);
}

// One chunk of the terrain: stone, then dirt, then a grass top. Returns nothing for a chunk that is
// entirely above the ground, so the world doesn't hold empty chunks.
std::optional<Chunk> makeTerrainChunk(glm::ivec3 chunkCoord, int maxHeight) {
  Chunk chunk;
  bool hasBlocks = false;
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = terrainHeight(chunkCoord.x * CHUNK_SIZE + x, chunkCoord.y * CHUNK_SIZE + y, maxHeight);
      for (int z = 0; z < CHUNK_SIZE; ++z) {
        int worldZ = chunkCoord.z * CHUNK_SIZE + z;
        if (worldZ >= height) {
          break;
        }
        chunk.setBlock(x, y, z, worldZ == height - 1 ? GRASS : worldZ >= height - 3 ? DIRT : STONE);
        hasBlocks = true;
      }
    }
  }
  return hasBlocks ? std::optional<Chunk>(std::move(chunk)) : std::nullopt;
}

/**
 * @brief Overhead camera controls: pan across the ground, orbit around the focus point, and zoom.
 *
 * WASD / arrow keys pan (relative to the current view direction), Q / E orbit, the scroll wheel zooms,
 * and Shift pans faster. The camera always looks at the focus point from a fixed downward angle.
 */
class CameraController final : public Component {
public:
  /**
   * @brief Create a controller.
   * @param input The input state to read.
   * @param focus The initial point on the ground the camera looks at.
   * @param distance The initial distance from the focus point to the camera.
   * @param maxDistance The furthest the camera can zoom out from the focus point.
   */
  CameraController(Input const &input, glm::vec3 focus, float distance, float maxDistance)
      : input(input), focus(focus), distance(distance), maxDistance(maxDistance) {}

  void initialize() override {
    transform = getOwner()->getComponent<TransformComponent>();
    camera = getOwner()->getComponent<CameraComponent>();
    apply();
  }

  void update(float deltaTime) override {
    yaw += (axis(Key::Q, Key::E)) * TURN_SPEED * deltaTime;

    glm::vec2 forward{-std::sin(yaw), std::cos(yaw)};
    glm::vec2 right{std::cos(yaw), std::sin(yaw)};
    glm::vec2 move = forward * (axis(Key::W, Key::S) + axis(Key::Up, Key::Down)) +
                     right * (axis(Key::D, Key::A) + axis(Key::Right, Key::Left));
    if (glm::length(move) > 1.0f) {
      move = glm::normalize(move);
    }
    // Pan speed scales with the distance so it feels the same at any zoom level.
    float speed = distance * PAN_SPEED * (input.isKeyDown(Key::LeftShift) ? 2.0f : 1.0f);
    focus += glm::vec3(move * speed * deltaTime, 0.0f);

    distance = glm::clamp(distance * std::pow(ZOOM_STEP, static_cast<float>(input.getScrollDelta())), MIN_DISTANCE,
                          maxDistance);

    apply();
  }

private:
  static constexpr float PITCH = glm::radians(47.0f);
  static constexpr float TURN_SPEED = glm::radians(90.0f);
  static constexpr float PAN_SPEED = 0.6f;
  static constexpr float ZOOM_STEP = 0.9f;
  static constexpr float MIN_DISTANCE = 4.0f;

  Input const &input;
  TransformComponent *transform = nullptr;
  CameraComponent *camera = nullptr;
  glm::vec3 focus;
  float distance;
  float maxDistance;
  float yaw = 0.0f;

  float axis(Key positive, Key negative) const {
    return (input.isKeyDown(positive) ? 1.0f : 0.0f) - (input.isKeyDown(negative) ? 1.0f : 0.0f);
  }

  void apply() {
    glm::vec2 forward{-std::sin(yaw), std::cos(yaw)};
    glm::vec3 offset{-forward * (distance * std::cos(PITCH)), distance * std::sin(PITCH)};
    transform->setPosition(focus + offset);
    camera->setTarget(focus);
  }
};

} // namespace

int main(int argc, char **argv) {
  try {
    WorldConfig worldConfig = parseWorldConfig(argc, argv);
    std::cout << "World: " << worldConfig.chunksPerSide << " x " << worldConfig.chunksPerSide << " chunks, "
              << worldConfig.layers << " tall (" << worldConfig.sizeInBlocks() << " x " << worldConfig.sizeInBlocks()
              << " x " << worldConfig.heightInBlocks() << " blocks), meshing " << worldConfig.meshesPerFrame
              << " chunks per frame\n";

    EngineConfig engineConfig;
    engineConfig.maxChunkMeshesPerFrame = worldConfig.meshesPerFrame;
    Engine engine(engineConfig);

    // Nearest magnification keeps the pixel art crisp when zoomed in; mipmaps smooth it when far away.
    auto tiles = makeBlockTiles();
    auto texture = std::make_shared<Texture const>(engine.getDevice(), TILE_SIZE, TILE_SIZE, TILE_COUNT, tiles,
                                                   vk::Filter::eNearest);

    World &world = engine.getWorld();
    world.setBlockTypes({
        {}, // BLOCK_AIR (never drawn)
        {.topTile = TILE_STONE, .sideTile = TILE_STONE, .bottomTile = TILE_STONE},         // STONE
        {.topTile = TILE_DIRT, .sideTile = TILE_DIRT, .bottomTile = TILE_DIRT},            // DIRT
        {.topTile = TILE_GRASS_TOP, .sideTile = TILE_GRASS_SIDE, .bottomTile = TILE_DIRT}, // GRASS
    });
    auto material = engine.getRenderer().createMaterial(texture);
    world.setMaterial(material);
    // The world meshes a few chunks per frame, so the terrain fills in over a handful of frames.
    for (int chunkZ = 0; chunkZ < worldConfig.layers; ++chunkZ) {
      for (int chunkY = 0; chunkY < worldConfig.chunksPerSide; ++chunkY) {
        for (int chunkX = 0; chunkX < worldConfig.chunksPerSide; ++chunkX) {
          glm::ivec3 chunkCoord{chunkX, chunkY, chunkZ};
          if (auto chunk = makeTerrainChunk(chunkCoord, worldConfig.heightInBlocks())) {
            world.setChunk(chunkCoord, std::move(*chunk));
          }
        }
      }
    }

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
    cameraEntity->addComponent<CameraController>(
        engine.getInput(),
        glm::vec3(worldSize / 2.0f, worldSize / 2.0f, static_cast<float>(worldConfig.heightInBlocks()) / 2.0f - 2.0f),
        std::min(maxDistance, worldSize * 0.7f), maxDistance);
    engine.setActiveCamera(camera);

    // Breaking and placing blocks. The outline is an ordinary entity that the controller shows around the
    // block under the cursor.
    Entity *outline = engine.createEntity("Block outline");
    outline->addComponent<TransformComponent>();
    outline->addComponent<MeshComponent>(engine.getRenderer().createMesh(makeBlockOutline(TILE_OUTLINE)), material);
    outline->setActive(false);

    Entity *builder = engine.createEntity("Builder");
    auto *buildController = builder->addComponent<BuildController>(
        engine, outline,
        std::vector<BuildController::Choice>{{STONE, "Stone"}, {DIRT, "Dirt"}, {GRASS, "Grass"}}, farPlane);

    // The sun, ambient light and sky follow a time of day that can be set by hand or left to cycle.
    Entity *sky = engine.createEntity("Lighting");
    auto *lightingController = sky->addComponent<LightingController>(engine.getRenderer());

    engine.setGuiFunction([buildController, lightingController] {
      buildController->drawGui();
      lightingController->drawGui();
    });

    engine.run();
  } catch (std::exception const &e) {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
