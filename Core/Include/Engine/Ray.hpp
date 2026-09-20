#pragma once

#include <glm/glm.hpp>

/**
 * @brief A half-line in world space: a starting point and the direction it runs in.
 */
struct Ray {
  glm::vec3 origin;
  /** @brief The direction, normalized. */
  glm::vec3 direction;
};
