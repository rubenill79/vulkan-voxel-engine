#pragma once

#include <cstdint>
#include <span>
#include <vector>
#include <glm/glm.hpp>

/**
 * @brief A coarse picture of what the camera saw a few frames ago: for each part of the screen, how far away the
 * farthest surface drawn there was. A box that lies behind nearer surfaces in every part of the screen it covers can't
 * be seen, so drawing what is in it is wasted work (a cave under the ground, whatever an opening doesn't show).
 *
 * The renderer makes it on the GPU (see OcclusionReducer) from the depth buffer of a finished frame and hands it over
 * when that frame is done, a few frames later, together with the camera it was drawn with; boxes are tested with that
 * old camera, so the picture and the box always agree. What the camera has moved to see since is not in it: a chunk
 * that comes out from behind something can take a few frames to be drawn.
 *
 * Every part of the picture holds the *farthest* distance, so a box is only called hidden when everything drawn where it
 * is lies nearer than it does. Anything unclear (partly off the picture, near the camera) counts as visible.
 */
class OcclusionBuffer {
public:
  /** @brief How many parts the picture has across the screen. */
  static constexpr uint32_t WIDTH = 256;
  /** @brief How many parts the picture has down the screen. */
  static constexpr uint32_t HEIGHT = 144;

  /**
   * @brief Replace the picture.
   * @param newViewProjection The projection times the view matrix of the frame it shows.
   * @param newDistances WIDTH * HEIGHT distances along the view direction (world units), row by row from the top left;
   * anything of the wrong size is ignored.
   */
  void set(glm::mat4 const &newViewProjection, std::span<float const> newDistances);

  /**
   * @brief Check whether there is a picture yet.
   * @return True once the renderer has handed one over.
   */
  bool isValid() const { return valid; }

  /**
   * @brief Work out how much to widen the tests because the camera has moved since the picture was taken: some points
   * in front of the camera are looked at now and in the picture's view, and the biggest shift on the screen is the answer.
   * @param view The camera's view matrix now.
   * @param projection The camera's projection matrix now.
   * @return How many parts of the picture to widen a box by on every side (at least 1), for isOccluded(); or -1 if
   * there is no picture, or the camera has moved so much that nothing can be said, so nothing should be skipped.
   */
  int motion(glm::mat4 const &view, glm::mat4 const &projection) const;

  /**
   * @brief Check whether an axis-aligned box can't be seen, judging by the picture.
   * @param boxMin The box's minimum corner, in world coordinates.
   * @param boxMax The box's maximum corner.
   * @param margin How many parts of the picture to widen the box by on every side (see motion()).
   * @return True only if the box was hidden behind nearer surfaces in the frame the picture shows. False if there is no
   * picture, or the box touches the edge of it or the camera, or anything could show it.
   */
  bool isOccluded(glm::vec3 const &boxMin, glm::vec3 const &boxMax, int margin = 1) const;

  /**
   * @brief Get one part of the picture (for showing it).
   * @param x The part's column, from 0 to WIDTH - 1.
   * @param y The part's row, from 0 (the top) to HEIGHT - 1.
   * @return The farthest distance drawn there, in world units.
   */
  float getDistance(uint32_t x, uint32_t y) const { return distances[y * WIDTH + x]; }

private:
  glm::mat4 viewProjection{1.0f};
  std::vector<float> distances;
  bool valid = false;
};
