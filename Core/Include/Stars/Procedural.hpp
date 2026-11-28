#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <glm/glm.hpp>

#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Stars/Catalogue.hpp"

/**
 * @file
 * A made sky (Docs/adr/021-stars-and-the-night-sky.md, section A): the stars of a body that has no catalogue, from a handful of numbers, **a deterministic function of them** (the engine's
 * counter-based random numbers and exact operations only, so the same sky on every machine and at any thread count). A different seed and band is how an alien world gets its own.
 */
namespace stars {

/** @brief The numbers of a made sky. A described struct, in the scene file's `stars` entry. */
struct ProceduralSky {
  std::uint64_t seed = 1;
  /** How many stars to make, from 0 to `maxStars`. */
  std::uint32_t count = 30000;
  /** The magnitudes of the brightest and the faintest star: the counts between them follow `slope`. */
  float brightest = -1.0f;
  float faintest = 8.0f;
  /** The log10 of the count per magnitude (0.5 is a factor of 3.16 a magnitude: between a uniform density's 3.98 and the Milky Way's 2.5, the real sky's), from 0.1 to 1. */
  float slope = 0.5f;
  /** The share of the stars in a band around a great circle (a galaxy's disc seen from inside), 0 to 1; the rest are spread evenly over the sphere. */
  float band = 0.6f;
  /** The band's pole, a direction (not necessarily a unit vector): the default is the Milky Way's, in the equatorial axes of J2000. */
  glm::vec3 bandPole{-0.8676f, -0.1984f, 0.4560f};
  /** The band's width as the standard deviation of a star's latitude from the circle, degrees, 1 to 60. */
  float bandWidth = 12.0f;
  /** The colour indices: normal with this mean and spread (the real sky's are about 0.6 and 0.45), limited to -0.3 to 2. */
  float colourMean = 0.6f;
  float colourSpread = 0.45f;

  bool operator==(ProceduralSky const &) const = default;
};
ENGINE_TYPE(ProceduralSky, "stars.ProceduralSky", 1, ENGINE_FIELD(seed), ENGINE_FIELD(count), ENGINE_FIELD(brightest).unit("mag"), ENGINE_FIELD(faintest).unit("mag"),
            ENGINE_FIELD(slope).range(0.1, 1.0), ENGINE_FIELD(band).range(0.0, 1.0), ENGINE_FIELD(bandPole), ENGINE_FIELD(bandWidth).range(1.0, 60.0).unit("deg"),
            ENGINE_FIELD(colourMean), ENGINE_FIELD(colourSpread).range(0.0, 2.0))

/**
 * @brief What is wrong with a made sky, in one sentence that names the field, or nothing: a count over `maxStars`, magnitudes that are not finite or outside the cooked form's range or
 * whose brightest is not brighter than its faintest, a slope outside 0.1 to 1, a band share outside 0 to 1, a pole that is not a finite non-zero vector, a width outside 1 to 60 degrees,
 * a colour that is not finite, a spread outside 0 to 2.
 */
std::optional<std::string> checkProceduralSky(ProceduralSky const &sky);

/** @brief The stars of `sky`, in the catalogue's order. The numbers must have passed `checkProceduralSky` (a sky that did not is empty and an `ENGINE_CHECK` says so). */
Catalogue generateSky(ProceduralSky const &sky);

} // namespace stars
