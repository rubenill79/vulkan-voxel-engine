#pragma once

#include <glm/glm.hpp>

/**
 * @brief A light a model gives, like a lamp's (see Content's models.ini: `light`): a point that shines in every direction and fades out at its radius.
 */
struct ModelLight {
  /** @brief Where it is, in the model's own space (Z up, in blocks, before the model's scale and turn): the middle of the bulb. */
  glm::vec3 offset{0.0f, 0.0f, 1.0f};
  /** @brief The color of the light, each number from 0 to 1. */
  glm::vec3 color{1.0f, 0.82f, 0.55f};
  /** @brief How bright it is: the color is multiplied by it. 1 lights a surface a block away fully. */
  float intensity = 5.0f;
  /** @brief How far it reaches, in blocks of the model's own size (it is made bigger with the model). */
  float radius = 12.0f;
};
