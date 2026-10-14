#include "LightingController.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

#include "Engine/Lighting.hpp"
#include "Engine/Localization.hpp"

LightingController::LightingController(Renderer &renderer) : renderer(renderer) {}

void LightingController::fixedUpdate(float fixedDeltaTime) {
  if (cycle) {
    timeOfDay = std::fmod(timeOfDay + fixedDeltaTime * 24.0f / dayLength, 24.0f);
    // A lunar month is eight days.
    moonPhase = std::fmod(moonPhase + fixedDeltaTime / (dayLength * 8.0f), 1.0f);
  }
}

void LightingController::update(float) {
  apply();
}

namespace {

// How much of each color of a body's light gets through the air on its way to the eye, compared with when the body is
// straight up. The blue is scattered away most, so a body low in the sky turns yellow, then orange, then red.
// `height` is the sine of how high the body is; `strength` says how much the air matters (1 for the sun).
glm::vec3 reddening(float height, float strength) {
  float sine = std::clamp(height, 0.0f, 1.0f);
  float degrees = glm::degrees(std::asin(sine));
  // The amount of air it crosses, after Kasten and Young: 1 straight up, about 38 along the horizon.
  float airMass = 1.0f / (sine + 0.50572f * std::pow(degrees + 6.07995f, -1.6364f));
  return glm::exp(-(airMass - 1.0f) * strength * glm::vec3(0.02f, 0.06f, 0.16f));
}

void writeColor(BinaryWriter &out, glm::vec3 const &color) {
  out.writeF32(color.r);
  out.writeF32(color.g);
  out.writeF32(color.b);
}

glm::vec3 readColor(BinaryReader &in) {
  glm::vec3 color;
  color.r = in.readF32();
  color.g = in.readF32();
  color.b = in.readF32();
  return color;
}

// The sizes of the water's reflections the menu offers, compared with the screen's.
constexpr std::array<float, 4> REFLECTION_SIZES = {0.25f, 0.5f, 0.75f, 1.0f};

} // namespace

void LightingController::writeState(BinaryWriter &out) const {
  out.writeF32(timeOfDay);
  out.writeBool(cycle);
  out.writeF32(dayLength);
  out.writeF32(maxElevation);
  out.writeF32(azimuth);
  writeColor(out, sunColor);
  out.writeF32(sunIntensity);
  writeColor(out, ambientColor);
  out.writeF32(ambientIntensity);
  writeColor(out, nightAmbientColor);
  out.writeF32(nightAmbientIntensity);
  writeColor(out, skyColor);
  writeColor(out, nightSkyColor);
}

void LightingController::readState(BinaryReader &in) {
  float newTimeOfDay = in.readF32();
  bool newCycle = in.readBool();
  float newDayLength = in.readF32();
  float newMaxElevation = in.readF32();
  float newAzimuth = in.readF32();
  glm::vec3 newSunColor = readColor(in);
  float newSunIntensity = in.readF32();
  glm::vec3 newAmbientColor = readColor(in);
  float newAmbientIntensity = in.readF32();
  glm::vec3 newNightAmbientColor = readColor(in);
  float newNightAmbientIntensity = in.readF32();
  glm::vec3 newSkyColor = readColor(in);
  glm::vec3 newNightSkyColor = readColor(in);

  timeOfDay = std::fmod(std::max(newTimeOfDay, 0.0f), 24.0f);
  cycle = newCycle;
  dayLength = std::max(newDayLength, 1.0f);
  maxElevation = newMaxElevation;
  azimuth = newAzimuth;
  sunColor = newSunColor;
  sunIntensity = newSunIntensity;
  ambientColor = newAmbientColor;
  ambientIntensity = newAmbientIntensity;
  nightAmbientColor = newNightAmbientColor;
  nightAmbientIntensity = newNightAmbientIntensity;
  skyColor = newSkyColor;
  nightSkyColor = newNightSkyColor;
  apply();
}

void LightingController::saveSettings(Settings &out) const {
  out.setBool("env.cycle", cycle);
  out.setFloat("env.dayLength", dayLength);
  out.setFloat("env.sunHeightAtNoon", maxElevation);
  out.setFloat("env.sunDirection", azimuth);
  out.setVec3("env.sunColor", sunColor);
  out.setFloat("env.sunIntensity", sunIntensity);
  out.setVec3("env.ambientColor", ambientColor);
  out.setFloat("env.ambientIntensity", ambientIntensity);
  out.setVec3("env.nightAmbientColor", nightAmbientColor);
  out.setFloat("env.nightAmbientIntensity", nightAmbientIntensity);
  out.setVec3("env.skyColor", skyColor);
  out.setVec3("env.nightSkyColor", nightSkyColor);
  out.setVec3("env.horizonColor", horizonColor);
  out.setVec3("env.nightHorizonColor", nightHorizonColor);

  out.setBool("sky.enabled", sky.enabled);
  out.setBool("sky.blocky", sky.blocky);
  out.setFloat("sky.sunSize", sky.sunSize);
  out.setFloat("sky.moonSize", sky.moonSize);
  out.setVec3("sky.moonColor", sky.moonColor);
  out.setFloat("sky.twilightGlow", sky.twilightGlow);
  out.setFloat("sky.stars", starLevel);

  out.setBool("clouds.enabled", clouds.enabled);
  out.setBool("clouds.blocky", clouds.blocky);
  out.setFloat("clouds.thickness", clouds.thickness);
  out.setFloat("clouds.variation", clouds.variation);
  out.setFloat("clouds.opacity", clouds.opacity);
  out.setFloat("clouds.shadowStrength", clouds.shadowStrength);
  out.setFloat("clouds.altitude", clouds.altitude);
  out.setFloat("clouds.layerSpacing", clouds.layerSpacing);
  out.setFloat("clouds.scale", clouds.scale);
  out.setFloat("clouds.windSpeed", windSpeed);
  out.setFloat("clouds.windAngle", windAngle);

  out.setBool("water.reflections", water.reflections);
  out.setFloat("water.reflectivity", water.reflectivity);
  out.setFloat("water.ripples", water.ripples);
  out.setFloat("water.depthShading", water.depthShading);
  out.setFloat("water.caustics", water.caustics);
  out.setFloat("water.foam", water.foam);
  out.setFloat("water.swell", water.swell);
  out.setFloat("water.variation", water.variation);
  out.setBool("water.terrain", water.terrain);
  out.setFloat("water.reflectionSize", water.resolution);
  out.setFloat("water.reflectionDistance", water.distance);
  out.setInt("water.reflectedHeights", water.planes);

  out.setBool("atmosphere.enabled", atmosphere.enabled);
  out.setFloat("atmosphere.visibility", atmosphere.visibility);
  out.setFloat("atmosphere.height", atmosphere.height);
  out.setFloat("atmosphere.mist", atmosphere.mist);
  out.setBool("atmosphere.shafts", atmosphere.shafts);
  out.setFloat("atmosphere.shaftStrength", atmosphere.shaftStrength);
}

void LightingController::loadSettings(Settings const &in) {
  // Each number is kept to the range of its slider in the menu: a file edited by hand must not be able to put the shaders
  // out of their range (a cloud size of zero is a division by zero).
  auto number = [&in](char const *name, float current, float lowest, float highest) {
    return std::clamp(in.getFloat(name, current), lowest, highest);
  };
  auto color = [&in](char const *name, glm::vec3 const &current) {
    return glm::clamp(in.getVec3(name, current), glm::vec3(0.0f), glm::vec3(4.0f));
  };

  cycle = in.getBool("env.cycle", cycle);
  dayLength = number("env.dayLength", dayLength, 10.0f, 600.0f);
  maxElevation = number("env.sunHeightAtNoon", maxElevation, 10.0f, 90.0f);
  azimuth = number("env.sunDirection", azimuth, -180.0f, 180.0f);
  sunColor = color("env.sunColor", sunColor);
  sunIntensity = number("env.sunIntensity", sunIntensity, 0.0f, 2.0f);
  ambientColor = color("env.ambientColor", ambientColor);
  ambientIntensity = number("env.ambientIntensity", ambientIntensity, 0.0f, 1.5f);
  nightAmbientColor = color("env.nightAmbientColor", nightAmbientColor);
  nightAmbientIntensity = number("env.nightAmbientIntensity", nightAmbientIntensity, 0.0f, 1.0f);
  skyColor = color("env.skyColor", skyColor);
  nightSkyColor = color("env.nightSkyColor", nightSkyColor);
  horizonColor = color("env.horizonColor", horizonColor);
  nightHorizonColor = color("env.nightHorizonColor", nightHorizonColor);

  sky.enabled = in.getBool("sky.enabled", sky.enabled);
  sky.blocky = in.getBool("sky.blocky", sky.blocky);
  sky.sunSize = number("sky.sunSize", sky.sunSize, 2.0f, 30.0f);
  sky.moonSize = number("sky.moonSize", sky.moonSize, 2.0f, 30.0f);
  sky.moonColor = color("sky.moonColor", sky.moonColor);
  sky.twilightGlow = number("sky.twilightGlow", sky.twilightGlow, 0.0f, 2.0f);
  starLevel = number("sky.stars", starLevel, 0.0f, 1.0f);

  clouds.enabled = in.getBool("clouds.enabled", clouds.enabled);
  clouds.blocky = in.getBool("clouds.blocky", clouds.blocky);
  clouds.thickness = number("clouds.thickness", clouds.thickness, 2.0f, 40.0f);
  clouds.variation = number("clouds.variation", clouds.variation, 0.0f, 0.9f);
  clouds.opacity = number("clouds.opacity", clouds.opacity, 0.0f, 1.0f);
  clouds.shadowStrength = number("clouds.shadowStrength", clouds.shadowStrength, 0.0f, 1.0f);
  clouds.altitude = number("clouds.altitude", clouds.altitude, 40.0f, 800.0f);
  clouds.layerSpacing = number("clouds.layerSpacing", clouds.layerSpacing, 10.0f, 200.0f);
  clouds.scale = number("clouds.scale", clouds.scale, 100.0f, 2000.0f);
  windSpeed = number("clouds.windSpeed", windSpeed, 0.0f, 80.0f);
  windAngle = number("clouds.windAngle", windAngle, -180.0f, 180.0f);

  water.reflections = in.getBool("water.reflections", water.reflections);
  water.reflectivity = number("water.reflectivity", water.reflectivity, 0.0f, 1.0f);
  water.ripples = number("water.ripples", water.ripples, 0.0f, 1.0f);
  water.depthShading = number("water.depthShading", water.depthShading, 0.0f, 1.0f);
  water.caustics = number("water.caustics", water.caustics, 0.0f, 1.0f);
  water.foam = number("water.foam", water.foam, 0.0f, 1.0f);
  water.swell = number("water.swell", water.swell, 0.0f, 1.0f);
  water.variation = number("water.variation", water.variation, 0.0f, 1.0f);
  water.terrain = in.getBool("water.terrain", water.terrain);
  water.resolution = number("water.reflectionSize", water.resolution, 0.25f, 1.0f);
  water.distance = number("water.reflectionDistance", water.distance, 0.0f, 640.0f);
  water.planes = std::clamp(in.getInt("water.reflectedHeights", water.planes), 1, MAX_MIRRORS);

  atmosphere.enabled = in.getBool("atmosphere.enabled", atmosphere.enabled);
  atmosphere.visibility = number("atmosphere.visibility", atmosphere.visibility, 500.0f, 8000.0f);
  atmosphere.height = number("atmosphere.height", atmosphere.height, 30.0f, 400.0f);
  atmosphere.mist = number("atmosphere.mist", atmosphere.mist, 0.0f, 1.0f);
  atmosphere.shafts = in.getBool("atmosphere.shafts", atmosphere.shafts);
  atmosphere.shaftStrength = number("atmosphere.shaftStrength", atmosphere.shaftStrength, 0.0f, 3.0f);
  apply();
}

void LightingController::apply() {
  float tilt = glm::radians(90.0f - maxElevation);
  float turn = glm::radians(azimuth);

  // Where a body is in the sky when it is this far along the path: 0 at sunrise, a quarter turn at the top, half a turn
  // at sunset. The path goes from east to west over the top, leaned over toward +Y by the tilt, then turned about the
  // vertical.
  auto pathDirection = [tilt, turn](float angle) {
    glm::vec3 path{std::cos(angle), std::sin(angle) * std::sin(tilt), std::sin(angle) * std::cos(tilt)};
    return glm::vec3{path.x * std::cos(turn) - path.y * std::sin(turn),
                     path.x * std::sin(turn) + path.y * std::cos(turn), path.z};
  };

  // The sun is at 6:00 at sunrise, a quarter turn along at noon. The moon is on the same path, its phase's share of a turn
  // behind: with none of it behind (new moon) it is where the sun is, and half a turn behind (full) it is opposite.
  float angle = glm::two_pi<float>() * (timeOfDay - 6.0f) / 24.0f;
  glm::vec3 direction = pathDirection(angle);
  glm::vec3 moonDirection = pathDirection(angle - glm::two_pi<float>() * moonPhase);
  lastSunDirection = direction;
  lastMoonDirection = moonDirection;

  // How far the sky has come from night to day, by how high the sun is (its height is the sine of its elevation): about
  // halfway with the sun on the horizon, still dark blue when it is ten degrees down, and all the way there when it is
  // twelve up. The light that comes from the sky follows it, so the ground stays lit through the twilight.
  float skyRamp = glm::smoothstep(-0.25f, 0.2f, direction.z);
  // How much of the sun's own light there is: it goes out as the sun's disc sets.
  float sunRamp = glm::smoothstep(-0.02f, 0.15f, direction.z);

  // The moon lights the night a little, more the fuller and the higher it is.
  float moonLit = 0.5f - 0.5f * glm::dot(direction, moonDirection);
  float moonlight = 0.6f + 0.8f * moonLit * glm::smoothstep(0.0f, 0.3f, moonDirection.z);

  // The weather: under a grey sky the sun is dimmer (the clouds' shadows do the rest), the light from the sky and the sky itself greyer,
  // and in rain or snow the air is thick and the water ripples.
  float const overcast = std::clamp(weather.overcast, 0.0f, 1.0f);
  float const wet = std::clamp(weather.precipitation, 0.0f, 1.0f);
  float const snowy = std::clamp(weather.snow, 0.0f, 1.0f);
  auto greyer = [](glm::vec3 const &color, float amount, float brightness) {
    float const luminance = glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    return glm::mix(color, glm::vec3(luminance * brightness), amount);
  };

  Lighting lighting;
  lighting.sunDirection = direction;
  // The sun is white overhead and reddens as it gets low (the color set is the one it has high up).
  lighting.sunColor = sunColor * reddening(direction.z, 1.0f) * (sunIntensity * sunRamp) * (1.0f - 0.45f * overcast - 0.3f * wet);
  lighting.ambientColor = glm::mix(nightAmbientColor * (nightAmbientIntensity * moonlight),
                                   ambientColor * ambientIntensity, skyRamp);
  lighting.ambientColor = greyer(lighting.ambientColor, 0.6f * overcast, 1.0f) * (1.0f - 0.1f * overcast - 0.1f * wet);
  lighting.skyColor = greyer(glm::mix(nightSkyColor, skyColor, skyRamp), 0.8f * overcast, 1.1f - 0.35f * wet);
  // In thick snow the air is white: the sky, the horizon (which the haze takes its color from) and the light turn a cold pale grey (as
  // bright as they were: at night it stays dark), and the sun is dimmer still.
  float const whiteout = std::clamp(0.4f * wet * snowy * weather.snowAmount, 0.0f, 0.8f);
  auto snowAir = [whiteout](glm::vec3 const &color) {
    float const luminance = glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    return glm::mix(color, glm::vec3(0.86f, 0.9f, 1.0f) * (luminance * 1.15f), whiteout);
  };
  lighting.skyColor = snowAir(lighting.skyColor);
  lighting.ambientColor = snowAir(lighting.ambientColor);
  lighting.sunColor /= 1.0f + 1.5f * whiteout;
  // A flash of lightning lights the whole sky and everything under it (the sun's shadows do not change: the light is from everywhere).
  float const flash = std::clamp(weather.flash, 0.0f, 1.0f);
  // (The sky and the horizon move towards a pale blue-white instead of getting it added, so that by day, when they are bright already, the
  // flash does not make them a white page; at night it takes them from black to a bright grey. By day the light under the clouds needs less
  // of it too.)
  lighting.ambientColor += flash * glm::vec3(0.5f, 0.55f, 0.75f) * (1.0f - 0.6f * skyRamp);
  lighting.skyColor = glm::mix(lighting.skyColor, glm::vec3(0.8f, 0.85f, 1.0f), 0.8f * flash);
  renderer.setLighting(lighting);

  Sky currentSky = sky;
  currentSky.horizonColor = greyer(glm::mix(nightHorizonColor, horizonColor, skyRamp), 0.7f * overcast, 1.0f - 0.3f * wet);
  currentSky.twilightGlow *= 1.0f - 0.7f * overcast;
  currentSky.horizonColor = glm::mix(snowAir(currentSky.horizonColor), glm::vec3(0.85f, 0.9f, 1.0f), 0.8f * flash);
  // The moon reddens too, less than the sun does.
  currentSky.moonColor = sky.moonColor * reddening(moonDirection.z, 0.5f);
  currentSky.moonDirection = moonDirection;
  // The stars come out as the sky darkens: the first when the sun is a few degrees down, all of them once it is well below.
  currentSky.starBrightness = starLevel * (1.0f - glm::smoothstep(-0.32f, -0.08f, direction.z)) * (1.0f - overcast);
  renderer.setSky(currentSky);

  Water currentWater = water;
  currentWater.ripples = std::max(water.ripples, 0.25f * wet * (1.0f - snowy));
  renderer.setWater(currentWater);
  Atmosphere currentAir = atmosphere;
  // (The thicker the rain or the snow, the less there is to see through it: at the most, snow is a whiteout.)
  float const thickness = wet * glm::mix(weather.rainAmount, weather.snowAmount, snowy);
  float const beyondUsual = std::max(thickness - 1.0f, 0.0f);
  currentAir.visibility /= 1.0f + thickness * glm::mix(1.8f, 4.0f, snowy) + beyondUsual * beyondUsual * glm::mix(3.6f, 32.0f, snowy);
  currentAir.shaftStrength *= 1.0f - 0.6f * overcast;
  renderer.setAtmosphere(currentAir);

  // (The engine sets the clouds' clock itself, every frame.)
  float windDirection = glm::radians(windAngle);
  clouds.wind = glm::vec2(std::cos(windDirection), std::sin(windDirection)) * windSpeed;
  // The clouds' coverage is the weather's (and they thicken under its fronts by themselves: see Weather).
  Clouds currentClouds = clouds;
  currentClouds.coverage = std::clamp(weather.cloudCoverage, 0.0f, 1.0f);
  renderer.setClouds(currentClouds);
}

void LightingController::lookAtSun() {
  if (lookToward) {
    lookToward(lastSunDirection);
  }
}

void LightingController::lookAtMoon() {
  if (lookToward) {
    lookToward(lastMoonDirection);
  }
}

void LightingController::drawMenu() {
  ImGui::SliderFloat(tr("Time of day"), &timeOfDay, 0.0f, 24.0f, "%.1f h");
  ImGui::Checkbox(tr("Day/night cycle"), &cycle);
  if (cycle) {
    ImGui::SliderFloat(tr("Day length"), &dayLength, 10.0f, 600.0f, "%.0f s");
  }
  ImGui::Separator();

  if (ImGui::BeginMenu(tr("Sun"))) {
    ImGui::SliderFloat(tr("Height at noon"), &maxElevation, 10.0f, 90.0f, tr("%.0f deg"));
    ImGui::SliderFloat(tr("Direction"), &azimuth, -180.0f, 180.0f, tr("%.0f deg"));
    ImGui::ColorEdit3(tr("Color (high up)"), &sunColor.x);
    ImGui::SliderFloat(tr("Intensity"), &sunIntensity, 0.0f, 2.0f);
    ImGui::SliderFloat(tr("Size"), &sky.sunSize, 2.0f, 30.0f, tr("%.0f deg"));
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu(tr("Moon"))) {
    ImGui::SliderFloat(tr("Phase"), &moonPhase, 0.0f, 1.0f, tr("%.2f (0 new, 0.5 full)"));
    ImGui::ColorEdit3(tr("Color (high up)"), &sky.moonColor.x);
    ImGui::SliderFloat(tr("Size"), &sky.moonSize, 2.0f, 30.0f, tr("%.0f deg"));
    ImGui::SliderFloat(tr("Stars"), &starLevel, 0.0f, 1.0f);
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu(tr("Sky"))) {
    ImGui::Checkbox(tr("Draw sky"), &sky.enabled);
    ImGui::Checkbox(tr("Square sun, moon and stars"), &sky.blocky);
    ImGui::ColorEdit3(tr("Day sky (overhead)"), &skyColor.x);
    ImGui::ColorEdit3(tr("Night sky (overhead)"), &nightSkyColor.x);
    ImGui::ColorEdit3(tr("Day horizon"), &horizonColor.x);
    ImGui::ColorEdit3(tr("Night horizon"), &nightHorizonColor.x);
    ImGui::SliderFloat(tr("Sunrise and sunset glow"), &sky.twilightGlow, 0.0f, 2.0f);
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu(tr("Ambient light"))) {
    ImGui::ColorEdit3(tr("Day color"), &ambientColor.x);
    ImGui::SliderFloat(tr("Day intensity"), &ambientIntensity, 0.0f, 1.5f);
    ImGui::ColorEdit3(tr("Night color"), &nightAmbientColor.x);
    ImGui::SliderFloat(tr("Night intensity"), &nightAmbientIntensity, 0.0f, 1.0f);
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu(tr("Clouds"))) {
    ImGui::Checkbox(tr("Clouds"), &clouds.enabled);
    if (clouds.enabled) {
      int style = clouds.blocky ? 1 : 0;
      if (ImGui::Combo(tr("Style"), &style, Localization::translateItems("Soft\0Blocky\0").c_str())) {
        clouds.blocky = style == 1;
      }
      if (clouds.blocky) {
        ImGui::SliderFloat(tr("Thickness"), &clouds.thickness, 2.0f, 40.0f, tr("%.0f blocks"));
        ImGui::SliderFloat(tr("Height variation"), &clouds.variation, 0.0f, 0.9f);
      }
      ImGui::SliderFloat(tr("Opacity"), &clouds.opacity, 0.0f, 1.0f);
      ImGui::SliderFloat(tr("Shadow strength"), &clouds.shadowStrength, 0.0f, 1.0f);
      ImGui::SliderFloat(tr("Height"), &clouds.altitude, 40.0f, 800.0f, tr("%.0f blocks"));
      ImGui::SliderFloat(tr("Layer spacing"), &clouds.layerSpacing, 10.0f, 200.0f, tr("%.0f blocks"));
      ImGui::SliderFloat(tr("Size"), &clouds.scale, 100.0f, 2000.0f, tr("%.0f blocks"));
      ImGui::SliderFloat(tr("Wind speed"), &windSpeed, 0.0f, 80.0f, tr("%.0f blocks/s"));
      ImGui::SliderFloat(tr("Wind direction"), &windAngle, -180.0f, 180.0f, tr("%.0f deg"));
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu(tr("Atmosphere"))) {
    ImGui::Checkbox(tr("Haze and mist"), &atmosphere.enabled);
    if (atmosphere.enabled) {
      // What is far away fades into the color of the sky; the air is thicker near the ground, and at sunrise and sunset a mist
      // lies low over the land.
      ImGui::SliderFloat(tr("Visibility"), &atmosphere.visibility, 500.0f, 8000.0f, tr("%.0f blocks"), ImGuiSliderFlags_Logarithmic);
      ImGui::SliderFloat(tr("Haze height"), &atmosphere.height, 30.0f, 400.0f, tr("%.0f blocks"));
      ImGui::SliderFloat(tr("Morning mist"), &atmosphere.mist, 0.0f, 1.0f);
      // The sun's light in the air is followed along each ray, asking at every step whether the clouds and the mountains' shadows let
      // it through: the air it doesn't reach is dark, and the air it does is bright, which shows as shafts of light.
      ImGui::Checkbox(tr("Shafts of light"), &atmosphere.shafts);
      if (atmosphere.shafts) {
        ImGui::SliderFloat(tr("Shaft strength"), &atmosphere.shaftStrength, 0.0f, 3.0f);
        ImGui::TextDisabled("%s", tr("Best seen looking toward the sun, low over clouds or mountains."));
      }
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu(tr("Water"))) {
    ImGui::Checkbox(tr("Reflections"), &water.reflections);
    if (water.reflections) {
      ImGui::SliderFloat(tr("Reflectivity"), &water.reflectivity, 0.0f, 1.0f);
      // The world drawn again as the water mirrors it: mountains, trees and buildings, with the sky and the clouds behind.
      ImGui::Checkbox(tr("Reflect the terrain"), &water.terrain);
      if (water.terrain) {
        int size = 0;
        for (int i = 0; i < static_cast<int>(REFLECTION_SIZES.size()); ++i) {
          if (std::abs(REFLECTION_SIZES[static_cast<std::size_t>(i)] - water.resolution) <
              std::abs(REFLECTION_SIZES[static_cast<std::size_t>(size)] - water.resolution)) {
            size = i;
          }
        }
        if (ImGui::Combo(tr("Reflection size"), &size, Localization::translateItems("A quarter of the screen\0Half\0Three quarters\0As big as the screen\0").c_str())) {
          water.resolution = REFLECTION_SIZES[static_cast<std::size_t>(size)];
        }
        ImGui::SliderFloat(tr("Reflection detail distance"), &water.distance, 0.0f, 640.0f, tr("%.0f blocks"));
        ImGui::SliderInt(tr("Water heights reflected"), &water.planes, 1, MAX_MIRRORS);
        ImGui::TextDisabled("%s", tr("Each height of water in view costs a pass. Beyond the detail distance only the far"));
        ImGui::TextDisabled("%s", tr("terrain is reflected. Other water shows only the sky, the sun, the moon and the clouds."));
      }
    }
    ImGui::SliderFloat(tr("Ripples"), &water.ripples, 0.0f, 1.0f);
    ImGui::SliderFloat(tr("Depth shading"), &water.depthShading, 0.0f, 1.0f);
    ImGui::SliderFloat(tr("Caustics"), &water.caustics, 0.0f, 1.0f);
    ImGui::SliderFloat(tr("Shore foam"), &water.foam, 0.0f, 1.0f);
    ImGui::SliderFloat(tr("Swell"), &water.swell, 0.0f, 1.0f);
    ImGui::SliderFloat(tr("Variation"), &water.variation, 0.0f, 1.0f);
    ImGui::EndMenu();
  }
}
