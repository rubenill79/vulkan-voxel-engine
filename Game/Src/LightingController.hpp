#pragma once

#include <glm/glm.hpp>

#include "Engine/BinaryIO.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Renderer.hpp"

/**
 * @brief Drives the scene's lighting from a time of day, and offers a "Lighting" window to change it.
 *
 * The sun rises in the east at 6:00, is highest at 12:00 and sets in the west at 18:00; its path can be
 * tilted (how high it climbs) and turned (which way the shadows-to-be point). It can be moved by hand with
 * a slider or left to run as a day/night cycle. At night the sun goes out and the ambient light and the sky
 * dim to their night colors. All the colors can be edited. The clouds' settings live here too, since they are part of
 * the sky.
 */
class LightingController final : public Component {
public:
  /**
   * @brief Create a controller.
   * @param renderer The renderer to set the lighting on (must outlive the controller).
   */
  explicit LightingController(Renderer &renderer);

  void initialize() override { apply(); }
  // The day/night cycle advances with the simulation, so it pauses and speeds up with it.
  void fixedUpdate(float fixedDeltaTime) override;
  void update(float deltaTime) override;

  /**
   * @brief Add the "Lighting" window to the current ImGui frame.
   */
  void drawGui();

  /**
   * @brief Write the time of day and all the lighting settings so that readState() can put them back.
   * @param out Where to write.
   */
  void writeState(BinaryWriter &out) const;

  /**
   * @brief Restore the time of day and the lighting settings.
   * @param in The saved state. All of it is read before anything changes.
   */
  void readState(BinaryReader &in);

private:
  Renderer &renderer;

  // When it is, in hours from 0 to 24, and whether it advances by itself (a whole day taking dayLength seconds).
  float timeOfDay = 10.0f;
  bool cycle = false;
  float dayLength = 120.0f;

  // The sun's path: how high it gets at noon and which way it leans, in degrees.
  float maxElevation = 55.0f;
  float azimuth = 35.0f;

  // The colors and intensities the day is made of; at night the sun goes out and the ambient and sky fade to
  // their night versions.
  glm::vec3 sunColor{1.0f, 0.95f, 0.85f};
  float sunIntensity = 0.75f;
  glm::vec3 ambientColor{0.65f, 0.75f, 1.0f};
  float ambientIntensity = 0.45f;
  glm::vec3 nightAmbientColor{0.30f, 0.38f, 0.65f};
  float nightAmbientIntensity = 0.10f;
  glm::vec3 skyColor{0.25f, 0.45f, 0.80f};
  glm::vec3 nightSkyColor{0.005f, 0.01f, 0.03f};

  // The clouds (see Clouds), and their wind as a speed and a direction to edit it by. They are not part of a save.
  Clouds clouds;
  float windSpeed = 8.5f;
  float windAngle = 20.0f;

  void apply();
};
