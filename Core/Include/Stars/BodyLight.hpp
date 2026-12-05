#pragma once

#include <optional>

#include <glm/glm.hpp>

#include "Universe/Bodies.hpp"

/**
 * @file
 * How bright a body of a system is from somewhere, as a fraction of the Sun's illuminance at 1 AU: the unit of the stars' light (Docs/adr/024-bodies-as-points-of-light.md, sections A and B).
 * A body's brightness is its document's (`universe::BodyPhotometry`, an almanac's formulas) or, without one, a Lambert sphere's; a star's is its luminosity. Pure.
 *
 * **Not deterministic code** (ADR 002 does not apply: the numbers are made for a picture and compared by tolerance): it uses the C library's `pow`, `exp`, `log10` and `atan2`.
 */
namespace stars {

/** @brief The Sun's nominal luminosity, W (IAU 2015). */
inline constexpr double solarLuminosity = 3.828e26;

/** @brief Where a body is seen from and lit from. */
struct BodyGeometry {
  /** The body's centre to the star's, metres. */
  double starDistance = 0.0;
  /** The body's centre to the observer, metres. */
  double observerDistance = 0.0;
  /** The angle at the body between the directions to the star and to the observer, radians, 0 (full) to pi (new). */
  double phaseAngle = 0.0;
  /** The latitudes of the directions to the star and to the observer over the body's equator, radians; 0 without a pole. */
  double starLatitude = 0.0;
  double observerLatitude = 0.0;
};

/** @brief The geometry from the vectors from the body to the star and to the observer (metres, any axes) and the body's pole, a unit vector in the same axes. A zero vector gives 0 for its angles. */
BodyGeometry bodyGeometry(glm::dvec3 const &toStar, glm::dvec3 const &toObserver, std::optional<glm::dvec3> const &pole) noexcept;

/** @brief A Lambert sphere's phase function, `(sin a + (pi - a) cos a) / pi`: 1 at 0, 1/pi at a quarter, 0 at pi; `a` is held to 0 to pi. */
double lambertPhase(double phaseAngle) noexcept;

/**
 * @brief The illuminance `body` gives at the observer, as a fraction of the Sun's at 1 AU (`irradianceRatio` of its apparent magnitude), under a star of `starLuminosity` watts.
 *
 * - A star: `(L / L_sun) (AU / d)^2` of its own luminosity (`starLuminosity` is not read).
 * - A body with photometry: the magnitude `V = V1(a) + 5 log10(r d / AU^2)` from the segment of the phase angle (with its flux polynomial, its rings' term for the rings' tilt, and the
 *   latitude slope), times `starLuminosity / L_sun`; beyond the last segment's `upTo`, the value there times the Lambert sphere's phase function over its value there.
 * - A body without: a Lambert sphere of geometric albedo two thirds of the Bond albedo, `p phase (R / d)^2 (AU / r)^2`, times `starLuminosity / L_sun`.
 *
 * 0 for a distance that is not above zero (of the observer, and of the star for what is not one), and for a flux polynomial that is not above zero.
 */
double bodyIrradianceRatio(universe::BodyInfo const &body, double starLuminosity, BodyGeometry const &geometry) noexcept;

/** @brief The apparent visual magnitude of the same, `magnitudeOfRatio`; infinity when the body gives no light. */
double bodyMagnitude(universe::BodyInfo const &body, double starLuminosity, BodyGeometry const &geometry) noexcept;

/** @brief The light a star of `luminosity` watts gives at `distance` metres from its centre, as a fraction of the Sun's at 1 AU: `(L / L_sun) (AU / d)^2`; 0 for a distance that is not above zero. */
double sunlightAt(double luminosity, double distance) noexcept;

/**
 * @brief The geometric albedo of a planet or a moon (Docs/adr/025-bodies-lit-as-they-are.md, section D): its brightness at full phase, with its equator edge on to the star and the observer
 * (so no tilt of rings and no latitude), over that of a white disk of its size, read from its photometry as `bodyIrradianceRatio` reads it; two thirds of the Bond albedo for a body with
 * none. 0 for a star and for a body with no size.
 */
double geometricAlbedo(universe::BodyInfo const &body) noexcept;

/** @brief The reflectance of a Lambert sphere with that geometric albedo, `1.5 p`: what a body's proxy reflects, so that it and its point are one brightness at full phase. */
double lambertReflectance(universe::BodyInfo const &body) noexcept;

/** @brief The most `phaseFactor` is: a Lambert sphere's light goes to nothing at new phase while some formulas do not. */
inline constexpr double maxPhaseFactor = 100.0;

/**
 * @brief The factor on the sunlight of a body's proxy that gives its whole disk the light of the body's point away from full phase (Docs/adr/026-a-spheres-phase-curve.md): the light of
 * the body's **globe** (no rings) by its own formula, at the geometry's phase angle and latitudes, over the light of a Lambert sphere of its geometric albedo at that angle. The distances
 * of the geometry are not read. At most `maxPhaseFactor`; 0 where the formula gives no light; 1 for a star and for a body with no photometry, which is a Lambert sphere.
 */
double phaseFactor(universe::BodyInfo const &body, BodyGeometry const &geometry) noexcept;

} // namespace stars
