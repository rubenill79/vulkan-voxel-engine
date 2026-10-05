#pragma once

#include <array>
#include <functional>

#include <glm/glm.hpp>

#include "Engine/CameraComponent.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/Settings.hpp"

class LightingController;

/**
 * @brief The weather where the camera looks: clear, overcast, rain or snow.
 *
 * Weather fronts are a broad noise (thousands of blocks across) that drifts with the clouds' wind and changes slowly as time goes on;
 * where it is high enough the clouds are thick, and higher still it rains under them. How high it has to be depends on the climate of each
 * place (a coarse map of it around the camera, WEATHER_GRID cells of 320 blocks each way): a desert is seldom even cloudy, a jungle often
 * in rain; and where it is cold, or high in the mountains, it snows instead. So a view over several lands has several weathers.
 *
 * The renderer is given the fronts and the climate map (see Weather): the clouds thicken under the fronts and the rain falls from them,
 * both worked out on the GPU for every place. This works the same out where the camera looks, for what the weather does to the light and
 * the sky there (a grey sky, a dimmer sun, thicker air, rippling water; see LightingController::setWeather()). It can also be set by hand
 * in the "Environment" menu, for an area (the one the camera looked at when it was chosen, out to a kilometre or so; the rest of the world keeps its weather), and an intensity makes each kind of weather lighter or heavier (and, left to the fronts,
 * the world wetter or drier). The fair-weather clouds follow it too: there is no coverage of their own. Changes are gradual.
 */
class WeatherController final : public Component {
public:
  /** @brief What the weather depends on at a place. */
  struct Climate {
    float heat = 0.5f;     // 0 (cold) to 1 (hot)
    float moisture = 0.5f; // 0 (dry) to 1 (wet)
    float ground = 0.0f;   // the height of the ground, in blocks
    float seaLevel = 0.0f; // the height of the sea, in blocks
  };

  /** @brief Tells the climate at a place (x, y, in blocks). Called on the main thread. */
  using ClimateSampler = std::function<Climate(float x, float y)>;

  /**
   * @brief Create a controller.
   * @param renderer The renderer to set the rain and the snow on (must outlive the controller).
   * @param lighting The lighting to tell what the weather does to the sky (must outlive the controller).
   * @param camera The camera: the weather is the one where it looks (must outlive the controller).
   */
  WeatherController(Renderer &renderer, LightingController &lighting, CameraComponent const &camera);

  /**
   * @brief Say how to find the climate at a place (the world generator knows it).
   * @param sampler The function; with none, every place is temperate and middling wet.
   */
  void setClimate(ClimateSampler sampler) { climate = std::move(sampler); }

  // The fronts move with the simulation, so they pause and speed up with it.
  void fixedUpdate(float fixedDeltaTime) override;
  void update(float deltaTime) override;

  /**
   * @brief Add the contents of the "Weather" menu to the menu that is open.
   */
  void drawMenu();

  /**
   * @brief Put the weather's settings (automatic or set by hand, and how often it rains) into `out`.
   * @param out Where to put them; the other settings in it are left alone.
   */
  void saveSettings(Settings &out) const;

  /**
   * @brief Apply settings saved with saveSettings(); what they don't have is left as it is.
   * @param in The saved settings.
   */
  void loadSettings(Settings const &in);

private:
  enum class Mode : int { Automatic, Clear, Cloudy, Rain, Snow, Storm, Count };

  // Work the climate map out again, for the cells from `origin` on.
  void refreshClimate(glm::vec2 origin);

  Renderer &renderer;
  LightingController &lighting;
  CameraComponent const &camera;
  ClimateSampler climate;

  Mode mode = Mode::Automatic;
  // How light or heavy the weather is, from 0 to 1 (see the menu).
  float intensity = 0.5f;
  // How many drops of rain and flakes of snow there are, compared with the usual, from 0 to 2.
  float rainAmount = 1.0f;
  float snowAmount = 1.0f;
  // Whether snow settles on the ground, and how much has (it grows while it snows where the camera looks, and melts when it stops).
  bool snowSettles = true;
  float snowCover = 0.0f;
  // Whether the rain wets the ground (and how much it has: it dries when it stops), and whether storms have lightning.
  bool rainWets = true;
  float wetCover = 0.0f;
  bool lightning = true;
  // The middle of the area the weather is set by hand in.
  glm::vec2 handCenter{0.0f};
  // The climate map (its cells' climates, from the corner at gridOrigin), and how long since it was last worked out.
  std::array<Climate, WEATHER_GRID * WEATHER_GRID> cells{};
  glm::vec2 gridOrigin{0.0f};
  float sinceClimate = 0.0f;
  // The weather's own clock, in simulated seconds, and for how long (in real seconds) it has stood still, as while the game is paused.
  double clock = 0.0;
  double lastClock = -1.0;
  float stillSeconds = 0.0f;
  // How much the weather is set by hand, the wetness it is set to, and the fair-weather clouds' coverage: they ease toward what they should be.
  float byHand = 0.0f;
  float wetness = 0.0f;
  float cloudCoverage = 0.3f;
  // The weather where the camera looks, as last worked out: how overcast, how hard it rains or snows, and how much of that is snow.
  float overcast = 0.0f;
  float precipitation = 0.0f;
  float snow = 0.0f;
  float storm = 0.0f; // how much of a thunderstorm it is where the camera looks (lightning strikes in one, if they are on)
  bool started = false;
};
