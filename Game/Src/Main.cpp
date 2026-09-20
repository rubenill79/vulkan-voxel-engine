#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/CameraComponent.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Input.hpp"
#include "Engine/Texture.hpp"
#include "Engine/TransformComponent.hpp"
#include "Engine/World.hpp"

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
constexpr uint32_t TILE_COUNT = 4;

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

// The world is WORLD_CHUNKS x WORLD_CHUNKS chunks on the ground plane and one chunk tall.
constexpr int WORLD_CHUNKS = 8;
constexpr int WORLD_SIZE = WORLD_CHUNKS * CHUNK_SIZE;

// Rolling hills from a few overlapping sine waves. It takes world coordinates (not chunk-local ones),
// so the terrain is continuous across chunk borders.
int terrainHeight(int worldX, int worldY) {
  double x = worldX;
  double y = worldY;
  double height = 8.0 + 3.0 * std::sin(x * 0.07) * std::cos(y * 0.05) + 2.0 * std::sin(x * 0.19 + y * 0.13) +
                  1.0 * std::cos(x * 0.31 - y * 0.27);
  return std::clamp(static_cast<int>(std::lround(height)), 1, CHUNK_SIZE);
}

// One chunk of the terrain: stone, then dirt, then a grass top.
Chunk makeTerrainChunk(glm::ivec2 chunkCoord) {
  Chunk chunk;
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = terrainHeight(chunkCoord.x * CHUNK_SIZE + x, chunkCoord.y * CHUNK_SIZE + y);
      for (int z = 0; z < height; ++z) {
        chunk.setBlock(x, y, z, z == height - 1 ? GRASS : z >= height - 3 ? DIRT : STONE);
      }
    }
  }
  return chunk;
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
   */
  CameraController(Input const &input, glm::vec3 focus, float distance)
      : input(input), focus(focus), distance(distance) {}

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
                          MAX_DISTANCE);

    apply();
  }

private:
  static constexpr float PITCH = glm::radians(47.0f);
  static constexpr float TURN_SPEED = glm::radians(90.0f);
  static constexpr float PAN_SPEED = 0.6f;
  static constexpr float ZOOM_STEP = 0.9f;
  static constexpr float MIN_DISTANCE = 4.0f;
  static constexpr float MAX_DISTANCE = 200.0f;

  Input const &input;
  TransformComponent *transform = nullptr;
  CameraComponent *camera = nullptr;
  glm::vec3 focus;
  float distance;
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

int main() {
  try {
    Engine engine(EngineConfig{});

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
    world.setMaterial(engine.getRenderer().createMaterial(texture));
    // The world meshes a few chunks per frame, so the terrain fills in over a handful of frames.
    for (int chunkY = 0; chunkY < WORLD_CHUNKS; ++chunkY) {
      for (int chunkX = 0; chunkX < WORLD_CHUNKS; ++chunkX) {
        world.setChunk({chunkX, chunkY, 0}, makeTerrainChunk({chunkX, chunkY}));
      }
    }

    // Overhead view: starts above and in front of the world, looking down at its centre; the
    // controller then moves it from keyboard and scroll input.
    Entity *cameraEntity = engine.createEntity("Camera");
    cameraEntity->addComponent<TransformComponent>();
    auto *camera = cameraEntity->addComponent<CameraComponent>();
    camera->setUp({0.0f, 0.0f, 1.0f});
    // A far plane that reaches the whole world even when zoomed all the way out.
    camera->setClipPlanes(0.5f, 500.0f);
    cameraEntity->addComponent<CameraController>(
        engine.getInput(), glm::vec3(WORLD_SIZE / 2.0f, WORLD_SIZE / 2.0f, 6.0f), 90.0f);
    engine.setActiveCamera(camera);

    engine.run();
  } catch (std::exception const &e) {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
