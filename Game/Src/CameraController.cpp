#include "CameraController.hpp"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <imgui.h>
#include "Engine/Localization.hpp"

namespace {

constexpr float DEFAULT_PITCH = glm::radians(47.0f);
// The tilt is the angle the camera looks down at, so a negative one looks up. The camera swings around the focus down to
// the lowest orbit; tilted past that it stays where it is and turns to look up at the sky, almost straight up at the least.
constexpr float LOWEST_ORBIT_PITCH = glm::radians(12.0f);
constexpr float MIN_PITCH = glm::radians(-85.0f);
constexpr float MAX_PITCH = glm::radians(89.0f);
constexpr float MIN_DISTANCE = 4.0f;

constexpr float TURN_SPEED = glm::radians(90.0f);     // Q / E, per second
constexpr float TILT_SPEED = glm::radians(45.0f);     // R / F, per second
constexpr float ORBIT_SENSITIVITY = glm::radians(0.25f); // per pixel of mouse drag
constexpr float PAN_SPEED = 0.6f;                     // ground covered per second, in distances to the focus
constexpr float FAST_FACTOR = 2.5f;                   // the Fast action
constexpr float SLOW_FACTOR = 0.3f;                   // the Slow action
constexpr float ZOOM_STEP = 0.88f;                    // per wheel notch
constexpr double EDGE_MARGIN = 6.0;                   // pixels from the window's edge that scroll the view

// Where a ray meets the horizontal plane at a height, in front of the ray's origin.
std::optional<glm::vec3> intersectPlane(Ray const &ray, float height) {
  if (std::abs(ray.direction.z) < 1e-4f) {
    return std::nullopt;
  }
  float t = (height - ray.origin.z) / ray.direction.z;
  if (t <= 0.0f) {
    return std::nullopt;
  }
  return ray.origin + ray.direction * t;
}

} // namespace

CameraController::CameraController(Engine &engine, glm::vec3 focus, float worldExtent)
    : engine(engine), targetFocus(focus), targetDistance(worldExtent * 0.7f), targetPitch(DEFAULT_PITCH), focus(focus),
      distance(worldExtent * 0.7f), pitch(DEFAULT_PITCH) {
  setWorldExtent(worldExtent);
}

void CameraController::initialize() {
  transform = getOwner()->getComponent<TransformComponent>();
  camera = getOwner()->getComponent<CameraComponent>();
  applyClipPlanes();
  apply();
}

void CameraController::setWorldExtent(float worldExtent) {
  // Far enough out to see the whole world, and a far plane that reaches past that.
  maxDistance = std::max(200.0f, worldExtent * 1.2f);
  reach = maxDistance * 3.0f;
  targetDistance = std::min(targetDistance, maxDistance);
  distance = std::min(distance, maxDistance);
  applyClipPlanes();
}

void CameraController::applyClipPlanes() {
  // The near plane grows with the far plane to keep depth precision.
  if (camera) {
    camera->setClipPlanes(std::clamp(reach / 3000.0f, 0.5f, 2.0f), reach);
  }
}

void CameraController::writeState(BinaryWriter &out) const {
  out.writeF32(targetFocus.x);
  out.writeF32(targetFocus.y);
  out.writeF32(targetFocus.z);
  out.writeF32(targetDistance);
  out.writeF32(targetYaw);
  out.writeF32(targetPitch);
}

void CameraController::readState(BinaryReader &in) {
  glm::vec3 newFocus;
  newFocus.x = in.readF32();
  newFocus.y = in.readF32();
  newFocus.z = in.readF32();
  float newDistance = std::clamp(in.readF32(), MIN_DISTANCE, maxDistance);
  float newYaw = in.readF32();
  float newPitch = std::clamp(in.readF32(), MIN_PITCH, MAX_PITCH);

  targetFocus = focus = newFocus;
  targetDistance = distance = newDistance;
  targetYaw = yaw = newYaw;
  targetPitch = pitch = newPitch;
  dragAnchor.reset();
  groundKnown = true; // the saved height was on the ground
}

void CameraController::jumpTo(glm::vec3 newFocus) {
  targetFocus = focus = newFocus;
  dragAnchor.reset();
  groundKnown = false; // the ground here isn't loaded yet: look for it, and stand on it once it is
}

void CameraController::steer(float forward, float right, float turn) {
  glm::vec2 ahead{-std::sin(yaw), std::cos(yaw)};
  glm::vec2 side{std::cos(yaw), std::sin(yaw)};
  moveFocus(ahead * forward + side * right);
  targetYaw += turn;
}

void CameraController::setView(float newDistance, float newPitch) {
  targetDistance = std::clamp(newDistance, MIN_DISTANCE, maxDistance);
  targetPitch = std::clamp(newPitch, MIN_PITCH, MAX_PITCH);
}

float CameraController::axis(Action positive, Action negative) const {
  Input const &input = engine.getInput();
  return (input.isActionDown(positive) ? 1.0f : 0.0f) - (input.isActionDown(negative) ? 1.0f : 0.0f);
}

std::optional<glm::vec3> CameraController::groundUnderCursor(float height) const {
  std::optional<Ray> ray = engine.getCursorRay();
  return ray ? intersectPlane(*ray, height) : std::nullopt;
}

std::optional<glm::vec3> CameraController::pointUnderCursor() const {
  std::optional<Ray> ray = engine.getCursorRay();
  if (!ray) {
    return std::nullopt;
  }
  if (std::optional<BlockHit> hit = engine.getWorld().raycast(*ray, reach, true)) {
    return ray->origin + ray->direction * hit->distance;
  }
  return intersectPlane(*ray, focus.z);
}

bool CameraController::followGround() {
  // Stand on the ground: the focus's height follows the terrain below it (the top of the highest block, or
  // the water surface), so the camera rises over hills and sinks into valleys as it moves.
  if (!followTerrain) {
    return false;
  }
  auto bounds = engine.getWorld().getBounds();
  if (!bounds) {
    return false;
  }
  float top = bounds->second.z + 1.0f;
  Ray down{{targetFocus.x, targetFocus.y, top}, {0.0f, 0.0f, -1.0f}};
  if (std::optional<BlockHit> hit = engine.getWorld().raycast(down, top - bounds->first.z + 1.0f, true)) {
    targetFocus.z = top - hit->distance;
    return true;
  }
  return false;
}

void CameraController::moveFocus(glm::vec2 groundMove) {
  targetFocus.x += groundMove.x;
  targetFocus.y += groundMove.y;
  followGround();
}

void CameraController::zoom(double scroll) {
  float newDistance = std::clamp(targetDistance * std::pow(ZOOM_STEP, static_cast<float>(scroll)), MIN_DISTANCE,
                                 maxDistance);
  float scale = newDistance / targetDistance;
  if (scale == 1.0f) {
    return;
  }

  // The camera keeps its orientation, so a point stays under the cursor if the camera moves along the ray
  // through it: scaling the focus's offset from that point by the same factor as the distance does exactly
  // that. Without a point (the cursor is off the world) it just zooms toward the focus.
  if (std::optional<glm::vec3> point = pointUnderCursor()) {
    targetFocus = *point + (targetFocus - *point) * scale;
  }
  targetDistance = newDistance;
}

void CameraController::update(float deltaTime) {
  Input const &input = engine.getInput();

  // The world streams in around the camera, so at first there is no ground under it: look for it until it shows
  // up, and then stand on it at once.
  if (!groundKnown && followGround()) {
    groundKnown = true;
    focus.z = targetFocus.z;
  }
  glm::dvec2 cursor = input.getCursorPosition();

  // Turning and tilting from the keyboard.
  targetYaw += axis(Action::TurnLeft, Action::TurnRight) * TURN_SPEED * deltaTime;
  targetPitch = std::clamp(targetPitch + axis(Action::TiltUp, Action::TiltDown) * TILT_SPEED * deltaTime, MIN_PITCH, MAX_PITCH);

  // Mouse dragging: orbit, or with Shift, grab the ground. A press over a GUI window never reaches the game, so
  // a drag that started there doesn't happen.
  bool shift = input.isActionDown(Action::Fast);
  if (input.isMouseButtonDown(MouseButton::Middle)) {
    glm::dvec2 delta = cursor - lastCursor;
    if (shift) {
      // Keep the point that was under the cursor when the drag started under it, on the ground plane at the focus.
      if (!dragAnchor) {
        dragAnchor = groundUnderCursor(focus.z);
      }
      if (dragAnchor) {
        if (std::optional<glm::vec3> now = groundUnderCursor(dragAnchor->z)) {
          glm::vec2 move = glm::vec2(*dragAnchor - *now);
          // Moved at once, not smoothed, so the ground sticks to the cursor.
          focus.x += move.x;
          focus.y += move.y;
          moveFocus(move);
        }
      }
    } else {
      dragAnchor.reset();
      float tiltDirection = invertTilt ? -1.0f : 1.0f;
      targetYaw -= static_cast<float>(delta.x) * ORBIT_SENSITIVITY;
      targetPitch = std::clamp(targetPitch + static_cast<float>(delta.y) * ORBIT_SENSITIVITY * tiltDirection,
                               MIN_PITCH, MAX_PITCH);
    }
  } else {
    dragAnchor.reset();
  }
  if (input.isMouseButtonDown(MouseButton::Middle)) {
    // (Dragging the view: the arrows of the four directions, until the button is let go.)
    engine.setCursorShape(CursorShape::Move);
  }
  lastCursor = cursor;

  // Moving the focus over the ground from the keyboard (and the window's edges), relative to where the
  // camera looks right now. Faster when far away, so it feels the same at any zoom.
  glm::vec2 forward{-std::sin(yaw), std::cos(yaw)};
  glm::vec2 right{std::cos(yaw), std::sin(yaw)};
  // (A controller's left stick moves it too, by as much as it is pushed.)
  glm::vec2 const stick = input.getGamepad().leftStick;
  glm::vec2 move = forward * (axis(Action::MoveForward, Action::MoveBack) + stick.y) +
                   right * (axis(Action::MoveRight, Action::MoveLeft) + stick.x);
  if (edgeScrolling && !engine.isMouseOverGui()) {
    auto [width, height] = engine.getWindowSize();
    if (cursor.x >= 0.0 && cursor.y >= 0.0 && cursor.x <= width && cursor.y <= height) {
      float const edgeX = (cursor.x >= width - EDGE_MARGIN ? 1.0f : 0.0f) - (cursor.x <= EDGE_MARGIN ? 1.0f : 0.0f);
      float const edgeY = (cursor.y <= EDGE_MARGIN ? 1.0f : 0.0f) - (cursor.y >= height - EDGE_MARGIN ? 1.0f : 0.0f);
      move += right * edgeX;
      move += forward * edgeY;
      // The cursor says which way the view goes: arrows along the edge it is at (diagonal in a corner).
      if (edgeX != 0.0f && edgeY != 0.0f) {
        engine.setCursorShape(edgeX * edgeY > 0.0f ? CursorShape::ResizeDiagonalNESW : CursorShape::ResizeDiagonalNWSE);
      } else if (edgeX != 0.0f) {
        engine.setCursorShape(CursorShape::ResizeHorizontal);
      } else if (edgeY != 0.0f) {
        engine.setCursorShape(CursorShape::ResizeVertical);
      }
    }
  }
  if (glm::length(move) > 1.0f) {
    move = glm::normalize(move);
  }
  if (move != glm::vec2(0.0f)) {
    float speed = targetDistance * PAN_SPEED;
    speed *= shift ? FAST_FACTOR : input.isActionDown(Action::Slow) ? SLOW_FACTOR : 1.0f;
    moveFocus(move * speed * deltaTime);
  }

  if (input.getScrollDelta() != 0.0) {
    zoom(input.getScrollDelta());
  }

  // Ease toward the targets. The focus and the distance share one factor, so a zoom that keeps a point under
  // the cursor keeps it there while it eases.
  float ease = smoothing ? 1.0f - std::exp(-responsiveness * deltaTime) : 1.0f;
  focus += (targetFocus - focus) * ease;
  distance += (targetDistance - distance) * ease;
  yaw += (targetYaw - yaw) * ease;
  pitch += (targetPitch - pitch) * ease;
  apply();
}

void CameraController::apply() {
  glm::vec2 forward{-std::sin(yaw), std::cos(yaw)};
  // Down to the lowest orbit the camera swings around the focus and looks at it; lower than that it stays at the lowest
  // orbit and only turns, to look level and then up. The focus stays the camera's target either way, since that is what
  // the world is loaded around.
  float orbitPitch = std::max(pitch, LOWEST_ORBIT_PITCH);
  glm::vec3 eye = focus + glm::vec3{-forward * (distance * std::cos(orbitPitch)), distance * std::sin(orbitPitch)};
  transform->setPosition(eye);
  camera->setTarget(focus);
  if (pitch < LOWEST_ORBIT_PITCH) {
    glm::vec3 viewDirection{forward * std::cos(pitch), -std::sin(pitch)};
    camera->setAim(eye + viewDirection * distance);
  } else {
    camera->setAim(std::nullopt);
  }
  camera->setFieldOfView(fieldOfView);
}

void CameraController::lookToward(glm::vec3 direction) {
  glm::vec2 flat{direction.x, direction.y};
  if (glm::length(flat) > 1e-4f) {
    // The nearest way around, so that turning to the other side of the sky doesn't spin the long way.
    float newYaw = std::atan2(-flat.x, flat.y);
    targetYaw = yaw + std::remainder(newYaw - yaw, glm::two_pi<float>());
  }
  // Something below the horizon is looked for on the horizon, where it will come up or has gone down.
  float elevation = std::max(std::asin(std::clamp(direction.z / glm::length(direction), -1.0f, 1.0f)), 0.0f);
  targetPitch = std::clamp(-elevation, MIN_PITCH, MAX_PITCH);
}

void CameraController::saveSettings(Settings &out) const {
  out.setBool("camera.smoothing", smoothing);
  out.setFloat("camera.responsiveness", responsiveness);
  out.setBool("camera.followTerrain", followTerrain);
  out.setBool("camera.edgeScrolling", edgeScrolling);
  out.setBool("camera.invertTilt", invertTilt);
  out.setFloat("camera.fieldOfView", fieldOfView);
}

void CameraController::loadSettings(Settings const &in) {
  smoothing = in.getBool("camera.smoothing", smoothing);
  responsiveness = std::clamp(in.getFloat("camera.responsiveness", responsiveness), 4.0f, 40.0f);
  followTerrain = in.getBool("camera.followTerrain", followTerrain);
  edgeScrolling = in.getBool("camera.edgeScrolling", edgeScrolling);
  invertTilt = in.getBool("camera.invertTilt", invertTilt);
  fieldOfView = std::clamp(in.getFloat("camera.fieldOfView", fieldOfView), 20.0f, 110.0f);
}

void CameraController::drawMenu() {
  ImGui::Checkbox(tr("Smooth movement"), &smoothing);
  if (smoothing) {
    ImGui::SliderFloat(tr("Responsiveness"), &responsiveness, 4.0f, 40.0f, "%.0f");
  }
  ImGui::Checkbox(tr("Follow terrain height"), &followTerrain);
  ImGui::Checkbox(tr("Edge scrolling"), &edgeScrolling);
  ImGui::Checkbox(tr("Invert tilt drag"), &invertTilt);
  ImGui::Checkbox(tr("Hints near the cursor"), &engine.showCursorHints());
  ImGui::SliderFloat(tr("Field of view"), &fieldOfView, 20.0f, 110.0f, tr("%.0f deg"));
  ImGui::Separator();
  // The game controller (see Gamepad for what the buttons do).
  GamepadSettings &pad = engine.getGamepadSettings();
  ImGui::Checkbox(tr("Use a game controller"), &pad.enabled);
  if (engine.getGamepadName().empty()) {
    ImGui::TextDisabled("%s", tr("No controller found"));
  } else {
    ImGui::TextDisabled("%s", engine.getGamepadName().c_str());
  }
  if (pad.enabled) {
    ImGui::SliderFloat(tr("Cursor speed"), &pad.cursorSpeed, 200.0f, 2000.0f, tr("%.0f px/s"));
    ImGui::SliderFloat(tr("Stick dead zone"), &pad.deadzone, 0.05f, 0.5f, "%.2f");
    if (ImGui::TreeNode(tr("Controller buttons"))) {
      ImGui::TextUnformatted(tr("Left stick: move the camera (L3: faster)\n"
                             "Right stick: move the cursor\n"
                             "A: left click (break, choose)    X: right click (place)\n"
                             "B: Escape    Y: inventory    Start: settings    R3: brush shape\n"
                             "LB / RB: turn the view    LT / RT: zoom out / in\n"
                             "D-pad up / down: tilt    left / right: previous / next block\n"
                             "Back held: LB / RB turn the model, D-pad up / down the brush's\n"
                             "depth, left / right its width"));
      ImGui::TreePop();
    }
  }
  ImGui::Separator();
  ImGui::TextDisabled(tr("Distance %.0f   Tilt %.0f deg (negative: looking up)"), static_cast<double>(distance),
                      static_cast<double>(glm::degrees(pitch)));
}
