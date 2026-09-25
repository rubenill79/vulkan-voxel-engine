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

// A convex polygon with room for the most vertices clipping a quad by six planes can give (each clip adds at most
// one), so that no memory has to be allocated.
struct Polygon {
  std::array<glm::vec3, 10> points;
  std::size_t count = 0;
};

// Keep the part of a convex polygon on the inner side of a plane (a*x + b*y + c*z + d >= 0).
Polygon clipPolygon(Polygon const &polygon, glm::vec4 const &plane) {
  Polygon result;
  for (std::size_t i = 0; i < polygon.count; ++i) {
    glm::vec3 const &from = polygon.points[i];
    glm::vec3 const &to = polygon.points[(i + 1) % polygon.count];
    float fromDistance = glm::dot(glm::vec3(plane), from) + plane.w;
    float toDistance = glm::dot(glm::vec3(plane), to) + plane.w;
    if (fromDistance >= 0.0f) {
      result.points[result.count++] = from;
    }
    if ((fromDistance >= 0.0f) != (toDistance >= 0.0f)) {
      result.points[result.count++] = from + (to - from) * (fromDistance / (fromDistance - toDistance));
    }
  }
  return result;
}

// The corners of the box that the camera can see: the corners of the box's faces after clipping them to the
// view frustum, plus the frustum's own corners that lie inside the box.
struct VisibleCorners {
  std::array<glm::vec3, 6 * 10 + 8> points;
  std::size_t count = 0;
};

VisibleCorners visibleCorners(glm::mat4 const &cameraViewProjection, glm::vec3 const &boxMin,
                              glm::vec3 const &boxMax) {
  Frustum frustum(cameraViewProjection);

  // Box corner i has its x at the maximum if bit 0 is set, y if bit 1 is, z if bit 2 is.
  std::array<glm::vec3, 8> box;
  for (int i = 0; i < 8; ++i) {
    box[i] = {i & 1 ? boxMax.x : boxMin.x, i & 2 ? boxMax.y : boxMin.y, i & 4 ? boxMax.z : boxMin.z};
  }
  constexpr std::array<std::array<int, 4>, 6> FACES = {{{0, 2, 6, 4}, {1, 3, 7, 5}, {0, 1, 5, 4},
                                                        {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 5, 7, 6}}};

  VisibleCorners corners;
  for (auto const &face : FACES) {
    Polygon polygon;
    for (int corner : face) {
      polygon.points[polygon.count++] = box[corner];
    }
    for (glm::vec4 const &plane : frustum.getPlanes()) {
      polygon = clipPolygon(polygon, plane);
    }
    for (std::size_t i = 0; i < polygon.count; ++i) {
      corners.points[corners.count++] = polygon.points[i];
    }
  }

  glm::mat4 inverse = glm::inverse(cameraViewProjection);
  for (float z : {0.0f, 1.0f}) {
    for (float y : {-1.0f, 1.0f}) {
      for (float x : {-1.0f, 1.0f}) {
        glm::vec4 point = inverse * glm::vec4(x, y, z, 1.0f);
        glm::vec3 position = glm::vec3(point) / point.w;
        if (glm::all(glm::greaterThanEqual(position, boxMin)) && glm::all(glm::lessThanEqual(position, boxMax))) {
          corners.points[corners.count++] = position;
        }
      }
    }
  }
  return corners;
}

// How far outside what is seen the polygon reaches, in texels of the map: the filtering reads a few texels around a point, the
// lookup is moved off the surface by a texel and a half, and the map is snapped to whole texels.
constexpr float HULL_MARGIN_TEXELS = 8.0f;

// The smallest convex polygon around some points, counter-clockwise (Andrew's monotone chain).
std::vector<glm::vec2> convexHull(std::vector<glm::vec2> points) {
  std::ranges::sort(points, [](glm::vec2 const &a, glm::vec2 const &b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
  points.erase(std::unique(points.begin(), points.end()), points.end());
  if (points.size() < 3) {
    return points;
  }
  auto cross = [](glm::vec2 const &o, glm::vec2 const &a, glm::vec2 const &b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
  };
  std::vector<glm::vec2> hull(2 * points.size());
  std::size_t count = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    while (count >= 2 && cross(hull[count - 2], hull[count - 1], points[i]) <= 0.0f) {
      --count;
    }
    hull[count++] = points[i];
  }
  for (std::size_t i = points.size() - 1, lower = count + 1; i > 0; --i) {
    while (count >= lower && cross(hull[count - 2], hull[count - 1], points[i - 1]) <= 0.0f) {
      --count;
    }
    hull[count++] = points[i - 1];
  }
  hull.resize(count - 1);
  return hull;
}

} // namespace

SunShadow fitSunShadow(glm::mat4 const &cameraViewProjection, glm::vec3 const &sunDirection,
                       glm::vec3 const &worldMin, glm::vec3 const &worldMax, uint32_t shadowMapSize,
                       std::span<glm::mat4 const> otherViews) {
  glm::vec3 worldCenter = (worldMin + worldMax) * 0.5f;
  float worldRadius = glm::length(worldMax - worldMin) * 0.5f;

  // The sphere around what the camera sees of the world; if it sees none of it, around the whole world.
  glm::vec3 center = worldCenter;
  float radius = worldRadius;
  VisibleCorners corners = visibleCorners(cameraViewProjection, worldMin, worldMax);
  if (corners.count > 0) {
    glm::vec3 low = corners.points[0];
    glm::vec3 high = corners.points[0];
    for (std::size_t i = 0; i < corners.count; ++i) {
      low = glm::min(low, corners.points[i]);
      high = glm::max(high, corners.points[i]);
    }
    center = (low + high) * 0.5f;
    radius = 0.0f;
    for (std::size_t i = 0; i < corners.count; ++i) {
      radius = std::max(radius, glm::length(corners.points[i] - center));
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

  // The outline of what is seen, along the sun's rays: the corners of what the cameras see of the box, in the map's clip space,
  // and the smallest polygon around them (a view is convex, so its outline is the polygon around its corners).
  if (corners.count > 0) {
    std::vector<glm::vec2> points;
    auto add = [&](VisibleCorners const &seen) {
      for (std::size_t i = 0; i < seen.count; ++i) {
        glm::vec4 clip = shadow.viewProjection * glm::vec4(seen.points[i], 1.0f);
        points.emplace_back(clip.x, clip.y);
      }
    };
    add(corners);
    for (glm::mat4 const &other : otherViews) {
      add(visibleCorners(other, worldMin, worldMax));
    }
    std::vector<glm::vec2> hull = convexHull(std::move(points));
    if (hull.size() >= 3 && hull.size() <= SunShadow::MAX_HULL_EDGES) {
      float const margin = HULL_MARGIN_TEXELS * 2.0f / static_cast<float>(shadowMapSize); // in clip space, which is 2 wide
      for (std::size_t i = 0; i < hull.size(); ++i) {
        glm::vec2 const from = hull[i];
        glm::vec2 const edge = hull[(i + 1) % hull.size()] - from;
        float const length = glm::length(edge);
        if (length < 1e-7f) {
          continue;
        }
        glm::vec2 const normal(edge.y / length, -edge.x / length); // outward, for a counter-clockwise polygon
        shadow.hullEdges[shadow.hullEdgeCount++] = {normal, glm::dot(normal, from) + margin};
      }
    }
  }
  return shadow;
}
