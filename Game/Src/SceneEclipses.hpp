#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "Atmosphere/Atmosphere.hpp"
#include "Atmosphere/AtmosphereTypes.hpp"
#include "Scene/SceneTypes.hpp"
#include "SceneBodies.hpp"
#include "SceneData.hpp"

/**
 * @file
 * Who shadows whom in a scene with a system (Docs/adr/028-eclipses.md, sections B to D): the spheres of the frame (the star and the bodies that may cover it, from the camera), the mask of each
 * draw that one may shadow, the planet's air's, and how much of the camera's light is left. Pure functions of the scene's numbers, so `--scene-check` holds them with no window and no GPU.
 */
namespace game {

/** @brief The radius of the circle of a camera's surroundings in air, in e-folding lengths of the air's Rayleigh scattering in green (ADR 028, section D): 221 km for the Earth's. */
inline constexpr double surroundingScales = 3.0;

struct SceneShadows {
  /** The star and the spheres that may shadow something, from the camera in the axes of its frame: what the frame's constants and the air's are given. */
  scene::EclipseSpheres spheres;
  /** The system's body in each place of `spheres.occluders` that is taken, in order. */
  std::vector<std::size_t> slots;
  /** The mask of each object of the world, in the world's order; empty for a world with no system. */
  std::vector<std::uint32_t> objects;
  /** The masks of the planet entry's tiles and chunks, and of its air. */
  std::uint32_t ground = 0;
  std::uint32_t air = 0;
  /** What is visible of the star at the camera past the bodies, and what the camera's light (its exposure and the ambient light) is multiplied by: the same, or more in air (section D). */
  double atCamera = 1.0;
  double cameraFactor = 1.0;

  /** @brief The mask of the object in place `index`; 0 for one there is none for. */
  std::uint32_t maskOf(std::size_t index) const noexcept { return index < objects.size() ? objects[index] : 0u; }
};

/**
 * @brief The shadows of one frame. A body whose centre is inside the planet entry's sphere **is** that planet. What may shadow what: every body but the star and itself, a proxy; every body but
 * the star and the planet, the planet's ground (up to its highest height), its air (`air`, the atmosphere that is drawn, or none) and an object that is no body (a ball of its `scale`). A
 * proxy of a body drawn as a point (in `views`, `viewBodies` of the same world) and the planet's ground and air when its body is one get no mask. The spheres get their places as they are
 * first named, the ground's first, then the air's, then the objects'; past `scene::maxOccluders` a sphere is left out.
 *
 * The camera: the star past every body, but for the planet while the camera is within `atmosphereMaxDistance` of its centre (there the light the exposure follows has the planet's night in
 * it, ADR 021); for a camera in the air (under `air->height` over the sphere) the factor is the larger of that and the mean on the circle of its surroundings.
 */
SceneShadows sceneShadows(World const &world, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, std::span<BodyView const> views,
                          std::optional<atmosphere::AtmosphereDesc> const &air);

/** @brief The air's frame in a world with a system: its spheres and mask, and no disk of the sun's of its own (the star is a body, and is drawn). A world with no system leaves it as it is. */
void shadowAir(atmosphere::AtmosphereFrame &frame, World const &world, SceneShadows const &shadows);

} // namespace game
