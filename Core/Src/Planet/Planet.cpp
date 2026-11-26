#include "Planet/Planet.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace planet {

std::optional<std::string> checkShape(Shape const &shape) {
  if (!std::isfinite(shape.radius) || shape.radius <= 0.0 || shape.radius > 1.0e9) {
    return std::format("a planet's radius is {}, not a finite number from above 0 to 1e9 metres", shape.radius);
  }
  if (!std::isfinite(shape.lowestHeight) || !std::isfinite(shape.highestHeight) || !(shape.lowestHeight < shape.highestHeight)) {
    return std::format("a planet's lowest height ({}) must be a finite number below its highest ({})", shape.lowestHeight, shape.highestHeight);
  }
  if (shape.lowestHeight <= -shape.radius) {
    return std::format("a planet's lowest height ({}) is at or past its centre (radius {})", shape.lowestHeight, shape.radius);
  }
  if (shape.hasSea && (!std::isfinite(shape.seaLevel) || shape.seaLevel < shape.lowestHeight || shape.seaLevel > shape.highestHeight)) {
    return std::format("a planet's sea level ({}) must be inside its range of heights ({} to {})", shape.seaLevel, shape.lowestHeight, shape.highestHeight);
  }
  if (!std::isfinite(shape.steepestSlope) || shape.steepestSlope <= 0.0 || shape.steepestSlope > 100.0) {
    return std::format("a planet's steepest slope is {}, not a finite number above 0 and at most 100", shape.steepestSlope);
  }
  if (!validCells(shape.cells)) {
    return std::format("a planet's tiles have {} cells a side, not a power of two from {} to {}", shape.cells, minCells, maxCells);
  }
  if (shape.finestLevel > maxLevel) {
    return std::format("a planet's finest level is {}, above the deepest a key can have ({})", shape.finestLevel, maxLevel);
  }
  return std::nullopt;
}

float shownHeight(Shape const &shape, float field) noexcept {
  auto const lowest = static_cast<float>(shape.lowestHeight);
  auto const highest = static_cast<float>(shape.highestHeight);
  float shown = field;
  if (!(shown > lowest)) {
    shown = lowest; // below it, and a NaN
  } else if (shown > highest) {
    shown = highest;
  }
  if (shape.hasSea) {
    auto const sea = static_cast<float>(shape.seaLevel);
    if (shown < sea) {
      shown = sea;
    }
  }
  return shown;
}

float rampPosition(Shape const &shape, float shown) noexcept {
  auto const lowest = static_cast<float>(shape.lowestHeight);
  auto const range = static_cast<float>(shape.highestHeight) - lowest;
  return range > 0.0f ? std::clamp((shown - lowest) / range, 0.0f, 1.0f) : 0.0f;
}

} // namespace planet
