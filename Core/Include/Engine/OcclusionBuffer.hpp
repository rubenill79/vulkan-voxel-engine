#pragma once

#include <cstdint>
#include <span>
#include <vector>
#include <glm/glm.hpp>

/**
 * @brief A coarse picture of what a viewer saw a few frames ago: for each part of its picture, how far away the
 * farthest surface drawn there was. A box that lies behind nearer surfaces in every part of the picture it covers can't
 * be seen from there, so drawing what is in it is wasted work (a cave under the ground, whatever an opening doesn't
 * show).
 *
 * There are two kinds: the camera's (a perspective view, holding distances along the view direction in world units)
 * and the sun's (the orthographic view the shadow map is drawn with, holding depths from 0 to 1). A box that is hidden
 * from the sun adds nothing to the shadow map, so it needn't be drawn into it.
 *
 * The renderer makes them on the GPU (see OcclusionReducer) from the depth of a finished frame and hands each over when
 * that frame is done, a few frames later, together with the matrix it was drawn with; boxes are tested with that old
 * matrix, so the picture and the box always agree. What has moved into view since is not in it: a chunk that comes out
 * from behind something can take a few frames to be drawn.
 *
 * Every part of the picture holds the *farthest* value, so a box is only called hidden when everything drawn where it
 * is lies nearer than it does. Anything unclear (partly off the picture, near the camera) counts as visible.
 */
class OcclusionBuffer {
public:
  /** @brief Whose view the picture is of. */
  enum class Kind {
    /** @brief The camera's perspective view, drawn upside down as the scene is; the parts hold view distances. */
    Camera,
    /** @brief The sun's orthographic view, as the shadow map is drawn; the parts hold depths from 0 to 1. */
    Sun,
  };

  /**
   * @brief Create an empty picture.
   * @param kind Whose view it is of.
   * @param width How many parts it has across.
   * @param height How many parts it has down.
   */
  OcclusionBuffer(Kind kind, uint32_t width, uint32_t height);

  /**
   * @brief Get how many parts the picture has across.
   * @return The width.
   */
  uint32_t getWidth() const { return width; }

  /**
   * @brief Get how many parts the picture has down.
   * @return The height.
   */
  uint32_t getHeight() const { return height; }

  /**
   * @brief Replace the picture.
   * @param newViewProjection The projection times the view matrix of the frame it shows.
   * @param newDistances width * height values (view distances for a camera's picture, depths for the sun's), row by row
   * from the top left; anything of the wrong size is ignored.
   */
  void set(glm::mat4 const &newViewProjection, std::span<float const> newDistances);

  /**
   * @brief Check whether there is a picture yet.
   * @return True once the renderer has handed one over.
   */
  bool isValid() const { return valid; }

  /** @brief Forget the picture: nothing is culled by it until the next set() (when what feeds it is not drawn, what it shows is out of date). */
  void invalidate() { valid = false; }

  /**
   * @brief For a camera's picture: work out how much to widen the tests because the camera has moved since the picture
   * was taken. Some points in front of the camera are looked at now and in the picture's view, and the biggest shift on
   * the screen is the answer.
   * @param view The camera's view matrix now.
   * @param projection The camera's projection matrix now.
   * @return How many parts of the picture to widen a box by on every side (at least 1), for isOccluded(); or -1 if
   * there is no picture, or the camera has moved so much that nothing can be said, so nothing should be skipped.
   */
  int motion(glm::mat4 const &view, glm::mat4 const &projection) const;

  /**
   * @brief The same for the sun's picture, from the matrix the shadow map is being fitted with now.
   * @param sunViewProjection The sun's projection times view matrix now.
   * @return How many parts to widen a box by (at least 1), or -1 if there is no picture or the map has changed too much.
   */
  int sunMotion(glm::mat4 const &sunViewProjection) const;

  /**
   * @brief Check whether an axis-aligned box can't be seen, judging by the picture.
   * @param boxMin The box's minimum corner, in world coordinates.
   * @param boxMax The box's maximum corner.
   * @param margin How many parts of the picture to widen the box by on every side (see motion()).
   * @return True only if the box was hidden behind nearer surfaces in the frame the picture shows: every line of sight to
   * it (as far as the picture can tell) had something nearer than the box's nearest corner, or nearer than the plane of its
   * top face when the viewer was above it, which is how a cave under the ground is found hidden. False if there is no
   * picture, or the box touches the edge of it or the viewer, or anything could show it.
   */
  bool isOccluded(glm::vec3 const &boxMin, glm::vec3 const &boxMax, int margin = 1) const;

  /**
   * @brief Get one part of the picture (for showing it).
   * @param x The part's column, from 0 to getWidth() - 1.
   * @param y The part's row, from 0 to getHeight() - 1.
   * @return The farthest value drawn there.
   */
  float getDistance(uint32_t x, uint32_t y) const { return distances[y * width + x]; }

  /**
   * @brief What the picture is made of, for the test that the GPU makes of the same boxes (GpuDraws; it works the way isOccluded() does from these).
   * @return The values, and for a camera's picture the place it was taken from (isEyeKnown() says whether it could be worked out).
   */
  std::span<float const> getDistances() const { return distances; }
  glm::mat4 const &getViewProjection() const { return viewProjection; }
  glm::vec3 const &getDepthGradient() const { return depthGradient; }
  float getDepthPerUnit() const { return depthPerUnit; }
  glm::vec3 const &getEye() const { return eye; }
  bool isEyeKnown() const { return eyeKnown; }
  Kind getKind() const { return kind; }

private:
  Kind kind;
  uint32_t width;
  uint32_t height;
  glm::mat4 viewProjection{1.0f};
  // How the depth grows with the world position (the depth row of the matrix), and how much depth a world unit along it is:
  // for the sun's picture, along the sun's rays, to turn the margin in blocks into one in depth.
  glm::vec3 depthGradient{0.0f};
  float depthPerUnit = 0.0f;
  // For the camera's picture: where the camera was.
  glm::vec3 eye{0.0f};
  bool eyeKnown = false;
  std::vector<float> distances;
  bool valid = false;
};
