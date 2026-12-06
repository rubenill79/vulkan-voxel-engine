#pragma once

#include <cstdint>
#include <span>

#include <glm/glm.hpp>

/**
 * @file
 * What a sphere takes of a star's light (Docs/adr/028-eclipses.md): the star and the sphere seen from a point are two flat disks of their angular radii, and what the sphere covers of the star's
 * disk is the area of their overlap, over the star's. The star's disk is uniform. The scene's and the atmosphere's shaders have the same formula in single precision, and the tests hold them to
 * this one. Pure.
 *
 * **Not deterministic code** (ADR 002 does not apply: the numbers are made for a picture and compared by tolerance): it uses the C library's `asin` and `atan2`.
 */
namespace stars {

/** @brief A sphere: its centre in metres, in any axes, and its radius. */
struct Ball {
  glm::dvec3 centre{0.0};
  double radius = 0.0;
};

/**
 * @brief The fraction, 0 to 1, of a disk of angular radius `starRadius` that a disk of angular radius `occluderRadius` covers when their middles are `separation` apart (radians, taken
 * flat). Written so that neither a small disk behind a large one nor two nearly equal ones loses digits.
 */
double coveredFraction(double starRadius, double occluderRadius, double separation) noexcept;

/**
 * @brief What is visible of `star` from `point` past `occluders`, 0 to 1: the product of `1 - coveredFraction` over those whose middle is nearer than the star's (one occluder is exact; two that
 * cover the same part make it darker than it is). A point inside an occluder sees it half the sky wide.
 */
double visibleFraction(glm::dvec3 const &point, Ball const &star, std::span<Ball const> occluders) noexcept;

/**
 * @brief Whether `occluder` could cover any of `star` as seen from some point of the ball `target`: never `false` where `visibleFraction` of one of its points is under 1. (A ray from a point of the
 * ball that meets both spheres is, from the ball's middle, a ray that meets both spheres grown by the ball's radius.)
 */
bool mayEclipse(Ball const &target, Ball const &star, Ball const &occluder) noexcept;

/** @brief The samples of a disk that `litDiskVisible` takes by default. */
inline constexpr std::uint32_t litDiskSamples = 256;

/**
 * @brief What is visible of `star` on average over the surface of `target` that `observer` sees lit: points spread evenly over the disk the observer sees (taken from far off), each weighted
 * by Lambert's cosine to the star. The factor on the light of a body drawn as a point. Where the observer sees nothing lit, what is visible from the body's middle.
 */
double litDiskVisible(Ball const &target, glm::dvec3 const &observer, Ball const &star, std::span<Ball const> occluders, std::uint32_t samples = litDiskSamples) noexcept;

/** @brief The points of the circle that `surroundingVisible` takes. */
inline constexpr std::uint32_t surroundingPoints = 8;

/**
 * @brief The mean of `visibleFraction` at `surroundingPoints` points of a circle of radius `reach` around `point`, in the plane across `up`: how much of the star the air around a camera
 * sees. At `point` itself when `reach` is not above 0 or `up` has no direction.
 */
double surroundingVisible(glm::dvec3 const &point, glm::dvec3 const &up, double reach, Ball const &star, std::span<Ball const> occluders) noexcept;

} // namespace stars
