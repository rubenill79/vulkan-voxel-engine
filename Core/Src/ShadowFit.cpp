#include "Engine/ShadowFit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Engine/Frustum.hpp"

namespace {

// Keep the part of a convex polygon on the inner side of a plane (a*x + b*y + c*z + d >= 0).
std::vector<glm::vec3> clipPolygon(std::vector<glm::vec3> const &polygon, glm::vec4 const &plane) {
  std::vector<glm::vec3> result;
  for (std::size_t i = 0; i < polygon.size(); ++i) {
    glm::vec3 const &from = polygon[i];
    glm::vec3 const &to = polygon[(i + 1) % polygon.size()];
    float fromDistance = glm::dot(glm::vec3(plane), from) + plane.w;
    float toDistance = glm::dot(glm::vec3(plane), to) + plane.w;
    if (fromDistance >= 0.0f) {
      result.push_back(from);
    }
    if ((fromDistance >= 0.0f) != (toDistance >= 0.0f)) {
      result.push_back(from + (to - from) * (fromDistance / (fromDistance - toDistance)));
    }
  }
  return result;
}

// The corners of the box that the camera can see: the corners of the box's faces after clipping them to the
// view frustum, plus the frustum's own corners that lie inside the box.
std::vector<glm::vec3> visibleCorners(glm::mat4 const &cameraViewProjection, glm::vec3 const &boxMin,
                                      glm::vec3 const &boxMax) {
  Frustum frustum(cameraViewProjection);

  // Box corner i has its x at the maximum if bit 0 is set, y if bit 1 is, z if bit 2 is.
  std::array<glm::vec3, 8> box;
  for (int i = 0; i < 8; ++i) {
    box[i] = {i & 1 ? boxMax.x : boxMin.x, i & 2 ? boxMax.y : boxMin.y, i & 4 ? boxMax.z : boxMin.z};
  }
  constexpr std::array<std::array<int, 4>, 6> FACES = {{{0, 2, 6, 4}, {1, 3, 7, 5}, {0, 1, 5, 4},
                                                        {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 5, 7, 6}}};

  std::vector<glm::vec3> corners;
  for (auto const &face : FACES) {
    std::vector<glm::vec3> polygon = {box[face[0]], box[face[1]], box[face[2]], box[face[3]]};
    for (glm::vec4 const &plane : frustum.getPlanes()) {
      polygon = clipPolygon(polygon, plane);
    }
    corners.insert(corners.end(), polygon.begin(), polygon.end());
  }

  glm::mat4 inverse = glm::inverse(cameraViewProjection);
  for (float z : {0.0f, 1.0f}) {
    for (float y : {-1.0f, 1.0f}) {
      for (float x : {-1.0f, 1.0f}) {
        glm::vec4 point = inverse * glm::vec4(x, y, z, 1.0f);
        glm::vec3 position = glm::vec3(point) / point.w;
        if (glm::all(glm::greaterThanEqual(position, boxMin)) && glm::all(glm::lessThanEqual(position, boxMax))) {
          corners.push_back(position);
        }
      }
    }
  }
  return corners;
}

} // namespace

SunShadow fitSunShadow(glm::mat4 const &cameraViewProjection, glm::vec3 const &sunDirection,
                       glm::vec3 const &worldMin, glm::vec3 const &worldMax, uint32_t shadowMapSize) {
  glm::vec3 worldCenter = (worldMin + worldMax) * 0.5f;
  float worldRadius = glm::length(worldMax - worldMin) * 0.5f;

  // The sphere around what the camera sees of the world; if it sees none of it, around the whole world.
  glm::vec3 center = worldCenter;
  float radius = worldRadius;
  std::vector<glm::vec3> corners = visibleCorners(cameraViewProjection, worldMin, worldMax);
  if (!corners.empty()) {
    glm::vec3 low = corners[0];
    glm::vec3 high = corners[0];
    for (glm::vec3 const &corner : corners) {
      low = glm::min(low, corner);
      high = glm::max(high, corner);
    }
    center = (low + high) * 0.5f;
    radius = 0.0f;
    for (glm::vec3 const &corner : corners) {
      radius = std::max(radius, glm::length(corner - center));
    }
  }
  // Round the radius up in steps of about 3%, so it only jumps now and then instead of changing every frame
  // (a changing size makes the texels swim).
  radius = std::max(radius, 1.0f);
  float step = std::exp2(std::floor(std::log2(radius)) - 5.0f);
  radius = std::ceil(radius / step) * step;

  // Look at the center from the sun's side, far enough back that the whole world is in front of the eye.
  glm::vec3 sun = glm::normalize(sunDirection);
  glm::vec3 up = std::abs(sun.z) > 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
  glm::vec3 eye = center + sun * (worldRadius * 2.0f + radius + 1.0f);
  glm::mat4 view = glm::lookAt(eye, center, up);

  // Snap the center to whole texels in the shadow map's plane, so that shadow edges stay put as the camera
  // moves and only the map's contents change.
  float texelSize = 2.0f * radius / static_cast<float>(shadowMapSize);
  glm::vec3 centerInView = glm::vec3(view * glm::vec4(center, 1.0f));
  glm::vec3 snap(std::round(centerInView.x / texelSize) * texelSize - centerInView.x,
                 std::round(centerInView.y / texelSize) * texelSize - centerInView.y, 0.0f);
  view = glm::translate(glm::mat4(1.0f), snap) * view;

  // The depth range takes in every corner of the world, so that anything up the sun's rays can cast a shadow.
  float nearest = std::numeric_limits<float>::max();
  float farthest = std::numeric_limits<float>::lowest();
  for (int i = 0; i < 8; ++i) {
    glm::vec3 corner{i & 1 ? worldMax.x : worldMin.x, i & 2 ? worldMax.y : worldMin.y,
                     i & 4 ? worldMax.z : worldMin.z};
    float distance = -(view * glm::vec4(corner, 1.0f)).z;
    nearest = std::min(nearest, distance);
    farthest = std::max(farthest, distance);
  }
  nearest = std::max(nearest - 1.0f, 0.01f);
  farthest += 1.0f;

  SunShadow shadow;
  shadow.enabled = true;
  shadow.viewProjection = glm::orthoRH_ZO(-radius, radius, -radius, radius, nearest, farthest) * view;
  shadow.texelSize = texelSize;
  shadow.depthRange = farthest - nearest;
  return shadow;
}
