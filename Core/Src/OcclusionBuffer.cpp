#include "Engine/OcclusionBuffer.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <span>
#include <glm/glm.hpp>

namespace {

// A box has to be at least this much farther than the surface in front of it to count as hidden, in world units: it
// keeps the ground from hiding the chunks that hold it, and the small errors in the picture from hiding real geometry.
constexpr float DEPTH_MARGIN = 2.0f;

// If the viewer has moved so much since the picture that points in front of it have shifted by more than this many parts,
// the picture is not used at all. (Widening the tests by that many parts is safe, but a box that wide can hardly be hidden.)
constexpr int MAX_MARGIN = 24;

// A box is always looked at with this many parts of the picture added on every side, because each part stands for many
// pixels.
constexpr int PART_MARGIN = 1;

// A corner this close to the camera's plane is too near to project.
constexpr float MIN_DISTANCE = 0.01f;

} // namespace

OcclusionBuffer::OcclusionBuffer(Kind kind, uint32_t width, uint32_t height) : kind(kind), width(width), height(height) {}

void OcclusionBuffer::set(glm::mat4 const &newViewProjection, std::span<float const> newDistances) {
  if (newDistances.size() != static_cast<std::size_t>(width) * height) {
    return;
  }
  viewProjection = newViewProjection;
  // How the depth grows: along the sun's rays for the sun's picture (a world unit along them is depthPerUnit of depth).
  depthGradient = glm::vec3(newViewProjection[0][2], newViewProjection[1][2], newViewProjection[2][2]);
  depthPerUnit = glm::length(depthGradient);
  eyeKnown = false;
  if (kind == Kind::Camera) {
    // The eye is the point that projects to (0, 0, z, 0): where the projection's w is zero.
    glm::vec4 const e = glm::inverse(newViewProjection) * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
    if (std::abs(e.w) > 1e-12f) {
      eye = glm::vec3(e) / e.w;
      eyeKnown = true;
    }
  }
  distances.assign(newDistances.begin(), newDistances.end());
  valid = true;
}

int OcclusionBuffer::motion(glm::mat4 const &view, glm::mat4 const &projection) const {
  if (!valid || kind != Kind::Camera) {
    return -1;
  }

  // Points where the picture shows surfaces, at a few places on the screen: how far it says the farthest surface is there
  // (limited, since sky is very far), and half that. Where each is now, and where the picture's camera saw it, differ by how
  // far the view has moved, as the surfaces see it (which is what matters: close things shift more than far ones).
  glm::mat4 const cameraToWorld = glm::inverse(view);
  float const scaleX = 1.0f / projection[0][0]; // view-space x per unit of distance, at the screen's edge
  float const scaleY = 1.0f / projection[1][1];
  float shift = 0.0f;
  for (float screenX : {-0.8f, 0.0f, 0.8f}) {
    for (float screenY : {-0.8f, 0.0f, 0.8f}) {
      int const column = std::clamp(static_cast<int>((screenX * 0.5f + 0.5f) * static_cast<float>(width)), 0,
                                    static_cast<int>(width) - 1);
      int const row = std::clamp(static_cast<int>((0.5f - screenY * 0.5f) * static_cast<float>(height)), 0,
                                 static_cast<int>(height) - 1);
      float const shown = std::clamp(distances[static_cast<std::size_t>(row) * width + static_cast<std::size_t>(column)],
                                     20.0f, 3000.0f);
      for (float distance : {shown, 0.5f * shown}) {
        glm::vec4 const world =
            cameraToWorld * glm::vec4(screenX * distance * scaleX, screenY * distance * scaleY, -distance, 1.0f);
        glm::vec4 const then = viewProjection * world;
        if (then.w < MIN_DISTANCE) {
          return -1;
        }
        float const dx = (then.x / then.w - screenX) * 0.5f * static_cast<float>(width);
        float const dy = (then.y / then.w - screenY) * 0.5f * static_cast<float>(height);
        shift = std::max(shift, std::max(std::abs(dx), std::abs(dy)));
      }
    }
  }
  int const margin = static_cast<int>(std::ceil(shift)) + PART_MARGIN;
  return margin > MAX_MARGIN ? -1 : margin;
}

int OcclusionBuffer::sunMotion(glm::mat4 const &sunViewProjection) const {
  if (!valid || kind != Kind::Sun) {
    return -1;
  }

  // Points in the map's volume at a few places and two depths: where each is in the map now, and where it was in the
  // picture's map.
  glm::mat4 const mapToWorld = glm::inverse(sunViewProjection);
  float shift = 0.0f;
  for (float depth : {0.25f, 0.75f}) {
    for (float mapX : {-0.8f, 0.0f, 0.8f}) {
      for (float mapY : {-0.8f, 0.0f, 0.8f}) {
        glm::vec4 const world = mapToWorld * glm::vec4(mapX, mapY, depth, 1.0f);
        glm::vec4 const then = viewProjection * world;
        float const dx = (then.x / then.w - mapX) * 0.5f * static_cast<float>(width);
        float const dy = (then.y / then.w - mapY) * 0.5f * static_cast<float>(height);
        shift = std::max(shift, std::max(std::abs(dx), std::abs(dy)));
      }
    }
  }
  int const margin = static_cast<int>(std::ceil(shift)) + PART_MARGIN;
  return margin > MAX_MARGIN ? -1 : margin;
}

bool OcclusionBuffer::isOccluded(glm::vec3 const &boxMin, glm::vec3 const &boxMax, int margin) const {
  if (!valid) {
    return false;
  }
  bool const fromCamera = kind == Kind::Camera;

  // The box's corners in clip space: the minimum corner, and what a step along each edge adds (the projection is
  // linear, so the other seven are sums of these). Corner bit 1 is +x, bit 2 is +y, bit 4 is +z.
  glm::vec3 const size = boxMax - boxMin;
  glm::vec4 const origin = viewProjection * glm::vec4(boxMin, 1.0f);
  glm::vec4 const stepX = viewProjection[0] * size.x;
  glm::vec4 const stepY = viewProjection[1] * size.y;
  glm::vec4 const stepZ = viewProjection[2] * size.z;

  float lowX = FLT_MAX;
  float highX = -FLT_MAX;
  float lowY = FLT_MAX;
  float highY = -FLT_MAX;
  // Each corner's place on the picture, and how far it is: its distance along the view direction (clip w is that) from the
  // camera, or its depth in the sun's map.
  std::array<float, 8> cornerX;
  std::array<float, 8> cornerY;
  std::array<float, 8> cornerValue;
  float nearest = FLT_MAX;
  for (int corner = 0; corner < 8; ++corner) {
    glm::vec4 clip = origin;
    if (corner & 1) {
      clip += stepX;
    }
    if (corner & 2) {
      clip += stepY;
    }
    if (corner & 4) {
      clip += stepZ;
    }
    float inverse = 1.0f;
    float value = clip.z;
    if (fromCamera) {
      if (clip.w < MIN_DISTANCE) {
        return false;
      }
      inverse = 1.0f / clip.w;
      value = clip.w;
    } else if (clip.z < 0.0f || clip.z > 1.0f) {
      return false; // outside the map's depth range
    }
    float const x = clip.x * inverse;
    float const y = clip.y * inverse;
    cornerX[static_cast<std::size_t>(corner)] = x;
    cornerY[static_cast<std::size_t>(corner)] = y;
    cornerValue[static_cast<std::size_t>(corner)] = value;
    lowX = std::min(lowX, x);
    highX = std::max(highX, x);
    lowY = std::min(lowY, y);
    highY = std::max(highY, y);
    nearest = std::min(nearest, value);
  }

  // Part of it outside the picture is something the picture says nothing about.
  if (lowX < -1.0f || highX > 1.0f || lowY < -1.0f || highY > 1.0f) {
    return false;
  }

  // The parts of the picture the box covers. The camera's picture runs down the screen (the scene is drawn with a flipped
  // viewport), so the box's highest y is its topmost row; the sun's map is not flipped.
  int const w = static_cast<int>(width);
  int const h = static_cast<int>(height);
  int const firstX = std::clamp(static_cast<int>(std::floor((lowX * 0.5f + 0.5f) * static_cast<float>(w))) - margin, 0, w - 1);
  int const lastX = std::clamp(static_cast<int>(std::floor((highX * 0.5f + 0.5f) * static_cast<float>(w))) + margin, 0, w - 1);
  float const rowLow = fromCamera ? 0.5f - highY * 0.5f : lowY * 0.5f + 0.5f;
  float const rowHigh = fromCamera ? 0.5f - lowY * 0.5f : highY * 0.5f + 0.5f;
  int const firstY = std::clamp(static_cast<int>(std::floor(rowLow * static_cast<float>(h))) - margin, 0, h - 1);
  int const lastY = std::clamp(static_cast<int>(std::floor(rowHigh * static_cast<float>(h))) + margin, 0, h - 1);

  // First: hidden if something nearer than the box's nearest corner was drawn in every one of those parts.
  float const depthMargin = fromCamera ? DEPTH_MARGIN : DEPTH_MARGIN * depthPerUnit;
  {
    float const limit = nearest - depthMargin;
    bool hidden = true;
    for (int y = firstY; y <= lastY && hidden; ++y) {
      float const *row = distances.data() + static_cast<std::size_t>(y) * width;
      for (int x = firstX; x <= lastX; ++x) {
        if (row[x] >= limit) {
          hidden = false;
          break;
        }
      }
    }
    if (hidden) {
      return true;
    }
  }

  // Second: the box's nearest corner is a poor bound for a box that is deep along the line of sight (the ground over a cave
  // is far from the nearest corner of the cave's box, but not from the box's top). Every line of sight that reaches the box
  // from above crosses the plane of its top face before it enters it, so if something nearer than that plane was drawn in
  // every part, the box was hidden. How far the top plane is along the line of sight through a part is a simple function of
  // where the part is on the picture (the reciprocal of the distance is, for a perspective view), which three corners of the
  // top face pin down.
  bool const fromAbove = fromCamera ? eyeKnown && eye.z > boxMax.z + 1.0f : depthGradient.z < -0.05f * depthPerUnit;
  if (!fromAbove) {
    return false;
  }
  float const x0 = cornerX[4];
  float const y0 = cornerY[4];
  float const x1 = cornerX[5];
  float const y1 = cornerY[5];
  float const x2 = cornerX[6];
  float const y2 = cornerY[6];
  float const f0 = fromCamera ? 1.0f / cornerValue[4] : cornerValue[4];
  float const f1 = fromCamera ? 1.0f / cornerValue[5] : cornerValue[5];
  float const f2 = fromCamera ? 1.0f / cornerValue[6] : cornerValue[6];
  float const det = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
  if (std::abs(det) < 1e-9f) {
    return false; // the top is seen edge on
  }
  float const fx = ((f1 - f0) * (y2 - y0) - (y1 - y0) * (f2 - f0)) / det;
  float const fy = ((x1 - x0) * (f2 - f0) - (f1 - f0) * (x2 - x0)) / det;
  // The plane is nearest within a part at the corner where its function is greatest (least for depth).
  float const slack = std::abs(fx) * (1.0f / static_cast<float>(w)) + std::abs(fy) * (1.0f / static_cast<float>(h));
  for (int y = firstY; y <= lastY; ++y) {
    float const rowPosition = (static_cast<float>(y) + 0.5f) * 2.0f / static_cast<float>(h);
    float const partY = fromCamera ? 1.0f - rowPosition : rowPosition - 1.0f;
    float const *row = distances.data() + static_cast<std::size_t>(y) * width;
    for (int x = firstX; x <= lastX; ++x) {
      float const partX = (static_cast<float>(x) + 0.5f) * 2.0f / static_cast<float>(w) - 1.0f;
      float const f = f0 + fx * (partX - x0) + fy * (partY - y0);
      if (fromCamera) {
        // The plane's distance is 1 / f: hidden here if the surface drawn (plus the margin) is nearer than that.
        float const nearestF = f + slack;
        if (nearestF <= 0.0f || (row[x] + DEPTH_MARGIN) * nearestF >= 1.0f) {
          return false;
        }
      } else if (row[x] + depthMargin >= f - slack) {
        return false;
      }
    }
  }
  return true;
}
