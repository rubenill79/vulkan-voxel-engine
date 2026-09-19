module;

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

export module Engine.CameraComponent;

import Engine.Entity;
import Engine.TransformComponent;

/**
 * @brief A perspective camera: looks from its entity's position toward a target point.
 */
export class CameraComponent final : public Component {
public:
  /**
   * @brief Set the vertical field of view.
   * @param fov The field of view, in degrees.
   */
  void setFieldOfView(float fov) { fieldOfView = fov; }

  /**
   * @brief Set the aspect ratio (width / height).
   * @param ratio The aspect ratio.
   */
  void setAspectRatio(float ratio) { aspectRatio = ratio; }

  /**
   * @brief Set the near and far clip planes.
   * @param nearPlaneDistance The near plane distance.
   * @param farPlaneDistance The far plane distance.
   */
  void setClipPlanes(float nearPlaneDistance, float farPlaneDistance) {
    nearPlane = nearPlaneDistance;
    farPlane = farPlaneDistance;
  }

  /**
   * @brief Set the point the camera looks at.
   * @param newTarget The world-space target.
   */
  void setTarget(glm::vec3 const &newTarget) { target = newTarget; }

  /**
   * @brief Set the camera's up vector.
   * @param newUp The world-space up direction.
   */
  void setUp(glm::vec3 const &newUp) { up = newUp; }

  /**
   * @brief Get the view matrix, from the owner's TransformComponent position toward the target.
   * @return The view matrix (identity-positioned at the origin if the owner has no transform).
   */
  glm::mat4 getViewMatrix() const {
    auto *transform = getOwner()->getComponent<TransformComponent>();
    glm::vec3 position = transform ? transform->getPosition() : glm::vec3(0.0f);
    return glm::lookAt(position, target, up);
  }

  /**
   * @brief Get the perspective projection matrix.
   * @return The projection matrix (Vulkan's Y flip is applied by the renderer's viewport).
   */
  glm::mat4 getProjectionMatrix() const {
    return glm::perspective(glm::radians(fieldOfView), aspectRatio, nearPlane, farPlane);
  }

private:
  float fieldOfView = 45.0f;
  float aspectRatio = 16.0f / 9.0f;
  float nearPlane = 0.1f;
  float farPlane = 100.0f;
  glm::vec3 target = {0.0f, 0.0f, 0.0f};
  glm::vec3 up = {0.0f, 1.0f, 0.0f};
};
