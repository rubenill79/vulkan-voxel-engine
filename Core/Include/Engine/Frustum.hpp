#pragma once

#include <array>
#include <glm/glm.hpp>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

/**
 * @brief The six planes bounding what a camera can see, used to skip things that are off screen.
 */
class Frustum {
public:
  /**
   * @brief Build the frustum from a camera's combined matrix.
   * @param viewProjection The projection matrix times the view matrix, using Vulkan's 0..1 clip depth
   * (GLM_FORCE_DEPTH_ZERO_TO_ONE), as the engine's cameras produce.
   */
  explicit Frustum(glm::mat4 const &viewProjection);

  /**
   * @brief Build the frustum from its planes.
   * @param planes The planes, each (a, b, c, d) with a*x + b*y + c*z + d >= 0 for points on the inside and (a, b, c) normalized.
   */
  explicit Frustum(std::array<glm::vec4, 6> const &planes);

  /**
   * @brief Get a frustum that holds this one and more: every plane moved out by a distance.
   * @param margin How far, in world units.
   * @return The larger frustum. A frustum that is turned a little, or moved a little, from this one is inside it as far as 'margin' divided by the angle.
   */
  Frustum widened(float margin) const;

  /**
   * @brief Check whether another frustum, as far as a distance from its eye, is inside this one (exactly: the pyramid it makes up to that distance has its
   * corners inside every plane of this one, so all of it is).
   * @param other The other frustum (a perspective one: its side planes meet at the eye).
   * @param range How far from the other's eye it matters (a frustum's far plane may be a lot farther than what there is to see).
   * @return True if everything of the other that is within the range is inside this one.
   */
  bool contains(Frustum const &other, float range) const;

  /**
   * @brief Check whether an axis-aligned box could be at least partly on screen.
   *
   * Conservative: a box that straddles a plane counts as visible, so nothing that is on screen is ever
   * skipped, though a box near a frustum corner can be kept when it is actually just outside.
   * @param min The box's minimum corner, in world space.
   * @param max The box's maximum corner, in world space.
   * @return False only if the box is entirely outside the frustum.
   *
   * It is asked millions of times a second (every chunk, for the camera, the sun and each reflection), so it is inline and tests four
   * planes at a time. It works out, for each plane, the same numbers in the same order as testing one plane after another would.
   */
  bool intersectsBox(glm::vec3 const &min, glm::vec3 const &max) const {
#if defined(__SSE2__)
    __m128 const lowX = _mm_set1_ps(min.x);
    __m128 const lowY = _mm_set1_ps(min.y);
    __m128 const lowZ = _mm_set1_ps(min.z);
    __m128 const highX = _mm_set1_ps(max.x);
    __m128 const highY = _mm_set1_ps(max.y);
    __m128 const highZ = _mm_set1_ps(max.z);
    __m128 const zero = _mm_setzero_ps();
    for (int group = 0; group < 2; ++group) {
      __m128 const a = _mm_load_ps(&normalX[group * 4]);
      __m128 const b = _mm_load_ps(&normalY[group * 4]);
      __m128 const c = _mm_load_ps(&normalZ[group * 4]);
      __m128 const d = _mm_load_ps(&offset[group * 4]);
      // The box corner furthest along each plane's normal: the high corner where the normal's component is not negative.
      __m128 const maskX = _mm_cmpge_ps(a, zero);
      __m128 const maskY = _mm_cmpge_ps(b, zero);
      __m128 const maskZ = _mm_cmpge_ps(c, zero);
      __m128 const cornerX = _mm_or_ps(_mm_and_ps(maskX, highX), _mm_andnot_ps(maskX, lowX));
      __m128 const cornerY = _mm_or_ps(_mm_and_ps(maskY, highY), _mm_andnot_ps(maskY, lowY));
      __m128 const cornerZ = _mm_or_ps(_mm_and_ps(maskZ, highZ), _mm_andnot_ps(maskZ, lowZ));
      __m128 const distance = _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(a, cornerX), _mm_mul_ps(b, cornerY)), _mm_mul_ps(c, cornerZ)), d);
      // If even that corner is behind the plane, the whole box is.
      if (_mm_movemask_ps(_mm_cmplt_ps(distance, zero)) != 0) {
        return false;
      }
    }
    return true;
#else
    for (glm::vec4 const &plane : planes) {
      glm::vec3 const corner(plane.x >= 0.0f ? max.x : min.x, plane.y >= 0.0f ? max.y : min.y, plane.z >= 0.0f ? max.z : min.z);
      if (glm::dot(glm::vec3(plane), corner) + plane.w < 0.0f) {
        return false;
      }
    }
    return true;
#endif
  }

  /**
   * @brief Get the six bounding planes.
   * @return The planes (left, right, bottom, top, near, far), each (a, b, c, d) with a*x + b*y + c*z + d >= 0
   * for points on the inside and (a, b, c) normalized.
   */
  std::array<glm::vec4, 6> const &getPlanes() const { return planes; }

private:
  // Each plane is (a, b, c, d) with a*x + b*y + c*z + d >= 0 for points on the inside, and (a, b, c)
  // normalized.
  std::array<glm::vec4, 6> planes;
  // The same planes, a component at a time, for testing four at once (the two spare slots are a plane that every point is inside of).
  alignas(16) std::array<float, 8> normalX{};
  alignas(16) std::array<float, 8> normalY{};
  alignas(16) std::array<float, 8> normalZ{};
  alignas(16) std::array<float, 8> offset{};
};
