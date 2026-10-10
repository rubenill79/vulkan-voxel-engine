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
  mirror.cullMatrix = mirror.proj * mirror.view;
  return mirror;
}

WaterScreen::WaterScreen(MirrorCulling const &mirrors, glm::mat4 const &viewProjection)
    : count(mirrors.count), viewProjection(viewProjection) {
  for (int i = 0; i < count; ++i) {
    heights[static_cast<std::size_t>(i)] = mirrors.views[static_cast<std::size_t>(i)].height;
  }
}

void WaterScreen::addSurface(float height, glm::vec2 low, glm::vec2 high) {
  // The mirrors the surface is one of (the scene's shader takes a surface for a mirror's within 0.55 of its height; a little more is safe).
  bool mine = false;
  for (int i = 0; i < count; ++i) {
    mine = mine || std::abs(heights[static_cast<std::size_t>(i)] - height) < 0.6f;
  }
  if (!mine) {
    return;
  }
  // Its four corners on the screen, as fractions from the top left (the scene is drawn with a flipped viewport: the highest y is the top).
  float left = 1e30f;
  float right = -1e30f;
  float top = 1e30f;
  float bottom = -1e30f;
  bool behind = false;
  for (int corner = 0; corner < 4; ++corner) {
    glm::vec4 const clip = viewProjection * glm::vec4((corner & 1) ? high.x : low.x, (corner & 2) ? high.y : low.y, height, 1.0f);
    if (clip.w < 0.05f) {
      behind = true;
      break;
    }
    float const x = clip.x / clip.w * 0.5f + 0.5f;
    float const y = 0.5f - clip.y / clip.w * 0.5f;
    left = std::min(left, x);
    right = std::max(right, x);
    top = std::min(top, y);
    bottom = std::max(bottom, y);
  }
  for (int i = 0; i < count; ++i) {
    if (std::abs(heights[static_cast<std::size_t>(i)] - height) >= 0.6f) {
      continue;
    }
    Region &region = regions[static_cast<std::size_t>(i)];
    if (behind) {
      region.whole = true;
      continue;
    }
    if (right < 0.0f || left > 1.0f || bottom < 0.0f || top > 1.0f) {
      continue; // (not on the screen: nothing reads the picture for it)
    }
    region.found = true;
    region.left = std::min(region.left, std::max(left, 0.0f));
    region.right = std::max(region.right, std::min(right, 1.0f));
    region.top = std::min(region.top, std::max(top, 0.0f));
    region.bottom = std::max(region.bottom, std::min(bottom, 1.0f));
  }
}

void WaterScreen::apply(MirrorCulling &mirrors, float marginX, float marginY) const {
  for (int i = 0; i < mirrors.count; ++i) {
    MirrorView &view = mirrors.views[static_cast<std::size_t>(i)];
    view.area = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
    view.cullMatrix = view.proj * view.view;
    Region const &region = regions[static_cast<std::size_t>(i)];
    if (!region.found || region.whole) {
      continue;
    }
    // The water at screen place x reads the picture at 1 - x (the picture is turned left to right), at the same height.
    float const u0 = std::clamp(1.0f - region.right - marginX, 0.0f, 1.0f);
    float const u1 = std::clamp(1.0f - region.left + marginX, 0.0f, 1.0f);
    float const v0 = std::clamp(region.top - marginY, 0.0f, 1.0f);
    float const v1 = std::clamp(region.bottom + marginY, 0.0f, 1.0f);
    if (u1 - u0 > 0.98f && v1 - v0 > 0.98f) {
      continue;
    }
    view.area = glm::vec4(u0, v0, u1, v1);
    // The same rectangle in the mirrored camera's clip space (x to the right, y up: the rows of the picture go down), turned into what makes it the whole
    // of the clip space: the frustum of what is drawn is that.
    float const xl = 2.0f * u0 - 1.0f;
    float const xr = 2.0f * u1 - 1.0f;
    float const yb = 1.0f - 2.0f * v1;
    float const yt = 1.0f - 2.0f * v0;
    glm::mat4 narrow(1.0f);
    narrow[0][0] = 2.0f / (xr - xl);
    narrow[3][0] = -(xr + xl) / (xr - xl);
    narrow[1][1] = 2.0f / (yt - yb);
    narrow[3][1] = -(yt + yb) / (yt - yb);
    view.cullMatrix = narrow * view.proj * view.view;
  }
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
