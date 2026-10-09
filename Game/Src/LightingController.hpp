#pragma once

#include <functional>

#include <glm/glm.hpp>

#include "Engine/BinaryIO.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/Settings.hpp"

/**
 * @brief Drives the scene's lighting from a time of day, and offers a "Lighting" window to change it.
 *
 * The sun rises in the east at 6:00, is highest at 12:00 and sets in the west at 18:00; its path can be
 * tilted (how high it climbs) and turned (which way the shadows-to-be point). It can be moved by hand with
 * a slider or left to run as a day/night cycle. At night the sun goes out and the ambient light and the sky
 * dim to their night colors, and the stars come out. All the colors can be edited. The moon follows the same path as the
 * sun, a phase's share of a turn behind it, and the phase moves on a little each day of the cycle. The clouds', the sky's
 * and the water's settings live here too, since they go with the sky. Its settings are in the "Environment" menu.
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
   * @brief Say how to turn the camera toward the sun and the moon (see lookAtSun()).
   * @param function Called with the direction to look along, from the scene toward the body.
   */
  void setLookToward(std::function<void(glm::vec3)> function) { lookToward = std::move(function); }

  /**
   * @brief Turn the camera toward the sun (if setLookToward() was called).
   */
  void lookAtSun();

  /**
   * @brief Turn the camera toward the moon (if setLookToward() was called).
   */
  void lookAtMoon();

  /** @brief What the weather does to the sky (see WeatherController), each from 0 to 1. */
  struct WeatherLook {
    float overcast = 0.0f;      // how grey the sky is
    float precipitation = 0.0f; // how hard it rains or snows
    float snow = 0.0f;          // how much of that is snow
    float cloudCoverage = 0.3f; // how much of the sky the fair-weather clouds cover (the fronts' clouds come on top)
    float rainAmount = 1.0f;    // how thick the rain and the snow are, compared with the usual (0 to 2): the air is thicker too
    float snowAmount = 1.0f;
    float flash = 0.0f;         // lightning: how bright the flash is just now (0 to 1)
  };

  /**
   * @brief Say what the weather is, which the sky, the light, the clouds, the air and the water follow from the next frame on (the settings
   * of the menu are what they are in fine weather).
   * @param look The weather.
   */
  void setWeather(WeatherLook const &look) { weather = look; }

  /**
   * @brief Add the contents of the "Environment" menu (time of day, and submenus for the sun, moon, sky, ambient light,
   * clouds and water) to the menu that is open.
   */
  void drawMenu();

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

  /** @brief The clouds, the water and the air as the menus set them (the weather and the time of day make what is drawn from them), for the settings window. */
  Clouds &getClouds() { return clouds; }
  Water &getWater() { return water; }
  Atmosphere &getAtmosphere() { return atmosphere; }

  /**
   * @brief Put the settings of the "Environment" menu (the sun's path, the colors, the sky, the clouds and the water) into
   * `out`, to be kept in a file. The time of day and the moon's phase are not among them: they belong to the world, and a
   * save holds them.
   * @param out Where to put them; the other settings in it are left alone.
   */
  void saveSettings(Settings &out) const;

  /**
   * @brief Apply settings saved with saveSettings(). What they don't have, or have wrongly (a file edited by hand), is left
   * as it is, and numbers are kept to the range the menu's sliders allow.
   * @param in The saved settings.
   */
  void loadSettings(Settings const &in);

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
  // The sky overhead is the two above; these are at the horizon.
  glm::vec3 horizonColor{0.57f, 0.75f, 0.93f};
  glm::vec3 nightHorizonColor{0.02f, 0.03f, 0.07f};

  // The clouds (see Clouds), and their wind as a speed and a direction to edit it by. They are not part of a save, and
  // neither are the sky's and the water's settings that follow.
  Clouds clouds;
  float windSpeed = 8.5f;
  float windAngle = 20.0f;

  // The sky's sun and moon (see Sky; its colors and the moon's place are worked out from the time of day), how many stars
  // there are at night, and where the moon is in its phases: 0 is new, 0.5 full and 1 new again.
  Sky sky;
  float starLevel = 1.0f;
  float moonPhase = 0.5f;
  Water water;
  // The air: haze, mist and shafts of light (see Atmosphere).
  Atmosphere atmosphere;

  // The weather, which apply() changes the day's colors, the clouds, the air and the water by.
  WeatherLook weather;

  // Where the sun and the moon were the last time apply() worked it out, and what the window's buttons do with them.
  glm::vec3 lastSunDirection{0.0f, 0.0f, 1.0f};
  glm::vec3 lastMoonDirection{0.0f, 0.0f, -1.0f};
  std::function<void(glm::vec3)> lookToward;

  void apply();
};
