#include "SceneStars.hpp"

#include <algorithm>
#include <cmath>

#include "Exposure/Exposure.hpp"
#include "SceneAtmosphere.hpp"

namespace game {

namespace {

double lengthOf(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

} // namespace

SkyPlace makeSkyPlace(std::optional<ResolvedPlanet> const &planet, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera,
                      glm::vec3 const &sunDirection) {
  SkyPlace place;
  // The first frame of a tree is its root, and the stars are fixed in it.
  constexpr universe::FrameId root = 0;
  place.frameToRoot = glm::normalize(tree.relativePose(locals, camera.frame, root).orientation);
  glm::dvec3 const sun = place.frameToRoot * glm::dvec3(sunDirection);
  double const sunLength = lengthOf(sun);
  if (sunLength > 0.0) {
    place.sun = sun / sunLength;
  }
  if (!planet) {
    return place;
  }
  // Where the planet's centre is in the camera's frame, in `double`; the vertical is from there to the camera.
  universe::Pose const planetInCamera = tree.relativePose(locals, planet->frame, camera.frame);
  glm::dvec3 const fromCentre = camera.position - planetInCamera.position;
  double const distance = lengthOf(fromCentre);
  if (!(distance > 0.0) || !std::isfinite(distance)) {
    return place;
  }
  place.hasPlanet = true;
  place.inReach = distance <= atmosphereMaxDistance;
  place.planetRadius = planet->shape.radius;
  place.distance = distance;
  place.height = std::max(distance - planet->shape.radius, 0.0);
  place.up = place.frameToRoot * (fromCentre / distance);
  return place;
}

stars::StarFrame makeStarFrame(SkyPlace const &place, ResolvedStars const &sky, scene::Camera const &camera, float aspect, vk::Extent2D extent, glm::vec3 const &sunColor) {
  stars::StarFrame frame;
  frame.camera = camera;
  frame.frameToRoot = place.frameToRoot;
  frame.aspect = aspect;
  frame.extent = extent;
  if (place.hasPlanet) {
    frame.planetRadius = place.planetRadius;
    frame.cameraHeight = place.height;
    frame.up = place.up;
  }
  frame.sunColor = sunColor;
  frame.psfSigma = sky.psfSigma;
  return frame;
}

std::optional<exposure::LightQuery> lightQueryOf(SkyPlace const &place, std::optional<atmosphere::AtmosphereDesc> const &air, std::uint32_t steps) {
  if (!place.hasPlanet || !place.inReach) {
    return std::nullopt;
  }
  exposure::LightQuery query;
  query.air = air;
  query.planetRadius = place.planetRadius;
  query.cameraHeight = place.height;
  query.up = place.up;
  query.sun = place.sun;
  query.steps = steps;
  return query;
}

SkyLight skyLight(SkyPlace const &place, std::optional<atmosphere::AtmosphereDesc> const &air, double maxExposure, std::uint32_t steps) {
  SkyLight light;
  light.exposure = exposure::exposureFor(1.0, maxExposure);
  std::optional<exposure::LightQuery> const query = lightQueryOf(place, air, steps);
  if (!query) {
    return light;
  }
  light.ratio = exposure::lightRatio(*query);
  light.exposure = exposure::exposureFor(light.ratio, maxExposure);
  return light;
}

} // namespace game
