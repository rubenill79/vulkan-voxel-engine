#pragma once

#include <array>
#include <cstdint>

#include <glm/glm.hpp>

/**
 * @brief The most water surfaces (each at its own height) that get a reflection of the terrain in one frame; each costs a pass
 * that draws the world mirrored in the plane of the surface.
 */
constexpr int MAX_MIRRORS = 3;

/**
 * @brief The heights of the water surfaces that are in view, and how much water there is at each, for choosing which
 * surfaces to draw a reflection for. The world and the far terrain add what they draw (World::appendDrawItems(),
 * FarTerrain::appendDrawItems()).
 */
class WaterLevels {
public:
  /** @brief A height, and how much water is seen at it (in chunk-sized units of ground). */
  struct Level {
    float height = 0.0f;
    float weight = 0.0f;
  };

  /** @brief The most different heights that are kept. */
  static constexpr int CAPACITY = 16;

  /**
   * @brief Forget everything.
   */
  void clear() { count = 0; }

  /**
   * @brief Say that some water was seen. A height within a tenth of a block of one already there adds to it; if there is no
   * room for a new one, it replaces the least seen one, if it is seen more.
   * @param height The height of the water's surface, in blocks.
   * @param weight How much of it, in the same units as the others'.
   */
  void add(float height, float weight);

  /**
   * @brief Make the water at a height count for more (or less) than it was seen to be.
   * @param height The height; nothing happens if it isn't there.
   * @param factor What its weight is multiplied by.
   */
  void scale(float height, float factor);

  /** @brief Get how many heights there are. */
  int size() const { return count; }

  /** @brief Get one of the heights, from 0 to size() - 1 (in no particular order). */
  Level const &operator[](int index) const { return levels[static_cast<std::size_t>(index)]; }

private:
  std::array<Level, CAPACITY> levels{};
  int count = 0;
};

/**
 * @brief The camera that sees the world as its reflection in a horizontal surface: the real camera mirrored to the other
 * side of the surface's plane.
 *
 * Its view is the real view times the reflection, so that a point of the world above the plane is drawn where its mirror image
 * would appear. A reflection turns the triangles inside out, so the projection is also flipped along x (which turns them back
 * and leaves the culling of the pipelines as it is): the picture comes out mirrored left to right, and the water reads it at
 * one minus its own x.
 */
struct MirrorView {
  /** @brief The height of the plane, in blocks. */
  float height = 0.0f;
  /** @brief The real view matrix times the reflection. */
  glm::mat4 view{1.0f};
  /** @brief The real projection, flipped along x. */
  glm::mat4 proj{1.0f};
  /** @brief Where the mirrored camera is: the real one, on the other side of the plane. */
  glm::vec3 eye{0.0f};
  /**
   * @brief The part of the picture that anything reads, as fractions of it from the top left: (left, top, right, bottom). The water mirrors a part of
   * the picture that is its own place on the screen (turned left to right), so what is drawn outside the places that water is seen in is not
   * looked at. The whole picture, unless the water's places were found (see WaterScreen).
   */
  glm::vec4 area{0.0f, 0.0f, 1.0f, 1.0f};
  /**
   * @brief The matrix the world is culled for this mirror with: proj * view, narrowed to `area` by WaterScreen::apply() (a chunk or a tile outside it is
   * not drawn in the reflection).
   */
  glm::mat4 cullMatrix{1.0f};
};

/**
 * @brief Make the camera that sees the reflection in the horizontal plane at a height.
 * @param view The real camera's view matrix.
 * @param proj The real camera's projection matrix (Vulkan depth range, as glm makes with GLM_FORCE_DEPTH_ZERO_TO_ONE).
 * @param height The height of the plane.
 * @return The mirrored camera.
 */
MirrorView makeMirrorView(glm::mat4 const &view, glm::mat4 const &proj, float height);

/**
 * @brief Check whether a horizontal plane could be seen by a camera above it: the camera is over the plane, and the view
 * reaches down through it.
 * @param view The camera's view matrix.
 * @param proj The camera's projection matrix.
 * @param height The height of the plane.
 * @return True if some of what the camera sees is below the height, and the camera is above it.
 */
bool mirrorPlaneVisible(glm::mat4 const &view, glm::mat4 const &proj, float height);

/**
 * @brief Pick the surfaces to draw a reflection for: the ones with the most water in view, among those a camera could see.
 * @param levels The water that is in view.
 * @param view The camera's view matrix.
 * @param proj The camera's projection matrix.
 * @param maxCount The most to pick (at most MAX_MIRRORS).
 * @param heights Where to put the heights, the one with the most water first.
 * @return How many heights were put there.
 */
int chooseMirrorHeights(WaterLevels const &levels, glm::mat4 const &view, glm::mat4 const &proj, int maxCount,
                        std::array<float, MAX_MIRRORS> &heights);

/**
 * @brief What the world and the far terrain need to put the things that a reflection shows in a draw list: the mirrored
 * cameras (to see which things are in each), and where the fine detail is wanted.
 */
struct MirrorCulling {
  /** @brief How many mirrors there are (0: there is nothing to do). */
  int count = 0;
  /** @brief The mirrored cameras. */
  std::array<MirrorView, MAX_MIRRORS> views;
  /** @brief The point on the ground around which chunks are drawn in reflections (the far terrain covers the rest). */
  glm::vec2 center{0.0f};
  /** @brief How far from it, in blocks, chunks are drawn in reflections. */
  float radius = 0.0f;
};

/**
 * @brief What the water's reflections are for: where on the screen the water (and the ice) that each mirror's picture is read by is seen, so that the mirror
 * draws only that part of its picture. A water surface is told as a horizontal rectangle of the world at a height; the screen's rectangle that holds it is
 * worked out for the mirror whose plane it is at, and what a mirror draws is that rectangle (turned left to right, as the water reads it), widened by what a
 * ripple moves the reflection and the ice's blur look round. A surface that reaches behind the camera, or no surface at all, leaves the whole picture.
 */
class WaterScreen {
public:
  /**
   * @brief Start for a frame.
   * @param mirrors The frame's mirrors (their heights say which surfaces are theirs).
   * @param viewProjection The camera's projection times its view.
   */
  WaterScreen(MirrorCulling const &mirrors, glm::mat4 const &viewProjection);

  /**
   * @brief Say that there is a surface of water (or ice) at a height, as seen from the camera if it is in view.
   * @param height The surface's height, in blocks.
   * @param low The minimum x and y of the rectangle that the surface is in.
   * @param high The maximum.
   */
  void addSurface(float height, glm::vec2 low, glm::vec2 high);

  /**
   * @brief Give each mirror the part of its picture that the surfaces told read (MirrorView::area, and MirrorView::cullMatrix narrowed to it).
   * @param mirrors The mirrors to narrow.
   * @param marginX How much to widen it by on the left and the right, as a fraction of the picture's width.
   * @param marginY The same up and down.
   */
  void apply(MirrorCulling &mirrors, float marginX, float marginY) const;

  /**
   * @brief Whether every mirror is already known to need all of its picture (a surface that reaches behind the camera, or surfaces that cover the whole
   * screen): further surfaces change nothing, so the search for them can stop.
   * @return True if so.
   */
  bool isWhole() const {
    for (int i = 0; i < count; ++i) {
      Region const &region = regions[static_cast<std::size_t>(i)];
      if (!region.whole && !(region.found && region.left <= 0.0f && region.right >= 1.0f && region.top <= 0.0f && region.bottom >= 1.0f)) {
        return false;
      }
    }
    return true;
  }

  /**
   * @brief Say what was found for a mirror, for a debug line: whether any surface was on the screen, whether one could not be put on it (so the whole picture
   * is drawn), and the rectangle of the screen, as fractions from the top left (left, top, right, bottom).
   * @param mirror The mirror's number.
   * @param found Whether a surface was on the screen.
   * @param whole Whether one reached behind the camera.
   * @return The rectangle.
   */
  glm::vec4 describe(int mirror, bool &found, bool &whole) const {
    Region const &region = regions[static_cast<std::size_t>(mirror)];
    found = region.found;
    whole = region.whole;
    return glm::vec4(region.left, region.top, region.right, region.bottom);
  }

private:
  struct Region {
    float left = 1.0f;
    float right = 0.0f;
    float top = 1.0f;
    float bottom = 0.0f;
    bool found = false;
    bool whole = false; // a surface that can't be put on the screen: all of it
  };
  std::array<float, MAX_MIRRORS> heights{};
  int count = 0;
  glm::mat4 viewProjection;
  std::array<Region, MAX_MIRRORS> regions;
};
