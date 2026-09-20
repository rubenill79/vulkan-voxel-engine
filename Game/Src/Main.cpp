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

// A 16x16 tile of light grey noise with a darker outline, tinted per block by the vertex color.
std::vector<uint8_t> makeBlockTile() {
  constexpr uint32_t size = 16;
  std::vector<uint8_t> pixels(size * size * 4);
  for (uint32_t y = 0; y < size; ++y) {
    for (uint32_t x = 0; x < size; ++x) {
      uint32_t hash = (x * 73856093u) ^ (y * 19349663u);
      hash ^= hash >> 13;
      hash *= 0x5bd1e995u;
      hash ^= hash >> 15;

      float value = static_cast<float>(192 + (hash & 0x3F));
      if (x == 0 || y == 0 || x == size - 1 || y == size - 1) {
        value *= 0.75f;
      }
      auto channel = static_cast<uint8_t>(value);
      uint8_t *pixel = &pixels[(y * size + x) * 4];
      pixel[0] = pixel[1] = pixel[2] = channel;
      pixel[3] = 255;
    }
  }
  return pixels;
}

// Gently rolling terrain: stone, then dirt, then a grass top.
Chunk makeTerrainChunk() {
  Chunk chunk;
  for (int y = 0; y < CHUNK_SIZE; ++y) {
    for (int x = 0; x < CHUNK_SIZE; ++x) {
      int height = 4 + static_cast<int>(std::lround(2.0 * std::sin(x * 0.45) * std::cos(y * 0.35) + 1.0));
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
  static constexpr float MAX_DISTANCE = 70.0f;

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

    auto tile = makeBlockTile();
    auto texture = std::make_shared<Texture const>(engine.getDevice(), 16, 16, tile);

    World &world = engine.getWorld();
    world.setBlockTypes({
        {},                                 // BLOCK_AIR (never drawn)
        {.color = {0.50f, 0.50f, 0.55f}},   // STONE
        {.color = {0.45f, 0.30f, 0.18f}},   // DIRT
        {.color = {0.30f, 0.65f, 0.25f}},   // GRASS
    });
    world.setMaterial(engine.getRenderer().createMaterial(texture));
    world.setChunk({0, 0, 0}, makeTerrainChunk());

    // Overhead view: starts above and in front of the chunk, looking down at its centre; the
    // controller then moves it from keyboard and scroll input.
    Entity *cameraEntity = engine.createEntity("Camera");
    cameraEntity->addComponent<TransformComponent>();
    auto *camera = cameraEntity->addComponent<CameraComponent>();
    camera->setUp({0.0f, 0.0f, 1.0f});
    cameraEntity->addComponent<CameraController>(engine.getInput(), glm::vec3(8.0f, 8.0f, 3.0f), 24.0f);
    engine.setActiveCamera(camera);

    engine.run();
  } catch (std::exception const &e) {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
