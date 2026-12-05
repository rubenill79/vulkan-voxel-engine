#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/glm.hpp>

#include "Stars/Rings.hpp"
#include "Universe/Bodies.hpp"

/**
 * @file
 * A globe with rings, seen from infinitely far, worked out ray by ray on the CPU: the reference of the ring pass and of Saturn's brightness (Docs/adr/027-rings.md). The geometry is written
 * here apart from the shader's; the slab's light is `stars::ringReflectance`, which has tests of its own against an integral.
 */
namespace support {

struct RingedGlobe {
  /** The globe's radius, in the unit the bands' radii are in. */
  double radius = 1.0;
  std::vector<universe::RingBand> bands;
  /** Unit vectors: the ring plane's normal, toward the sun and toward the viewer. */
  glm::dvec3 pole{0.0, 0.0, 1.0};
  glm::dvec3 sun{1.0, 0.0, 0.0};
  glm::dvec3 viewer{1.0, 0.0, 0.0};
  /** The globe is a Lambert sphere: its `I/F` is this times the cosine of the sun's angle. */
  double globeReflectance = 0.0;
  /** The factor on the rings' own light (the surge). */
  double ringFactor = 1.0;
  /** Off for a control: the rings' shadow on the globe and the globe's on the rings. */
  bool shadows = true;
};

inline universe::RingBand const *bandAt(RingedGlobe const &scene, double radius) {
  for (universe::RingBand const &band : scene.bands) {
    if (radius >= band.inner && radius < band.outer) {
      return &band;
    }
  }
  return nullptr;
}

/** @brief The globe's `I/F` at a point of its surface (from its centre), the rings' shadow with it. */
inline double globeBrightness(RingedGlobe const &scene, glm::dvec3 const &surface) {
  double light = scene.globeReflectance * std::max(glm::dot(glm::normalize(surface), scene.sun), 0.0);
  double const rise = glm::dot(scene.sun, scene.pole);
  if (scene.shadows && rise != 0.0) {
    double const along = -glm::dot(surface, scene.pole) / rise;
    if (along > 0.0) {
      if (universe::RingBand const *const band = bandAt(scene, glm::length(surface + along * scene.sun))) {
        light *= stars::ringTransmission(band->opticalDepth, std::abs(rise));
      }
    }
  }
  return light;
}

/** @brief The `I/F` along the line through `point` (from the globe's centre) toward the viewer. */
inline double ringedBrightness(RingedGlobe const &scene, glm::dvec3 const &point) {
  glm::dvec3 const across = point - glm::dot(point, scene.viewer) * scene.viewer;
  double const inside = scene.radius * scene.radius - glm::dot(across, across);
  bool const globe = inside > 0.0;
  // Distances along `viewer` from the point `across`: the viewer is at the far end, so the larger is the nearer.
  double const surfaceAt = globe ? std::sqrt(inside) : 0.0;
  double const light = globe ? globeBrightness(scene, across + surfaceAt * scene.viewer) : 0.0;
  double const facing = glm::dot(scene.viewer, scene.pole);
  if (facing == 0.0) {
    return light;
  }
  double const planeAt = -glm::dot(across, scene.pole) / facing;
  glm::dvec3 const inPlane = across + planeAt * scene.viewer;
  universe::RingBand const *const band = bandAt(scene, glm::length(inPlane));
  if (band == nullptr || (globe && planeAt <= surfaceAt)) {
    return light;
  }
  double const rise = glm::dot(scene.sun, scene.pole);
  double own = scene.ringFactor * stars::ringReflectance(band->albedo, band->opticalDepth, std::abs(facing), std::abs(rise), facing * rise > 0.0);
  double const toward = glm::dot(inPlane, scene.sun);
  if (scene.shadows && toward < 0.0 && glm::dot(inPlane, inPlane) - toward * toward < scene.radius * scene.radius) {
    own = 0.0;
  }
  return own + stars::ringTransmission(band->opticalDepth, std::abs(facing)) * light;
}

/** @brief The integral of `ringedBrightness` over the plane across the viewer's direction, by `n` x `n` midpoints: `I/F` times area. */
inline double ringedLight(RingedGlobe const &scene, int n) {
  double outer = scene.radius;
  for (universe::RingBand const &band : scene.bands) {
    outer = std::max(outer, band.outer);
  }
  glm::dvec3 const side = glm::normalize(glm::cross(scene.viewer, std::abs(scene.viewer.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0)));
  glm::dvec3 const up = glm::cross(scene.viewer, side);
  double const step = 2.0 * outer / n;
  double sum = 0.0;
  for (int j = 0; j < n; ++j) {
    for (int i = 0; i < n; ++i) {
      sum += ringedBrightness(scene, (-outer + (i + 0.5) * step) * side + (-outer + (j + 0.5) * step) * up);
    }
  }
  return sum * step * step;
}

} // namespace support
