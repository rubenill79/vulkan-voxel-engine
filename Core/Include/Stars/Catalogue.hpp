#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

/**
 * @file
 * A sky as data (Docs/adr/021-stars-and-the-night-sky.md, section A): the stars as unit directions in the root frame's axes, with their apparent visual magnitude and their colour
 * index, **sorted brightest first** so that "the stars brighter than a limit" is a prefix. Pure: no graphics, no jobs.
 *
 * The axes are the equatorial ones of the epoch J2000 (+z toward the celestial north pole, +x toward the vernal equinox), which is what a catalogue's right ascension and declination
 * mean; the scene's frame tree takes them as its root's.
 */
namespace stars {

/** @brief One star. At the distances of a sky it has no parallax: a direction, a brightness and a colour are all it is. */
struct Star {
  /** A unit vector in the root frame's axes. */
  glm::vec3 direction{0.0f, 0.0f, 1.0f};
  /** The apparent visual magnitude: the sun's is -26.74, Sirius's -1.46, the faintest a naked eye sees about 6.5. A smaller number is brighter. */
  float magnitude = 0.0f;
  /** B-V: -0.3 for a blue star, 0.65 for the sun, 1.8 for a red giant. */
  float colourIndex = 0.65f;

  bool operator==(Star const &) const = default;
};

/** @brief The stars of a sky, brightest first (`sortCatalogue` makes it so). */
struct Catalogue {
  std::vector<Star> stars;
};

/** @brief The most stars a catalogue may hold: a file of this many is 64 MiB cooked, and it is far more than a sky shows. */
inline constexpr std::uint32_t maxStars = 4'000'000;

/** @brief The faintest and the brightest magnitudes the cooked form holds (`-8` to `24` in steps of 1/2000). */
inline constexpr float minMagnitude = -8.0f;
inline constexpr float maxMagnitude = 24.0f;
/** @brief The colour indices the cooked form holds (`-2` to `4.5` in steps of 1/10000). */
inline constexpr float minColourIndex = -2.0f;
inline constexpr float maxColourIndex = 4.5f;

/**
 * @brief Whether `a` comes before `b`: the brighter first, and between equal magnitudes the direction's components by their bits, so that the order is total and the same on every
 * machine whatever order the stars were found in.
 */
bool brighterFirst(Star const &a, Star const &b) noexcept;

/** @brief Put the stars in the catalogue's order (`brighterFirst`). Stable, and a catalogue that has it already is not changed. */
void sortCatalogue(Catalogue &catalogue);

/** @brief Whether the stars are in the catalogue's order. */
bool isSorted(Catalogue const &catalogue) noexcept;

/**
 * @brief How many stars are as bright as `limit` or brighter (a magnitude at most `limit`): the length of the prefix to draw. The catalogue must be sorted. A limit below every star is 0 and
 * a NaN is 0.
 */
std::size_t countBrighterThan(Catalogue const &catalogue, float limit) noexcept;

/**
 * @brief The unit direction of a right ascension (in hours, 0 to 24) and a declination (in degrees, -90 to 90): `(cos dec cos ra, cos dec sin ra, sin dec)`. Made in `double` with the
 * engine's own sine and cosine, so the same on every machine, and cast once.
 */
glm::vec3 directionOfEquatorial(double rightAscensionHours, double declinationDegrees) noexcept;

/** @brief The direction of a right ascension and a declination in radians, as above. */
glm::vec3 directionOfRadians(double rightAscension, double declination) noexcept;

} // namespace stars
