#include "LightingController.hpp"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

#include "Engine/Lighting.hpp"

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

  Lighting lighting;
  lighting.sunDirection = direction;
  // The sun is white overhead and reddens as it gets low (the color set is the one it has high up).
  lighting.sunColor = sunColor * reddening(direction.z, 1.0f) * (sunIntensity * sunRamp);
  lighting.ambientColor = glm::mix(nightAmbientColor * (nightAmbientIntensity * moonlight),
                                   ambientColor * ambientIntensity, skyRamp);
  lighting.skyColor = glm::mix(nightSkyColor, skyColor, skyRamp);
  renderer.setLighting(lighting);

  Sky currentSky = sky;
  currentSky.horizonColor = glm::mix(nightHorizonColor, horizonColor, skyRamp);
  // The moon reddens too, less than the sun does.
  currentSky.moonColor = sky.moonColor * reddening(moonDirection.z, 0.5f);
  currentSky.moonDirection = moonDirection;
  // The stars come out as the sky darkens: the first when the sun is a few degrees down, all of them once it is well below.
  currentSky.starBrightness = starLevel * (1.0f - glm::smoothstep(-0.32f, -0.08f, direction.z));
  renderer.setSky(currentSky);
  renderer.setWater(water);

  // (The engine sets the clouds' clock itself, every frame.)
  float windDirection = glm::radians(windAngle);
  clouds.wind = glm::vec2(std::cos(windDirection), std::sin(windDirection)) * windSpeed;
  renderer.setClouds(clouds);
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
  ImGui::SliderFloat("Time of day", &timeOfDay, 0.0f, 24.0f, "%.1f h");
  ImGui::Checkbox("Day/night cycle", &cycle);
  if (cycle) {
    ImGui::SliderFloat("Day length", &dayLength, 10.0f, 600.0f, "%.0f s");
  }
  ImGui::Separator();

  if (ImGui::BeginMenu("Sun")) {
    ImGui::SliderFloat("Height at noon", &maxElevation, 10.0f, 90.0f, "%.0f deg");
    ImGui::SliderFloat("Direction", &azimuth, -180.0f, 180.0f, "%.0f deg");
    ImGui::ColorEdit3("Color (high up)", &sunColor.x);
    ImGui::SliderFloat("Intensity", &sunIntensity, 0.0f, 2.0f);
    ImGui::SliderFloat("Size", &sky.sunSize, 2.0f, 30.0f, "%.0f deg");
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Moon")) {
    ImGui::SliderFloat("Phase", &moonPhase, 0.0f, 1.0f, "%.2f (0 new, 0.5 full)");
    ImGui::ColorEdit3("Color (high up)", &sky.moonColor.x);
    ImGui::SliderFloat("Size", &sky.moonSize, 2.0f, 30.0f, "%.0f deg");
    ImGui::SliderFloat("Stars", &starLevel, 0.0f, 1.0f);
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Sky")) {
    ImGui::Checkbox("Draw sky", &sky.enabled);
    ImGui::Checkbox("Square sun, moon and stars", &sky.blocky);
    ImGui::ColorEdit3("Day sky (overhead)", &skyColor.x);
    ImGui::ColorEdit3("Night sky (overhead)", &nightSkyColor.x);
    ImGui::ColorEdit3("Day horizon", &horizonColor.x);
    ImGui::ColorEdit3("Night horizon", &nightHorizonColor.x);
    ImGui::SliderFloat("Sunrise and sunset glow", &sky.twilightGlow, 0.0f, 2.0f);
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Ambient light")) {
    ImGui::ColorEdit3("Day color", &ambientColor.x);
    ImGui::SliderFloat("Day intensity", &ambientIntensity, 0.0f, 1.5f);
    ImGui::ColorEdit3("Night color", &nightAmbientColor.x);
    ImGui::SliderFloat("Night intensity", &nightAmbientIntensity, 0.0f, 1.0f);
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Clouds")) {
    ImGui::Checkbox("Clouds", &clouds.enabled);
    if (clouds.enabled) {
      int style = clouds.blocky ? 1 : 0;
      if (ImGui::Combo("Style", &style, "Soft\0Blocky\0")) {
        clouds.blocky = style == 1;
      }
      if (clouds.blocky) {
        ImGui::SliderFloat("Thickness", &clouds.thickness, 2.0f, 40.0f, "%.0f blocks");
        ImGui::SliderFloat("Height variation", &clouds.variation, 0.0f, 0.9f);
      }
      ImGui::SliderFloat("Coverage", &clouds.coverage, 0.0f, 1.0f);
      ImGui::SliderFloat("Opacity", &clouds.opacity, 0.0f, 1.0f);
      ImGui::SliderFloat("Shadow strength", &clouds.shadowStrength, 0.0f, 1.0f);
      ImGui::SliderFloat("Height", &clouds.altitude, 40.0f, 800.0f, "%.0f blocks");
      ImGui::SliderFloat("Layer spacing", &clouds.layerSpacing, 10.0f, 200.0f, "%.0f blocks");
      ImGui::SliderFloat("Size", &clouds.scale, 100.0f, 2000.0f, "%.0f blocks");
      ImGui::SliderFloat("Wind speed", &windSpeed, 0.0f, 80.0f, "%.0f blocks/s");
      ImGui::SliderFloat("Wind direction", &windAngle, -180.0f, 180.0f, "%.0f deg");
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Water")) {
    ImGui::Checkbox("Reflections", &water.reflections);
    if (water.reflections) {
      ImGui::SliderFloat("Reflectivity", &water.reflectivity, 0.0f, 1.0f);
    }
    ImGui::SliderFloat("Ripples", &water.ripples, 0.0f, 1.0f);
    ImGui::EndMenu();
  }
}
