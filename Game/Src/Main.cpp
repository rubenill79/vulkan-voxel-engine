#include <cstdlib>
#include <iostream>
#include <memory>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

import Engine;

/**
 * @brief Spins an entity around the world Z axis at 90 degrees per second.
 */
class SpinComponent final : public Component {
public:
  void update(float deltaTime) override {
    angle += deltaTime * glm::radians(90.0f);
    if (auto *transform = getOwner()->getComponent<TransformComponent>()) {
      transform->setRotation(glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
  }

private:
  float angle = 0.0f;
};

int main() {
  try {
    Engine engine(EngineConfig{});

    auto texture = std::make_shared<Texture const>(engine.getDevice(), "textures/viking_room.png");
    auto material = engine.getRenderer().createMaterial(texture);
    auto mesh = std::make_shared<Mesh const>(engine.getDevice(), loadObj("models/viking_room.obj"));

    Entity *room = engine.createEntity("VikingRoom");
    room->addComponent<TransformComponent>();
    room->addComponent<MeshComponent>(mesh, material);
    room->addComponent<SpinComponent>();

    Entity *cameraEntity = engine.createEntity("Camera");
    cameraEntity->addComponent<TransformComponent>()->setPosition({2.0f, 2.0f, 2.0f});
    auto *camera = cameraEntity->addComponent<CameraComponent>();
    camera->setUp({0.0f, 0.0f, 1.0f});
    engine.setActiveCamera(camera);

    engine.run();
  } catch (std::exception const &e) {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
