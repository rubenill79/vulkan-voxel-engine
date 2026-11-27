#pragma once

#include <optional>
#include <span>

#include <glm/glm.hpp>

#include "Atmosphere/AtmosphereTypes.hpp"
#include "SceneData.hpp"

/**
 * @file
 * What the scene gives the atmosphere each frame (Docs/adr/020-the-atmosphere.md, section E): the camera's height over the planet and the vertical at the camera, made in `double`
 * through the frame tree, and the sun's colour at the ground. Pure functions of the scene's numbers, so `--scene-check` holds them with no window and no GPU.
 */
namespace game {

/**
 * Past this distance from the planet's centre the camera is given no atmosphere: a `float` in the shader holds a position to about a metre only up to a few hundred million metres,
 * and at a billion the whole atmosphere is under a thousandth of a radian across (the Moon, at 3.8e8 m, sees the Earth's air as a ring of 1.0 degree): ADR 020's limit.
 */
inline constexpr double atmosphereMaxDistance = 1.0e9;

/**
 * @brief The frame the atmosphere passes are made from, or none: the planet has no air, or the camera is at the centre or past `atmosphereMaxDistance`.
 * The height is `|camera - centre| - radius` made in `double` (the camera's position and the planet's origin in the camera's frame, subtracted), held at 0 under the sphere, and the
 * vertical is that difference's direction; `sunDirection` and `sunColor` are the scene's own (a unit vector in the axes of the camera's frame and the colour the light on a surface is
 * made with), and the camera's axes are `camera.orientation`.
 */
std::optional<atmosphere::AtmosphereFrame> makeAtmosphereFrame(ResolvedPlanet const &planet, universe::FrameTree const &tree, std::span<universe::Pose const> locals,
                                                               scene::Camera const &camera, glm::vec3 const &sunDirection, glm::vec3 const &sunColor, float aspect);

/**
 * @brief The sun's colour for the light on the ground under the camera: `frame.sunColor` times the fraction of its light that reaches the sea level there, from the sun's height over the
 * vertical at the camera. White light at noon, orange at sunset and black when the planet is between the ground and the sun. **One colour for the whole scene** (the per-fragment version,
 * with the transmittance at each point, is a follow-up: a mountain at sunset and a far plain are lit with the camera's own sunset).
 */
glm::vec3 groundSunColor(atmosphere::AtmosphereFrame const &frame);

} // namespace game
