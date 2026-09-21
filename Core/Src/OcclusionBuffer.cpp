#include "Engine/OcclusionBuffer.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <span>
#include <glm/glm.hpp>

namespace {

// A box has to be at least this much farther than the surface in front of it to count as hidden, in world units: it
// keeps the ground from hiding the chunks that hold it, and the small errors in the picture from hiding real geometry.
constexpr float DEPTH_MARGIN = 2.0f;

// A box is always looked at with this many parts of the picture added on every side, because each part stands for many
// pixels.
constexpr int PART_MARGIN = 1;

// If the camera has moved so much since the picture that points in front of it have shifted by more than this many parts
// (a twentieth of the screen), the picture is not used at all.
constexpr int MAX_MARGIN = 12;

// A corner this close to the camera's plane is too near to project.
constexpr float MIN_DISTANCE = 0.01f;

} // namespace

void OcclusionBuffer::set(glm::mat4 const &newViewProjection, std::span<float const> newDistances) {
  if (newDistances.size() != static_cast<std::size_t>(WIDTH) * HEIGHT) {
    return;
  }
  viewProjection = newViewProjection;
  distances.assign(newDistances.begin(), newDistances.end());
  valid = true;
}

int OcclusionBuffer::motion(glm::mat4 const &view, glm::mat4 const &projection) const {
  if (!valid) {
    return -1;
  }

  // Points in front of the camera at a few places on the screen and two distances: near (the ground under a close camera)
  // and farther. Where each is now, and where the picture's camera saw it, differ by how far the view has moved.
  glm::mat4 const cameraToWorld = glm::inverse(view);
  float const scaleX = 1.0f / projection[0][0]; // view-space x per unit of distance, at the screen's edge
  float const scaleY = 1.0f / projection[1][1];
  float shift = 0.0f;
  for (float distance : {80.0f, 300.0f}) {
    for (float screenX : {-0.8f, 0.0f, 0.8f}) {
      for (float screenY : {-0.8f, 0.0f, 0.8f}) {
        glm::vec4 const world =
            cameraToWorld * glm::vec4(screenX * distance * scaleX, screenY * distance * scaleY, -distance, 1.0f);
        glm::vec4 const then = viewProjection * world;
        if (then.w < MIN_DISTANCE) {
          return -1;
        }
        float const dx = (then.x / then.w - screenX) * 0.5f * static_cast<float>(WIDTH);
        float const dy = (then.y / then.w - screenY) * 0.5f * static_cast<float>(HEIGHT);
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

  // The box's corners in clip space: the minimum corner, and what a step along each edge adds (the projection is
  // linear, so the other seven are sums of these).
  glm::vec3 const size = boxMax - boxMin;
  glm::vec4 const origin = viewProjection * glm::vec4(boxMin, 1.0f);
  glm::vec4 const stepX = viewProjection[0] * size.x;
  glm::vec4 const stepY = viewProjection[1] * size.y;
  glm::vec4 const stepZ = viewProjection[2] * size.z;

  float lowX = FLT_MAX;
  float highX = -FLT_MAX;
  float lowY = FLT_MAX;
  float highY = -FLT_MAX;
  float nearest = FLT_MAX; // the distance of the closest corner along the view direction (clip w is that distance)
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
    if (clip.w < MIN_DISTANCE) {
      return false;
    }
    float const inverse = 1.0f / clip.w;
    float const x = clip.x * inverse;
    float const y = clip.y * inverse;
    lowX = std::min(lowX, x);
    highX = std::max(highX, x);
    lowY = std::min(lowY, y);
    highY = std::max(highY, y);
    nearest = std::min(nearest, clip.w);
  }

  // Part of it outside the picture is something the picture says nothing about.
  if (lowX < -1.0f || highX > 1.0f || lowY < -1.0f || highY > 1.0f) {
    return false;
  }

  // The parts of the picture the box covers. The screen's y runs down (the scene is drawn with a flipped viewport), so
  // the box's highest y is its topmost row.
  constexpr int width = static_cast<int>(WIDTH);
  constexpr int height = static_cast<int>(HEIGHT);
  int const firstX = std::clamp(static_cast<int>(std::floor((lowX * 0.5f + 0.5f) * width)) - margin, 0, width - 1);
  int const lastX = std::clamp(static_cast<int>(std::floor((highX * 0.5f + 0.5f) * width)) + margin, 0, width - 1);
  int const firstY = std::clamp(static_cast<int>(std::floor((0.5f - highY * 0.5f) * height)) - margin, 0, height - 1);
  int const lastY = std::clamp(static_cast<int>(std::floor((0.5f - lowY * 0.5f) * height)) + margin, 0, height - 1);

  // Hidden only if something nearer than the box's nearest corner was drawn in every one of those parts.
  float const limit = nearest - DEPTH_MARGIN;
  for (int y = firstY; y <= lastY; ++y) {
    float const *row = distances.data() + static_cast<std::size_t>(y) * WIDTH;
    for (int x = firstX; x <= lastX; ++x) {
      if (row[x] >= limit) {
        return false;
      }
    }
  }
  return true;
}
