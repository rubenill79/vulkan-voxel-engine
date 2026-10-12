#include "WeatherController.hpp"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <imgui.h>

#include "LightingController.hpp"
#include "Engine/Localization.hpp"

namespace {

// How fast the fronts change as they drift, in their noise's units a second.
constexpr float FRONT_CHANGE = 0.00025f;
// How long the weather takes to come about most of the way to what it should be when it is changed by hand, in seconds.
constexpr float EASE_SECONDS = 6.0f;
// The climate map: how big its cells are, and how often it is worked out again even if the camera stays in the same cell (a new world
// has another climate), in seconds.
constexpr float CELL_SIZE = 320.0f;
constexpr float CLIMATE_REFRESH_SECONDS = 5.0f;
// The area the weather is set by hand in: all of it out to the first distance from its middle, and fading out to the second, in blocks.
constexpr float HAND_INNER = 400.0f;
constexpr float HAND_OUTER = 1100.0f;
// How long the snow takes to cover the ground (most of the way) when it snows at the usual, and to melt when it stops, in seconds.
constexpr float SETTLE_SECONDS = 14.0f;
constexpr float MELT_SECONDS = 60.0f;
// How long the ground takes to get wet when it rains, and to dry when it stops, in seconds.
constexpr float WET_SECONDS = 8.0f;
constexpr float DRY_SECONDS = 120.0f;
// How often a flash of lightning can happen in a storm, in seconds (one chance in each).
constexpr double LIGHTNING_PERIOD = 6.0;
// What the weather's settings are to begin with (and after "Reset to default").
constexpr float DEFAULT_INTENSITY = 0.5f;

// The fronts' noise, as the shaders work it out (hash21, valueNoise and frontNoise in common.slang): keep them alike.
float hash21(glm::vec2 p) {
  glm::vec3 p3 = glm::fract(glm::vec3(p.x, p.y, p.x) * 0.1031f);
  p3 += glm::dot(p3, glm::vec3(p3.y, p3.z, p3.x) + 33.33f);
  return glm::fract((p3.x + p3.y) * p3.z);
}

float valueNoise(glm::vec2 p) {
  glm::vec2 const cell = glm::floor(p);
  glm::vec2 const f = p - cell;
  glm::vec2 const u = f * f * (3.0f - 2.0f * f);
  float const a = hash21(cell);
  float const b = hash21(cell + glm::vec2(1.0f, 0.0f));
  float const c = hash21(cell + glm::vec2(0.0f, 1.0f));
  float const d = hash21(cell + glm::vec2(1.0f, 1.0f));
  return glm::mix(glm::mix(a, b, u.x), glm::mix(c, d, u.x), u.y);
}

float frontNoise(glm::vec2 p) {
  float sum = 0.0f;
  float amplitude = 0.5f;
  for (int i = 0; i < 3; ++i) {
    sum += amplitude * valueNoise(p);
    p = p * 2.03f + glm::vec2(17.1f, 9.2f);
    amplitude *= 0.5f;
  }
  return sum / 0.875f;
}

// The climate map as the shaders read it (weatherClimateAt in common.slang).
glm::vec4 climateAt(Weather const &weather, glm::vec2 place) {
  glm::vec2 const g = glm::clamp((place - weather.gridOrigin) / weather.cellSize - 0.5f, glm::vec2(0.0f),
                                 glm::vec2(static_cast<float>(WEATHER_GRID - 1) - 0.001f));
  glm::ivec2 const i(glm::floor(g));
  glm::vec2 const f = g - glm::vec2(i);
  std::size_t const base = static_cast<std::size_t>(i.y * WEATHER_GRID + i.x);
  glm::vec4 const bottom = glm::mix(weather.climate[base], weather.climate[base + 1], f.x);
  glm::vec4 const top = glm::mix(weather.climate[base + WEATHER_GRID], weather.climate[base + WEATHER_GRID + 1], f.x);
  return glm::mix(bottom, top, f.y);
}

// A flash of lightning (see lightningAt()).
struct Lightning {
  float flash = 0.0f;       // how bright it is now, from 0 to 1 (0: none)
  float age = 0.0f;         // seconds since it struck (only while there is a flash)
  glm::vec2 strike{0.0f};   // where the bolt comes down (only while there is a flash)
};

// The flash of lightning at a time, for a storm of this strength over `focus`: one chance in each stretch of LIGHTNING_PERIOD seconds (more
// often the stronger the storm), at a random moment of it, and where it strikes: 120 to 500 blocks from the focus.
Lightning lightningAt(double time, float storm, glm::vec2 focus) {
  Lightning result;
  if (storm <= 0.15f) {
    return result;
  }
  double const slot = std::floor(time / LIGHTNING_PERIOD);
  auto random = [&](float which) { return hash21(glm::vec2(static_cast<float>(std::fmod(slot, 4096.0)) * 0.731f + which * 31.7f, which * 17.3f + 5.1f)); };
  if (random(1.0f) >= 0.25f + 0.65f * storm) {
    return result;
  }
  float const age = static_cast<float>(time - slot * LIGHTNING_PERIOD) - random(2.0f) * 4.0f;
  if (age < 0.0f || age > 1.0f) {
    return result;
  }
  float const angle = random(3.0f) * 6.2831853f;
  float const away = 120.0f + 380.0f * random(4.0f);
  result.age = age;
  result.strike = focus + away * glm::vec2(std::cos(angle), std::sin(angle));
  // Two flashes, the second a little weaker: it strikes, and flickers.
  float const flash = std::exp(-age * 9.0f) + (age > 0.16f ? 0.7f * std::exp(-(age - 0.16f) * 10.0f) : 0.0f);
  result.flash = std::min(flash, 1.0f) * std::min(1.0f, (storm - 0.15f) * 3.0f);
  return result;
}

} // namespace

WeatherController::WeatherController(Renderer &renderer, LightingController &lighting, CameraComponent const &camera)
    : renderer(renderer), lighting(lighting), camera(camera) {}

void WeatherController::fixedUpdate(float fixedDeltaTime) {
  clock += fixedDeltaTime;
}

void WeatherController::refreshClimate(glm::vec2 origin) {
  gridOrigin = origin;
  for (int y = 0; y < WEATHER_GRID; ++y) {
    for (int x = 0; x < WEATHER_GRID; ++x) {
      glm::vec2 const middle = origin + (glm::vec2(x, y) + 0.5f) * CELL_SIZE;
      cells[static_cast<std::size_t>(y * WEATHER_GRID + x)] =
          climate ? climate(middle.x, middle.y) : Climate{0.5f, 0.5f, 0.0f, 0.0f};
    }
  }
}

void WeatherController::update(float deltaTime) {
  glm::vec3 const focus = camera.getTarget();

  // The climate map, around where the camera looks: worked out again when the camera goes into another cell, and now and then.
  glm::vec2 const origin = (glm::floor(glm::vec2(focus) / CELL_SIZE) - static_cast<float>(WEATHER_GRID / 2)) * CELL_SIZE;
  sinceClimate += deltaTime;
  if (!started || origin != gridOrigin || sinceClimate > CLIMATE_REFRESH_SECONDS) {
    refreshClimate(origin);
    sinceClimate = 0.0f;
  }

  Weather weather;
  weather.enabled = true;
  weather.gridOrigin = gridOrigin;
  weather.cellSize = CELL_SIZE;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    Climate const &cell = cells[i];
    // How wet a front has to be for rain: much in a desert, little in a jungle. Snow where it is cold, and high in the mountains.
    float const threshold = glm::mix(0.74f, 0.56f, glm::smoothstep(0.1f, 0.8f, cell.moisture));
    float const snowShare = std::max(1.0f - glm::smoothstep(0.24f, 0.34f, cell.heat), glm::smoothstep(40.0f, 55.0f, cell.ground - cell.seaLevel));
    weather.climate[i] = glm::vec4(threshold, snowShare, std::max(cell.ground, cell.seaLevel), 0.0f);
  }

  // The fronts drift with the clouds' wind, and change slowly as they go (the same way the clouds' shader does: their place in the noise is
  // the position times the frequency, plus this). The intensity makes them wetter or drier everywhere.
  glm::vec2 const wind = renderer.getClouds().wind;
  float const drift = static_cast<float>(clock) * FRONT_CHANGE;
  weather.frontOffset = -wind * (static_cast<float>(clock) * WEATHER_FRONT_FREQUENCY) + glm::vec2(drift, -0.6f * drift);
  weather.wetter = (intensity - 0.5f) * 0.3f;

  // Set by hand, the weather is this where the camera looks (the renderer fades it out further away): the wetness a little under the threshold for clouds without rain, and from a little
  // to well over it for rain, snow and a storm, by the intensity. The fair-weather clouds (away from the fronts) follow the intensity too.
  float wantByHand = 1.0f;
  float wantWetness = wetness;
  float wantSnow = -1.0f;
  float coverage = 0.15f + 0.3f * intensity;
  switch (mode) {
  case Mode::Automatic:
    wantByHand = 0.0f;
    break;
  case Mode::Clear:
    wantWetness = 0.0f;
    coverage = 0.35f * intensity;
    break;
  case Mode::Cloudy:
    wantWetness = WEATHER_HAND_THRESHOLD - 0.12f + 0.11f * intensity;
    break;
  case Mode::Rain:
    wantWetness = WEATHER_HAND_THRESHOLD + 0.02f + 0.08f * intensity;
    wantSnow = 0.0f;
    break;
  case Mode::Snow:
    wantWetness = WEATHER_HAND_THRESHOLD + 0.02f + 0.08f * intensity;
    wantSnow = 1.0f;
    break;
  case Mode::Storm:
    wantWetness = WEATHER_HAND_THRESHOLD + 0.08f + 0.1f * intensity;
    wantSnow = 0.0f;
    break;
  default:
    break;
  }

  // Gradually, except at the start (a world doesn't begin with the weather changing).
  float const ease = started ? 1.0f - std::exp(-std::max(deltaTime, 0.0f) / EASE_SECONDS) : 1.0f;
  started = true;
  byHand += (wantByHand - byHand) * ease;
  wetness += (wantWetness - wetness) * ease;
  // The snow set by hand: what the weather asks for, or how the climate has it in the area. (Not eased: rain that begins as snow for a few
  // seconds looks wrong, and so does the other way round.)
  float const handSnow = wantSnow >= 0.0f ? wantSnow : climateAt(weather, handCenter).y;
  cloudCoverage += (coverage - cloudCoverage) * ease;
  weather.setByHand = byHand;
  weather.rainAmount = rainAmount;
  weather.snowAmount = snowAmount;
  weather.handCenter = handCenter;
  weather.handInner = HAND_INNER;
  weather.handOuter = HAND_OUTER;
  weather.wetness = wetness;
  weather.snow = byHand > 0.001f ? handSnow : -1.0f;

  Clouds const &clouds = renderer.getClouds();
  weather.focus = glm::vec2(focus);
  weather.top = clouds.enabled ? clouds.altitude : climateAt(weather, glm::vec2(focus)).z + 150.0f;

  // The weather where the camera looks, for the light and the sky (the same sums as weatherOvercast and weatherPrecipitation).
  glm::vec4 const here = climateAt(weather, glm::vec2(focus));
  float const hand = byHand * (1.0f - glm::smoothstep(HAND_INNER, HAND_OUTER, glm::distance(glm::vec2(focus), handCenter)));
  float const threshold = glm::mix(here.x, WEATHER_HAND_THRESHOLD, hand);
  float const fronts = frontNoise(glm::vec2(focus) * WEATHER_FRONT_FREQUENCY + weather.frontOffset) + weather.wetter;
  float const hereWetness = glm::mix(fronts, wetness, hand);
  overcast = glm::smoothstep(threshold - 0.12f, threshold, hereWetness);
  precipitation = glm::smoothstep(threshold, threshold + 0.08f, hereWetness);
  snow = byHand > 0.001f ? glm::mix(here.y, handSnow, hand) : here.y;
  // The snow settles while it snows where the camera looks (sooner the harder it snows), and melts when it stops.
  float const snowing = snowSettles ? std::clamp(precipitation * snow * 1.15f, 0.0f, 1.0f) : 0.0f;
  float const settleSeconds = snowing > snowCover ? SETTLE_SECONDS / std::max(snowAmount, 0.3f) : MELT_SECONDS;
  snowCover += (snowing - snowCover) * (1.0f - std::exp(-std::max(deltaTime, 0.0f) / settleSeconds));
  weather.snowCover = snowCover;

  // The ground gets wet while it rains where the camera looks (sooner the harder it rains) and dries slowly when it stops.
  float const raining = rainWets ? std::clamp(precipitation * (1.0f - snow) * 1.15f, 0.0f, 1.0f) : 0.0f;
  float const wetSeconds = raining > wetCover ? WET_SECONDS / std::max(rainAmount, 0.3f) : DRY_SECONDS;
  wetCover += (raining - wetCover) * (1.0f - std::exp(-std::max(deltaTime, 0.0f) / wetSeconds));
  weather.wetCover = wetCover;
  weather.rainNow = precipitation * (1.0f - snow);

  // Lightning in storms: a storm is a front much wetter than rain needs (or the Storm weather, in its area), and not snow.
  float const strength = mode == Mode::Storm ? hand : mode == Mode::Automatic ? glm::smoothstep(0.2f, 0.35f, hereWetness - threshold) : 0.0f;
  storm = strength * (1.0f - snow);
  // (A flash is a moment of the weather's clock, which stands still while the game is paused: one that has been on for half a second of real
  // time is over, so that pausing in the middle of a flash does not leave the sky white.)
  stillSeconds = clock == lastClock ? stillSeconds + std::max(deltaTime, 0.0f) : 0.0f;
  lastClock = clock;
  Lightning const bolt = stillSeconds > 0.5f ? Lightning{} : lightningAt(clock, this->lightning ? storm : 0.0f, glm::vec2(focus));
  float const flash = bolt.flash;
  glm::vec2 const strike = bolt.strike;
  if (flash > 0.0f && bolt.age < 0.3f) {
    // The bolt: a jagged line from the clouds to the ground (as high as the climate map has it where it strikes, and a little lower), brightest
    // at the start and gone in a moment (it is a few lines side by side, so that it is thicker than a pixel up close).
    float const top = weather.top;
    float const bottom = std::max(climateAt(weather, strike).z, 1.0f) - 4.0f;
    int const segments = 14;
    glm::vec3 point(strike, top);
    float const brightness = std::clamp(1.4f * flash, 0.0f, 1.0f);
    glm::vec3 const color = glm::vec3(0.82f, 0.88f, 1.0f) * brightness;
    for (int i = 0; i < segments; ++i) {
      float const t = static_cast<float>(i + 1) / static_cast<float>(segments);
      glm::vec2 const jitter = 9.0f * (1.0f - t) * glm::vec2(hash21(strike + glm::vec2(static_cast<float>(i), 1.7f)) - 0.5f, hash21(strike + glm::vec2(static_cast<float>(i), 8.3f)) - 0.5f);
      glm::vec3 next(strike + jitter * (i + 1 == segments ? 0.0f : 1.0f), glm::mix(top, bottom, t));
      for (glm::vec2 const &side : {glm::vec2(0.0f), glm::vec2(0.25f, 0.0f), glm::vec2(0.0f, 0.25f)}) {
        renderer.addDebugLine(point + glm::vec3(side, 0.0f), next + glm::vec3(side, 0.0f), color);
      }
      if (i == 4 || i == 8) {
        // A branch, going off to a side a few blocks and ending.
        glm::vec3 branch = point;
        glm::vec2 const direction = glm::normalize(glm::vec2(hash21(strike + glm::vec2(static_cast<float>(i), 3.1f)) - 0.5f, hash21(strike + glm::vec2(static_cast<float>(i), 6.7f)) - 0.5f) + glm::vec2(0.001f));
        for (int k = 0; k < 4; ++k) {
          glm::vec3 const stepTo = branch + glm::vec3(direction * 5.0f, -(top - bottom) * 0.045f) + glm::vec3(hash21(glm::vec2(branch) + 1.1f) - 0.5f, hash21(glm::vec2(branch) + 2.2f) - 0.5f, 0.0f) * 3.0f;
          renderer.addDebugLine(branch, stepTo, color * 0.7f);
          branch = stepTo;
        }
      }
      point = next;
    }
  }
  lighting.setWeather(LightingController::WeatherLook{
      .overcast = overcast,
      .precipitation = precipitation,
      .snow = snow,
      .cloudCoverage = cloudCoverage,
      .rainAmount = rainAmount,
      .snowAmount = snowAmount,
      .flash = flash});
  renderer.setWeather(weather);
}

void WeatherController::drawMenu() {
  glm::vec2 const focus(camera.getTarget());
  int current = static_cast<int>(mode);
  if (ImGui::Combo(tr("Weather"), &current, Localization::translateItems("Changes with the place and the time\0Clear\0Cloudy\0Rain\0Snow\0Storm\0").c_str())) {
    // Choosing a weather sets it in the area the camera looks at now; it stays there.
    if (static_cast<Mode>(current) != Mode::Automatic && (mode == Mode::Automatic || current != static_cast<int>(mode))) {
      handCenter = focus;
    }
    mode = static_cast<Mode>(current);
  }
  static constexpr char const *INTENSITY_HELP[] = {
      "Wetter or drier everywhere: more or fewer clouds and fronts, and more or less rain.", "How many clouds there are.",
      "How overcast it is.", "From a drizzle to a downpour.", "From a few flakes to a blizzard.", "How hard it pours."};
  ImGui::SliderFloat(tr("Intensity"), &intensity, 0.0f, 1.0f, "%.2f");
  ImGui::TextDisabled("%s", tr(INTENSITY_HELP[static_cast<int>(mode)]));
  if (mode == Mode::Automatic) {
    ImGui::TextDisabled("%s", tr("Fronts drift with the wind: thick clouds, and rain or snow under them. Wet lands"));
    ImGui::TextDisabled("%s", tr("get them often, deserts seldom; cold lands and high mountains get snow."));
  } else {
    ImGui::Text(tr("In the area around %.0f, %.0f (%.0f blocks from where the camera looks)"), handCenter.x, handCenter.y,
                glm::distance(focus, handCenter));
    ImGui::TextDisabled("%s", tr("Out to about a kilometre from there; beyond, the weather is its own."));
    if (ImGui::Button(tr("Move it to where the camera looks"))) {
      handCenter = focus;
    }
  }
  ImGui::SliderFloat(tr("Rain amount"), &rainAmount, 0.0f, 2.0f, "%.2f x");
  ImGui::SliderFloat(tr("Snow amount"), &snowAmount, 0.0f, 2.0f, "%.2f x");
  ImGui::TextDisabled("%s", tr("How many drops and flakes there are, and how much they show, wherever it rains or snows."));
  ImGui::Checkbox(tr("Snow settles on the ground"), &snowSettles);
  ImGui::Checkbox(tr("Rain wets the ground"), &rainWets);
  ImGui::Checkbox(tr("Lightning in storms"), &lightning);
  if (ImGui::Button(tr("Reset to default"))) {
    mode = Mode::Automatic;
    intensity = DEFAULT_INTENSITY;
    rainAmount = 1.0f;
    snowAmount = 1.0f;
  }
  char const *now = overcast < 0.3f ? tr("clear")
                    : precipitation < 0.05f ? (overcast < 0.7f ? tr("some clouds") : tr("overcast"))
                    : snow > 0.5f   ? (precipitation < 0.4f ? tr("light snow") : tr("snow"))
                    : storm > 0.3f  ? tr("thunderstorm")
                                    : (precipitation < 0.4f ? tr("light rain") : precipitation < 0.8f ? tr("rain") : tr("heavy rain"));
  ImGui::Text(tr("Where the camera looks: %s"), now);
}

void WeatherController::saveSettings(Settings &out) const {
  out.setInt("weather.mode", static_cast<int>(mode));
  out.setFloat("weather.intensity", intensity);
  out.setFloat("weather.rainAmount", rainAmount);
  out.setFloat("weather.snowAmount", snowAmount);
  out.setBool("weather.snowSettles", snowSettles);
  out.setBool("weather.rainWets", rainWets);
  out.setBool("weather.lightning", lightning);
  out.setFloat("weather.areaX", handCenter.x);
  out.setFloat("weather.areaY", handCenter.y);
}

void WeatherController::loadSettings(Settings const &in) {
  mode = static_cast<Mode>(std::clamp(in.getInt("weather.mode", static_cast<int>(mode)), 0, static_cast<int>(Mode::Count) - 1));
  intensity = std::clamp(in.getFloat("weather.intensity", intensity), 0.0f, 1.0f);
  rainAmount = std::clamp(in.getFloat("weather.rainAmount", rainAmount), 0.0f, 2.0f);
  snowAmount = std::clamp(in.getFloat("weather.snowAmount", snowAmount), 0.0f, 2.0f);
  snowSettles = in.getBool("weather.snowSettles", snowSettles);
  rainWets = in.getBool("weather.rainWets", rainWets);
  lightning = in.getBool("weather.lightning", lightning);
  handCenter = glm::vec2(in.getFloat("weather.areaX", handCenter.x), in.getFloat("weather.areaY", handCenter.y));
}
