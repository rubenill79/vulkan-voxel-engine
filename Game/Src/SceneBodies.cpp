#include "SceneBodies.hpp"

#include <algorithm>
#include <cmath>

#include "Stars/BodyLight.hpp"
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
  views.reserve(system.bodies.size());
  for (std::size_t index = 0; index < system.bodies.size(); ++index) {
    universe::BodyInfo const &body = system.bodies[index];
    glm::dvec3 const offset = centreInCamera(*world.frames.find(body.orbitFrame));
    BodyView view;
    view.body = index;
    view.offset = universe::rotate(frameToRoot, offset);
    view.distance = lengthOf(offset);
    if (view.distance > body.radius) {
      view.pixels = 2.0 * std::asin(body.radius / view.distance) / pixel;
    }
    view.point = view.pixels < bodyPointPixels;
    // The planet under the camera hides what is behind it, but not itself: a body whose centre is inside its sphere is the planet.
    if (world.planet && lengthOf(offset - planetCentre) > world.planet->shape.radius && view.distance > 0.0) {
      view.hidden = hiddenBySphere(planetCentre, world.planet->shape.radius, offset / view.distance, view.distance);
    }
    stars::BodyGeometry const geometry = stars::bodyGeometry(universe::rotate(frameToRoot, starOffset - offset), -view.offset, body.pole);
    view.ratio = stars::bodyIrradianceRatio(body, star.luminosity, geometry);
    view.magnitude = stars::bodyMagnitude(body, star.luminosity, geometry);
    views.push_back(view);
  }
  return views;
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
