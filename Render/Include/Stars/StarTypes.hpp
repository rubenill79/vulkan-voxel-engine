#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Scene/ScenePass.hpp"
#include "Scene/SceneTypes.hpp"
#include "Stars/Catalogue.hpp"

/**
 * @file
 * What the star pass reads (Docs/adr/021-stars-and-the-night-sky.md, sections B and C): the structures `stars.slang` reads by address, the push constants, the conversion of a
 * catalogue into the GPU's form and the function that makes a frame's constants. **Every direction that depends on where the camera and the planet are is made in `double` by the
 * caller or here, and a float is made last**, as the atmosphere's are (ADR 020).
 */
namespace stars {

/** @brief The HDR format the stars are added to: the scene's (`scene::hdrFormat`, which the .cpp holds it to). */
inline constexpr vk::Format colourFormat = vk::Format::eR16G16B16A16Sfloat;

/** @brief The star as the shader reads it: 32 bytes. */
struct GpuStar {
  /** `xyz`: a unit direction in the root frame's axes; `w`: the magnitude (not read by the shader: it is for a debugger and for the limit). */
  glm::vec4 direction;
  /** `xyz`: the colour (luminance 1) times the star's illuminance as a fraction of the sun's; `w`: unused. */
  glm::vec4 light;
};
static_assert(sizeof(GpuStar) == 32);

/** @brief The stars of a catalogue in the GPU's form, in the catalogue's order. The light is `colourOfIndex(bv) * irradianceRatio(m)`, made in `double` and cast once. */
std::vector<GpuStar> makeGpuStars(Catalogue const &catalogue);

/** @brief Read once per frame by the pass, by address. Only `vec4` members, like the atmosphere's. */
struct StarConstants {
  /** `xyz`: the camera's right axis in the root frame's axes; `w`: `1 / (tan(fov / 2) * aspect)`. */
  glm::vec4 viewX;
  /** `xyz`: the camera's up axis in the same axes; `w`: `1 / tan(fov / 2)`. */
  glm::vec4 viewY;
  /** `xyz`: the direction the camera looks along, in the same axes. */
  glm::vec4 viewZ;
  /** `xyz`: the sun's illuminance (pi times the scene's sun colour, pre-exposed); `w`: 1 over the solid angle of a pixel at the middle of the view. */
  glm::vec4 light;
  /** `x`: the point-spread function's sigma in pixels; `y`: the half size of a star's quad in pixels; `z`: the cosine to the vertical of the ray that just touches the planet (below it a star is hidden), -2 for no planet. */
  glm::vec4 shape;
  /** `xyz`: the unit vector from the planet's centre to the camera, in the root's axes. */
  glm::vec4 up;
  /** `xy`: two over the extent in pixels (the size of a pixel in clip space); `zw`: the extent. */
  glm::vec4 pixel;
};
static_assert(sizeof(StarConstants) == 112);
static_assert(offsetof(StarConstants, light) == 48 && offsetof(StarConstants, shape) == 64 && offsetof(StarConstants, pixel) == 96);

/** @brief The push constants (16 bytes of the 128 every pipeline layout has): the constants' address and the stars'. */
struct StarPush {
  std::uint64_t constants = 0;
  std::uint64_t stars = 0;
};
static_assert(sizeof(StarPush) == 16);

/** @brief What one frame's stars are made from. */
struct StarFrame {
  /** The camera, in the axes of its own frame. */
  scene::Camera camera;
  /** The turn of the camera's frame in the root's axes: a vector in the frame's axes times this is in the root's (the stars are fixed in the root's). */
  glm::dquat frameToRoot{1.0, 0.0, 0.0, 0.0};
  float aspect = 1.0f;
  vk::Extent2D extent{1, 1};
  /** The planet under the camera: its radius (0 for none: no star is hidden by it), the camera's height over it and the vertical, a unit vector in the root's axes. */
  double planetRadius = 0.0;
  double cameraHeight = 0.0;
  glm::dvec3 up{0.0, 1.0, 0.0};
  /** The scene's sun colour as the lit geometry uses it, pre-exposed: the sun's illuminance is pi times it. */
  glm::vec3 sunColor{1.0f};
  /** The width of a star's point-spread function in pixels, standard deviation. */
  float psfSigma = 0.75f;
};

/** @brief The constants of a frame: the camera's axes in the root's axes, the field of view and the pixel's solid angle, the planet's horizon as a cosine made in `double`. */
StarConstants makeStarConstants(StarFrame const &frame);

/** @brief The solid angle of a pixel at the middle of a view of `verticalFov` radians over `height` pixels, in steradians. */
double pixelSolidAngle(double verticalFov, std::uint32_t height) noexcept;

} // namespace stars
