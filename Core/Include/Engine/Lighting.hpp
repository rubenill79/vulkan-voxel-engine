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
 * @brief How the far edge of the world fades into the sky: surfaces further than fadeStart from a center point (in the
 * ground plane) blend towards the sky color, and are all sky color from fadeEnd on, so the terrain's edge is never
 * seen. Only distant terrain is affected: the fade normally starts far beyond the loaded chunks.
 */
struct Fog {
  /** @brief The point the distances are measured from (x and y), e.g. what the camera looks at. */
  glm::vec2 center{0.0f};
  /** @brief The distance from the center where the fade begins, in blocks. */
  float fadeStart = 1.0e9f;
  /** @brief The distance where the fade is complete, in blocks. */
  float fadeEnd = 1.0e9f;
};

/**
 * @brief The clouds: a few layers of drifting cloud, high above the ground, drawn over the scene.
 *
 * The layers are horizontal sheets, one above the other, each with its own pattern and drift, so that from high up
 * you look through them at the ground (with gaps in the coverage to see it by), and from below you see them in the
 * sky. They are lit by the sun and the ambient light, so they go dark at night.
 */
struct Clouds {
  /** @brief How many layers there are. */
  static constexpr int LAYERS = 3;

  /** @brief Whether the clouds are drawn. */
  bool enabled = true;
  /** @brief How much of the sky is cloud, from 0 (clear) to 1 (overcast). */
  float coverage = 0.5f;
  /** @brief How solid the clouds are, from 0 to 1. */
  float opacity = 0.9f;
  /** @brief Whether the clouds are made of square blocks (to suit the world) instead of soft. */
  bool blocky = false;
  /**
   * @brief How much of the sun's light a solid cloud blocks, from 0 (the clouds cast no shadows) to 1 (a solid cloud's
   * shadow is black, apart from the ambient light).
   */
  float shadowStrength = 0.75f;
  /** @brief The height of the lowest layer, in blocks. */
  float altitude = 100.0f;
  /** @brief How far apart the layers are, in blocks. */
  float layerSpacing = 40.0f;
  /** @brief How fast the clouds drift, in blocks per second (each layer a little differently). */
  glm::vec2 wind{8.0f, 3.0f};
  /** @brief The size of the biggest cloud shapes, in blocks. */
  float scale = 500.0f;
  /** @brief Clouds fade out between these distances from the camera (over the ground), so that they don't end at a line. */
  float fadeStart = 2000.0f;
  float fadeEnd = 4500.0f;
  /** @brief The time the drift is measured from, in seconds; the engine sets it every frame. */
  float time = 0.0f;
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
