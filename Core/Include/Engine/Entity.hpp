#pragma once

#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

class Entity;

/**
 * @brief Base class for everything that can be attached to an entity.
 *
 * Components are data plus per-frame behavior. They never touch the GPU: what to draw is read
 * out of them by whatever builds the renderer's draw list.
 */
class Component {
public:
  virtual ~Component() = default;

  /**
   * @brief Called once, right after the component is added to an entity.
   */
  virtual void initialize() {}

  /**
   * @brief Called every frame while the component and its entity are active. Use it for what should follow
   * the real clock: reading input, moving a camera, animating what is on screen.
   * @param deltaTime Seconds elapsed since the previous frame.
   */
  virtual void update(float deltaTime) {}

  /**
   * @brief Called at a fixed rate (see EngineConfig::ticksPerSecond) while the component and its entity are
   * active: zero, one or several times per frame, always with the same interval. Use it for the game
   * simulation (machines, belts, growth), which then behaves the same at any frame rate and can be paused or
   * sped up. Don't read "pressed this frame" input here; do that in update().
   * @param fixedDeltaTime Seconds one tick lasts.
   */
  virtual void fixedUpdate(float fixedDeltaTime) {}

  /**
   * @brief Set the entity this component belongs to.
   * @param entity The owning entity.
   */
  void setOwner(Entity *entity) { owner = entity; }

  /**
   * @brief Get the entity this component belongs to.
   * @return The owning entity.
   */
  Entity *getOwner() const { return owner; }

  /**
   * @brief Check if the component is active.
   * @return True if the component is updated each frame.
   */
  bool isActive() const { return active; }

  /**
   * @brief Enable or disable the component.
   * @param isActive The new active state.
   */
  void setActive(bool isActive) { active = isActive; }

protected:
  Entity *owner = nullptr;
  bool active = true;
};

/**
 * @brief A named container of components; gains all its behavior from what is attached to it.
 */
class Entity {
public:
  /**
   * @brief Create an entity.
   * @param entityName The entity's name.
   */
  explicit Entity(std::string entityName) : name(std::move(entityName)) {}

  /**
   * @brief Get the entity's name.
   * @return The name.
   */
  std::string const &getName() const { return name; }

  /**
   * @brief Check if the entity is active.
   * @return True if the entity is updated and drawn.
   */
  bool isActive() const { return active; }

  /**
   * @brief Enable or disable the entity.
   * @param isActive The new active state.
   */
  void setActive(bool isActive) { active = isActive; }

  /**
   * @brief Update every active component.
   * @param deltaTime Seconds elapsed since the previous frame.
   */
  void update(float deltaTime) {
    if (!active) {
      return;
    }
    // Index loop: a component may add components to its own entity while updating.
    for (size_t i = 0; i < components.size(); ++i) {
      if (components[i]->isActive()) {
        components[i]->update(deltaTime);
      }
    }
  }

  /**
   * @brief Run one simulation tick of every active component.
   * @param fixedDeltaTime Seconds one tick lasts.
   */
  void fixedUpdate(float fixedDeltaTime) {
    if (!active) {
      return;
    }
    for (size_t i = 0; i < components.size(); ++i) {
      if (components[i]->isActive()) {
        components[i]->fixedUpdate(fixedDeltaTime);
      }
    }
  }

  /**
   * @brief Construct a component in place and attach it.
   * @tparam T The component type.
   * @param args Arguments forwarded to T's constructor.
   * @return The new component, owned by this entity.
   */
  template <typename T, typename... Args> T *addComponent(Args &&...args) {
    static_assert(std::is_base_of_v<Component, T>, "T must derive from Component");

    auto component = std::make_unique<T>(std::forward<Args>(args)...);
    T *componentPtr = component.get();
    componentPtr->setOwner(this);
    components.push_back(std::move(component));
    componentPtr->initialize();
    return componentPtr;
  }

  /**
   * @brief Find the most recently added component of a type.
   * @tparam T The component type.
   * @return The component, or nullptr if the entity has none.
   */
  template <typename T> T *getComponent() const {
    static_assert(std::is_base_of_v<Component, T>, "T must derive from Component");

    for (auto it = components.rbegin(); it != components.rend(); ++it) {
      if (auto *casted = dynamic_cast<T *>(it->get())) {
        return casted;
      }
    }
    return nullptr;
  }

  /**
   * @brief Check if the entity has a component of a type.
   * @tparam T The component type.
   * @return True if it does.
   */
  template <typename T> bool hasComponent() const { return getComponent<T>() != nullptr; }

  /**
   * @brief Remove the most recently added component of a type.
   * @tparam T The component type.
   * @return True if a component was removed.
   */
  template <typename T> bool removeComponent() {
    static_assert(std::is_base_of_v<Component, T>, "T must derive from Component");

    for (auto it = components.rbegin(); it != components.rend(); ++it) {
      if (dynamic_cast<T *>(it->get()) != nullptr) {
        components.erase(std::next(it).base());
        return true;
      }
    }
    return false;
  }

private:
  std::string name;
  bool active = true;
  std::vector<std::unique_ptr<Component>> components;
};
