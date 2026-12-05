#include "Stars/Rings.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace stars {

double ringReflectance(double albedo, double opticalDepth, double mu, double mu0, bool litSide) noexcept {
  if (!(albedo > 0.0 && opticalDepth > 0.0 && mu > 0.0 && mu0 > 0.0)) {
    return 0.0;
  }
  if (litSide) {
    return 2.0 * albedo * mu0 / (mu + mu0) * -std::expm1(-opticalDepth * (1.0 / mu + 1.0 / mu0));
  }
  // The light left after the shallower of the two paths, and what the longer one takes of it: `|exp(-tau/mu0) - exp(-tau/mu)|` in a form that neither overflows nor loses its digits
  // where the two sines are close.
  double const shallow = std::exp(-opticalDepth / std::max(mu, mu0));
  double const difference = std::abs(mu0 - mu);
  if (difference == 0.0) {
    return 2.0 * albedo * (opticalDepth / mu) * shallow;
  }
  return 2.0 * albedo * mu0 / difference * shallow * -std::expm1(-opticalDepth * difference / (mu * mu0));
}

double ringTransmission(double opticalDepth, double mu) noexcept {
  if (!(opticalDepth > 0.0)) {
    return 1.0;
  }
  return mu > 0.0 ? std::exp(-opticalDepth / mu) : 0.0;
}

double ringSurge(universe::BodyInfo const &body, BodyGeometry const &geometry) noexcept {
  if (!body.photometry) {
    return 1.0;
  }
  double const degrees = std::clamp(geometry.phaseAngle, 0.0, std::numbers::pi) * (180.0 / std::numbers::pi);
  std::vector<universe::PhaseSegment> const &segments = body.photometry->segments;
  auto const segment = std::find_if(segments.begin(), segments.end(), [degrees](universe::PhaseSegment const &s) { return degrees <= s.upTo; });
  if (segment == segments.end() || !segment->rings) {
    return 1.0;
  }
  // The formula's tilt: nothing when the two latitudes have contrary signs.
  double const product = geometry.starLatitude * geometry.observerLatitude;
  if (!(product > 0.0)) {
    return 1.0;
  }
  double const sine = std::sin(std::sqrt(product));
  universe::RingLight const &rings = *segment->rings;
  // The rings' light over the globe's, `10^(-0.4 m) - 1` of the formula's ring term `m`.
  auto const light = [sine](double perSineTilt) { return std::expm1(-0.4 * std::numbers::ln10 * perSineTilt * sine); };
  double const without = light(rings.perSineTilt);
  if (!(without > 0.0)) {
    return 1.0;
  }
  return std::max(light(rings.perSineTilt + rings.surge * std::exp(-rings.surgeRate * degrees)) / without, 0.0);
}

} // namespace stars
