#include "Stars/Eclipse.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace stars {

namespace {

constexpr double goldenAngle = 2.399963229728653;

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/** `a - sin a cos a`: the area of a circle's segment of half angle `a`, over the radius squared. Below 0.3 from its series, where the two terms nearly cancel. */
double segment(double a) noexcept {
  if (a < 0.3) {
    double const a2 = a * a;
    return a * a2 * (2.0 / 3.0 - a2 * (2.0 / 15.0 - a2 * (4.0 / 315.0 - a2 * (2.0 / 2835.0))));
  }
  return a - std::sin(a) * std::cos(a);
}

/** The angular radius of a sphere of `radius` whose middle is `distance` away; a quarter turn from inside it. */
double angularRadius(double radius, double distance) noexcept { return std::asin(std::min(radius / distance, 1.0)); }

double angleBetween(glm::dvec3 const &a, glm::dvec3 const &b) noexcept { return std::atan2(lengthOf(glm::cross(a, b)), glm::dot(a, b)); }

/** Two unit vectors across `axis`, a unit vector, and across each other. */
void across(glm::dvec3 const &axis, glm::dvec3 &first, glm::dvec3 &second) noexcept {
  glm::dvec3 const other = std::abs(axis.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
  glm::dvec3 const side = glm::cross(axis, other);
  first = side / lengthOf(side);
  second = glm::cross(axis, first);
}

} // namespace

double coveredFraction(double starRadius, double occluderRadius, double separation) noexcept {
  double const r = starRadius;
  double const big = occluderRadius;
  double const d = separation;
  if (d >= r + big) {
    return 0.0;
  }
  if (d <= big - r) {
    return 1.0;
  }
  if (d <= r - big) {
    double const ratio = big / r;
    return ratio * ratio;
  }
  // The lens: the segment of each disk beyond the common chord, which is `x` from the star's middle toward the occluder's and `2 y` long.
  double const x = ((d - big) * (d + big) + r * r) / (2.0 * d);
  double const y = std::sqrt(std::max((r - x) * (r + x), 0.0));
  double const ratio = big / r;
  double const covered = (segment(std::atan2(y, x)) + ratio * ratio * segment(std::atan2(y, d - x))) / std::numbers::pi;
  return std::clamp(covered, 0.0, 1.0);
}

double visibleFraction(glm::dvec3 const &point, Ball const &star, std::span<Ball const> occluders) noexcept {
  glm::dvec3 const toStar = star.centre - point;
  double const starDistance = lengthOf(toStar);
  if (!(starDistance > 0.0)) {
    return 1.0;
  }
  double const r = angularRadius(star.radius, starDistance);
  double visible = 1.0;
  for (Ball const &occluder : occluders) {
    glm::dvec3 const to = occluder.centre - point;
    double const distance = lengthOf(to);
    if (!(distance < starDistance)) {
      continue;
    }
    visible *= 1.0 - coveredFraction(r, angularRadius(occluder.radius, distance), angleBetween(toStar, to));
  }
  return visible;
}

bool mayEclipse(Ball const &target, Ball const &star, Ball const &occluder) noexcept {
  glm::dvec3 const toOccluder = occluder.centre - target.centre;
  glm::dvec3 const toStar = star.centre - target.centre;
  double const occluderDistance = lengthOf(toOccluder);
  double const starDistance = lengthOf(toStar);
  double const grown = occluder.radius + target.radius;
  if (occluderDistance <= grown) {
    return true;
  }
  // From no point of the ball is the occluder's middle nearer than the star's.
  if (occluderDistance - target.radius >= starDistance + target.radius) {
    return false;
  }
  double const grownStar = star.radius + target.radius;
  if (starDistance <= grownStar) {
    return true;
  }
  return angleBetween(toStar, toOccluder) < std::asin(grown / occluderDistance) + std::asin(grownStar / starDistance);
}

double litDiskVisible(Ball const &target, glm::dvec3 const &observer, Ball const &star, std::span<Ball const> occluders, std::uint32_t samples) noexcept {
  glm::dvec3 const toObserver = observer - target.centre;
  double const distance = lengthOf(toObserver);
  double total = 0.0;
  double seen = 0.0;
  if (distance > 0.0) {
    glm::dvec3 const axis = toObserver / distance;
    glm::dvec3 first;
    glm::dvec3 second;
    across(axis, first, second);
    for (std::uint32_t i = 0; i < samples; ++i) {
      // A golden spiral over the disk: equal areas of it, so each point of the disk the observer sees counts alike.
      double const from = std::sqrt((static_cast<double>(i) + 0.5) / static_cast<double>(samples));
      double const angle = static_cast<double>(i) * goldenAngle;
      double const toward = std::sqrt(std::max(1.0 - from * from, 0.0));
      glm::dvec3 const normal = first * (from * std::cos(angle)) + second * (from * std::sin(angle)) + axis * toward;
      glm::dvec3 const point = target.centre + normal * target.radius;
      glm::dvec3 const toStar = star.centre - point;
      double const cosine = glm::dot(normal, toStar) / lengthOf(toStar);
      if (!(cosine > 0.0)) {
        continue;
      }
      total += cosine;
      seen += cosine * visibleFraction(point, star, occluders);
    }
  }
  return total > 0.0 ? seen / total : visibleFraction(target.centre, star, occluders);
}

double surroundingVisible(glm::dvec3 const &point, glm::dvec3 const &up, double reach, Ball const &star, std::span<Ball const> occluders) noexcept {
  double const length = lengthOf(up);
  if (!(reach > 0.0) || !(length > 0.0)) {
    return visibleFraction(point, star, occluders);
  }
  glm::dvec3 first;
  glm::dvec3 second;
  across(up / length, first, second);
  double sum = 0.0;
  for (std::uint32_t i = 0; i < surroundingPoints; ++i) {
    double const angle = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(surroundingPoints);
    sum += visibleFraction(point + (first * std::cos(angle) + second * std::sin(angle)) * reach, star, occluders);
  }
  return sum / static_cast<double>(surroundingPoints);
}

} // namespace stars
