#include "Universe/Frames.hpp"

#include <array>
#include <cmath>

#include "Assert/Assert.hpp"

namespace universe {

namespace {

constexpr double twoPi = 2.0 * math::detail::pi;

} // namespace

FrameId FrameTree::add(FrameDesc const &desc) {
  if (nodes_.empty()) {
    ENGINE_CHECK(desc.parent == noFrame, "the first frame is the root and has no parent");
    if (desc.parent != noFrame) {
      return noFrame;
    }
  } else {
    ENGINE_CHECK(desc.parent < nodes_.size(), "a frame's parent has to be added before it");
    if (desc.parent >= nodes_.size()) {
      return noFrame;
    }
    ENGINE_CHECK(nodes_[desc.parent].depth + 1 < maxDepth, "the frame tree is too deep");
    if (nodes_[desc.parent].depth + 1 >= maxDepth) {
      return noFrame;
    }
  }
  if (desc.motion == Motion::Orbit) {
    OrbitElements const &o = desc.orbit;
    bool const valid = o.semiMajorAxis > 0.0 && std::isfinite(o.semiMajorAxis) && o.eccentricity >= 0.0 && o.eccentricity <= 0.99 &&
                       o.period.ticks > 0 && std::isfinite(o.inclination) && std::isfinite(o.longitudeOfAscendingNode) &&
                       std::isfinite(o.argumentOfPeriapsis) && std::isfinite(o.meanAnomalyAtEpoch) && std::isfinite(o.rates.semiMajorAxis) &&
                       std::isfinite(o.rates.eccentricity) && std::isfinite(o.rates.inclination) && std::isfinite(o.rates.longitudeOfAscendingNode) &&
                       std::isfinite(o.rates.argumentOfPeriapsis);
    ENGINE_CHECK(valid, "an orbit needs a positive finite axis, an eccentricity from 0 to 0.99, finite angles and rates, and a positive period");
    if (!valid) {
      return noFrame;
    }
  } else if (desc.motion == Motion::Spin) {
    SpinElements const &s = desc.spin;
    double const length = std::sqrt(s.axis.x * s.axis.x + s.axis.y * s.axis.y + s.axis.z * s.axis.z);
    // (A NaN or infinite length fails the two comparisons: no test of its own.)
    bool const valid = length > 0.999999 && length < 1.000001 && s.period.ticks > 0 && std::isfinite(s.phaseAtEpoch);
    ENGINE_CHECK(valid, "a spin needs a unit axis, a finite phase and a positive period");
    if (!valid) {
      return noFrame;
    }
  }
  Node node;
  node.desc = desc;
  node.depth = nodes_.empty() ? 0u : nodes_[desc.parent].depth + 1;
  if (desc.motion == Motion::Orbit) {
    node.basis = orbitBasis(desc.orbit);
    node.movingOrbit = hasRates(desc.orbit.rates);
  }
  nodes_.push_back(node);
  return static_cast<FrameId>(nodes_.size() - 1);
}

FrameDesc const &FrameTree::desc(FrameId frame) const {
  ENGINE_ASSERT(frame < nodes_.size());
  return nodes_[frame].desc;
}

FrameId FrameTree::parent(FrameId frame) const {
  ENGINE_ASSERT(frame < nodes_.size());
  return nodes_[frame].desc.parent;
}

std::uint32_t FrameTree::depth(FrameId frame) const {
  ENGINE_ASSERT(frame < nodes_.size());
  return nodes_[frame].depth;
}

void FrameTree::setFree(FrameId frame, Pose const &pose) {
  ENGINE_ASSERT(frame < nodes_.size());
  if (frame >= nodes_.size()) {
    return;
  }
  ENGINE_ASSERT(nodes_[frame].desc.motion == Motion::Free, "only a Free frame is given its pose");
  nodes_[frame].desc.fixed = pose;
}

Pose FrameTree::localPose(FrameId frame, Time time) const {
  ENGINE_ASSERT(frame < nodes_.size());
  Node const &node = nodes_[frame];
  switch (node.desc.motion) {
  case Motion::Orbit:
    if (node.movingOrbit) {
      OrbitElements const moved = elementsAt(node.desc.orbit, time);
      return {orbitPosition(moved, orbitBasis(moved), time), node.desc.fixed.orientation};
    }
    return {orbitPosition(node.desc.orbit, node.basis, time), node.desc.fixed.orientation};
  case Motion::Spin: {
    SpinElements const &spin = node.desc.spin;
    double const turned = spin.phaseAtEpoch + twoPi * phaseOf(time, spin.period);
    return {node.desc.fixed.position, multiply(node.desc.fixed.orientation, axisAngle(spin.axis, turned))};
  }
  case Motion::Fixed:
  case Motion::Free:
    break;
  }
  return node.desc.fixed;
}

void FrameTree::evaluateLocal(Time time, std::span<Pose> locals) const {
  ENGINE_CHECK(locals.size() >= nodes_.size(), "the table of poses is smaller than the tree");
  if (locals.size() < nodes_.size()) {
    return;
  }
  for (std::size_t i = 0; i < nodes_.size(); ++i) {
    locals[i] = localPose(static_cast<FrameId>(i), time);
  }
}

void FrameTree::evaluateWorld(std::span<Pose const> locals, std::span<Pose> world) const {
  ENGINE_CHECK(locals.size() >= nodes_.size() && world.size() >= nodes_.size(), "a table of poses is smaller than the tree");
  if (locals.size() < nodes_.size() || world.size() < nodes_.size()) {
    return;
  }
  for (std::size_t i = 0; i < nodes_.size(); ++i) {
    FrameId const up = nodes_[i].desc.parent;
    world[i] = up == noFrame ? locals[i] : compose(world[up], locals[i]);
  }
}

Pose FrameTree::worldPose(FrameId frame, Time time) const {
  ENGINE_ASSERT(frame < nodes_.size());
  std::array<FrameId, maxDepth> chain;
  std::size_t count = 0;
  for (FrameId f = frame; f != noFrame; f = nodes_[f].desc.parent) {
    chain[count++] = f;
  }
  Pose world = localPose(chain[count - 1], time);
  for (std::size_t i = count - 1; i-- > 0;) {
    world = compose(world, localPose(chain[i], time));
  }
  return world;
}

Pose FrameTree::relativePose(std::span<Pose const> locals, FrameId from, FrameId to) const {
  ENGINE_ASSERT(from < nodes_.size() && to < nodes_.size());
  ENGINE_ASSERT(locals.size() >= nodes_.size());
  Pose pose;
  FrameId a = from;
  FrameId b = to;
  std::array<FrameId, maxDepth> down;
  std::size_t downCount = 0;
  while (nodes_[a].depth > nodes_[b].depth) {
    pose = compose(locals[a], pose);
    a = nodes_[a].desc.parent;
  }
  while (nodes_[b].depth > nodes_[a].depth) {
    down[downCount++] = b;
    b = nodes_[b].desc.parent;
  }
  while (a != b) {
    pose = compose(locals[a], pose);
    a = nodes_[a].desc.parent;
    down[downCount++] = b;
    b = nodes_[b].desc.parent;
  }
  for (std::size_t i = downCount; i-- > 0;) {
    pose = compose(inverse(locals[down[i]]), pose);
  }
  return pose;
}

glm::dvec3 FrameTree::transform(std::span<Pose const> locals, glm::dvec3 const &point, FrameId from, FrameId to) const {
  ENGINE_ASSERT(from < nodes_.size() && to < nodes_.size());
  ENGINE_ASSERT(locals.size() >= nodes_.size());
  glm::dvec3 p = point;
  FrameId a = from;
  FrameId b = to;
  std::array<FrameId, maxDepth> down;
  std::size_t downCount = 0;
  while (nodes_[a].depth > nodes_[b].depth) {
    p = apply(locals[a], p);
    a = nodes_[a].desc.parent;
  }
  while (nodes_[b].depth > nodes_[a].depth) {
    down[downCount++] = b;
    b = nodes_[b].desc.parent;
  }
  while (a != b) {
    p = apply(locals[a], p);
    a = nodes_[a].desc.parent;
    down[downCount++] = b;
    b = nodes_[b].desc.parent;
  }
  for (std::size_t i = downCount; i-- > 0;) {
    p = applyInverse(locals[down[i]], p);
  }
  return p;
}

glm::vec3 FrameTree::relative(std::span<Pose const> locals, FrameId frame, glm::dvec3 const &local, FrameId cameraFrame,
                              glm::dvec3 const &cameraLocal) const {
  glm::dvec3 const offset = transform(locals, local, frame, cameraFrame) - cameraLocal;
  return {static_cast<float>(offset.x), static_cast<float>(offset.y), static_cast<float>(offset.z)};
}

} // namespace universe
