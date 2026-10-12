#include "Engine/CasterRegion.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

bool insideShadowHull(SunShadow const &shadow, glm::vec3 const &boxMin, glm::vec3 const &boxMax) {
  if (shadow.hullEdgeCount == 0) {
    return true;
  }
  glm::mat4 const &m = shadow.viewProjection;
  glm::vec3 const middle = 0.5f * (boxMin + boxMax);
  glm::vec3 const half = 0.5f * (boxMax - boxMin);
  glm::vec2 const center(m[0][0] * middle.x + m[1][0] * middle.y + m[2][0] * middle.z + m[3][0],
                         m[0][1] * middle.x + m[1][1] * middle.y + m[2][1] * middle.z + m[3][1]);
  glm::vec2 const reach(std::abs(m[0][0]) * half.x + std::abs(m[1][0]) * half.y + std::abs(m[2][0]) * half.z,
                        std::abs(m[0][1]) * half.x + std::abs(m[1][1]) * half.y + std::abs(m[2][1]) * half.z);
  for (uint32_t i = 0; i < shadow.hullEdgeCount; ++i) {
    SunShadow::HullEdge const &edge = shadow.hullEdges[i];
    // The nearest the box's outline comes to the inside of the edge.
    if (glm::dot(edge.normal, center) - (std::abs(edge.normal.x) * reach.x + std::abs(edge.normal.y) * reach.y) > edge.offset) {
      return false;
    }
  }
  return true;
}

CasterRegion::CasterRegion(SunShadow const &source, float regionMargin, bool useOutline) : shadow(source), margin(regionMargin) {
  if (!useOutline) {
    shadow.hullEdgeCount = 0;
  }
  frustum.emplace(shadow.viewProjection);
}

bool CasterRegion::admits(glm::vec3 const &boxMin, glm::vec3 const &boxMax) const {
  glm::vec3 const low = boxMin - glm::vec3(margin);
  glm::vec3 const high = boxMax + glm::vec3(margin);
  return frustum->intersectsBox(low, high) && insideShadowHull(shadow, low, high);
}

bool CasterRegion::holds(SunShadow const &other, bool otherOutline, float boxHalfExtent) const {
  if (!frustum) {
    return false;
  }
  constexpr float EPSILON = 1.0e-3f;
  // What the other frame lets a box through by (World::cullRange()) is the box's centre being inside the frustum's planes and the outline's edges moved out by how far
  // the box reaches along them (the planes' test and the outline's are conservative: they let through boxes that touch neither): at most `boxHalfExtent` along each
  // axis. That region, `lenient` below, is what has to be inside this region (made larger by the margin): then every box the other frame lets through is let through
  // by this one (which also reaches farther along its own planes).
  glm::mat4 const &o = other.viewProjection;
  auto rowOf = [&o](int column) { return glm::vec3(o[0][column], o[1][column], o[2][column]); };
  // The frustum is the clip space's box [-1, 1] x [-1, 1] x [0, 1]; a plane moved out by a distance moves the bound by that distance times the row's length.
  std::array<glm::vec3, 3> const rows = {rowOf(0), rowOf(1), rowOf(2)};
  std::array<float, 3> grow{};
  for (int axis = 0; axis < 3; ++axis) {
    float const length = glm::length(rows[static_cast<std::size_t>(axis)]);
    if (length < 1.0e-9f) {
      return false;
    }
    glm::vec3 const normal = rows[static_cast<std::size_t>(axis)] / length;
    grow[static_cast<std::size_t>(axis)] = boxHalfExtent * (std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z)) * length;
  }
  float const clipScaleX = std::abs(o[0][0]) + std::abs(o[1][0]) + std::abs(o[2][0]);
  float const clipScaleY = std::abs(o[0][1]) + std::abs(o[1][1]) + std::abs(o[2][1]);

  // The outline's polygon (cut by the box's sides) is found by crossing every two of its lines and keeping the points that are inside all of them.
  struct Line {
    glm::vec2 normal;
    float offset;
  };
  std::vector<Line> lines = {{{1.0f, 0.0f}, 1.0f + grow[0]}, {{-1.0f, 0.0f}, 1.0f + grow[0]}, {{0.0f, 1.0f}, 1.0f + grow[1]}, {{0.0f, -1.0f}, 1.0f + grow[1]}};
  if (otherOutline) {
    for (uint32_t i = 0; i < other.hullEdgeCount; ++i) {
      SunShadow::HullEdge const &edge = other.hullEdges[i];
      float const reach = boxHalfExtent * (std::abs(edge.normal.x) * clipScaleX + std::abs(edge.normal.y) * clipScaleY);
      lines.push_back({edge.normal, edge.offset + reach});
    }
  }
  std::vector<glm::vec2> polygon;
  for (std::size_t a = 0; a < lines.size(); ++a) {
    for (std::size_t b = a + 1; b < lines.size(); ++b) {
      float const determinant = lines[a].normal.x * lines[b].normal.y - lines[a].normal.y * lines[b].normal.x;
      if (std::abs(determinant) < 1.0e-9f) {
        continue; // parallel
      }
      glm::vec2 const point((lines[a].offset * lines[b].normal.y - lines[b].offset * lines[a].normal.y) / determinant,
                            (lines[a].normal.x * lines[b].offset - lines[b].normal.x * lines[a].offset) / determinant);
      bool inside = true;
      for (Line const &line : lines) {
        if (glm::dot(line.normal, point) > line.offset + EPSILON) {
          inside = false;
          break;
        }
      }
      if (inside) {
        polygon.push_back(point);
      }
    }
  }
  if (polygon.empty()) {
    return false; // (nothing known about it: the list is made again)
  }

  glm::mat4 const inverse = glm::inverse(other.viewProjection);
  glm::mat4 const &m = shadow.viewProjection;
  std::array<glm::vec4, 6> const &planes = frustum->getPlanes();
  float const keptScaleX = std::abs(m[0][0]) + std::abs(m[1][0]) + std::abs(m[2][0]);
  float const keptScaleY = std::abs(m[0][1]) + std::abs(m[1][1]) + std::abs(m[2][1]);
  for (glm::vec2 const &vertex : polygon) {
    for (float const depth : {-grow[2], 1.0f + grow[2]}) {
      glm::vec4 const world4 = inverse * glm::vec4(vertex.x, vertex.y, depth, 1.0f);
      glm::vec3 const point = glm::vec3(world4) / world4.w;
      // Inside this region's frustum, as a box made larger by the margin would be: each plane is moved out by the margin along every axis of its normal.
      for (glm::vec4 const &plane : planes) {
        float const slack = margin * (std::abs(plane.x) + std::abs(plane.y) + std::abs(plane.z));
        if (glm::dot(glm::vec3(plane), point) + plane.w + slack < -EPSILON) {
          return false;
        }
      }
      // And inside its outline, likewise.
      if (shadow.hullEdgeCount > 0) {
        glm::vec2 const clip(m[0][0] * point.x + m[1][0] * point.y + m[2][0] * point.z + m[3][0],
                             m[0][1] * point.x + m[1][1] * point.y + m[2][1] * point.z + m[3][1]);
        for (uint32_t i = 0; i < shadow.hullEdgeCount; ++i) {
          SunShadow::HullEdge const &edge = shadow.hullEdges[i];
          float const slack = margin * (std::abs(edge.normal.x) * keptScaleX + std::abs(edge.normal.y) * keptScaleY);
          if (glm::dot(edge.normal, clip) > edge.offset + slack + EPSILON) {
            return false;
          }
        }
      }
    }
  }
  return true;
}
