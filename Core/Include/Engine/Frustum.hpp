#pragma once

#include <array>
#include <glm/glm.hpp>

/**
 * @brief The six planes bounding what a camera can see, used to skip things that are off screen.
 */
class Frustum {
public:
  /**
   * @brief Build the frustum from a camera's combined matrix.
   * @param viewProjection The projection matrix times the view matrix, using Vulkan's 0..1 clip depth
   * (GLM_FORCE_DEPTH_ZERO_TO_ONE), as the engine's cameras produce.
   */
  explicit Frustum(glm::mat4 const &viewProjection);

  /**
   * @brief Check whether an axis-aligned box could be at least partly on screen.
   *
   * Conservative: a box that straddles a plane counts as visible, so nothing that is on screen is ever
   * skipped, though a box near a frustum corner can be kept when it is actually just outside.
   * @param min The box's minimum corner, in world space.
   * @param max The box's maximum corner, in world space.
   * @return False only if the box is entirely outside the frustum.
   */
  bool intersectsBox(glm::vec3 const &min, glm::vec3 const &max) const;

  /**
   * @brief Get the six bounding planes.
   * @return The planes (left, right, bottom, top, near, far), each (a, b, c, d) with a*x + b*y + c*z + d >= 0
   * for points on the inside and (a, b, c) normalized.
   */
  std::array<glm::vec4, 6> const &getPlanes() const { return planes; }

private:
  // Each plane is (a, b, c, d) with a*x + b*y + c*z + d >= 0 for points on the inside, and (a, b, c)
  // normalized.
  std::array<glm::vec4, 6> planes;
};
