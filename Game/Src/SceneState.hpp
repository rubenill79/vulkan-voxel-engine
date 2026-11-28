#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "Scene/SceneTypes.hpp"
#include "SceneData.hpp"
#include "Universe/Clock.hpp"
#include "Universe/Frames.hpp"
#include "Universe/Pose.hpp"

/**
 * @file
 * What the first scene is while it runs, with no window and no GPU (Docs/adr/012-input-ui-and-gpu-timing.md, section H): the world, the clock, and a fly
 * camera in `Game` (the editor's camera is the editor's). A frame of input is a `Controls`; `step` moves the clock and the camera, so the window feeds it
 * from the keyboard and the mouse and `--scene-check` feeds it a scripted flight.
 *
 * **The camera is a point of a frame** and moves in that frame's own axes, in `double`. Its speed is a fraction of the distance to the nearest object (so
 * one flight goes from the star to a cube on the moon without an hour of key holding, and slows by itself as the cube nears), and when another frame's
 * object looks bigger than the current frame's (`scale / distance`), the camera is **handed over** to that frame: its position and its turn are carried
 * through the frame tree, so nothing moves on the screen, and from then on it rides with that body (an orbit, a spin). Yaw is about the frame's +z and
 * pitch about the camera's own right, so the horizon stays level, and a handover levels it again.
 */
namespace game {

/** @brief One frame of what the player asks of the camera and the clock. */
struct Controls {
  /** x right, y up, z forward, each from -1 to 1 (the actions' axes). */
  glm::dvec3 move{0.0};
  /** Radians this frame: positive yaw turns the view to the left (counter-clockwise from above), positive pitch looks up. */
  double yaw = 0.0;
  double pitch = 0.0;
  /** Notches of the wheel: each multiplies the speed factor by 1.25. */
  double wheel = 0.0;
  bool boost = false;
  /** The index of a place to go to. */
  std::optional<std::size_t> goTo;
  /** The clock's warp one step faster (+1) or slower (-1). */
  int warpStep = 0;
};

class SceneState {
public:
  /** The fraction of the distance to the nearest object that the camera covers in a second, before the wheel. */
  static constexpr double defaultSpeedFactor = 0.5;
  static constexpr double minSpeedFactor = 0.01;
  static constexpr double maxSpeedFactor = 1000.0;
  /** The speed that the camera never goes below (inside an object, or touching one), in metres a second. */
  static constexpr double minSpeed = 0.5;
  /** What `boost` multiplies the speed by. */
  static constexpr double boostFactor = 5.0;
  /** An object in another frame has to look this many times bigger than the best in the camera's frame before the camera is handed over. */
  static constexpr double handoverRatio = 1.25;
  /** The camera never looks closer to straight up or down than this: the sine of the view's elevation above the horizon, so 88.2 degrees at most. */
  static constexpr double pitchLimit = 0.9995;

  /** The warps the clock steps through: 0 (stopped), real time, and powers of ten. */
  static constexpr std::int64_t warps[] = {0, 1, 10, 100, 1'000, 10'000, 100'000, 1'000'000};

  /**
   * The height of the planet's ground above its reference radius in a direction (a unit vector in the planet's frame), as it is drawn (the sea held at its level): what
   * the planet's far terrain makes of the graph. Without one the ground is the sphere of the radius. It is asked on the owner thread, once or twice a frame.
   */
  using HeightProbe = std::function<double(glm::dvec3 const &direction)>;

  SceneState() = default;

  /** @brief Where the ground of the scene's planet is (a probe survives a rebuilt scene). */
  void setHeightProbe(HeightProbe probe) { probe_ = std::move(probe); }

  /**
   * @brief Use `file`: build its world and, when that works, replace the current one. The camera keeps its place if the new tree has a frame of the name
   * of the camera's frame (the position is the same numbers in the new frame); otherwise it goes to the first place, or, in a scene with
   * no places, 10 m behind the first frame's origin looking at it. The reason for a failure is a sentence, and nothing changes.
   */
  std::expected<void, std::string> apply(SceneFile const &file, universe::SystemFile const *system = nullptr);

  bool hasWorld() const noexcept { return world_.has_value(); }
  World const &world() const { return *world_; }

  /** @brief One frame: the clock, then the camera's look, speed factor, movement and handover. `dt` is in real seconds. */
  void step(Controls const &controls, double dt);

  /** @brief Put the camera at a place, looking at its point, with the horizon level. */
  void goTo(ResolvedPlace const &place);
  void goTo(std::size_t index);
  /** @brief Turn the camera toward a point given in the axes of the camera's own frame (a point at the camera is ignored); the horizon stays level. */
  void lookAt(glm::dvec3 const &point);

  /** @name What the frame draws and shows. @{ */
  scene::Camera const &camera() const noexcept { return camera_; }
  universe::FrameTree const &tree() const { return world_->frames.tree; }
  std::span<universe::Pose const> locals() const noexcept { return locals_; }
  universe::Time clock() const noexcept { return clock_; }
  std::int64_t warp() const noexcept { return warp_.numerator(); }
  double speedFactor() const noexcept { return speedFactor_; }
  /** @brief The speed the camera would move at now, metres a second, boost not counted. */
  double speed() const noexcept { return speed_; }
  std::string const &frameName() const { return world_->frames.names[camera_.frame]; }
  /** @brief The distance to the nearest object's surface (0 inside or touching), and which it is (an index into the world's objects), after the last step. */
  double nearestDistance() const noexcept { return nearestDistance_; }
  std::optional<std::size_t> nearestObject() const noexcept { return nearestObject_; }
  /** @brief The planet's ground is nearer than any object (the planet entry's sphere with its height, under the camera). */
  bool nearestIsPlanet() const noexcept { return nearestIsPlanet_; }
  /** @brief A unit vector toward the light in the axes of the camera's frame; +z when there is no sun or the camera is at it. */
  glm::vec3 sunDirection() const;
  /** @} */

  /** @brief How many times the camera has been handed to another frame (a counter for the check and the window). */
  std::uint64_t handovers() const noexcept { return handovers_; }

  /** @name The pieces, public so that the check and the tests can try each. @{ */
  /** @brief The distance from the camera to the surface of an object's box, in metres: 0 inside it. Exact for a box of any turn and scale. */
  double distanceToObject(ResolvedObject const &object) const;
  /** @brief `scale / distance to the centre` (at most 2): how big the object looks, the measure that decides the handover. */
  double apparentSize(ResolvedObject const &object) const;
  /** @brief The height of the camera above the planet's ground, 0 at or under it; needs a planet in the world. */
  double distanceToPlanet() const;
  /** @brief The planet's diameter over the distance to its centre (at most 2), as `apparentSize` is for an object. */
  double apparentSizeOfPlanet() const;
  /** @brief Hand the camera to `frame`: the same point and the same view, in the frame's axes, with the horizon levelled. */
  void handOver(universe::FrameId frame);
  /** @} */

private:
  void evaluate();
  void chooseFrame();
  void measure();

  std::optional<World> world_;
  scene::Camera camera_;
  universe::Time clock_{};
  universe::Warp warp_{1, 1};
  std::size_t warpIndex_ = 1;
  std::vector<universe::Pose> locals_;
  double speedFactor_ = defaultSpeedFactor;
  double speed_ = minSpeed;
  double nearestDistance_ = 0.0;
  std::optional<std::size_t> nearestObject_;
  bool nearestIsPlanet_ = false;
  HeightProbe probe_;
  std::uint64_t handovers_ = 0;
};

/** @brief An orientation whose forward (-z) is `forward` and whose right is level (perpendicular to +z); straight up or down keeps `fallbackUp` for the horizon. */
glm::dquat orientationLookingAlong(glm::dvec3 const &forward, glm::dvec3 const &fallbackUp = {0.0, 1.0, 0.0});

/** @brief The same view with the roll taken out (the camera's right made level); a view within `SceneState::pitchLimit` of vertical is returned as it is. */
glm::dquat levelled(glm::dquat const &orientation);

} // namespace game
