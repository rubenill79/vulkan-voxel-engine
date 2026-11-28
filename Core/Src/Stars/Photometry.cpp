#include "Stars/Photometry.hpp"

#include <algorithm>
#include <cmath>

namespace stars {

double irradianceRatio(double magnitude) noexcept { return std::pow(10.0, -0.4 * (magnitude - sunMagnitude)); }

double magnitudeOfRatio(double ratio) noexcept { return sunMagnitude - 2.5 * std::log10(ratio); }

double temperatureOfIndex(double bv) noexcept { return 4600.0 * (1.0 / (0.92 * bv + 1.7) + 1.0 / (0.92 * bv + 0.62)); }

glm::vec3 colourOfIndex(float bv) noexcept {
  // The fit is meant for -0.4 to 2.0 and has a pole at -0.67 and -1.85. Held to -0.35 to 2.4 the temperature is 18,800 K to 2,800 K, which is inside Kim et al.'s locus (1,667 to 25,000 K) and
  // above its lowest range's end (2,222 K), so only the two upper ranges below are ever used, and every colour has three positive components (checked over the range by a test).
  double const index = std::clamp(static_cast<double>(bv), -0.35, 2.4);
  double const t = temperatureOfIndex(index);
  double const t2 = t * t;
  double const t3 = t2 * t;
  // Kim et al.'s Planckian locus: x from the temperature in two ranges, y from x in two (above and below 4,000 K).
  double const x = t <= 4000.0 ? -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910 : -3.0258469e9 / t3 + 2.1070379e6 / t2 + 0.2226347e3 / t + 0.240390;
  double const y = t <= 4000.0 ? -0.9549476 * x * x * x - 1.37418593 * x * x + 2.09137015 * x - 0.16748867 : 3.0817580 * x * x * x - 5.87338670 * x * x + 3.75112997 * x - 0.37001483;
  // XYZ with Y = 1, then linear sRGB.
  double const bigX = x / y;
  double const bigZ = (1.0 - x - y) / y;
  double const r = 3.2406 * bigX - 1.5372 - 0.4986 * bigZ;
  double const g = -0.9689 * bigX + 1.8758 + 0.0415 * bigZ;
  double const b = 0.0557 * bigX - 0.2040 + 1.0570 * bigZ;
  double const luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
  if (!(luminance > 0.0)) {
    return glm::vec3(1.0f);
  }
  return glm::vec3(static_cast<float>(r / luminance), static_cast<float>(g / luminance), static_cast<float>(b / luminance));
}

} // namespace stars
