#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <glm/glm.hpp>

#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"

/**
 * @file
 * The atmosphere of a body (Docs/adr/020-the-atmosphere.md): the numbers that describe one, the profiles and geometry that every method of drawing it shares, the mappings of the two
 * tables the sky is made from, and **the reference**: the same light computed by direct numerical integration, with no table, that the tests hold the shader to. Pure: no graphics, no jobs.
 *
 * **Not deterministic code** (ADR 002 does not apply: nothing here is saved, hashed or compared bit for bit between machines): it uses the C library's `exp` and `sqrt`. What a picture
 * may differ by is a tolerance of the tests, not a rule.
 *
 * Conventions: lengths in metres, coefficients per metre (the description's are per megametre, the unit a table of an atmosphere is written in), `r` the distance from the planet's
 * centre, `mu` the cosine of the angle between a ray and the vertical at its point, a "sun" an unit vector toward it, and every radiance **per unit of sun illuminance**: the caller
 * multiplies by the illuminance, so one light has one unit. The vertical of the reference's own frame is +Y and the observer is at `(0, R + height, 0)`.
 */
namespace atmosphere {

/** @brief One atmosphere: a layer of gas and aerosols around a sphere. The units are the ones its tables are published in (per megametre, metres, radians). */
struct AtmosphereDesc {
  /** The top of the atmosphere over the surface, metres. */
  double height = 60000.0;
  /** Rayleigh (the molecules): scattering per megametre at the surface, rgb, and the height over which the density falls by `e`. The Earth's: 5.802, 13.558, 33.1 and 8 km. */
  glm::dvec3 rayleighScattering{5.802, 13.558, 33.1};
  double rayleighScaleHeight = 8000.0;
  /** Mie (the aerosols): scattering and absorption per megametre at the surface, the scale height and Henyey-Greenstein's `g` (0 isotropic, toward 1 forward). The Earth's: 3.996, 4.4, 1.2 km and 0.8. */
  glm::dvec3 mieScattering{3.996, 3.996, 3.996};
  glm::dvec3 mieAbsorption{4.4, 4.4, 4.4};
  double mieScaleHeight = 1200.0;
  double mieAnisotropy = 0.8;
  /** The ozone layer: absorption per megametre at its densest, and the layer, a tent of height `ozoneCenter` and half-width `ozoneHalfWidth` (25 km and 15 km on the Earth). */
  glm::dvec3 ozoneAbsorption{0.650, 1.881, 0.085};
  double ozoneCenter = 25000.0;
  double ozoneHalfWidth = 15000.0;
  /** The colour of the ground that the light bounces off for the multiple-scattering table, 0 to 1 each. */
  glm::vec3 groundAlbedo{0.3f};
  /** The sun's angular radius in radians (0.004675 from the Earth). */
  double sunAngularRadius = 0.004675;

  bool operator==(AtmosphereDesc const &) const = default;
};
ENGINE_TYPE(AtmosphereDesc, "atmosphere.Atmosphere", 1, ENGINE_FIELD(height).unit("m"), ENGINE_FIELD(rayleighScattering).unit("1/Mm"), ENGINE_FIELD(rayleighScaleHeight).unit("m"),
            ENGINE_FIELD(mieScattering).unit("1/Mm"), ENGINE_FIELD(mieAbsorption).unit("1/Mm"), ENGINE_FIELD(mieScaleHeight).unit("m"), ENGINE_FIELD(mieAnisotropy).range(-0.999, 0.999),
            ENGINE_FIELD(ozoneAbsorption).unit("1/Mm"), ENGINE_FIELD(ozoneCenter).unit("m"), ENGINE_FIELD(ozoneHalfWidth).unit("m"), ENGINE_FIELD(groundAlbedo).color(),
            ENGINE_FIELD(sunAngularRadius).unit("rad"))

/** @brief The Earth's atmosphere as Hillaire's 2020 paper tabulates it (Rayleigh and Mie scattering, Mie absorption, ozone): the description's own defaults. */
AtmosphereDesc earthAtmosphere();

/**
 * @brief What is wrong with an atmosphere around a planet of `planetRadius` metres, in one sentence naming the field, or nothing: a height that is not from 1 m to half the radius, a scale
 * height under a metre or not finite, a coefficient that is negative, not finite or over 10,000 per megametre (a fog an inch deep), `|g|` of 0.999 or more, an ozone layer whose width is
 * not positive, an albedo outside 0 to 1, a sun whose radius is not above 0 and at most half a radian.
 */
std::optional<std::string> checkAtmosphere(AtmosphereDesc const &desc, double planetRadius);

/** @brief The two radii every geometric function needs: the planet's and the top of the atmosphere's, in metres from the centre. */
struct Shell {
  double radius = 6371000.0;
  double top = 6431000.0;
  /** The distance from the surface to the horizon of a point on the top: `sqrt(top^2 - radius^2)`, the range of the transmittance table's `v`. */
  double horizon() const noexcept;
};
Shell shellOf(AtmosphereDesc const &desc, double planetRadius) noexcept;

// ---- Profiles ----

/** @brief The three dimensionless density profiles at a height over the surface: 1 at the surface for the first two and 1 at the ozone layer's middle for the third. A height under the surface is taken as 0. */
struct Densities {
  double rayleigh = 0.0;
  double mie = 0.0;
  double ozone = 0.0;
};
Densities densitiesAt(AtmosphereDesc const &desc, double height) noexcept;

/** @brief The scattering coefficients at a height, per metre: Rayleigh's and Mie's apart (their phase functions differ). */
struct Scattering {
  glm::dvec3 rayleigh{0.0};
  glm::dvec3 mie{0.0};
};
Scattering scatteringAt(AtmosphereDesc const &desc, double height) noexcept;

/** @brief The extinction (scattering and absorption) at a height, per metre, rgb. */
glm::dvec3 extinctionAt(AtmosphereDesc const &desc, double height) noexcept;

/** @brief Rayleigh's phase function, `3 (1 + cos^2) / (16 pi)`: per steradian, integrating to 1 over the sphere. */
double rayleighPhase(double cosTheta) noexcept;
/** @brief The Cornette-Shanks form of Henyey-Greenstein's phase function with anisotropy `g`: per steradian, integrating to 1 over the sphere. */
double miePhase(double g, double cosTheta) noexcept;

// ---- Geometry: a ray is its point's `r` and `mu`, the cosine of its angle with the vertical ----

/** @brief The distance along the ray from `(r, mu)` to where it leaves the sphere of radius `shell.top`: 0 when `r` is at or past it and the ray goes out, and for a ray from outside that never meets it, a negative number. */
double distanceToTop(Shell const &shell, double r, double mu) noexcept;
/** @brief Whether the ray from `(r, mu)` meets the planet (`mu` below 0 and the closest approach `r sqrt(1 - mu^2)` under the radius). */
bool hitsPlanet(Shell const &shell, double r, double mu) noexcept;
/** @brief The distance to the planet's surface, or a negative number when the ray misses it. */
double distanceToPlanet(Shell const &shell, double r, double mu) noexcept;

// ---- The two tables ----

inline constexpr std::uint32_t transmittanceWidth = 256;
inline constexpr std::uint32_t transmittanceHeight = 64;
inline constexpr std::uint32_t multiScatterSize = 32;
/** @brief The steps of a transmittance table's texel, of the multiple-scattering table's directions and of its march: the shader's, so that the reference can match it. */
inline constexpr std::uint32_t transmittanceSteps = 40;
inline constexpr std::uint32_t multiScatterDirections = 64;
inline constexpr std::uint32_t multiScatterSteps = 20;
/**
 * @brief The composite's march: one step for each `metresPerSkyStep` of path, at least `minSkySteps` and at most `maxSkySteps`, so that a surface a kilometre off costs 4 steps and a
 * ray through the whole air 16. ADR 020's Result has the error of seven views against the reference at 32, 24, 16, 12 and 8 steps at most (2.6%, 2.6%, 2.6%, 4.1% and 7.8%, apart from
 * one limb pixel at 1e9 m) and the cost at 2560 x 1440 (+2.7 ms for the composite at 32 steps, +1.3 at 16).
 */
inline constexpr std::uint32_t minSkySteps = 4;
inline constexpr std::uint32_t maxSkySteps = 16;
inline constexpr double metresPerSkyStep = 2500.0;

/** @brief A point of the transmittance table's domain. */
struct RayState {
  double r = 0.0;
  double mu = 0.0;
};

/**
 * @brief Where `T(r, mu)` is in the transmittance table, as texture coordinates from 0 to 1 (half-texel offsets included: `0.5 / n + x (1 - 1 / n)`): Bruneton's (2017) parametrisation,
 * `v` from the distance to the horizon `rho = sqrt(r^2 - R^2)` over the shell's, `u` from the distance `d` to the top, `(d - d_min) / (d_max - d_min)`. `r` is held to the shell and `mu` to -1 to 1.
 */
glm::dvec2 transmittanceUv(Shell const &shell, double r, double mu) noexcept;
/** @brief The inverse: the ray state at the centre of a texel's coordinates `uv`, with the half-texel offsets undone. */
RayState transmittanceFromUv(Shell const &shell, glm::dvec2 uv) noexcept;

/** @brief Where the multiple-scattering table keeps the value for the sun's cosine to the vertical `sunMu` at radius `r`: `x = (1 + sunMu) / 2`, `y = (r - R) / (top - R)`, with the same half-texel offsets. */
glm::dvec2 multiScatterUv(Shell const &shell, double r, double sunMu) noexcept;
RayState multiScatterFromUv(Shell const &shell, glm::dvec2 uv) noexcept;

// ---- The reference: the same light by direct integration, with no table ----

/** @brief The transmittance from `(r, mu)` to the top of the atmosphere along the ray, by `steps` midpoint steps of the extinction (the table's texels are 40; the reference uses 256). rgb, 0 to 1. */
glm::dvec3 transmittanceToTop(AtmosphereDesc const &desc, Shell const &shell, double r, double mu, std::uint32_t steps = 256);

/** @brief The transmittance along `length` metres of the ray from `(r, mu)`. */
glm::dvec3 transmittanceAlong(AtmosphereDesc const &desc, Shell const &shell, double r, double mu, double length, std::uint32_t steps = 256);

/**
 * @brief The fraction of the sun's light that reaches a point at `r` whose sun has cosine `sunMu` to the vertical: `transmittanceToTop(r, sunMu)`, or 0 where the planet is between the point and
 * the sun. Per unit of illuminance; the light on a surface there is `illuminance * this * N.L`.
 */
glm::dvec3 sunLightAt(AtmosphereDesc const &desc, Shell const &shell, double r, double sunMu, std::uint32_t steps = 256);

/**
 * @brief **Psi**, the multiple-scattering table's value at `(r, sunMu)` by direct evaluation: for `multiScatterDirections` directions of the golden-spiral sample of the sphere, march
 * `multiScatterSteps` steps along each to the top or the ground, sum the sun's light single-scattered isotropically (`L_2`) and the fraction of a step's scattering that scatters again
 * (`f_ms`); `Psi = mean(L_2) / (1 - mean(f_ms))`, the sum of all orders after the first as a geometric series. The light that every point adds is `Psi * sigma_s`.
 */
glm::dvec3 multipleScatteringAt(AtmosphereDesc const &desc, Shell const &shell, double r, double sunMu, std::uint32_t steps = multiScatterSteps);

/** @brief The golden-spiral sample of the sphere that the multiple-scattering table's directions are (`k` from 0 to `multiScatterDirections - 1`), +Y the vertical. Unit vectors. */
glm::dvec3 multiScatterDirection(std::uint32_t k) noexcept;

/** @brief A view ray's question: where the observer is, where it looks, where the sun is, and how far the path goes. */
struct SkyQuery {
  /** The observer's height over the surface. */
  double height = 0.0;
  /** Unit vectors in the reference's frame (+Y the vertical at the observer). */
  glm::dvec3 view{0.0, 1.0, 0.0};
  glm::dvec3 sun{0.0, 1.0, 0.0};
  /** The end of the path, metres from the observer (a surface that was drawn there); empty is the top of the atmosphere, or the planet when the ray meets it. */
  std::optional<double> distance;
  std::uint32_t steps = 256;
  bool multipleScattering = true;
  /**
   * What is visible of the sun, 0 to 1, from a point of the path given from the observer in the same frame (an eclipse: Docs/adr/028-eclipses.md); it scales the light scattered at the point,
   * once and many times over. Empty: all of it.
   */
  std::function<double(glm::dvec3 const &fromObserver)> visible;
};

/** @brief What a view ray sees through the air, per unit of sun illuminance: the light scattered into the ray (`inScattered`) and the transmittance of the path (`transmittance`). */
struct Sky {
  glm::dvec3 inScattered{0.0};
  glm::dvec3 transmittance{1.0};
};
Sky skyReference(AtmosphereDesc const &desc, Shell const &shell, SkyQuery const &query);

} // namespace atmosphere
