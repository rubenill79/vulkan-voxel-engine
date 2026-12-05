#include "Stars/BodyLight.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "Stars/Photometry.hpp"
#include "Universe/BodyPhysics.hpp"

namespace stars {

namespace {

constexpr double pi = 3.14159265358979323846;
constexpr double radiansToDegrees = 180.0 / pi;

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/** The angle between two vectors, 0 when either is zero. */
double angleBetween(glm::dvec3 const &a, glm::dvec3 const &b) noexcept { return std::atan2(lengthOf(glm::cross(a, b)), glm::dot(a, b)); }

/** The latitude of `to` over the equator of the unit `pole`, 0 when `to` is zero. */
double latitudeOf(glm::dvec3 const &pole, glm::dvec3 const &to) noexcept { return std::atan2(glm::dot(pole, to), lengthOf(glm::cross(pole, to))); }

/** Whether a formula's rings are part of the light: they are of a body's point, and not of its globe. */
enum class Rings { Counted, Left };

/** `V1` of a segment's formula at a phase angle in degrees; infinity when its flux polynomial is not above zero. */
double segmentMagnitude(universe::PhaseSegment const &segment, double degrees, universe::BodyPhotometry const &photometry, BodyGeometry const &geometry, Rings rings) noexcept {
  double magnitude = segment.magnitude;
  double power = 1.0;
  for (double const coefficient : segment.coefficients) {
    power *= degrees;
    magnitude += coefficient * power;
  }
  if (!segment.flux.empty()) {
    double const x = degrees / 180.0;
    double share = 0.0;
    for (std::size_t term = segment.flux.size(); term-- > 0;) {
      share = share * x + segment.flux[term];
    }
    if (!(share > 0.0)) {
      return std::numeric_limits<double>::infinity();
    }
    magnitude -= 2.5 * std::log10(share);
  }
  if (segment.rings && rings == Rings::Counted) {
    // The rings are lit on one side and seen from the other when the latitudes have contrary signs: no tilt then.
    double const product = geometry.starLatitude * geometry.observerLatitude;
    double const tilt = product > 0.0 ? std::sqrt(product) : 0.0;
    magnitude += (segment.rings->perSineTilt + segment.rings->surge * std::exp(-segment.rings->surgeRate * degrees)) * std::sin(tilt);
  }
  magnitude += photometry.perDegreeOfSubLatitude * 0.5 * (std::abs(geometry.starLatitude) + std::abs(geometry.observerLatitude)) * radiansToDegrees;
  return magnitude;
}

/** `bodyIrradianceRatio`, with or without the rings. */
double irradianceOf(universe::BodyInfo const &body, double starLuminosity, BodyGeometry const &geometry, Rings rings) noexcept {
  double const d = geometry.observerDistance / universe::astronomicalUnit;
  if (!(d > 0.0)) {
    return 0.0;
  }
  if (body.kind == universe::BodyKind::Star) {
    return body.luminosity / solarLuminosity / (d * d);
  }
  double const r = geometry.starDistance / universe::astronomicalUnit;
  if (!(r > 0.0)) {
    return 0.0;
  }
  double const light = starLuminosity / solarLuminosity;
  double const phase = std::clamp(geometry.phaseAngle, 0.0, pi);
  if (!body.photometry || body.photometry->segments.empty()) {
    double const size = body.radius / universe::astronomicalUnit;
    return light * (2.0 / 3.0) * body.bondAlbedo * lambertPhase(phase) * (size * size) / (r * r * d * d);
  }
  universe::BodyPhotometry const &photometry = *body.photometry;
  double degrees = phase * radiansToDegrees;
  auto segment = std::find_if(photometry.segments.begin(), photometry.segments.end(), [degrees](universe::PhaseSegment const &s) { return degrees <= s.upTo; });
  double share = 1.0;
  if (segment == photometry.segments.end()) {
    // No formula beyond the last segment: its value at its end, falling off as a Lambert sphere does from there.
    --segment;
    degrees = segment->upTo;
    double const atEnd = lambertPhase(degrees / radiansToDegrees);
    share = atEnd > 0.0 ? lambertPhase(phase) / atEnd : 0.0;
  }
  double const magnitude = segmentMagnitude(*segment, degrees, photometry, geometry, rings) + 5.0 * std::log10(r * d);
  return light * share * irradianceRatio(magnitude);
}

} // namespace

BodyGeometry bodyGeometry(glm::dvec3 const &toStar, glm::dvec3 const &toObserver, std::optional<glm::dvec3> const &pole) noexcept {
  BodyGeometry geometry;
  geometry.starDistance = lengthOf(toStar);
  geometry.observerDistance = lengthOf(toObserver);
  geometry.phaseAngle = angleBetween(toStar, toObserver);
  if (pole) {
    geometry.starLatitude = latitudeOf(*pole, toStar);
    geometry.observerLatitude = latitudeOf(*pole, toObserver);
  }
  return geometry;
}

double lambertPhase(double phaseAngle) noexcept {
  double const a = std::clamp(phaseAngle, 0.0, pi);
  // Rounding can leave a hair under zero at pi.
  return std::max((std::sin(a) + (pi - a) * std::cos(a)) / pi, 0.0);
}

double bodyIrradianceRatio(universe::BodyInfo const &body, double starLuminosity, BodyGeometry const &geometry) noexcept {
  return irradianceOf(body, starLuminosity, geometry, Rings::Counted);
}

double bodyMagnitude(universe::BodyInfo const &body, double starLuminosity, BodyGeometry const &geometry) noexcept {
  double const ratio = bodyIrradianceRatio(body, starLuminosity, geometry);
  return ratio > 0.0 ? magnitudeOfRatio(ratio) : std::numeric_limits<double>::infinity();
}

double sunlightAt(double luminosity, double distance) noexcept {
  double const d = distance / universe::astronomicalUnit;
  return d > 0.0 ? luminosity / solarLuminosity / (d * d) : 0.0;
}

double geometricAlbedo(universe::BodyInfo const &body) noexcept {
  if (body.kind == universe::BodyKind::Star || !(body.radius > 0.0)) {
    return 0.0;
  }
  // The body 1 AU from a Sun and seen from 1 AU, full, with its equator edge on to both.
  BodyGeometry standard;
  standard.starDistance = universe::astronomicalUnit;
  standard.observerDistance = universe::astronomicalUnit;
  double const size = body.radius / universe::astronomicalUnit;
  return bodyIrradianceRatio(body, solarLuminosity, standard) / (size * size);
}

double lambertReflectance(universe::BodyInfo const &body) noexcept { return 1.5 * geometricAlbedo(body); }

double phaseFactor(universe::BodyInfo const &body, BodyGeometry const &geometry) noexcept {
  if (body.kind == universe::BodyKind::Star || !body.photometry || body.photometry->segments.empty()) {
    return 1.0;
  }
  // The globe and the Lambert sphere both 1 AU from a Sun and seen from 1 AU: the distances are the same for the two.
  BodyGeometry standard = geometry;
  standard.starDistance = universe::astronomicalUnit;
  standard.observerDistance = universe::astronomicalUnit;
  double const globe = irradianceOf(body, solarLuminosity, standard, Rings::Left);
  if (!(globe > 0.0)) {
    return 0.0;
  }
  double const size = body.radius / universe::astronomicalUnit;
  double const sphere = geometricAlbedo(body) * lambertPhase(geometry.phaseAngle) * size * size;
  // Compared before dividing: the sphere's light is nothing at new phase.
  return globe < maxPhaseFactor * sphere ? globe / sphere : maxPhaseFactor;
}

} // namespace stars
