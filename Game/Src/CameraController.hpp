#pragma once

#include <optional>

#include <glm/glm.hpp>

#include "Engine/BinaryIO.hpp"
#include "Engine/CameraComponent.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Settings.hpp"
#include "Engine/Input.hpp"
#include "Engine/TransformComponent.hpp"

/**
 * @brief City-builder camera: it looks down at a focus point on the ground from a distance, and everything
 * about that view is smoothed.
 *
 * - WASD / arrow keys move the focus over the ground (relative to the view direction); Shift is faster,
 *   Ctrl slower. The focus follows the terrain's height.
 * - Q / E turn the view around the focus; R / F raise / lower the camera (tilt). Lowered past the lowest orbit, the
 *   camera stays put and looks level and then up at the sky, to see the sun, the moon and the stars.
 * - The mouse wheel zooms toward the point under the cursor, which stays where it is on screen.
 * - Holding the middle mouse button and dragging orbits (left / right turns, up / down tilts); with Shift held
 *   it drags the ground under the cursor instead.
 * - Optionally, pushing the cursor against a window edge moves the focus that way.
 * The "Camera" menu has the settings.
 */
class CameraController final : public Component {
public:
  /**
   * @brief Create a controller.
   * @param engine The engine, for the input, the cursor ray and the world (must outlive the controller).
   * @param focus The initial point on the ground the camera looks at.
   * @param worldExtent How wide the world is, in blocks: it sets how far the camera can zoom out and how far it
   * can see, and the initial distance.
   */
  CameraController(Engine &engine, glm::vec3 focus, float worldExtent);

  void initialize() override;
  void update(float deltaTime) override;

  /**
   * @brief Tell the controller how wide the world is now (e.g. after loading a different one). It changes how
   * far the camera can zoom out and how far it sees.
   * @param worldExtent The world's width, in blocks.
   */
  void setWorldExtent(float worldExtent);

  /**
   * @brief Get how far from the camera things can be picked and seen (its far plane).
   * @return The distance, in blocks.
   */
  float getReach() const { return reach; }

  /**
   * @brief Write where the camera is (and looks) so that readState() can put it back.
   * @param out Where to write.
   */
  void writeState(BinaryWriter &out) const;

  /**
   * @brief Restore where the camera is; it jumps there instead of gliding.
   * @param in The saved state. All of it is read before anything changes.
   */
  void readState(BinaryReader &in);

  /**
   * @brief Turn the view toward a direction, e.g. the sun or the moon. The camera stays where it is and eases round; a
   * direction below the horizon is turned to on the horizon.
   * @param direction The world-space direction to look along (it needn't be a unit vector).
   */
  void lookToward(glm::vec3 direction);

  /**
   * @brief Jump to a place, e.g. the start of a new world. The camera keeps its distance and angles; it stands on the
   * ground there as soon as that has loaded.
   * @param newFocus Where to look, in blocks; the height only matters until the ground is found.
   */
  void jumpTo(glm::vec3 newFocus);

  /**
   * @brief Move the camera as if by the keys, for a scripted flight (the benchmark): over the ground, and round.
   * @param forward How far to move the focus along the way the camera faces, in blocks (negative: back).
   * @param right How far to move it to the right, in blocks.
   * @param turn How far to turn round it, in radians (positive: to the left).
   */
  void steer(float forward, float right, float turn);

  /**
   * @brief Put the camera at a distance from the focus and a tilt, eased to like a zoom.
   * @param newDistance How far, in blocks (kept within what the camera allows).
   * @param newPitch The angle it looks down at, in radians.
   */
  void setView(float newDistance, float newPitch);

  /**
   * @brief Choose whether the focus stands on the ground under it (as it does by default) or stays at the height it has.
   * @param follow True to stand on the ground.
   */
  void setFollowTerrain(bool follow) { followTerrain = follow; }

  /**
   * @brief Check whether the focus stands on the ground under it.
   * @return True if it does.
   */
  bool isFollowingTerrain() const { return followTerrain; }

  /**
   * @brief Get the camera's field of view, the angle the picture covers from the bottom to the top.
   * @return The angle, in degrees.
   */
  float getFieldOfView() const { return fieldOfView; }

  /**
   * @brief Set the field of view.
   * @param degrees The angle, from 20 to 110.
   */
  void setFieldOfView(float degrees) { fieldOfView = std::clamp(degrees, 20.0f, 110.0f); }

  /**
   * @brief Get the point on the ground the camera looks at (where it is easing to).
   * @return The point, in blocks.
   */
  glm::vec3 getFocus() const { return targetFocus; }

  /**
   * @brief Turn the view to a direction (eased to like a zoom).
   * @param newYaw The angle round the focus, in radians (0: looking toward +Y).
   */
  void setYaw(float newYaw) { targetYaw = newYaw; }

  /**
   * @brief Get how far the camera is from what it looks at (where it is easing to).
   * @return The distance, in blocks.
   */
  float getDistance() const { return targetDistance; }

  /**
   * @brief Put the settings of the "Camera" menu into `out`, to be kept in a file. Where the camera is belongs to the world, and a save
   * holds it.
   * @param out Where to put them; the other settings in it are left alone.
   */
  void saveSettings(Settings &out) const;

  /**
   * @brief Apply settings saved with saveSettings(). What they don't have is left as it is, and numbers are kept to the range the menu's
   * sliders allow.
   * @param in The saved settings.
   */
  void loadSettings(Settings const &in);

  /**
   * @brief Add the contents of the "Camera" menu (the settings) to the menu that is open.
   */
  void drawMenu();

private:
  Engine &engine;
  TransformComponent *transform = nullptr;
  CameraComponent *camera = nullptr;
  float maxDistance = 0.0f;
  float reach = 0.0f;

  // Where the camera is going (the input moves these) and where it is (they follow the targets).
  glm::vec3 targetFocus;
  float targetDistance;
  float targetYaw = 0.0f;
  float targetPitch;
  glm::vec3 focus;
  float distance;
  float yaw = 0.0f;
  float pitch;

  // Settings, changed in the Camera window.
  bool smoothing = true;
  float responsiveness = 14.0f; // higher settles faster
  bool followTerrain = true;
  bool edgeScrolling = false;
  bool invertTilt = false;
  float fieldOfView = 45.0f;

  // False until the ground under the focus has been found (the world streams in, so it isn't there at first).
  bool groundKnown = false;

  // While the ground is being dragged: the point on it that stays under the cursor.
  std::optional<glm::vec3> dragAnchor;
  glm::dvec2 lastCursor{0.0};

  void applyClipPlanes();
  float axis(Action positive, Action negative) const;
  std::optional<glm::vec3> pointUnderCursor() const;
  std::optional<glm::vec3> groundUnderCursor(float height) const;
  bool followGround();
  void moveFocus(glm::vec2 groundMove);
  void zoom(double scroll);
  void apply();
};
