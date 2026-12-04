#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "SceneData.hpp"
#include "SceneStars.hpp"
#include "Stars/StarTypes.hpp"

/**
 * @file
 * The bodies of a scene's system as the camera sees them (Docs/adr/024-bodies-as-points-of-light.md, sections C and D): how big each one is on the screen, how bright it is, whether it is
 * small enough to be a point of light instead of its sphere or its tiles, and whether the planet under the camera hides it. Pure functions of the scene's numbers, so `--scene-check`
 * holds them with no window and no GPU.
 */
namespace game {

/** @brief A body smaller than this many pixels across at the middle of the view is drawn as a point of light and not as its sphere (or, for the planet entry's body, its tiles). */
inline constexpr double bodyPointPixels = 2.0;

/** @brief The width of a body's point in pixels (standard deviation) in a scene with no `stars` entry; with one, the stars' own. */
inline constexpr float bodyPointSigma = 0.75f;

struct BodyView {
  /** The index into the system's bodies. */
  std::size_t body = 0;
  /** From the camera to the body's centre, in the root frame's axes, metres. */
  glm::dvec3 offset{0.0};
  double distance = 0.0;
  /** The body's apparent diameter in pixels at the middle of the view; infinite with the camera inside it. */
  double pixels = std::numeric_limits<double>::infinity();
  /** Smaller than `bodyPointPixels`: a point of light. */
  bool point = false;
  /** Behind the planet under the camera (never the planet itself: a body whose centre is inside its sphere): a point there is not drawn. */
  bool hidden = false;
  /** The illuminance at the camera as a fraction of the Sun's at 1 AU, and the apparent magnitude of it. */
  double ratio = 0.0;
  double magnitude = std::numeric_limits<double>::infinity();
};

/**
 * @brief Whether the sphere of `radius` around `centre` (the camera is the origin) stands between the camera and a point `distance` away along the unit vector `toward`: the ray goes under
 * the sphere's horizon and the point is farther than where the ray first meets it. A camera under the sphere is taken to be on it (a valley under the reference radius).
 */
bool hiddenBySphere(glm::dvec3 const &centre, double radius, glm::dvec3 const &toward, double distance) noexcept;

/** @brief Every body of the world's system seen from `camera` on a view `viewHeight` pixels high, in the system's order; none for a world with no system. */
std::vector<BodyView> viewBodies(World const &world, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, std::uint32_t viewHeight);

/** @brief Whether the body of `index` is drawn as a point in `views` (and so its sphere or tiles are not). */
bool drawnAsPoint(std::span<BodyView const> views, std::size_t index) noexcept;

/** @brief The colour of a body's light: white for a star, the body's colour scaled to a luminance of 1 for the rest (white if it is black). */
glm::dvec3 bodyPointColour(universe::BodyInfo const &body) noexcept;

/** @brief The points to draw: the bodies that are points, are not hidden and give light, each with its direction in the root's axes, its magnitude and its light. */
std::vector<stars::GpuStar> bodyPoints(universe::BuiltSystem const &system, std::span<BodyView const> views);

/** @brief The star pass's frame for the points: the camera among the stars, no planet (the points hide behind it by `hidden`, not by the shader's horizon), the width and the sun's colour. */
stars::StarFrame makeBodyFrame(SkyPlace const &place, float psfSigma, scene::Camera const &camera, float aspect, vk::Extent2D extent, glm::vec3 const &sunColor);

} // namespace game
