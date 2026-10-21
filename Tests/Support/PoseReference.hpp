#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <span>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Support/DoubleDoubleReference.hpp"
#include "Universe/Frames.hpp"

/*
 * The reference that the tests of the frame tree measure against (ADR 008): poses and points in double-double, with each
 * quaternion scaled to length 1 exactly (so what is measured includes the error of an orientation that is a unit quaternion
 * only to a double's precision, as well as the rounding of the operations), and a chain of frames composed point by point.
 */
namespace reference {

struct Vec {
  DoubleDouble x;
  DoubleDouble y;
  DoubleDouble z;
};

struct Quat {
  DoubleDouble w;
  DoubleDouble x;
  DoubleDouble y;
  DoubleDouble z;
};

struct Pose {
  Vec position;
  Quat orientation; // of length 1
};

inline Vec toVec(glm::dvec3 const &v) { return {{v.x, 0.0}, {v.y, 0.0}, {v.z, 0.0}}; }

inline Quat toUnitQuat(glm::dquat const &q) {
  DoubleDouble const w{q.w, 0.0};
  DoubleDouble const x{q.x, 0.0};
  DoubleDouble const y{q.y, 0.0};
  DoubleDouble const z{q.z, 0.0};
  DoubleDouble const length = reference::sqrt(w * w + x * x + y * y + z * z);
  return {w / length, x / length, y / length, z / length};
}

inline Pose toPose(universe::Pose const &p) { return {toVec(p.position), toUnitQuat(p.orientation)}; }

inline Vec operator+(Vec const &a, Vec const &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec const &a, Vec const &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec const &a, DoubleDouble s) { return {a.x * s, a.y * s, a.z * s}; }

inline Vec cross(Vec const &a, Vec const &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

inline Quat conjugate(Quat const &q) { return {q.w, -q.x, -q.y, -q.z}; }

/** @brief `v` turned by the unit quaternion `q`: `v + w t + q.xyz x t` with `t = 2 q.xyz x v`. */
inline Vec rotate(Quat const &q, Vec const &v) {
  Vec const axis{q.x, q.y, q.z};
  Vec const t = cross(axis, v) * DoubleDouble{2.0, 0.0};
  return v + t * q.w + cross(axis, t);
}

inline Vec apply(Pose const &pose, Vec const &p) { return pose.position + rotate(pose.orientation, p); }

inline Vec applyInverse(Pose const &pose, Vec const &p) { return rotate(conjugate(pose.orientation), p - pose.position); }

/** @brief The distance, in meters, between a point of the engine and the exact one. */
inline double distance(glm::dvec3 const &got, Vec const &exact) {
  DoubleDouble const dx = DoubleDouble{got.x, 0.0} - exact.x;
  DoubleDouble const dy = DoubleDouble{got.y, 0.0} - exact.y;
  DoubleDouble const dz = DoubleDouble{got.z, 0.0} - exact.z;
  return std::sqrt(dx.hi * dx.hi + dy.hi * dy.hi + dz.hi * dz.hi);
}

/** @brief The point `p` of `from` in the root, composed through the poses of the chain (the locals), exactly. */
inline Vec toRoot(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Vec p, universe::FrameId from) {
  for (universe::FrameId f = from; f != universe::noFrame; f = tree.parent(f)) {
    p = apply(toPose(locals[f]), p);
  }
  return p;
}

/** @brief The point `p` of the root, in the coordinates of `to`: `toRoot` undone, the root's pose first. */
inline Vec fromRoot(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Vec p, universe::FrameId to) {
  std::array<universe::FrameId, universe::FrameTree::maxDepth> chain;
  std::size_t count = 0;
  for (universe::FrameId f = to; f != universe::noFrame; f = tree.parent(f)) {
    chain[count++] = f;
  }
  for (std::size_t i = count; i-- > 0;) {
    p = applyInverse(toPose(locals[chain[i]]), p);
  }
  return p;
}

} // namespace reference
