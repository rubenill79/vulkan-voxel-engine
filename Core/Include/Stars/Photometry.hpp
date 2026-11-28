#pragma once

#include <glm/glm.hpp>

/**
 * @file
 * What a star's magnitude and colour index mean in the engine's units (Docs/adr/021-stars-and-the-night-sky.md, section B). Pure.
 *
 * **Not deterministic code** (ADR 002 does not apply: these numbers are made for a picture and compared by tolerance): the magnitude uses the C library's `pow`.
 */
namespace stars {

/** @brief The sun's apparent visual magnitude, the zero of the engine's light: a star's illuminance is the sun's times `irradianceRatio(magnitude)`. */
inline constexpr double sunMagnitude = -26.74;

/** @brief `10^(-0.4 (magnitude - sunMagnitude))`: the illuminance a star gives, relative to the sun's (Sirius, -1.46, is 7.7e-11). A magnitude is a logarithmic scale of 5 steps for 100. */
double irradianceRatio(double magnitude) noexcept;

/** @brief The inverse: the magnitude of a star with that fraction of the sun's illuminance (the fraction must be positive). */
double magnitudeOfRatio(double ratio) noexcept;

/**
 * @brief The colour of a star of colour index `bv` (B-V), as linear sRGB with a luminance of 1, so that the magnitude alone says how bright it is.
 *
 * The temperature comes from the index by Ballesteros's fit (`4600 (1 / (0.92 bv + 1.7) + 1 / (0.92 bv + 0.62))` kelvin), clamped to 1,700 to 25,000 K; the chromaticity of a black body
 * at that temperature is Kim et al.'s cubic spline, taken to XYZ with Y = 1 and to linear sRGB (D65); a component below zero (a saturated red or blue outside the display's gamut) is
 * set to 0 and the result is scaled to a luminance of 1. Exact operations only.
 */
glm::vec3 colourOfIndex(float bv) noexcept;

/** @brief The temperature in kelvin that `colourOfIndex` takes from a colour index, before its clamp (Ballesteros's fit). */
double temperatureOfIndex(double bv) noexcept;

} // namespace stars
