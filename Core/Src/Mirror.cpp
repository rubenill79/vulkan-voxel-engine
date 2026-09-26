#include "Engine/Mirror.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <glm/glm.hpp>

namespace {

// Surfaces this close in height (in blocks) share a mirror: the top of the water is at 14/16 of its block and the top of the ice at the top of
// its block, an eighth apart, and a reflection cannot tell them apart. (The scene's shader takes a surface for one of a mirror's within 0.55.)
constexpr float LEVEL_MERGE = 0.5f;

} // namespace

void WaterLevels::add(float height, float weight) {
  for (int i = 0; i < count; ++i) {
    Level &level = levels[static_cast<std::size_t>(i)];
    if (std::abs(level.height - height) < LEVEL_MERGE) {
      level.weight += weight;
      level.height = std::min(level.height, height); // (the lower one, whichever came first, so that it doesn't depend on the order)
      return;
    }
  }
  if (count < CAPACITY) {
    levels[static_cast<std::size_t>(count++)] = Level{height, weight};
    return;
  }
  auto least = std::min_element(levels.begin(), levels.end(),
                                [](Level const &a, Level const &b) { return a.weight < b.weight; });
  if (weight > least->weight) {
    *least = Level{height, weight};
  }
}

void WaterLevels::scale(float height, float factor) {
  for (int i = 0; i < count; ++i) {
    if (std::abs(levels[static_cast<std::size_t>(i)].height - height) < LEVEL_MERGE) {
      levels[static_cast<std::size_t>(i)].weight *= factor;
      return;
    }
  }
}

MirrorView makeMirrorView(glm::mat4 const &view, glm::mat4 const &proj, float height) {
  // z becomes 2 * height - z (glm matrices are indexed by column first).
  glm::mat4 reflection(1.0f);
  reflection[2][2] = -1.0f;
  reflection[3][2] = 2.0f * height;

  glm::vec3 const eye(glm::inverse(view)[3]);

  MirrorView mirror;
  mirror.height = height;
  mirror.view = view * reflection;
  mirror.proj = proj;
  for (int row = 0; row < 4; ++row) {
    mirror.proj[0][row] = -mirror.proj[0][row]; // the first row of the matrix is x: flipping it flips the picture
  }
  mirror.eye = glm::vec3(eye.x, eye.y, 2.0f * height - eye.z);
  return mirror;
}

bool mirrorPlaneVisible(glm::mat4 const &view, glm::mat4 const &proj, float height) {
  glm::mat4 const inverse = glm::inverse(proj * view);
  if (glm::vec3(glm::inverse(view)[3]).z <= height + 0.05f) {
    return false;
  }
  // The view is a convex volume: it reaches below the plane if any of its corners is below it.
  for (float z : {0.0f, 1.0f}) {
    for (float y : {-1.0f, 1.0f}) {
      for (float x : {-1.0f, 1.0f}) {
        glm::vec4 corner = inverse * glm::vec4(x, y, z, 1.0f);
        if (corner.w != 0.0f && corner.z / corner.w < height) {
          return true;
        }
      }
    }
  }
  return false;
}

int chooseMirrorHeights(WaterLevels const &levels, glm::mat4 const &view, glm::mat4 const &proj, int maxCount,
                        std::array<float, MAX_MIRRORS> &heights) {
  std::array<WaterLevels::Level, WaterLevels::CAPACITY> candidates;
  int candidateCount = 0;
  for (int i = 0; i < levels.size(); ++i) {
    if (levels[i].weight > 0.0f && mirrorPlaneVisible(view, proj, levels[i].height)) {
      candidates[static_cast<std::size_t>(candidateCount++)] = levels[i];
    }
  }
  std::sort(candidates.begin(), candidates.begin() + candidateCount,
            [](WaterLevels::Level const &a, WaterLevels::Level const &b) { return a.weight > b.weight; });
  int chosen = std::min({candidateCount, maxCount, MAX_MIRRORS});
  for (int i = 0; i < chosen; ++i) {
    heights[static_cast<std::size_t>(i)] = candidates[static_cast<std::size_t>(i)].height;
  }
  return chosen;
}
