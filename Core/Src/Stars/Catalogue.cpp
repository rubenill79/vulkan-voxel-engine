#include "Stars/Catalogue.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

#include "Math/TrigDouble.hpp"

namespace stars {

namespace {

/** The float's bits ordered as numbers (a negative float's bits reversed), so that the comparison is by value and `-0.0` is before `0.0`: total, no NaN case in a unit vector. */
std::uint32_t orderedBits(float value) noexcept {
  std::uint32_t const bits = std::bit_cast<std::uint32_t>(value);
  return (bits & 0x80000000u) != 0 ? ~bits : bits | 0x80000000u;
}

} // namespace

bool brighterFirst(Star const &a, Star const &b) noexcept {
  if (a.magnitude != b.magnitude) {
    return a.magnitude < b.magnitude;
  }
  for (int i = 0; i < 3; ++i) {
    std::uint32_t const x = orderedBits(a.direction[i]);
    std::uint32_t const y = orderedBits(b.direction[i]);
    if (x != y) {
      return x < y;
    }
  }
  return false;
}

void sortCatalogue(Catalogue &catalogue) { std::stable_sort(catalogue.stars.begin(), catalogue.stars.end(), brighterFirst); }

bool isSorted(Catalogue const &catalogue) noexcept {
  for (std::size_t i = 1; i < catalogue.stars.size(); ++i) {
    if (brighterFirst(catalogue.stars[i], catalogue.stars[i - 1])) {
      return false;
    }
  }
  return true;
}

std::size_t countBrighterThan(Catalogue const &catalogue, float limit) noexcept {
  if (std::isnan(limit)) {
    return 0;
  }
  auto const end = std::upper_bound(catalogue.stars.begin(), catalogue.stars.end(), limit, [](float value, Star const &star) { return value < star.magnitude; });
  return static_cast<std::size_t>(end - catalogue.stars.begin());
}

glm::vec3 directionOfRadians(double rightAscension, double declination) noexcept {
  double sinRa = 0.0;
  double cosRa = 1.0;
  double sinDec = 0.0;
  double cosDec = 1.0;
  math::sincos(rightAscension, sinRa, cosRa);
  math::sincos(declination, sinDec, cosDec);
  return glm::vec3(static_cast<float>(cosDec * cosRa), static_cast<float>(cosDec * sinRa), static_cast<float>(sinDec));
}

glm::vec3 directionOfEquatorial(double rightAscensionHours, double declinationDegrees) noexcept {
  // An hour of right ascension is 15 degrees: the multiplications by pi / 12 and pi / 180 are the rounded constants, the same on every machine.
  return directionOfRadians(rightAscensionHours * (std::numbers::pi / 12.0), declinationDegrees * (std::numbers::pi / 180.0));
}

} // namespace stars
