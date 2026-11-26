#include "Planet/Mapping.hpp"

#include <algorithm>
#include <cmath>
#include <format>

#include "Assert/Assert.hpp"
#include "Math/TrigDouble.hpp"

namespace planet {

namespace {

/** pi / 4 as a `double`, the angle at which the tangent is 1 (a hexadecimal literal: the same bits on every compiler). */
constexpr double quarterPi = 0x1.921fb54442d18p-1;

// For each face: the axis it fixes and its sign, the axis that carries `a` and the one that carries `b`. u x v = n on every row:
//   +x: u = y, v = z      -x: u = z, v = y      +y: u = z, v = x      -y: u = x, v = z      +z: u = x, v = y      -z: u = y, v = x
constexpr FaceAxes faceTable[faceCount] = {
    {0, +1, 1, 2}, {0, -1, 2, 1}, {1, +1, 2, 0}, {1, -1, 0, 2}, {2, +1, 0, 1}, {2, -1, 1, 0},
};

} // namespace

TileKey parentOf(TileKey key) noexcept {
  if (key.level == 0) {
    return key;
  }
  TileKey parent;
  parent.face = key.face;
  parent.level = static_cast<std::uint8_t>(key.level - 1);
  parent.i = key.i >> 1;
  parent.j = key.j >> 1;
  return parent;
}

TileKey childOf(TileKey key, unsigned quadrant) noexcept {
  ENGINE_ASSERT(key.level < maxLevel && quadrant < 4, "a child of a tile above the deepest level, one of four");
  TileKey child;
  child.face = key.face;
  child.level = static_cast<std::uint8_t>(key.level + 1);
  child.i = key.i * 2u + (quadrant & 1u);
  child.j = key.j * 2u + (quadrant >> 1);
  return child;
}

std::string describe(TileKey key) { return std::format("face {} level {} ({}, {})", static_cast<unsigned>(key.face), static_cast<unsigned>(key.level), key.i, key.j); }

FaceAxes faceAxes(unsigned face) noexcept {
  ENGINE_ASSERT(face < faceCount, "a face from 0 to 5");
  return faceTable[face < faceCount ? face : 0];
}

double faceCoordinate(std::uint32_t tile, std::int32_t sample, unsigned level, std::uint32_t cells) noexcept {
  ENGINE_ASSERT(validCells(cells) && level <= maxLevel, "cells is a power of two and the level is one a key can have");
  // 2 (tile cells + sample) - cells 2^level: both terms are integers below 2^40, so the numerator is exact in a double, and a division by a power of two is exact.
  std::int64_t const numerator = std::int64_t{tile} * cells + sample;
  std::int64_t const denominator = std::int64_t{cells} << level;
  return static_cast<double>(2 * numerator - denominator) / static_cast<double>(denominator);
}

double tangentCoordinate(double s) noexcept {
  double const magnitude = std::fabs(s);
  if (magnitude == 0.0) {
    return s; // the tangent of a zero is that zero, signed as it came (sin(-0.0) is -0.0 too)
  }
  if (magnitude == 1.0) {
    return s < 0.0 ? -1.0 : 1.0;
  }
  double sine = 0.0;
  double cosine = 1.0;
  math::sincos(magnitude * quarterPi, sine, cosine);
  double const value = sine / cosine;
  return s < 0.0 ? -value : value;
}

glm::dvec3 cubePoint(unsigned face, double a, double b) noexcept {
  FaceAxes const axes = faceAxes(face);
  double c[3] = {0.0, 0.0, 0.0};
  c[axes.normalAxis] = axes.normalSign > 0 ? 1.0 : -1.0;
  c[axes.aAxis] = a;
  c[axes.bAxis] = b;
  return glm::dvec3(c[0], c[1], c[2]);
}

glm::dvec3 normalizedDirection(glm::dvec3 const &point) noexcept {
  // x x + y y + z z in this order on every face, so two faces that hold one point add the same numbers in the same order.
  double const lengthSquared = point.x * point.x + point.y * point.y + point.z * point.z;
  double const length = std::sqrt(lengthSquared);
  return glm::dvec3(point.x / length, point.y / length, point.z / length);
}

glm::dvec3 faceDirection(unsigned face, double s, double t) noexcept { return normalizedDirection(cubePoint(face, tangentCoordinate(s), tangentCoordinate(t))); }

glm::dvec3 sampleDirection(TileKey key, std::int32_t a, std::int32_t b, std::uint32_t cells) noexcept {
  double const s = faceCoordinate(key.i, a, key.level, cells);
  double const t = faceCoordinate(key.j, b, key.level, cells);
  return faceDirection(key.face, s, t);
}

glm::dvec3 tileCentreDirection(TileKey key, std::uint32_t cells) noexcept {
  auto const middle = static_cast<std::int32_t>(cells / 2);
  return sampleDirection(key, middle, middle, cells);
}

FacePoint facePointOf(glm::dvec3 const &direction) noexcept {
  FacePoint result;
  double const components[3] = {direction.x, direction.y, direction.z};
  double const sizes[3] = {std::fabs(direction.x), std::fabs(direction.y), std::fabs(direction.z)};
  if (!std::isfinite(sizes[0]) || !std::isfinite(sizes[1]) || !std::isfinite(sizes[2]) || (sizes[0] == 0.0 && sizes[1] == 0.0 && sizes[2] == 0.0)) {
    return result;
  }
  unsigned axis = 0;
  if (sizes[1] > sizes[axis]) {
    axis = 1;
  }
  if (sizes[2] > sizes[axis]) {
    axis = 2;
  }
  bool const negative = components[axis] < 0.0;
  result.face = axis * 2u + (negative ? 1u : 0u);
  FaceAxes const axes = faceAxes(result.face);
  double const along = sizes[axis];
  double const a = components[axes.aAxis] / along;
  double const b = components[axes.bAxis] / along;
  result.s = math::atan2(a, 1.0) / quarterPi;
  result.t = math::atan2(b, 1.0) / quarterPi;
  return result;
}

TileKey keyAt(glm::dvec3 const &direction, unsigned level) noexcept {
  ENGINE_ASSERT(level <= maxLevel, "a level a key can have");
  FacePoint const point = facePointOf(direction);
  auto const tiles = static_cast<double>(std::uint32_t{1} << level);
  auto const indexOf = [tiles](double coordinate) {
    double const scaled = std::floor((coordinate + 1.0) * 0.5 * tiles);
    return static_cast<std::uint32_t>(std::clamp(scaled, 0.0, tiles - 1.0));
  };
  TileKey key;
  key.face = static_cast<std::uint8_t>(point.face);
  key.level = static_cast<std::uint8_t>(level);
  key.i = indexOf(point.s);
  key.j = indexOf(point.t);
  return key;
}

} // namespace planet
