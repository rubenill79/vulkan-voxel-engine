#include "Stars/Procedural.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

#include "Assert/Assert.hpp"
#include "Math/Exact.hpp"
#include "Math/Random.hpp"
#include "Math/TrigDouble.hpp"

namespace stars {

namespace {

constexpr double log2Of10 = 3.321928094887362;

bool finite(float value) noexcept { return std::isfinite(value); }

/** A unit vector from a direction that need not be one. */
glm::dvec3 normalized(glm::dvec3 const &v) noexcept {
  double const length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
  return v / length;
}

} // namespace

std::optional<std::string> checkProceduralSky(ProceduralSky const &sky) {
  if (sky.count > maxStars) {
    return std::format("a sky's count is {}, more than the {} stars a catalogue may hold", sky.count, maxStars);
  }
  if (!finite(sky.brightest) || !finite(sky.faintest) || sky.brightest < minMagnitude || sky.faintest > maxMagnitude) {
    return std::format("a sky's magnitudes are {} and {}, not finite numbers from {} to {}", sky.brightest, sky.faintest, minMagnitude, maxMagnitude);
  }
  if (!(sky.brightest < sky.faintest)) {
    return std::format("a sky's brightest magnitude {} is not brighter than its faintest {}", sky.brightest, sky.faintest);
  }
  if (!(sky.slope >= 0.1f && sky.slope <= 1.0f)) {
    return std::format("a sky's slope is {}, not a number from 0.1 to 1", sky.slope);
  }
  if (!(sky.band >= 0.0f && sky.band <= 1.0f)) {
    return std::format("a sky's band is {}, not a share from 0 to 1", sky.band);
  }
  if (!finite(sky.bandPole.x) || !finite(sky.bandPole.y) || !finite(sky.bandPole.z) || !(glm::dot(sky.bandPole, sky.bandPole) > 1.0e-12f)) {
    return std::format("a sky's band pole is ({}, {}, {}), not a finite vector that is not zero", sky.bandPole.x, sky.bandPole.y, sky.bandPole.z);
  }
  if (!(sky.bandWidth >= 1.0f && sky.bandWidth <= 60.0f)) {
    return std::format("a sky's band width is {} degrees, not a number from 1 to 60", sky.bandWidth);
  }
  if (!finite(sky.colourMean) || !finite(sky.colourSpread) || !(sky.colourSpread >= 0.0f && sky.colourSpread <= 2.0f)) {
    return std::format("a sky's colours are a mean of {} and a spread of {}, not finite numbers with a spread from 0 to 2", sky.colourMean, sky.colourSpread);
  }
  return std::nullopt;
}

Catalogue generateSky(ProceduralSky const &sky) {
  Catalogue catalogue;
  std::optional<std::string> const problem = checkProceduralSky(sky);
  ENGINE_CHECK(!problem.has_value(), problem.value_or(std::string()));
  if (problem.has_value()) {
    return catalogue;
  }
  catalogue.stars.reserve(sky.count);

  // The band's frame: `n` the pole, `u` and `v` two axes across it, from the axis the pole is least along.
  glm::dvec3 const n = normalized(glm::dvec3(sky.bandPole));
  glm::dvec3 const least = std::abs(n.x) <= std::abs(n.y) && std::abs(n.x) <= std::abs(n.z) ? glm::dvec3(1.0, 0.0, 0.0)
                           : std::abs(n.y) <= std::abs(n.z)                                 ? glm::dvec3(0.0, 1.0, 0.0)
                                                                                            : glm::dvec3(0.0, 0.0, 1.0);
  glm::dvec3 const u = normalized(glm::cross(n, least));
  glm::dvec3 const v = glm::cross(n, u);

  // The cumulative count by magnitude is 10^(slope m): its inverse turns a uniform number into a magnitude. The powers are made with the exact `exp2`.
  float const slope = sky.slope;
  float const lowEnd = math::exp2(slope * sky.brightest * static_cast<float>(log2Of10));
  float const highEnd = math::exp2(slope * sky.faintest * static_cast<float>(log2Of10));
  double const widthRadians = static_cast<double>(sky.bandWidth) * (std::numbers::pi / 180.0);

  math::Stream random(sky.seed, 0);
  for (std::uint32_t i = 0; i < sky.count; ++i) {
    // Each star draws the same numbers in the same order whatever it turns out to be, so the stars before it never change what comes after.
    double const pickBand = random.nextDouble();
    double const uAzimuth = random.nextDouble();
    double const uHeight = random.nextDouble();
    double const latitudeNormal = random.nextNormalDouble();
    double const uMagnitude = random.nextDouble();
    double const colourNormal = random.nextNormalDouble();

    double const azimuth = uAzimuth * (2.0 * std::numbers::pi);
    double sinAz = 0.0;
    double cosAz = 1.0;
    math::sincos(azimuth, sinAz, cosAz);
    glm::dvec3 direction;
    if (pickBand < static_cast<double>(sky.band)) {
      double const latitude = std::clamp(latitudeNormal * widthRadians, -1.5, 1.5);
      double sinLat = 0.0;
      double cosLat = 1.0;
      math::sincos(latitude, sinLat, cosLat);
      direction = u * (cosLat * cosAz) + v * (cosLat * sinAz) + n * sinLat;
    } else {
      double const z = 2.0 * uHeight - 1.0;
      double const ring = std::sqrt(std::max(0.0, 1.0 - z * z));
      direction = glm::dvec3(ring * cosAz, ring * sinAz, z);
    }
    direction = normalized(direction);

    Star star;
    star.direction = glm::vec3(direction);
    float const cumulative = lowEnd + static_cast<float>(uMagnitude) * (highEnd - lowEnd);
    star.magnitude = math::log2(cumulative) / (slope * static_cast<float>(log2Of10));
    star.magnitude = std::clamp(star.magnitude, sky.brightest, sky.faintest);
    star.colourIndex = std::clamp(sky.colourMean + sky.colourSpread * static_cast<float>(colourNormal), -0.3f, 2.0f);
    catalogue.stars.push_back(star);
  }
  sortCatalogue(catalogue);
  return catalogue;
}

} // namespace stars
