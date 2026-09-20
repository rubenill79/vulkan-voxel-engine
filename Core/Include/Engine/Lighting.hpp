#pragma once

#include <glm/glm.hpp>

/**
 * @brief How the scene is lit: one directional light (the sun) plus a constant ambient light, and the sky
 * color behind everything.
 *
 * Colors are linear RGB with the light's intensity already multiplied in, so values above 1 are possible
 * (though a surface lit by more than about 1 in total is drawn saturated). A surface's brightness is
 * (ambientColor + sunColor * max(dot(normal, sunDirection), 0)) times its baked ambient occlusion.
 */
struct Lighting {
  /** @brief The unit vector from the scene toward the sun (so a sun overhead is (0, 0, 1)). */
  glm::vec3 sunDirection = glm::normalize(glm::vec3(0.4f, 0.3f, 0.85f));
  /** @brief The sun's light. Black turns the sun off (night). */
  glm::vec3 sunColor = glm::vec3(0.65f);
  /** @brief The light that reaches every surface from every direction. */
  glm::vec3 ambientColor = glm::vec3(0.35f);
  /** @brief The color of the sky, i.e. of the background where nothing is drawn. */
  glm::vec3 skyColor = glm::vec3(0.1f, 0.2f, 0.4f);
};

/**
 * @brief How the sun's shadow map is set up for one frame: the orthographic view from the sun that the
 * scene is rendered into, and what is needed to look shadows up again.
 */
struct SunShadow {
  /** @brief Whether the sun casts shadows this frame; if not, everything is lit. */
  bool enabled = false;
  /** @brief World space to the shadow map's clip space (an orthographic view along the sun's rays). */
  glm::mat4 viewProjection{1.0f};
  /** @brief How many world units one shadow map texel covers. */
  float texelSize = 1.0f;
  /** @brief How many world units the shadow map's depth range 0 to 1 spans. */
  float depthRange = 1.0f;
};
