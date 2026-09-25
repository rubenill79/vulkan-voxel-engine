#pragma once

#include <optional>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Engine/Entity.hpp"
#include "Engine/Ray.hpp"
#include "Engine/TransformComponent.hpp"

/**
 * @brief A perspective camera: looks from its entity's position toward a target point.
 */
class CameraComponent final : public Component {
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
   * @brief Get the point the camera looks at.
   * @return The world-space target.
   */
  glm::vec3 const &getTarget() const { return target; }

  /**
   * @brief Aim the view somewhere other than at the target. The target stays what the game is centered on (it is what the
   * world is loaded around), while the view looks at this point instead, e.g. up at the sky.
   * @param newAim The world-space point to look at, or nothing to look at the target.
   */
  void setAim(std::optional<glm::vec3> const &newAim) { aim = newAim; }

  /**
   * @brief Set the camera's up vector.
   * @param newUp The world-space up direction.
   */
  void setUp(glm::vec3 const &newUp) { up = newUp; }

  /**
   * @brief Get the view matrix, from the owner's TransformComponent position toward the aim point if there is one, or
   * else the target.
   * @return The view matrix (identity-positioned at the origin if the owner has no transform).
   */
  glm::mat4 getViewMatrix() const {
    auto *transform = getOwner()->getComponent<TransformComponent>();
    glm::vec3 position = transform ? transform->getPosition() : glm::vec3(0.0f);
    return glm::lookAt(position, aim.value_or(target), up);
  }

  /**
   * @brief Get the perspective projection matrix.
   * @return The projection matrix (Vulkan's Y flip is applied by the renderer's viewport).
   */
  glm::mat4 getProjectionMatrix() const {
    return glm::perspective(glm::radians(fieldOfView), aspectRatio, nearPlane, farPlane);
  }

  /**
   * @brief Get the ray that passes through a point of the screen, e.g. the mouse cursor.
   * @param ndc The point in normalized device coordinates: x from -1 (left edge) to 1 (right edge), y from
   * -1 (bottom edge) to 1 (top edge).
   * @return The ray, starting at the near plane and running away from the camera.
   */
  Ray getRay(glm::vec2 const &ndc) const {
    glm::mat4 inverse = glm::inverse(getProjectionMatrix() * getViewMatrix());
    // Vulkan's clip depth runs from 0 at the near plane to 1 at the far plane.
    glm::vec4 nearPoint = inverse * glm::vec4(ndc, 0.0f, 1.0f);
    glm::vec4 farPoint = inverse * glm::vec4(ndc, 1.0f, 1.0f);
    glm::vec3 origin = glm::vec3(nearPoint) / nearPoint.w;
    return Ray{origin, glm::normalize(glm::vec3(farPoint) / farPoint.w - origin)};
  }

private:
  float fieldOfView = 45.0f;
  float aspectRatio = 16.0f / 9.0f;
  float nearPlane = 0.1f;
  float farPlane = 100.0f;
  glm::vec3 target = {0.0f, 0.0f, 0.0f};
  std::optional<glm::vec3> aim;
  glm::vec3 up = {0.0f, 1.0f, 0.0f};
};
