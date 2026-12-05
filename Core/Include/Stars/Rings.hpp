#pragma once

#include "Stars/BodyLight.hpp"
#include "Universe/Bodies.hpp"

/**
 * @file
 * The light of a body's rings (Docs/adr/027-rings.md, section B): each band of `universe::RingBand` a thin slab that scatters the sun's light once. A band's `albedo` is the brightness of an
 * opaque band with the sun and the viewer equally high over the ring plane. Brightness is `I/F`, a fraction of a white surface facing the sun: what the engine multiplies a sun colour by.
 *
 * **Not deterministic code** (ADR 002 does not apply: numbers made for a picture and compared by tolerance). `rings.slang` has the same formulas.
 */
namespace stars {

/**
 * @brief The `I/F` of a band. `mu` and `mu0` are the sines of the elevations of the viewer and of the sun over the ring plane (above 0 to 1), `litSide` whether both are on one side of it.
 *
 * - The lit side: `2 A mu0 / (mu + mu0) (1 - exp(-tau (1/mu + 1/mu0)))`.
 * - The other: `2 A mu0 / (mu0 - mu) (exp(-tau / mu0) - exp(-tau / mu))`, `2 A (tau / mu) exp(-tau / mu)` where `mu0 = mu`.
 *
 * 0 for a band with no depth or no albedo, and for a viewer or a sun in the plane.
 */
double ringReflectance(double albedo, double opticalDepth, double mu, double mu0, bool litSide) noexcept;

/** @brief What of the light from behind comes through a band along a line whose elevation over the plane has the sine `mu`: `exp(-tau / mu)`; 1 for no depth, else 0 for a line in the plane. */
double ringTransmission(double opticalDepth, double mu) noexcept;

/**
 * @brief The factor on the light of a body's rings for the opposition surge of its formula: the ring light that the body's photometry has at the geometry (what it adds to the light of the
 * globe) over the same without the surge term. 1 at a phase angle whose segment has no ring terms or past the last segment, for a body with no photometry, and where the formula's tilt is
 * nothing (the rings edge on, or seen from their other side).
 */
double ringSurge(universe::BodyInfo const &body, BodyGeometry const &geometry) noexcept;

} // namespace stars
