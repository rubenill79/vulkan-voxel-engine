#include "SceneAtmosphere.hpp"

#include <algorithm>
#include <cmath>

namespace game {

std::optional<atmosphere::AtmosphereFrame> makeAtmosphereFrame(ResolvedPlanet const &planet, universe::FrameTree const &tree, std::span<universe::Pose const> locals,
                                                               scene::Camera const &camera, glm::vec3 const &sunDirection, glm::vec3 const &sunColor, float aspect) {
  if (!planet.atmosphere) {
    return std::nullopt;
  }
  // Where the planet's centre is in the camera's frame, in `double`; the vertical is from there to the camera.
  universe::Pose const planetInCamera = tree.relativePose(locals, planet.frame, camera.frame);
  glm::dvec3 const fromCentre = camera.position - planetInCamera.position;
  double const distance = std::sqrt(fromCentre.x * fromCentre.x + fromCentre.y * fromCentre.y + fromCentre.z * fromCentre.z);
  if (!(distance > 0.0) || !(distance <= atmosphereMaxDistance)) {
    return std::nullopt;
  }
  atmosphere::AtmosphereFrame frame;
  frame.desc = *planet.atmosphere;
  frame.planetRadius = planet.shape.radius;
  frame.cameraHeight = std::max(distance - planet.shape.radius, 0.0);
  frame.camera = camera;
  frame.aspect = aspect;
  frame.sunDirection = sunDirection;
  frame.sunColor = sunColor;
  frame.up = fromCentre / distance;
  return frame;
}

glm::vec3 groundSunColor(atmosphere::AtmosphereFrame const &frame) {
  atmosphere::Shell const shell = atmosphere::shellOf(frame.desc, frame.planetRadius);
  glm::dvec3 const sun = glm::dvec3(frame.sunDirection);
  double const length = std::sqrt(sun.x * sun.x + sun.y * sun.y + sun.z * sun.z);
  if (!(length > 0.0)) {
    return frame.sunColor;
  }
  double const sunMu = std::clamp(glm::dot(frame.up, sun / length), -1.0, 1.0);
  glm::dvec3 const reaches = atmosphere::sunLightAt(frame.desc, shell, frame.planetRadius, sunMu, 64);
  return frame.sunColor * glm::vec3(reaches);
}

} // namespace game
