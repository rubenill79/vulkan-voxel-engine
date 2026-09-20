#pragma once

#include <optional>

#include <glm/glm.hpp>

#include "Engine/CameraComponent.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Input.hpp"
#include "Engine/TransformComponent.hpp"

/**
 * @brief City-builder camera: it looks down at a focus point on the ground from a distance, and everything
 * about that view is smoothed.
 *
 * - WASD / arrow keys move the focus over the ground (relative to the view direction); Shift is faster,
 *   Ctrl slower. The focus follows the terrain's height.
 * - Q / E turn the view around the focus; R / F raise / lower the camera (tilt).
 * - The mouse wheel zooms toward the point under the cursor, which stays where it is on screen.
 * - Holding the middle mouse button and dragging orbits (left / right turns, up / down tilts); with Shift held
 *   it drags the ground under the cursor instead.
 * - Optionally, pushing the cursor against a window edge moves the focus that way.
 * A "Camera" window has the settings.
 */
class CameraController final : public Component {
public:
  /**
   * @brief Create a controller.
   * @param engine The engine, for the input, the cursor ray and the world (must outlive the controller).
   * @param focus The initial point on the ground the camera looks at.
   * @param distance The initial distance from the focus point to the camera.
   * @param maxDistance The furthest the camera can zoom out from the focus point.
   * @param reach How far from the camera the ground can be found under the cursor (the camera's far plane).
   */
  CameraController(Engine &engine, glm::vec3 focus, float distance, float maxDistance, float reach);

  void initialize() override;
  void update(float deltaTime) override;

  /**
   * @brief Add the "Camera" window (settings and controls) to the current ImGui frame.
   */
  void drawGui();

private:
  Engine &engine;
  TransformComponent *transform = nullptr;
  CameraComponent *camera = nullptr;
  float maxDistance;
  float reach;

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

  // While the ground is being dragged: the point on it that stays under the cursor.
  std::optional<glm::vec3> dragAnchor;
  glm::dvec2 lastCursor{0.0};

  float axis(Key positive, Key negative) const;
  std::optional<glm::vec3> pointUnderCursor() const;
  std::optional<glm::vec3> groundUnderCursor(float height) const;
  void followGround();
  void moveFocus(glm::vec2 groundMove);
  void zoom(double scroll);
  void apply();
};
