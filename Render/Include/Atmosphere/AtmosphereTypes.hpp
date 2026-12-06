#pragma once

#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Atmosphere/Atmosphere.hpp"
#include "Scene/SceneTypes.hpp"

/**
 * @file
 * What the atmosphere passes read (Docs/adr/020-the-atmosphere.md, section D): the structures `atmosphere.slang` reads by address and the push constants, and the function that
 * makes the first from the model's description, the camera and the sun. **The camera's height over the planet is a `double` made by the caller, and so is every direction that
 * depends on the planet's place** (the vertical at the camera, the sun, the camera's axes): a float is made last, here, like `FrameTree::relative` does for a position.
 */
namespace atmosphere {

/** @brief The format of the two tables and of the composite's output (the scene's HDR format: `scene::hdrFormat`, which the .cpp holds it to). */
inline constexpr vk::Format colourFormat = vk::Format::eR16G16B16A16Sfloat;

/** @brief The most spheres that can shadow the air in a frame (Docs/adr/028-eclipses.md). */
inline constexpr std::size_t maxAirOccluders = 4;

/** @brief Read once per frame by the three passes, by address. Only `vec4` members, like `scene::FrameConstants`: the shader's layout and this one agree with no padding to reason about. */
struct AtmosphereConstants {
  /** `xyz`: Rayleigh's scattering per metre at the surface; `w`: its scale height in metres. */
  glm::vec4 rayleigh;
  /** `xyz`: Mie's scattering per metre; `w`: its scale height. */
  glm::vec4 mieScattering;
  /** `xyz`: Mie's absorption per metre; `w`: Henyey-Greenstein's `g`. */
  glm::vec4 mieAbsorption;
  /** `xyz`: the ozone's absorption per metre at its densest; `w`: the height of the layer's middle. */
  glm::vec4 ozone;
  /** `x`: the planet's radius; `y`: the top's; `z`: the camera's height over the surface; `w`: the ozone layer's half-width. */
  glm::vec4 shape;
  /** `xyz`: the ground's albedo. */
  glm::vec4 albedo;
  /** `xyz`: a unit vector toward the sun, in the axes of the camera's frame; `w`: its angular radius, 0 for no disk over the sky. */
  glm::vec4 sun;
  /** `xyz`: the sun's illuminance, pi times the scene's sun colour; `w`: 1 when the multiple scattering is added. */
  glm::vec4 sunLight;
  /** `xyz`: the unit vector from the planet's centre to the camera, in the same axes; `w`: the cosine to it of the ray that just touches the planet (negative, `-sqrt(h (2 R + h)) / (R + h)`). */
  glm::vec4 up;
  /** The view ray of a pixel is `rayX * ndc.x + rayY * ndc.y + rayZ`, in the same axes; `rayX.w` is the near plane. */
  glm::vec4 rayX;
  glm::vec4 rayY;
  glm::vec4 rayZ;
  /** The star and the spheres that can shadow the air (ADR 028): `xyz` the middle from the camera in the axes of its frame, `w` the radius, metres; the first sphere with no radius ends the list. */
  glm::vec4 star;
  glm::vec4 occluders[maxAirOccluders];
};
static_assert(sizeof(AtmosphereConstants) == 272);
static_assert(offsetof(AtmosphereConstants, shape) == 64 && offsetof(AtmosphereConstants, sun) == 96 && offsetof(AtmosphereConstants, up) == 128 &&
              offsetof(AtmosphereConstants, rayZ) == 176 && offsetof(AtmosphereConstants, star) == 192 && offsetof(AtmosphereConstants, occluders) == 208);

/** @brief The push constants of the three passes (32 bytes of the 128 every pipeline layout has): the constants' address and the bindless slots of what the pass reads. */
struct AtmospherePush {
  std::uint64_t constants = 0;
  std::uint32_t transmittance = 0;
  std::uint32_t multiScatter = 0;
  std::uint32_t scene = 0;
  std::uint32_t depth = 0;
  /** `rhi::SamplerKind` of the tables' lookups (linear, clamped). */
  std::uint32_t sampler = 0;
  std::uint32_t padding = 0;
};
static_assert(sizeof(AtmospherePush) == 32);

/** @brief What one frame's atmosphere is made from. Directions are in the axes of the camera's frame, as the scene's sun is. */
struct AtmosphereFrame {
  AtmosphereDesc desc;
  /** The planet's radius in metres: the radius the model's surface is at. */
  double planetRadius = 6371000.0;
  /** The camera's height over that sphere, in metres, made in `double`. A camera under it is taken to be on it. */
  double cameraHeight = 0.0;
  scene::Camera camera;
  float aspect = 1.0f;
  /** A unit vector toward the sun. */
  glm::vec3 sunDirection{0.0f, 1.0f, 0.0f};
  /** The scene's sun colour (`scene::Sun::color`): the light on a surface is `color * N.L`, so the illuminance is pi times it. */
  glm::vec3 sunColor{1.0f};
  /** The unit vector from the planet's centre to the camera, made in `double` and cast last. */
  glm::dvec3 up{0.0, 1.0, 0.0};
  bool multipleScattering = true;
  /** The scene's spheres and which of them can shadow this air: bit `i` is `eclipse.occluders[i]`; only the first `maxAirOccluders` named are taken. */
  scene::EclipseSpheres eclipse;
  std::uint32_t occluders = 0;
  /** Whether the composite draws the sun's disk of the description over the sky: not in a scene where the star is a body of its own. */
  bool sunDisk = true;
};

/** @brief The constants of a frame: the coefficients per metre, the camera's axes with the field of view and the y flip applied, the planet's horizon as a cosine made in `double`. */
AtmosphereConstants makeAtmosphereConstants(AtmosphereFrame const &frame);

} // namespace atmosphere
