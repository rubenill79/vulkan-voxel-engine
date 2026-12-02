#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Universe/Clock.hpp"
#include "Universe/Kepler.hpp"
#include "Universe/Pose.hpp"

namespace universe {

/*
 * Reference frames: a tree of poses evaluated at a time (Docs/adr/008-numeric-model-frames-and-time.md, decisions 1 to 3).
 * A star, a planet's orbit, its body-fixed frame, a tangent frame on its surface, a vehicle: each is a frame in its parent's,
 * and a thing is placed as `{frame, local double3}`. Everything is `double` until `relative` makes a `float` of the offset
 * from the camera, the only place one is made.
 *
 * A frame's pose in its parent is an analytic function of the clock (`Fixed`, `Orbit`, `Spin`), or the simulation's own
 * (`Free`), so time warp costs nothing. The poses of all frames at one time are evaluated once, into a table ("the locals"),
 * and every question after that is answered from the table: `transform` goes up from a frame to the common ancestor and down
 * to the other, never through the root, so a point near the camera is exact to a fraction of a millimetre however far both
 * are from the origin of the universe.
 */

using FrameId = std::uint32_t;
inline constexpr FrameId noFrame = ~FrameId{0};

/** @brief How a frame's pose in its parent depends on the clock. */
enum class Motion : std::uint8_t {
  Fixed, // `fixed`, always
  Orbit, // the position from the Kepler elements, the orientation `fixed.orientation`
  Spin,  // the position `fixed.position`, the orientation `fixed.orientation` turned about `spin.axis` by the clock's angle
  Free,  // `fixed`, set by the simulation each step (`setFree`)
};

/** @brief A body's rotation about its axis: `phaseAtEpoch + 2 pi * (ticks mod period) / period` (it turns the other way about the opposite axis). */
struct SpinElements {
  glm::dvec3 axis{0.0, 0.0, 1.0}; // a unit vector, in the axes that `fixed.orientation` gives the frame
  double phaseAtEpoch = 0.0;
  Duration period{86'400 * ticksPerSecond};
};

/** @brief What a frame is. The first frame added is the root and has no parent; every other has one added before it. */
struct FrameDesc {
  FrameId parent = noFrame;
  Motion motion = Motion::Fixed;
  Pose fixed;
  OrbitElements orbit;
  SpinElements spin;
};

class FrameTree {
public:
  /** @brief The most levels a tree may have (a chain of 32 frames is far more than a star, planet, moon and vehicle). */
  static constexpr std::size_t maxDepth = 32;

  /**
   * @brief Add a frame and return its id, which is also its index in every table. The first one is the root (its parent is
   * `noFrame`); a later one names a parent already added, so that parents always come before their children. A mistake
   * (a parent that does not exist, a tree too deep, an orbit or spin that cannot be evaluated) is an `ENGINE_CHECK` and
   * returns `noFrame`.
   */
  FrameId add(FrameDesc const &desc);

  std::size_t size() const noexcept { return nodes_.size(); }
  FrameDesc const &desc(FrameId frame) const;
  FrameId parent(FrameId frame) const;
  /** @brief The levels between a frame and the root (the root is 0). */
  std::uint32_t depth(FrameId frame) const;

  /** @brief Give a `Free` frame its pose in its parent. */
  void setFree(FrameId frame, Pose const &pose);

  /** @brief The pose of one frame in its parent at `time`. */
  Pose localPose(FrameId frame, Time time) const;
  /** @brief The pose of every frame in its parent at `time`, into a table of `size()` poses. */
  void evaluateLocal(Time time, std::span<Pose> locals) const;
  /** @brief The pose of every frame in the root, from the locals: parents first, one `compose` each. */
  void evaluateWorld(std::span<Pose const> locals, std::span<Pose> world) const;
  /** @brief The pose of one frame in the root at `time`, composed from the root down: the very bits of `evaluateWorld`'s. */
  Pose worldPose(FrameId frame, Time time) const;

  /** @brief The pose that takes the coordinates of `from` to those of `to`, going through their common ancestor. */
  Pose relativePose(std::span<Pose const> locals, FrameId from, FrameId to) const;
  /** @brief The point `point`, given in `from`'s coordinates, in `to`'s: up to the common ancestor and down, in `double`. */
  glm::dvec3 transform(std::span<Pose const> locals, glm::dvec3 const &point, FrameId from, FrameId to) const;
  /**
   * @brief Where the point `local` of `frame` is, as seen from the point `cameraLocal` of `cameraFrame`: transformed into the
   * camera's frame and subtracted in `double`, and only then made a `float`. In the axes of the camera's frame.
   */
  glm::vec3 relative(std::span<Pose const> locals, FrameId frame, glm::dvec3 const &local, FrameId cameraFrame,
                     glm::dvec3 const &cameraLocal) const;

private:
  struct Node {
    FrameDesc desc;
    OrbitBasis basis;          // made when the frame is added, for an orbit with no rates
    bool movingOrbit = false;  // an orbit with rates: its elements and basis are made at each evaluation
    std::uint32_t depth = 0;
  };

  std::vector<Node> nodes_;
};

} // namespace universe
