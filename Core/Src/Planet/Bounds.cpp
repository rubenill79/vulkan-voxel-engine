#include "Planet/Bounds.hpp"

#include <algorithm>
#include <cmath>

namespace planet {

namespace {

double distance(glm::dvec3 const &a, glm::dvec3 const &b) {
  double const dx = a.x - b.x;
  double const dy = a.y - b.y;
  double const dz = a.z - b.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

double cellSize(Shape const &shape, TileKey key) {
  std::int32_t const last = static_cast<std::int32_t>(shape.cells);
  glm::dvec3 const c00 = sampleDirection(key, 0, 0, shape.cells);
  glm::dvec3 const c10 = sampleDirection(key, last, 0, shape.cells);
  glm::dvec3 const c01 = sampleDirection(key, 0, last, shape.cells);
  glm::dvec3 const c11 = sampleDirection(key, last, last, shape.cells);
  double const longest = std::max(std::max(distance(c00, c10), distance(c00, c01)), std::max(distance(c11, c10), distance(c11, c01)));
  return shape.radius * longest / static_cast<double>(shape.cells);
}

BoundingSphere tileBoundingSphere(Shape const &shape, TileKey key, Relief relief) {
  std::int32_t const last = static_cast<std::int32_t>(shape.cells);
  std::int32_t const middle = last / 2;
  glm::dvec3 const centreDirection = sampleDirection(key, middle, middle, shape.cells);
  double widest = 0.0;
  for (std::int32_t b : {0, middle, last}) {
    for (std::int32_t a : {0, middle, last}) {
      widest = std::max(widest, distance(sampleDirection(key, a, b, shape.cells), centreDirection));
    }
  }
  double const lowest = static_cast<double>(relief.lowest);
  double const highest = static_cast<double>(relief.highest);
  BoundingSphere sphere;
  double const middleRadius = shape.radius + 0.5 * (lowest + highest);
  sphere.centre = glm::dvec3(centreDirection.x * middleRadius, centreDirection.y * middleRadius, centreDirection.z * middleRadius);
  sphere.radius = (shape.radius + highest) * widest + 0.5 * (highest - lowest);
  return sphere;
}

Relief widenedRelief(Shape const &shape, double sourceCellSize, Relief samples) {
  double const margin = shape.steepestSlope * sourceCellSize;
  Relief widened;
  widened.lowest = shownHeight(shape, static_cast<float>(static_cast<double>(samples.lowest) - margin));
  widened.highest = shownHeight(shape, static_cast<float>(static_cast<double>(samples.highest) + margin));
  return widened;
}

Relief fullRelief(Shape const &shape) {
  Relief full;
  full.lowest = shownHeight(shape, static_cast<float>(shape.lowestHeight));
  full.highest = shownHeight(shape, static_cast<float>(shape.highestHeight));
  return full;
}

double skirtDrop(Shape const &shape, TileKey key) {
  double const range = shape.highestHeight - shape.lowestHeight;
  return std::min(range, 2.0 * shape.steepestSlope * cellSize(shape, key));
}

} // namespace planet
