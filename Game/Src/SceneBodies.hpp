#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Rings/RingTypes.hpp"
#include "Scene/SceneTypes.hpp"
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
  /** The unit vector from the body to the system's star, in the axes of the camera's frame; zero for the star itself. */
  glm::vec3 toStar{0.0f};
  /** The star's light at the body's centre, as a fraction of the Sun's at 1 AU (ADR 025); 0 for the star itself. */
  double sunlight = 0.0;
  /** The factor on the sunlight of the body's proxy that gives its disk the light of its point as seen from here (ADR 026, `stars::phaseFactor`); 1 for the star. */
  double phaseFactor = 1.0;
  double distance = 0.0;
  /** The body's apparent diameter in pixels at the middle of the view; infinite with the camera inside it. */
  double pixels = std::numeric_limits<double>::infinity();
  /** Smaller than `bodyPointPixels`: a point of light. */
  bool point = false;
  /** Behind the planet under the camera (never the planet itself: a body whose centre is inside its sphere): a point there is not drawn. */
  bool hidden = false;
  /** The illuminance at the camera as a fraction of the Sun's at 1 AU, and the apparent magnitude of it, after what other bodies cover of the star on it (ADR 028). */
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

/** @brief The system's star's light at the camera, as a fraction of the Sun's at 1 AU, a camera inside the star counting as on its surface; 1 for a world with no system. */
double sunlightAtCamera(World const &world, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera);

/**
 * @brief How a body's proxy is lit (ADR 025 and 026). A planet's or a moon's: from its own direction to the star, by `sunBeforeAir` (the frame's pre-exposed sun before the camera's air,
 * which its sunlight has not crossed) times the body's phase factor as seen from the camera, times its sunlight over the camera's (`cameraSunlight`), and by no ambient light. A star's:
 * by nothing but itself, the radiance of its surface `sunBeforeAir (L / L_sun) (AU / R)^2 / cameraSunlight`, held to what the HDR image takes (`scene::maxSceneRadiance`).
 */
scene::DrawLight bodyProxyLight(universe::BuiltSystem const &system, BodyView const &view, double cameraSunlight, glm::vec3 const &sunBeforeAir);

/** @brief How the tiles and chunks of the planet entry's body are lit: the frame's own sun and ambient (it is under the camera, in the same air), from the body's direction, times its sunlight over the camera's. */
scene::DrawLight bodyGroundLight(BodyView const &view, double cameraSunlight);

/** @brief The light of an object's draws: its body's (`bodyProxyLight`) for a body's proxy, the frame's for everything else. `views` are `viewBodies` of the same world. */
scene::DrawLight objectLight(World const &world, std::span<BodyView const> views, ResolvedObject const &object, double cameraSunlight, glm::vec3 const &sunBeforeAir);

/** @brief The light of the planet entry's tiles and chunks: its body's (`bodyGroundLight`), the frame's for a world with no planet entry or one that names no body. */
scene::DrawLight planetLight(World const &world, std::span<BodyView const> views, double cameraSunlight);

/** @brief Whether the body of `index` is drawn as a point in `views` (and so its sphere or tiles are not). */
bool drawnAsPoint(std::span<BodyView const> views, std::size_t index) noexcept;

/** @brief The colour of a body's light: white for a star, the body's colour scaled to a luminance of 1 for the rest (white if it is black). */
glm::dvec3 bodyPointColour(universe::BodyInfo const &body) noexcept;

/**
 * @brief The rings to draw (ADR 027): one for each body of `views` that has rings and is not a point, the farthest first and, past `rings::maxSystems`, only the nearest. A ring is lit as its
 * body's proxy is (from the body's direction to the star, by `sunBeforeAir` times its sunlight over the camera's), in the hue of the body's colour, times its formula's opposition surge as
 * seen from the camera (`stars::ringSurge`). `frameToRoot` is the turn of the camera's frame in the root's axes. The bands are the system's: what is returned lasts as long as it does.
 */
std::vector<rings::RingFrame> bodyRings(universe::BuiltSystem const &system, std::span<BodyView const> views, double cameraSunlight, glm::vec3 const &sunBeforeAir, glm::dquat const &frameToRoot,
                                        scene::Camera const &camera, float aspect, vk::Extent2D extent);

/** @brief The points to draw: the bodies that are points, are not hidden and give light, each with its direction in the root's axes, its magnitude and its light. */
std::vector<stars::GpuStar> bodyPoints(universe::BuiltSystem const &system, std::span<BodyView const> views);

/** @brief The star pass's frame for the points: the camera among the stars, no planet (the points hide behind it by `hidden`, not by the shader's horizon), the width and the sun's colour. */
stars::StarFrame makeBodyFrame(SkyPlace const &place, float psfSigma, scene::Camera const &camera, float aspect, vk::Extent2D extent, glm::vec3 const &sunColor);

} // namespace game
