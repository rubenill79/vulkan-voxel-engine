#pragma once

#include <optional>
#include <span>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Atmosphere/Atmosphere.hpp"
#include "Exposure/Exposure.hpp"
#include "SceneData.hpp"
#include "Stars/StarTypes.hpp"

/**
 * @file
 * What the scene gives the stars and the exposure each frame (Docs/adr/021-stars-and-the-night-sky.md, section E): where the camera is in the root frame's axes (the stars' own), the
 * planet under it, the sun's direction there, and the light the camera stands in. Pure functions of the scene's numbers, so `--scene-check` holds them with no window and no GPU.
 */
namespace game {

/** @brief The seconds an exposure takes to fall (the view got brighter: fast, as the eye's does) and to rise (the view got darker: slow). */
inline constexpr double exposureFallSeconds = 1.5;
inline constexpr double exposureRiseSeconds = 6.0;

/** @brief Where the camera is, in the root frame's axes (the stars' own). All of it made in `double` through the frame tree. */
struct SkyPlace {
  /** The turn that takes a vector in the axes of the camera's frame to the root's. */
  glm::dquat frameToRoot{1.0, 0.0, 0.0, 0.0};
  /** A unit vector toward the sun in the root's axes. */
  glm::dvec3 sun{0.0, 1.0, 0.0};
  /** True when the scene has a planet and the camera is not at its centre. */
  bool hasPlanet = false;
  /** True when the planet is within `atmosphereMaxDistance` of the camera: past it the planet is a dot, the vertical means nothing and the light is the sun's. */
  bool inReach = false;
  double planetRadius = 0.0;
  double distance = 0.0;
  /** The camera's height over the sphere, held at 0 under it. */
  double height = 0.0;
  /** The vertical at the camera in the root's axes, a unit vector: (0, 1, 0) when there is no planet. */
  glm::dvec3 up{0.0, 1.0, 0.0};
};

/** @brief The place of `camera` among the stars: the turn of its frame in the root's, the planet's centre seen from it and the sun's direction (`sunDirection` is in the camera's frame's axes). */
SkyPlace makeSkyPlace(std::optional<ResolvedPlanet> const &planet, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera,
                      glm::vec3 const &sunDirection);

/** @brief The star pass's frame: the camera, the frame's turn, the planet that hides what is under its horizon, and `sunColor`, the scene's sun as the lit geometry has it, pre-exposed. */
stars::StarFrame makeStarFrame(SkyPlace const &place, ResolvedStars const &sky, scene::Camera const &camera, float aspect, vk::Extent2D extent, glm::vec3 const &sunColor);

/** @brief The steps of a frame's light measurement: 2.3% from the 256-step answer in the day and 0.7% in a twilight, 10 ms on a job (`LightQuery::steps`). */
inline constexpr std::uint32_t lightMeterSteps = 12;

/**
 * @brief What the light meter is asked at a place: the planet's air (or none), its radius, the camera's height, the vertical and the sun. Nothing for a place with no planet or one out of reach
 * (the planet is a dot, the light is the sun's and the ratio is 1). `air` is the planet's atmosphere or none (an airless body, or the player has turned it off).
 */
std::optional<exposure::LightQuery> lightQueryOf(SkyPlace const &place, std::optional<atmosphere::AtmosphereDesc> const &air, std::uint32_t steps = lightMeterSteps);

/** @brief The light the camera stands in: the ratio to the noon's (1 with no planet, or one that is out of reach) and the exposure that follows from it, at most `maxExposure`. */
struct SkyLight {
  double ratio = 1.0;
  double exposure = 1.0;
};

/** @brief `exposure::lightRatio` of the camera's place (made here, at once, in the time a query takes: a check's, not a frame's: a frame asks the `LightMeter`), and the exposure for it. */
SkyLight skyLight(SkyPlace const &place, std::optional<atmosphere::AtmosphereDesc> const &air, double maxExposure, std::uint32_t steps = lightMeterSteps);

} // namespace game
