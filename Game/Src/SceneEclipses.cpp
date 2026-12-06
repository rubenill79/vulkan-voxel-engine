#include "SceneEclipses.hpp"

#include <algorithm>
#include <cmath>

#include "SceneAtmosphere.hpp"
#include "Stars/Eclipse.hpp"

namespace game {

namespace {

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

glm::vec4 packed(stars::Ball const &ball) noexcept { return glm::vec4(glm::vec3(ball.centre), static_cast<float>(ball.radius)); }

} // namespace

SceneShadows sceneShadows(World const &world, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, std::span<BodyView const> views,
                          std::optional<atmosphere::AtmosphereDesc> const &air) {
  SceneShadows shadows;
  if (!world.system) {
    return shadows;
  }
  // Every sphere from the camera in the axes of its frame, made in `double` through the frame tree.
  std::vector<universe::BodyInfo> const &bodies = world.system->bodies;
  std::vector<stars::Ball> balls;
  balls.reserve(bodies.size());
  for (universe::BodyInfo const &body : bodies) {
    balls.push_back({tree.relativePose(locals, *world.frames.find(body.orbitFrame), camera.frame).position - camera.position, body.radius});
  }
  stars::Ball const &star = balls.front();
  shadows.spheres.star = packed(star);
  std::optional<glm::dvec3> planetCentre;
  double planetRadius = 0.0;
  if (world.planet) {
    planetCentre = tree.relativePose(locals, world.planet->frame, camera.frame).position - camera.position;
    planetRadius = world.planet->shape.radius;
  }
  std::vector<bool> isPlanet(balls.size(), false);
  for (std::size_t i = 0; i < balls.size(); ++i) {
    isPlanet[i] = planetCentre && lengthOf(balls[i].centre - *planetCentre) <= planetRadius;
  }

  auto const maskFor = [&](stars::Ball const &target, auto const &leftOut) {
    std::uint32_t mask = 0;
    for (std::size_t body = 1; body < balls.size(); ++body) {
      if (leftOut(body) || !stars::mayEclipse(target, star, balls[body])) {
        continue;
      }
      std::size_t const slot = static_cast<std::size_t>(std::ranges::find(shadows.slots, body) - shadows.slots.begin());
      if (slot == shadows.slots.size()) {
        if (slot == scene::maxOccluders) {
          continue;
        }
        shadows.spheres.occluders[slot] = packed(balls[body]);
        shadows.slots.push_back(body);
      }
      mask |= 1u << slot;
    }
    return mask;
  };
  auto const thePlanet = [&](std::size_t body) { return static_cast<bool>(isPlanet[body]); };

  if (planetCentre && !(world.planet->body && drawnAsPoint(views, *world.planet->body))) {
    shadows.ground = maskFor({*planetCentre, planetRadius + std::max(world.planet->shape.highestHeight, 0.0)}, thePlanet);
    if (air) {
      shadows.air = maskFor({*planetCentre, planetRadius + air->height}, thePlanet);
    }
  }
  shadows.objects.assign(world.objects.size(), 0u);
  for (std::size_t i = 0; i < world.objects.size(); ++i) {
    ResolvedObject const &object = world.objects[i];
    if (object.body) {
      // A body's proxy: a star's gives off its own light, and one that is a point is not drawn.
      std::size_t const own = *object.body;
      if (own > 0 && own < balls.size() && !drawnAsPoint(views, own)) {
        shadows.objects[i] = maskFor(balls[own], [own](std::size_t body) { return body == own; });
      }
    } else {
      stars::Ball const ball{tree.transform(locals, object.placement.position, object.frame, camera.frame) - camera.position, object.placement.scale};
      shadows.objects[i] = maskFor(ball, thePlanet);
    }
  }

  // The camera's own light.
  bool const modelled = planetCentre && lengthOf(*planetCentre) <= atmosphereMaxDistance;
  std::vector<stars::Ball> past;
  for (std::size_t body = 1; body < balls.size(); ++body) {
    if (!(modelled && isPlanet[body])) {
      past.push_back(balls[body]);
    }
  }
  shadows.atCamera = stars::visibleFraction(glm::dvec3(0.0), star, past);
  shadows.cameraFactor = shadows.atCamera;
  if (air && planetCentre) {
    double const distance = lengthOf(*planetCentre);
    if (distance > 0.0 && distance - planetRadius < air->height) {
      double const reach = std::min(surroundingScales / (air->rayleighScattering.g * 1.0e-6), 0.25 * planetRadius);
      shadows.cameraFactor = std::max(shadows.atCamera, stars::surroundingVisible(glm::dvec3(0.0), -*planetCentre / distance, reach, star, past));
    }
  }
  return shadows;
}

void shadowAir(atmosphere::AtmosphereFrame &frame, World const &world, SceneShadows const &shadows) {
  if (!world.system) {
    return;
  }
  frame.eclipse = shadows.spheres;
  frame.occluders = shadows.air;
  frame.sunDisk = false;
}

} // namespace game
