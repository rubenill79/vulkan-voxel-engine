#include "SceneState.hpp"

#include <algorithm>
#include <cmath>
#include <format>

#include <glm/gtc/quaternion.hpp>

namespace game {

namespace {

constexpr glm::dvec3 up{0.0, 0.0, 1.0};

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/** The camera's forward (its -z) in the axes of its frame. */
glm::dvec3 forwardOf(glm::dquat const &orientation) { return universe::rotate(orientation, glm::dvec3(0.0, 0.0, -1.0)); }

} // namespace

glm::dquat orientationLookingAlong(glm::dvec3 const &forward, glm::dvec3 const &fallbackUp) {
  double const length = lengthOf(forward);
  if (!(length > 0.0) || !std::isfinite(length)) {
    return glm::dquat{1.0, 0.0, 0.0, 0.0};
  }
  glm::dvec3 const direction = forward / length;
  return glm::quatLookAt(direction, std::abs(direction.z) > SceneState::pitchLimit ? fallbackUp : up);
}

glm::dquat levelled(glm::dquat const &orientation) {
  glm::dvec3 const forward = forwardOf(orientation);
  if (std::abs(forward.z) > SceneState::pitchLimit) {
    return orientation;
  }
  return glm::quatLookAt(forward / lengthOf(forward), up);
}

std::expected<void, std::string> SceneState::apply(SceneFile const &file, universe::SystemFile const *system) {
  if (file.frames.empty() && file.system.empty()) {
    return std::unexpected("the scene has no frames");
  }
  std::expected<World, std::string> built = buildWorld(file, system);
  if (!built) {
    return std::unexpected(std::move(built.error()));
  }
  std::optional<std::string> const previousFrame = world_ ? std::optional<std::string>(frameName()) : std::nullopt;
  if (!world_) {
    // The first scene sets the clock; an edit of it later leaves the clock where it is.
    clock_ = universe::Time{universe::durationFromSeconds(file.startSeconds).ticks};
  }
  world_ = std::move(*built);
  locals_.assign(world_->frames.tree.size(), universe::Pose{});
  evaluate();

  std::optional<universe::FrameId> const kept = previousFrame ? world_->frames.find(*previousFrame) : std::nullopt;
  if (kept) {
    camera_.frame = *kept; // the same numbers in the frame of the same name
  } else if (!world_->places.empty()) {
    goTo(world_->places.front());
  } else {
    camera_ = scene::Camera{};
    camera_.frame = 0;
    camera_.position = {0.0, -10.0, 0.0};
    camera_.orientation = orientationLookingAlong({0.0, 1.0, 0.0});
    camera_.nearPlane = 0.05f;
  }
  measure();
  return {};
}

void SceneState::evaluate() { world_->frames.tree.evaluateLocal(clock_, locals_); }

void SceneState::goTo(ResolvedPlace const &place) {
  camera_.frame = place.frame;
  camera_.position = place.position;
  camera_.orientation = orientationLookingAlong(place.lookAt - place.position);
  camera_.nearPlane = 0.05f;
  measure();
}

void SceneState::lookAt(glm::dvec3 const &point) {
  glm::dvec3 const direction = point - camera_.position;
  if (lengthOf(direction) > 0.0) {
    camera_.orientation = orientationLookingAlong(direction);
  }
}

void SceneState::goTo(std::size_t index) {
  if (world_ && index < world_->places.size()) {
    goTo(world_->places[index]);
  }
}

void SceneState::step(Controls const &controls, double dt) {
  if (!world_) {
    return;
  }
  if (controls.goTo) {
    goTo(*controls.goTo);
  }
  if (controls.warpStep != 0) {
    std::size_t const count = std::size(warps);
    std::size_t const next = controls.warpStep > 0 ? std::min(warpIndex_ + 1, count - 1) : (warpIndex_ > 0 ? warpIndex_ - 1 : 0);
    if (next != warpIndex_) {
      warpIndex_ = next;
      warp_.set(warps[warpIndex_], 1);
    }
  }
  clock_ = clock_ + warp_.advance(universe::durationFromSeconds(dt));
  evaluate();

  // Look: yaw about the frame's +z (so the horizon stays level), pitch about the camera's own right, held short of straight up or down.
  if (controls.yaw != 0.0) {
    camera_.orientation = universe::normalized(universe::axisAngle(up, controls.yaw) * camera_.orientation);
  }
  if (controls.pitch != 0.0) {
    // The elevation (the angle of the view above the horizon) is clamped, so that no one input, however large, carries the view over the pole and
    // leaves the camera upside down; a view that starts beyond the limit (a place that looks straight down) is brought back to it.
    double const limit = std::asin(pitchLimit);
    double const elevation = std::asin(std::clamp(forwardOf(camera_.orientation).z, -1.0, 1.0));
    double const turn = std::clamp(elevation + controls.pitch, -limit, limit) - elevation;
    if (turn != 0.0) {
      camera_.orientation = universe::normalized(camera_.orientation * universe::axisAngle({1.0, 0.0, 0.0}, turn));
    }
  }

  if (controls.wheel != 0.0) {
    speedFactor_ = std::clamp(speedFactor_ * std::pow(1.25, controls.wheel), minSpeedFactor, maxSpeedFactor);
  }

  // Move in the camera's axes, at a speed that follows the distance to the nearest object as it was at the end of the last frame.
  speed_ = std::max(minSpeed, speedFactor_ * nearestDistance_);
  glm::dvec3 direction = controls.move;
  double const length = lengthOf(direction);
  if (length > 1.0) {
    direction /= length; // a diagonal is not faster
  }
  if (length > 0.0) {
    glm::dvec3 const inCameraAxes(direction.x, direction.y, -direction.z);
    camera_.position += universe::rotate(camera_.orientation, inCameraAxes) * (speed_ * (controls.boost ? boostFactor : 1.0) * dt);
  }

  chooseFrame();
  measure();
}

double SceneState::distanceToObject(ResolvedObject const &object) const {
  glm::dvec3 const inObjectFrame = tree().transform(locals_, camera_.position, camera_.frame, object.frame);
  glm::dvec3 const offset = inObjectFrame - object.placement.position;
  if (object.round) {
    // A sphere of diameter `scale`: the box would be nearer than the surface at the box's corners.
    return std::max(lengthOf(offset) - 0.5 * object.placement.scale, 0.0);
  }
  glm::dvec3 const local = universe::rotate(glm::conjugate(object.placement.orientation), offset) / object.placement.scale;
  glm::dvec3 const outside = glm::max(glm::abs(local) - 0.5, glm::dvec3(0.0));
  return lengthOf(outside) * object.placement.scale;
}

double SceneState::apparentSize(ResolvedObject const &object) const {
  glm::dvec3 const inObjectFrame = tree().transform(locals_, camera_.position, camera_.frame, object.frame);
  double const distance = lengthOf(inObjectFrame - object.placement.position);
  double const scale = object.placement.scale;
  return scale / std::max(distance, 0.5 * scale);
}

double SceneState::distanceToPlanet() const {
  ResolvedPlanet const &planet = *world_->planet;
  glm::dvec3 const inPlanetFrame = tree().transform(locals_, camera_.position, camera_.frame, planet.frame);
  double const radius = lengthOf(inPlanetFrame);
  if (!(radius > 0.0)) {
    return 0.0;
  }
  double const height = probe_ ? probe_(inPlanetFrame / radius) : 0.0;
  return std::max(radius - (planet.shape.radius + height), 0.0);
}

double SceneState::apparentSizeOfPlanet() const {
  ResolvedPlanet const &planet = *world_->planet;
  glm::dvec3 const inPlanetFrame = tree().transform(locals_, camera_.position, camera_.frame, planet.frame);
  double const diameter = 2.0 * planet.shape.radius;
  return diameter / std::max(lengthOf(inPlanetFrame), planet.shape.radius);
}

void SceneState::chooseFrame() {
  std::optional<std::size_t> best;
  bool bestIsPlanet = false;
  double bestSize = 0.0;
  double bestInCurrent = 0.0;
  if (world_->planet) {
    // The planet competes like an object whose size is its diameter: it hands the camera to its own frame from afar, and the ground beneath is what slows it.
    bestSize = apparentSizeOfPlanet();
    bestIsPlanet = true;
    if (world_->planet->frame == camera_.frame) {
      bestInCurrent = bestSize;
    }
  }
  for (std::size_t i = 0; i < world_->objects.size(); ++i) {
    ResolvedObject const &object = world_->objects[i];
    double const size = apparentSize(object);
    if (size > bestSize) {
      bestSize = size;
      best = i;
      bestIsPlanet = false;
    }
    if (object.frame == camera_.frame) {
      bestInCurrent = std::max(bestInCurrent, size);
    }
  }
  if (bestIsPlanet) {
    if (world_->planet->frame != camera_.frame && bestSize > handoverRatio * bestInCurrent) {
      handOver(world_->planet->frame);
    }
  } else if (best && world_->objects[*best].frame != camera_.frame && bestSize > handoverRatio * bestInCurrent) {
    handOver(world_->objects[*best].frame);
  }
}

void SceneState::handOver(universe::FrameId frame) {
  if (frame == camera_.frame || frame >= tree().size()) {
    return;
  }
  universe::Pose const through = tree().relativePose(locals_, camera_.frame, frame);
  camera_.position = universe::apply(through, camera_.position);
  camera_.orientation = levelled(universe::normalized(through.orientation * camera_.orientation));
  camera_.frame = frame;
  ++handovers_;
}

void SceneState::measure() {
  nearestObject_.reset();
  nearestDistance_ = 0.0;
  double best = 0.0;
  for (std::size_t i = 0; i < world_->objects.size(); ++i) {
    double const distance = distanceToObject(world_->objects[i]);
    if (!nearestObject_ || distance < best) {
      best = distance;
      nearestObject_ = i;
    }
  }
  nearestDistance_ = nearestObject_ ? best : 0.0;
  nearestIsPlanet_ = false;
  if (world_->planet) {
    double const ground = distanceToPlanet();
    if (!nearestObject_ || ground < nearestDistance_) {
      nearestDistance_ = ground;
      nearestIsPlanet_ = true;
    }
  }
  speed_ = std::max(minSpeed, speedFactor_ * nearestDistance_);
}

glm::vec3 SceneState::sunDirection() const {
  if (!world_ || !world_->sun) {
    return {0.0f, 0.0f, 1.0f};
  }
  glm::vec3 const toSun = tree().relative(locals_, *world_->sun, glm::dvec3(0.0), camera_.frame, camera_.position);
  float const length = std::sqrt(toSun.x * toSun.x + toSun.y * toSun.y + toSun.z * toSun.z);
  if (!(length > 1e-6f)) {
    return {0.0f, 0.0f, 1.0f};
  }
  return toSun / length;
}

} // namespace game
