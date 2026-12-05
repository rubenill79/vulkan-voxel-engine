#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Scene/SceneTypes.hpp"
#include "Universe/Bodies.hpp"

/**
 * @file
 * What the ring pass reads (Docs/adr/027-rings.md, sections C and D): the structure `rings.slang` reads by address, the push constants and the function that makes the first from a body's
 * place, its pole, the way to its star and its bands. **Lengths in the shader are in the body's radius**, and every difference of large numbers (the camera from the body, its height over
 * the ring plane) is made here in `double` and cast last, like the atmosphere's (ADR 020).
 */
namespace rings {

/** @brief The HDR format the pass reads and writes: the scene's (`scene::hdrFormat`, which the .cpp holds it to). */
inline constexpr vk::Format colourFormat = vk::Format::eR16G16B16A16Sfloat;

/** @brief The most bands one pass reads (a body's: `universe::maxRingBands`) and the most ringed bodies a frame draws. */
inline constexpr std::size_t maxBands = universe::maxRingBands;
inline constexpr std::size_t maxSystems = 4;

/** @brief How far from a ringed body, in its radii, a surface still takes the rings' shadow: past it the sun's rays are no longer the ones that pass the body (and its disk is not a point). */
inline constexpr float shadowReach = 100.0f;

/** @brief Read by the pass for one ringed body, by address. Only `vec4` members, like the atmosphere's. */
struct RingConstants {
  /** The view ray of a pixel is `rayX * ndc.x + rayY * ndc.y + rayZ`, in the root frame's axes, with `rayZ` a unit vector: its parameter is the distance forward. `rayX.w`: the near plane in metres. */
  glm::vec4 rayX;
  glm::vec4 rayY;
  glm::vec4 rayZ;
  /** `xyz`: the camera from the body's centre, in body radii; `w`: its height over the ring plane, `xyz . normal.xyz`, made in `double`. */
  glm::vec4 camera;
  /** `xyz`: the ring plane's unit normal (the body's north pole); `w`: 1 over the body's radius in metres. */
  glm::vec4 normal;
  /** `xyz`: a unit vector from the body toward its star; `w`: the size of its sine over the ring plane, `|xyz . normal.xyz|`. */
  glm::vec4 sun;
  /** `xyz`: what a white surface facing the star would show there, in the rings' hue (a band shows `I/F` times it); `w`: the number of bands. */
  glm::vec4 light;
  /** `xy`: two over the extent in pixels; `z`: `shadowReach`. */
  glm::vec4 pixel;
  /** `x`, `y`: the inner and outer radius in body radii; `z`: the optical depth; `w`: the albedo. */
  glm::vec4 bands[maxBands];
};
static_assert(sizeof(RingConstants) == 384);
static_assert(offsetof(RingConstants, camera) == 48 && offsetof(RingConstants, light) == 96 && offsetof(RingConstants, bands) == 128);

/** @brief The push constants (16 bytes of the 128 every pipeline layout has): the constants' address and the bindless slots of the image and the depth. */
struct RingPush {
  std::uint64_t constants = 0;
  std::uint32_t scene = 0;
  std::uint32_t depth = 0;
};
static_assert(sizeof(RingPush) == 16);

/** @brief What one ringed body's pass is made from. */
struct RingFrame {
  /** The camera, in the axes of its own frame. */
  scene::Camera camera;
  /** The turn of the camera's frame in the root's axes. */
  glm::dquat frameToRoot{1.0, 0.0, 0.0, 0.0};
  float aspect = 1.0f;
  vk::Extent2D extent{1, 1};
  /** From the camera to the body's centre, in the root's axes, metres. */
  glm::dvec3 offset{0.0};
  /** The body's radius in metres. */
  double radius = 1.0;
  /** The body's north pole and the way from the body to its star, in the root's axes (any length above 0). */
  glm::dvec3 pole{0.0, 0.0, 1.0};
  glm::dvec3 toStar{1.0, 0.0, 0.0};
  /** The sun's colour for this body as the lit geometry uses it, in the rings' hue. */
  glm::vec3 light{1.0f};
  /** The bands, at most `maxBands` (the rest are left out). */
  std::span<universe::RingBand const> bands;
};

/** @brief The constants of one ringed body in a frame. A body with no radius gives constants with no bands. */
RingConstants makeRingConstants(RingFrame const &frame);

} // namespace rings
