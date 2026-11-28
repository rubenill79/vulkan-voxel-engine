#include "Exposure/Exposure.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace exposure {

namespace {

/** A unit vector, or nothing for one with no direction. */
std::optional<glm::dvec3> unit(glm::dvec3 const &v) noexcept {
  double const length2 = v.x * v.x + v.y * v.y + v.z * v.z;
  if (!(length2 > 0.0) || !std::isfinite(length2)) {
    return std::nullopt;
  }
  return v / std::sqrt(length2);
}

double luminanceAt(LightQuery const &query, double height, double sunMu) {
  double const mu = std::clamp(sunMu, -1.0, 1.0);
  if (!query.air) {
    return static_cast<double>(query.groundAlbedo) * std::max(mu, 0.0) / std::numbers::pi;
  }
  atmosphere::Shell const shell = atmosphere::shellOf(*query.air, query.planetRadius);
  // The ground's light: the sun's through the air to the surface (the planet's own shadow included), by the cosine of its angle, spread by a Lambertian surface.
  glm::dvec3 const reaches = atmosphere::sunLightAt(*query.air, shell, query.planetRadius, mu, query.steps);
  double const albedo = luminanceOf(glm::dvec3(query.air->groundAlbedo));
  double const ground = albedo * luminanceOf(reaches) * std::max(mu, 0.0) / std::numbers::pi;

  // The sky overhead: a view straight up from the camera, the sun in the plane of the vertical and a horizontal.
  atmosphere::SkyQuery sky;
  sky.height = std::min(std::max(height, 0.0), query.air->height);
  sky.view = glm::dvec3(0.0, 1.0, 0.0);
  sky.sun = glm::dvec3(std::sqrt(std::max(0.0, 1.0 - mu * mu)), mu, 0.0);
  sky.steps = query.steps;
  atmosphere::Sky const seen = atmosphere::skyReference(*query.air, shell, sky);
  return std::max(ground, luminanceOf(seen.inScattered));
}

/** The cosine of the sun to the vertical, or nothing for a query with no direction. */
std::optional<double> sunCosine(LightQuery const &query) noexcept {
  std::optional<glm::dvec3> const up = unit(query.up);
  std::optional<glm::dvec3> const sun = unit(query.sun);
  if (!up || !sun) {
    return std::nullopt;
  }
  return glm::dot(*up, *sun);
}

/** Whether the noon's luminance is the same for two queries: it depends on the air, the radius, the albedo of an airless ground and the steps, and on nothing else. */
bool sameReference(LightQuery const &a, LightQuery const &b) noexcept {
  return a.air == b.air && a.planetRadius == b.planetRadius && a.groundAlbedo == b.groundAlbedo && a.steps == b.steps;
}

} // namespace

double luminanceOf(glm::dvec3 const &rgb) noexcept { return 0.2126 * rgb.x + 0.7152 * rgb.y + 0.0722 * rgb.z; }

double sceneLuminance(LightQuery const &query) {
  std::optional<glm::dvec3> const up = unit(query.up);
  std::optional<glm::dvec3> const sun = unit(query.sun);
  if (!up || !sun) {
    return 0.0;
  }
  return luminanceAt(query, query.cameraHeight, glm::dot(*up, *sun));
}

double referenceLuminance(LightQuery const &query) { return luminanceAt(query, 0.0, 1.0); }

double lightRatio(LightQuery const &query) {
  double const reference = referenceLuminance(query);
  if (!(reference > 0.0)) {
    return 0.0;
  }
  return std::max(sceneLuminance(query) / reference, 0.0);
}

double exposureFor(double ratio, double maxExposure) noexcept {
  double const cap = std::isnan(maxExposure) ? 1.0 : std::max(maxExposure, 1.0);
  if (!(ratio > 0.0)) {
    return cap;
  }
  return std::clamp(1.0 / ratio, 1.0, cap);
}

double adaptExposure(double current, double target, double dt, double fallTime, double riseTime) noexcept {
  bool const targetOk = target > 0.0 && std::isfinite(target);
  if (!targetOk) {
    return 1.0;
  }
  if (!(current > 0.0) || !std::isfinite(current)) {
    return target;
  }
  if (!(dt > 0.0)) {
    return current;
  }
  double const tau = target < current ? fallTime : riseTime;
  if (!(tau > 0.0)) {
    return target;
  }
  double const fraction = 1.0 - std::exp(-dt / tau);
  return std::exp(std::log(current) + (std::log(target) - std::log(current)) * fraction);
}

LightMeter::LightMeter(jobs::JobSystem &jobs) : jobs_(jobs) {}

LightMeter::~LightMeter() { jobs_.wait(group_); }

bool LightMeter::moved(LightQuery const &asked, LightQuery const &now) noexcept {
  if (!sameReference(asked, now)) {
    return true;
  }
  double const tolerance = 20.0 + 0.02 * std::max(asked.cameraHeight, 0.0);
  if (!(std::abs(now.cameraHeight - asked.cameraHeight) <= tolerance)) {
    return true;
  }
  std::optional<double> const before = sunCosine(asked);
  std::optional<double> const after = sunCosine(now);
  if (before.has_value() != after.has_value()) {
    return true;
  }
  return before && std::abs(*after - *before) > 0.002;
}

double LightMeter::update(LightQuery const &query) {
  if (group_.isDone() && (!asked_ || moved(*asked_, query))) {
    jobs_.wait(group_);
    asked_ = query;
    ++started_;
    jobs_.submit(group_, [this, query]() noexcept { measure(query); }, jobs::Priority::Background, "light meter");
  }
  return ratio();
}

void LightMeter::measure(LightQuery const &query) noexcept {
  if (!referenceOf_ || !sameReference(*referenceOf_, query)) {
    reference_ = referenceLuminance(query);
    referenceOf_ = query;
    references_.fetch_add(1, std::memory_order_relaxed);
  }
  double const measured = reference_ > 0.0 ? std::max(sceneLuminance(query) / reference_, 0.0) : 0.0;
  ratio_.store(measured, std::memory_order_release);
  finished_.fetch_add(1, std::memory_order_release);
}

LightMeter::Stats LightMeter::stats() const noexcept {
  return Stats{started_, finished_.load(std::memory_order_acquire), references_.load(std::memory_order_relaxed)};
}

void LightMeter::waitIdle() { jobs_.wait(group_); }

} // namespace exposure
