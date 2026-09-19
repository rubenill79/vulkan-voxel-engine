module;

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

export module Engine.TransformComponent;

import Engine.Entity;

/**
 * @brief Position, rotation and scale of an entity in the world.
 */
export class TransformComponent final : public Component {
public:
  /**
   * @brief Set the position.
   * @param newPosition The new world position.
   */
  void setPosition(glm::vec3 const &newPosition) {
    position = newPosition;
    matrixDirty = true;
  }

  /**
   * @brief Get the position.
   * @return The world position.
   */
  glm::vec3 const &getPosition() const { return position; }

  /**
   * @brief Set the rotation.
   * @param newRotation The new rotation.
   */
  void setRotation(glm::quat const &newRotation) {
    rotation = newRotation;
    matrixDirty = true;
  }

  /**
   * @brief Get the rotation.
   * @return The rotation.
   */
  glm::quat const &getRotation() const { return rotation; }

  /**
   * @brief Set the scale.
   * @param newScale The new per-axis scale.
   */
  void setScale(glm::vec3 const &newScale) {
    scale = newScale;
    matrixDirty = true;
  }

  /**
   * @brief Get the scale.
   * @return The per-axis scale.
   */
  glm::vec3 const &getScale() const { return scale; }

  /**
   * @brief Get the model matrix (translation * rotation * scale).
   * @return The matrix taking local space to world space.
   */
  glm::mat4 const &getModelMatrix() const {
    if (matrixDirty) {
      modelMatrix = glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation) *
                    glm::scale(glm::mat4(1.0f), scale);
      matrixDirty = false;
    }
    return modelMatrix;
  }

private:
  glm::vec3 position = {0.0f, 0.0f, 0.0f};
  glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
  glm::vec3 scale = {1.0f, 1.0f, 1.0f};

  mutable glm::mat4 modelMatrix = glm::mat4(1.0f);
  mutable bool matrixDirty = true;
};
