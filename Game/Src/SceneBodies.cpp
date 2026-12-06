#include "SceneBodies.hpp"

#include <algorithm>
#include <cmath>

#include "Stars/BodyLight.hpp"
#include "Stars/Eclipse.hpp"
#include "Stars/Photometry.hpp"
#include "Stars/Rings.hpp"
#include "Universe/BodyPhysics.hpp"
#include "Universe/Pose.hpp"

namespace game {

namespace {

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

} // namespace

bool hiddenBySphere(glm::dvec3 const &centre, double radius, glm::dvec3 const &toward, double distance) noexcept {
  glm::dvec3 const fromCentre = -centre;
  double const r = lengthOf(fromCentre);
  if (!(r > 0.0) || !(radius > 0.0)) {
    return false;
  }
  double const height = std::max(r - radius, 0.0);
  double const r0 = radius + height;
  double const cosine = glm::dot(toward, fromCentre / r);
  // The ray that just touches the sphere has this cosine to the vertical; a ray over it never meets the sphere.
  double const horizon = -std::sqrt(height * (2.0 * radius + height)) / r0;
  if (!(cosine < horizon)) {
    return false;
  }
  // How far along the ray the sphere begins.
  double const under = radius * radius - r0 * r0 * (1.0 - cosine * cosine);
  double const first = -r0 * cosine - std::sqrt(std::max(under, 0.0));
  return distance > first;
}

std::vector<BodyView> viewBodies(World const &world, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, std::uint32_t viewHeight) {
  std::vector<BodyView> views;
  if (!world.system) {
    return views;
  }
  universe::BuiltSystem const &system = *world.system;
  // Every offset is made in `double` in the camera's frame's axes, from poses that go up to the common ancestor and down (ADR 008), and then turned into the root's axes.
  constexpr universe::FrameId root = 0;
  glm::dquat const frameToRoot = universe::normalized(tree.relativePose(locals, camera.frame, root).orientation);
  auto const centreInCamera = [&](universe::FrameId frame) { return tree.relativePose(locals, frame, camera.frame).position - camera.position; };
  universe::BodyInfo const &star = system.bodies.front();
  glm::dvec3 const starOffset = centreInCamera(*world.frames.find(star.orbitFrame));
  glm::dvec3 const planetCentre = world.planet ? centreInCamera(world.planet->frame) : glm::dvec3(0.0);
  double const pixel = 2.0 * std::tan(static_cast<double>(camera.verticalFov) * 0.5) / static_cast<double>(std::max(viewHeight, 1u));
  std::vector<stars::Ball> balls;
  balls.reserve(system.bodies.size());
  for (universe::BodyInfo const &body : system.bodies) {
    balls.push_back({centreInCamera(*world.frames.find(body.orbitFrame)), body.radius});
  }
  std::vector<stars::Ball> between;
  views.reserve(system.bodies.size());
  for (std::size_t index = 0; index < system.bodies.size(); ++index) {
    universe::BodyInfo const &body = system.bodies[index];
    glm::dvec3 const offset = balls[index].centre;
    BodyView view;
    view.body = index;
    view.offset = universe::rotate(frameToRoot, offset);
    view.distance = lengthOf(offset);
    if (double const toStar = lengthOf(starOffset - offset); body.kind != universe::BodyKind::Star && toStar > 0.0) {
      view.toStar = glm::vec3((starOffset - offset) / toStar);
      view.sunlight = stars::sunlightAt(star.luminosity, toStar);
    }
    if (view.distance > body.radius) {
      view.pixels = 2.0 * std::asin(body.radius / view.distance) / pixel;
    }
    view.point = view.pixels < bodyPointPixels;
    // The planet under the camera hides what is behind it, but not itself: a body whose centre is inside its sphere is the planet.
    if (world.planet && lengthOf(offset - planetCentre) > world.planet->shape.radius && view.distance > 0.0) {
      view.hidden = hiddenBySphere(planetCentre, world.planet->shape.radius, offset / view.distance, view.distance);
    }
    stars::BodyGeometry const geometry = stars::bodyGeometry(universe::rotate(frameToRoot, starOffset - offset), -view.offset, body.pole);
    view.phaseFactor = stars::phaseFactor(body, geometry);
    view.ratio = stars::bodyIrradianceRatio(body, star.luminosity, geometry);
    view.magnitude = stars::bodyMagnitude(body, star.luminosity, geometry);
    // Another body between it and the star (ADR 028): its light is what is visible of the star over the disk that is seen lit. A point is drawn with this; a sphere is shadowed pixel by pixel,
    // and this is what the list of the bodies says of it.
    if (index > 0) {
      between.clear();
      for (std::size_t other = 1; other < balls.size(); ++other) {
        if (other != index && stars::mayEclipse(balls[index], balls.front(), balls[other])) {
          between.push_back(balls[other]);
        }
      }
      if (!between.empty()) {
        view.ratio *= stars::litDiskVisible(balls[index], glm::dvec3(0.0), balls.front(), between);
        view.magnitude = view.ratio > 0.0 ? stars::magnitudeOfRatio(view.ratio) : std::numeric_limits<double>::infinity();
      }
    }
    views.push_back(view);
  }
  return views;
}

double sunlightAtCamera(World const &world, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera) {
  if (!world.system) {
    return 1.0;
  }
  universe::BodyInfo const &star = world.system->bodies.front();
  glm::dvec3 const offset = tree.relativePose(locals, *world.frames.find(star.orbitFrame), camera.frame).position - camera.position;
  double const light = stars::sunlightAt(star.luminosity, std::max(lengthOf(offset), star.radius));
  return light > 0.0 ? light : 1.0;
}

scene::DrawLight bodyProxyLight(universe::BuiltSystem const &system, BodyView const &view, double cameraSunlight, glm::vec3 const &sunBeforeAir) {
  universe::BodyInfo const &body = system.bodies[view.body];
  scene::DrawLight light;
  if (body.kind == universe::BodyKind::Star) {
    // A surface is as bright from anywhere: its illuminance at 1 AU over the solid angle it has there, and only the exposure changes it.
    double const size = body.radius / universe::astronomicalUnit;
    double const radiance = stars::sunlightAt(body.luminosity, universe::astronomicalUnit) / (size * size) / cameraSunlight;
    light.scale = 0.0f;
    light.emission = glm::vec3(glm::min(glm::dvec3(sunBeforeAir) * radiance, glm::dvec3(scene::maxSceneRadiance)));
    return light;
  }
  light = bodyGroundLight(view, cameraSunlight);
  // The sphere is as bright over its disk as the body's own formula says at this angle, and the fill of the camera's surroundings does not reach it (ADR 026).
  light.sunColor = sunBeforeAir * static_cast<float>(view.phaseFactor);
  light.ambient = 0.0f;
  return light;
}

scene::DrawLight bodyGroundLight(BodyView const &view, double cameraSunlight) {
  scene::DrawLight light;
  light.toStar = view.toStar;
  light.scale = static_cast<float>(view.sunlight / cameraSunlight);
  return light;
}

scene::DrawLight objectLight(World const &world, std::span<BodyView const> views, ResolvedObject const &object, double cameraSunlight, glm::vec3 const &sunBeforeAir) {
  if (!object.body || *object.body >= views.size()) {
    return {};
  }
  return bodyProxyLight(*world.system, views[*object.body], cameraSunlight, sunBeforeAir);
}

scene::DrawLight planetLight(World const &world, std::span<BodyView const> views, double cameraSunlight) {
  if (!world.planet || !world.planet->body || *world.planet->body >= views.size()) {
    return {};
  }
  return bodyGroundLight(views[*world.planet->body], cameraSunlight);
}

bool drawnAsPoint(std::span<BodyView const> views, std::size_t index) noexcept { return index < views.size() && views[index].point; }

glm::dvec3 bodyPointColour(universe::BodyInfo const &body) noexcept {
  glm::dvec3 const white(1.0);
  if (body.kind == universe::BodyKind::Star) {
    return white;
  }
  glm::dvec3 const colour(body.colour);
  double const luminance = 0.2126 * colour.r + 0.7152 * colour.g + 0.0722 * colour.b;
  return luminance > 0.0 ? colour / luminance : white;
}

std::vector<rings::RingFrame> bodyRings(universe::BuiltSystem const &system, std::span<BodyView const> views, double cameraSunlight, glm::vec3 const &sunBeforeAir, glm::dquat const &frameToRoot,
                                        scene::Camera const &camera, float aspect, vk::Extent2D extent) {
  std::vector<BodyView const *> ringed;
  for (BodyView const &view : views) {
    if (!view.point && view.body < system.bodies.size() && !system.bodies[view.body].rings.empty() && system.bodies[view.body].pole) {
      ringed.push_back(&view);
    }
  }
  // The farthest first, so that a nearer body's rings are drawn over a farther one's; of more than the pass takes, the nearest.
  std::ranges::stable_sort(ringed, [](BodyView const *a, BodyView const *b) { return a->distance > b->distance; });
  if (ringed.size() > rings::maxSystems) {
    ringed.erase(ringed.begin(), ringed.end() - static_cast<std::ptrdiff_t>(rings::maxSystems));
  }
  std::vector<rings::RingFrame> systems;
  for (BodyView const *view : ringed) {
    universe::BodyInfo const &body = system.bodies[view->body];
    rings::RingFrame ring;
    ring.camera = camera;
    ring.frameToRoot = frameToRoot;
    ring.aspect = aspect;
    ring.extent = extent;
    ring.offset = view->offset;
    ring.radius = body.radius;
    ring.pole = *body.pole;
    // The system's first body is its star, and `views` are the system's bodies in order.
    ring.toStar = views.front().offset - view->offset;
    double const surge = stars::ringSurge(body, stars::bodyGeometry(ring.toStar, -view->offset, body.pole));
    ring.light = sunBeforeAir * glm::vec3(bodyPointColour(body) * (view->sunlight / cameraSunlight * surge));
    ring.bands = body.rings;
    systems.push_back(ring);
  }
  return systems;
}

std::vector<stars::GpuStar> bodyPoints(universe::BuiltSystem const &system, std::span<BodyView const> views) {
  std::vector<stars::GpuStar> points;
  for (BodyView const &view : views) {
    if (!view.point || view.hidden || !(view.ratio > 0.0) || !(view.distance > 0.0) || view.body >= system.bodies.size()) {
      continue;
    }
    stars::GpuStar point;
    point.direction = glm::vec4(glm::vec3(view.offset / view.distance), static_cast<float>(view.magnitude));
    point.light = glm::vec4(glm::vec3(bodyPointColour(system.bodies[view.body]) * view.ratio), 0.0f);
    points.push_back(point);
  }
  return points;
}

stars::StarFrame makeBodyFrame(SkyPlace const &place, float psfSigma, scene::Camera const &camera, float aspect, vk::Extent2D extent, glm::vec3 const &sunColor) {
  stars::StarFrame frame;
  frame.camera = camera;
  frame.frameToRoot = place.frameToRoot;
  frame.aspect = aspect;
  frame.extent = extent;
  frame.sunColor = sunColor;
  frame.psfSigma = psfSigma;
  return frame;
}

} // namespace game
