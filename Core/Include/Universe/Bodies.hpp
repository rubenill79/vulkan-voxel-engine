#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Atmosphere/Atmosphere.hpp"
#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Universe/FrameData.hpp"

/**
 * @file
 * A star system as data (Docs/adr/022-bodies-as-data.md): a list of bodies by name, each with the numbers its source publishes (a radius, a gravitational parameter, Kepler elements
 * at the epoch, the IAU's pole and prime meridian, an air), and `buildSystem`, which checks the list and makes the **frame entries** that a `FrameTree` is built from (`FrameData.hpp`)
 * and the table of what follows from the numbers (`BodyPhysics.hpp`). The units are the ones a source writes: metres, seconds, **degrees**, m^3/s^2.
 *
 * **The clock's zero is the epoch** (J2000.0, JD 2451545.0 TT, for the real solar system): the elements' mean anomalies and the prime meridians' angles are taken there. **The root
 * frame's axes are the ICRF's** (the equatorial J2000 axes, in which `Stars/` gives its directions). **Orbits are in the system's reference plane**: the published elements of the planets
 * and of the Moon are in the ecliptic, so a plane frame `<root>.plane` (a fixed turn of the root) is the parent of the root's children, and every orbit frame below it has its axes.
 */
namespace universe {

enum class BodyKind : std::uint8_t { Star, Planet, Moon };
ENGINE_ENUM(BodyKind, "universe.BodyKind", ENGINE_ENUMERATOR(Star), ENGINE_ENUMERATOR(Planet), ENGINE_ENUMERATOR(Moon))

/** @brief Kepler elements at the epoch in the system's reference plane: metres, degrees, seconds. */
struct BodyOrbit {
  double semiMajorAxis = 1.495978707e11;
  /** From 0 to 0.99, the limit of the solver's eight steps (ADR 008). */
  double eccentricity = 0.0;
  double inclination = 0.0;
  double longitudeOfAscendingNode = 0.0;
  double argumentOfPeriapsis = 0.0;
  double meanAnomalyAtEpoch = 0.0;
  /** One revolution; **0 derives it** from Kepler's third law with the parent's gravitational parameter and the body's own. A given period that differs from the derived by more than 1% is a warning. */
  double periodSeconds = 0.0;
  /**
   * How the elements above change with the clock, per Julian century and linear (ADR 023): all zero is a fixed orbit. With a rate for the argument of periapsis, `periodSeconds`
   * is the **anomalistic** period (the one of the mean anomaly), which Kepler's third law does not give: a derived period with such a rate is a warning.
   */
  OrbitRatesData rates;
};
ENGINE_TYPE(BodyOrbit, "universe.BodyOrbit", 1, ENGINE_FIELD(semiMajorAxis).unit("m"), ENGINE_FIELD(eccentricity).range(0, 0.99), ENGINE_FIELD(inclination).unit("deg"),
            ENGINE_FIELD(longitudeOfAscendingNode).unit("deg"), ENGINE_FIELD(argumentOfPeriapsis).unit("deg"), ENGINE_FIELD(meanAnomalyAtEpoch).unit("deg"),
            ENGINE_FIELD(periodSeconds).unit("s"), ENGINE_FIELD(rates))

/**
 * @brief A body's turn as the IAU's working group publishes it: the north pole's right ascension and declination in the ICRF, the angle `W0` from the ascending node of the body's equator
 * on the ICRF's equator to its prime meridian at the epoch, and the sidereal period, **negative for a retrograde turn** (Venus and Uranus: the pole is still the IAU's north).
 */
struct BodyRotation {
  double poleRightAscension = 0.0;
  double poleDeclination = 90.0;
  double primeMeridianAtEpoch = 0.0;
  double periodSeconds = 86'164.0905;
};
ENGINE_TYPE(BodyRotation, "universe.BodyRotation", 1, ENGINE_FIELD(poleRightAscension).unit("deg"), ENGINE_FIELD(poleDeclination).range(-90, 90).unit("deg"),
            ENGINE_FIELD(primeMeridianAtEpoch).unit("deg"), ENGINE_FIELD(periodSeconds).unit("s"))

/**
 * @brief Saturn's rings in a phase segment (ADR 024): `(perSineTilt + surge * exp(-surgeRate * a)) * sin(beta)` magnitudes are added, with `a` the phase angle in degrees and `beta` the
 * rings' effective tilt: the square root of the product of the sub-observer's and the sub-star's latitudes when they have the same sign, 0 when they have not.
 */
struct RingLight {
  double perSineTilt = 0.0;
  double surge = 0.0;
  double surgeRate = 0.0;
};
ENGINE_TYPE(RingLight, "universe.RingLight", 1, ENGINE_FIELD(perSineTilt).unit("mag"), ENGINE_FIELD(surge).unit("mag"), ENGINE_FIELD(surgeRate).unit("1/deg"))

/**
 * @brief The brightness of a body over a range of phase angles, as an almanac's formula gives it (ADR 024): `V(1,0) = magnitude + c1 a + c2 a^2 + ...` with `a` in degrees, plus
 * `-2.5 log10(f0 + f1 x + ...)` with `x = a / 180` when there is a flux polynomial (Jupiter beyond 12 degrees is published so), plus the ring terms.
 */
struct PhaseSegment {
  /** The phase angle the segment goes up to, degrees; the segments are in order, each above the one before. */
  double upTo = 180.0;
  /** The magnitude at 1 AU from the star and from the observer at phase 0, as the segment's formula has it. */
  double magnitude = 0.0;
  /** Of `a`, `a^2`, ... in magnitudes for each degree to that power. */
  std::vector<double> coefficients;
  /** Empty for none: of `1`, `x`, `x^2`, ... of a share of the light, `x = a / 180`. */
  std::vector<double> flux;
  std::optional<RingLight> rings;
};
ENGINE_TYPE(PhaseSegment, "universe.PhaseSegment", 1, ENGINE_FIELD(upTo).range(0, 180).unit("deg"), ENGINE_FIELD(magnitude).unit("mag"), ENGINE_FIELD(coefficients), ENGINE_FIELD(flux),
            ENGINE_FIELD(rings))

/** @brief How bright a body is by its phase (ADR 024); a body without it is a Lambert sphere of two thirds of its Bond albedo. */
struct BodyPhotometry {
  /** By increasing phase angle; beyond the last one's `upTo` the light falls off as a Lambert sphere's does from the segment's value there. */
  std::vector<PhaseSegment> segments;
  /** Magnitudes for each degree of the mean of the sizes of the sub-observer's and the sub-star's latitudes (Uranus's pole is brighter: a negative number). */
  double perDegreeOfSubLatitude = 0.0;
};
ENGINE_TYPE(BodyPhotometry, "universe.Photometry", 1, ENGINE_FIELD(segments), ENGINE_FIELD(perDegreeOfSubLatitude).unit("mag/deg"))

/** @brief The most phase segments of a photometry, and the most terms of a segment's polynomials. */
inline constexpr std::size_t maxPhaseSegments = 8;
inline constexpr std::size_t maxPhaseTerms = 12;

/** @brief A band of a body's rings (Docs/adr/027-rings.md): between two radii, how much light it lets through and how bright it is. */
struct RingBand {
  /** The radii of its edges from the body's centre, metres. */
  double inner = 0.0;
  double outer = 0.0;
  /** Seen straight through: `exp(-opticalDepth)` of the light from behind comes through. */
  double opticalDepth = 0.0;
  /** The brightness (`I/F`) of an opaque band with the sun and the viewer equally high over the ring plane (`stars::ringReflectance`). */
  double albedo = 0.0;
};
ENGINE_TYPE(RingBand, "universe.RingBand", 1, ENGINE_FIELD(inner).unit("m"), ENGINE_FIELD(outer).unit("m"), ENGINE_FIELD(opticalDepth), ENGINE_FIELD(albedo).range(0, 1))

/** @brief The most bands of a body's rings, and the most a band's optical depth may be. */
inline constexpr std::size_t maxRingBands = 16;
inline constexpr double maxRingOpticalDepth = 100.0;

/** @brief One body of a system. */
struct BodyEntry {
  std::string name;
  /** The name of an earlier body; empty for the root, which is the first body and the only one with no parent. */
  std::string parent;
  BodyKind kind = BodyKind::Planet;
  /** The volumetric mean radius, metres (the bodies are spheres). */
  double radius = 6.371e6;
  /** The gravitational parameter `G M`, m^3/s^2: known better than the mass, and what an orbit uses. */
  double gm = 3.986004418e14;
  /** The share of the star's light the whole body reflects, 0 to 1 (the equilibrium temperature uses it). */
  double bondAlbedo = 0.3;
  /** What a proxy of the body is tinted by (linear, above 1 for a star). */
  glm::vec3 colour{0.5f};
  /** A star's power in watts; 0 for what is not a star. */
  double luminosity = 0.0;
  /** None for the root. */
  std::optional<BodyOrbit> orbit;
  /** None: the body has no body frame (nothing stands on it and the sky does not turn with it). */
  std::optional<BodyRotation> rotation;
  /** None: no air. */
  std::optional<atmosphere::AtmosphereDesc> atmosphere;
  /** None: a Lambert sphere (what a body drawn as a point of light is as bright as). Never for a star: its light is its luminosity. */
  std::optional<BodyPhotometry> photometry;
  /** The bands of its rings, in the plane of its equator, in order outward; empty for none. A body with rings needs a `rotation`; a star has none. */
  std::vector<RingBand> rings;
};
ENGINE_TYPE(BodyEntry, "universe.Body", 1, ENGINE_FIELD(name), ENGINE_FIELD(parent), ENGINE_FIELD(kind), ENGINE_FIELD(radius).unit("m"), ENGINE_FIELD(gm).unit("m3/s2"),
            ENGINE_FIELD(bondAlbedo).range(0, 1), ENGINE_FIELD(colour).color(), ENGINE_FIELD(luminosity).unit("W"), ENGINE_FIELD(orbit), ENGINE_FIELD(rotation), ENGINE_FIELD(atmosphere),
            ENGINE_FIELD(photometry), ENGINE_FIELD(rings))

/** @brief The plane the orbits are in, as its north pole in the ICRF (the ecliptic's, at J2000, is 270 and 66.5607). */
struct ReferencePlane {
  double poleRightAscension = 270.0;
  double poleDeclination = 66.5607089;
};
ENGINE_TYPE(ReferencePlane, "universe.ReferencePlane", 1, ENGINE_FIELD(poleRightAscension).unit("deg"), ENGINE_FIELD(poleDeclination).range(-90, 90).unit("deg"))

/** @brief A star system: its bodies, the first the root star. */
struct SystemFile {
  /** What the clock's zero is, for a person to read; the engine reads nothing from it. */
  std::string epoch = "J2000.0 (JD 2451545.0 TT)";
  ReferencePlane plane;
  std::vector<BodyEntry> bodies;
};
ENGINE_TYPE(SystemFile, "universe.System", 1, ENGINE_FIELD(epoch), ENGINE_FIELD(plane), ENGINE_FIELD(bodies))

/** @brief The most bytes of a body's name: its frames add up to six (`.plane`) and a frame's name is at most `maxFrameNameBytes`. */
inline constexpr std::size_t maxBodyNameBytes = maxFrameNameBytes - 6;

/** @brief A body as `buildSystem` resolved it: its frames' names, what it says and what follows from it. */
struct BodyInfo {
  std::string name;
  std::string parent;
  BodyKind kind = BodyKind::Planet;
  /** The body's orbit frame (its name) and its body frame (`<name>.body`, empty when it has no rotation). */
  std::string orbitFrame;
  std::string bodyFrame;
  double radius = 0.0;
  double gm = 0.0;
  double bondAlbedo = 0.0;
  glm::vec3 colour{0.0f};
  double luminosity = 0.0;
  std::optional<atmosphere::AtmosphereDesc> atmosphere;
  std::optional<BodyPhotometry> photometry;
  std::vector<RingBand> rings;
  /** The north pole as a unit vector in the root frame's (the ICRF's) axes; none without a `rotation`. */
  std::optional<glm::dvec3> pole;
  /** Zero for the root: the orbit's semi-major axis and eccentricity. */
  double semiMajorAxis = 0.0;
  double eccentricity = 0.0;
  /** The period the frame uses (the given one or the derived), and the one Kepler's third law gives; both 0 for the root. */
  double orbitalPeriod = 0.0;
  double derivedPeriod = 0.0;
  /** The distance of the body (or of the planet it orbits, for a moon) from the root star, the star's light there and the temperature a body settles at in it; 0 for the root. */
  double distanceFromStar = 0.0;
  double solarFlux = 0.0;
  double equilibriumTemperature = 0.0;
  /** The radius of the body's Hill sphere about its parent; 0 for the root. */
  double hillRadius = 0.0;
  double surfaceGravity = 0.0;
  double escapeSpeed = 0.0;
};

/** @brief A system built: the frame entries (parents first) for `buildFrames`, a table of the bodies in the file's order, and the warnings (a given period that is not Kepler's, a moon outside its parent's Hill sphere). */
struct BuiltSystem {
  std::vector<FrameEntry> frames;
  std::vector<BodyInfo> bodies;
  std::vector<std::string> warnings;

  BodyInfo const *find(std::string_view name) const noexcept;
};

/** @brief A turn as an axis and an angle in degrees, the form a `FrameEntry` has. */
struct AxisAngleDegrees {
  glm::dvec3 axis{0.0, 0.0, 1.0};
  double degrees = 0.0;
};

/**
 * @brief The rotation that takes the axes of a body whose north pole is at right ascension `alpha` and declination `delta` (degrees, in the ICRF) to the ICRF's axes, as the IAU defines
 * it: `Rz(alpha + 90 deg) Rx(90 deg - delta)`. Its +z is the pole and its +x the ascending node of the body's equator on the ICRF's equator, from which the prime meridian is `W` along the equator.
 */
glm::dquat poleOrientation(double rightAscensionDegrees, double declinationDegrees) noexcept;

/** @brief `q` as an axis and an angle in degrees, the angle from 0 to 180 (zero degrees about +z for the identity). */
AxisAngleDegrees axisAngleOf(glm::dquat const &q) noexcept;

/**
 * @brief Check `file` and make its frames and its table. Nothing is made when anything is wrong: the error is the first problem, a sentence of the form
 * `$.bodies[3] ("moon").orbit.eccentricity is 1.2, not from 0 to 0.99` (the path a file's reader would give). Checked: the plane's pole; the first body is the root, a star with a
 * luminosity, and has no parent and no orbit, and no other body is without a parent or an orbit; a parent is the name of an earlier body; a planet's parent is a star and a moon's is not
 * a star; names are not empty, at most `maxBodyNameBytes` long, and no frame name made from them (`<name>`, `<name>.body`, `<root>.plane`) is used twice; radius and gravitational parameter
 * are finite and above zero; an albedo is from 0 to 1; a colour is finite and not negative; only a star has a luminosity and a star must have one; an orbit has a positive semi-major
 * axis, an eccentricity from 0 to 0.99, finite angles, a period that is 0 or at least a tick, and a periapsis outside the parent's radius plus the body's own; a rotation has finite
 * angles, a declination from -90 to 90 and a period that is not zero and at least a tick (in its magnitude); an air is `atmosphere::checkAtmosphere`'s to accept for the body's radius;
 * a photometry is not a star's, has from one to `maxPhaseSegments` segments whose `upTo` rise from above 0 to at most 180, finite magnitudes and at most `maxPhaseTerms` finite terms in
 * each polynomial, finite ring terms with a rate that is not negative, and needs a `rotation` for rings or a latitude slope.
 * The frames are `<root>`, `<root>.body` if the root turns, `<root>.plane`, then for each other body `<name>` and, if it turns, `<name>.body`.
 */
std::expected<BuiltSystem, std::string> buildSystem(SystemFile const &file);

/**
 * @brief A table of the system for a person (the `system` console command): one row for each body with its kind, radius, surface gravity, period (in days: the year of a planet, the month of a
 * moon), distance from its parent (in AU for a planet, in km for a moon), the light it gets as a multiple of the Earth's and its equilibrium temperature, then the warnings. Display only.
 */
std::string formatSystem(BuiltSystem const &system);

/** @brief One body in full: every number of `BodyInfo`, one to a line, with the units. Display only. */
std::string formatBody(BodyInfo const &body);

} // namespace universe
