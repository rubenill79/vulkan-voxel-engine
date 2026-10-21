#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Math/TrigDouble.hpp"

namespace universe {

/*
 * A position and an orientation in double precision (Docs/adr/008-numeric-model-frames-and-time.md, decision 1), and the
 * handful of operations on them, written out here and not taken from glm so that the order of every addition and product is
 * in this file: they are deterministic code (ADR 002), made only of `+ - * /`, `sqrt` and `math::sin` and `math::cos`, and
 * the golden hashes pin them. glm's `dvec3` and `dquat` are the storage. A quaternion is `(w, x, y, z)` in glm's constructor
 * and is a unit one wherever it is used as an orientation; nothing here renormalizes it behind the caller's back.
 */

/**
 * @brief Where a child frame is in its parent: a point `p` of the child is at `position + orientation * p` in the parent.
 *
 * The orientation turns the child's axes into the parent's, so a pose is also the matrix that takes child coordinates to
 * parent coordinates, and `compose` is the product of two of them.
 */
struct Pose {
  glm::dvec3 position{0.0};
  glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
};

/** @brief The cross product, `a x b`. */
inline glm::dvec3 crossProduct(glm::dvec3 const &a, glm::dvec3 const &b) noexcept {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline glm::dquat conjugate(glm::dquat const &q) noexcept { return {q.w, -q.x, -q.y, -q.z}; }

/** @brief The Hamilton product: the rotation `b` first, then `a`. */
inline glm::dquat multiply(glm::dquat const &a, glm::dquat const &b) noexcept {
  return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

/** @brief `v` turned by the unit quaternion `q`: `v + w t + q.xyz x t` with `t = 2 q.xyz x v`. */
inline glm::dvec3 rotate(glm::dquat const &q, glm::dvec3 const &v) noexcept {
  glm::dvec3 const axis{q.x, q.y, q.z};
  glm::dvec3 const t = crossProduct(axis, v) * 2.0;
  return v + t * q.w + crossProduct(axis, t);
}

/** @brief The quaternion that turns by `angle` radians about the unit vector `axis`. */
inline glm::dquat axisAngle(glm::dvec3 const &axis, double angle) noexcept {
  double sine = 0.0;
  double cosine = 0.0;
  math::sincos(angle * 0.5, sine, cosine);
  return {cosine, axis.x * sine, axis.y * sine, axis.z * sine};
}

/** @brief `q` scaled to length 1: `q / sqrt(q . q)`. */
inline glm::dquat normalized(glm::dquat const &q) noexcept {
  double const scale = 1.0 / std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
  return {q.w * scale, q.x * scale, q.y * scale, q.z * scale};
}

/** @brief The point `p` of the child frame, in the parent frame. */
inline glm::dvec3 apply(Pose const &pose, glm::dvec3 const &p) noexcept { return pose.position + rotate(pose.orientation, p); }

/** @brief The point `p` of the parent frame, in the child frame: `apply` undone. */
inline glm::dvec3 applyInverse(Pose const &pose, glm::dvec3 const &p) noexcept {
  return rotate(conjugate(pose.orientation), p - pose.position);
}

/** @brief The pose of `inner` seen through `outer`: applying it is applying `inner`, then `outer`. */
inline Pose compose(Pose const &outer, Pose const &inner) noexcept {
  return {apply(outer, inner.position), multiply(outer.orientation, inner.orientation)};
}

/** @brief The pose that undoes `pose`: `compose(inverse(p), p)` is the identity, up to rounding. */
inline Pose inverse(Pose const &pose) noexcept {
  glm::dquat const back = conjugate(pose.orientation);
  return {rotate(back, -pose.position), back};
}

} // namespace universe
