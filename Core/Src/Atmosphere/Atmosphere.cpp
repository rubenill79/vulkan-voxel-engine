#include "Atmosphere/Atmosphere.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace atmosphere {

namespace {

constexpr double perMegametre = 1.0e-6;
constexpr double pi = std::numbers::pi;
constexpr double goldenAngle = 2.399963229728653; // pi (3 - sqrt 5)

/** The unit interval onto the centres of a table of `size` texels: the half-texel offsets that keep a lookup of 0 and of 1 inside the first and last texel's own values. */
double unitToSub(double x, std::uint32_t size) noexcept {
  double const n = static_cast<double>(size);
  return 0.5 / n + x * (1.0 - 1.0 / n);
}

double subToUnit(double u, std::uint32_t size) noexcept {
  double const n = static_cast<double>(size);
  return (u - 0.5 / n) / (1.0 - 1.0 / n);
}

bool inRange(double value, double lowest, double highest) noexcept { return std::isfinite(value) && value >= lowest && value <= highest; }

bool coefficientOk(glm::dvec3 const &value) noexcept {
  return inRange(value.x, 0.0, 1.0e4) && inRange(value.y, 0.0, 1.0e4) && inRange(value.z, 0.0, 1.0e4);
}

/** Division that leaves a channel with nothing to divide by at the step's own length: `(S - S T) / sigma` is `S dt` as `sigma` goes to 0. */
double integrateStep(double source, double extinction, double stepTransmittance, double dt) noexcept {
  return extinction > 1.0e-12 ? (source - source * stepTransmittance) / extinction : source * dt;
}

glm::dvec3 integrateStep(glm::dvec3 const &source, glm::dvec3 const &extinction, glm::dvec3 const &stepTransmittance, double dt) noexcept {
  return {integrateStep(source.x, extinction.x, stepTransmittance.x, dt), integrateStep(source.y, extinction.y, stepTransmittance.y, dt),
          integrateStep(source.z, extinction.z, stepTransmittance.z, dt)};
}

glm::dvec3 exponentOf(glm::dvec3 const &value) noexcept { return {std::exp(value.x), std::exp(value.y), std::exp(value.z)}; }

} // namespace

AtmosphereDesc earthAtmosphere() { return AtmosphereDesc{}; }

std::optional<std::string> checkAtmosphere(AtmosphereDesc const &desc, double planetRadius) {
  if (!inRange(planetRadius, 1.0, 1.0e9)) {
    return std::format("an atmosphere's planet has a radius of {}, not a finite number from 1 to 1e9 metres", planetRadius);
  }
  if (!inRange(desc.height, 1.0, 0.5 * planetRadius)) {
    return std::format("an atmosphere's height is {}, not a finite number from 1 metre to half the planet's radius ({})", desc.height, 0.5 * planetRadius);
  }
  if (!inRange(desc.rayleighScaleHeight, 1.0, 1.0e9)) {
    return std::format("an atmosphere's Rayleigh scale height is {}, not a finite number from 1 to 1e9 metres", desc.rayleighScaleHeight);
  }
  if (!inRange(desc.mieScaleHeight, 1.0, 1.0e9)) {
    return std::format("an atmosphere's Mie scale height is {}, not a finite number from 1 to 1e9 metres", desc.mieScaleHeight);
  }
  if (!coefficientOk(desc.rayleighScattering)) {
    return std::format("an atmosphere's Rayleigh scattering ({}, {}, {}) is not three finite numbers from 0 to 10,000 per megametre", desc.rayleighScattering.x,
                       desc.rayleighScattering.y, desc.rayleighScattering.z);
  }
  if (!coefficientOk(desc.mieScattering)) {
    return std::format("an atmosphere's Mie scattering ({}, {}, {}) is not three finite numbers from 0 to 10,000 per megametre", desc.mieScattering.x, desc.mieScattering.y,
                       desc.mieScattering.z);
  }
  if (!coefficientOk(desc.mieAbsorption)) {
    return std::format("an atmosphere's Mie absorption ({}, {}, {}) is not three finite numbers from 0 to 10,000 per megametre", desc.mieAbsorption.x, desc.mieAbsorption.y,
                       desc.mieAbsorption.z);
  }
  if (!coefficientOk(desc.ozoneAbsorption)) {
    return std::format("an atmosphere's ozone absorption ({}, {}, {}) is not three finite numbers from 0 to 10,000 per megametre", desc.ozoneAbsorption.x,
                       desc.ozoneAbsorption.y, desc.ozoneAbsorption.z);
  }
  if (!inRange(desc.mieAnisotropy, -0.999, 0.999)) {
    return std::format("an atmosphere's Mie anisotropy is {}, not a finite number from -0.999 to 0.999", desc.mieAnisotropy);
  }
  if (!inRange(desc.ozoneCenter, 0.0, 1.0e9)) {
    return std::format("an atmosphere's ozone layer is centred at {}, not a finite height from 0 to 1e9 metres", desc.ozoneCenter);
  }
  if (!inRange(desc.ozoneHalfWidth, 1.0, 1.0e9)) {
    return std::format("an atmosphere's ozone layer is {} metres wide on each side, not a finite number from 1 to 1e9", desc.ozoneHalfWidth);
  }
  if (!inRange(static_cast<double>(desc.groundAlbedo.x), 0.0, 1.0) || !inRange(static_cast<double>(desc.groundAlbedo.y), 0.0, 1.0) ||
      !inRange(static_cast<double>(desc.groundAlbedo.z), 0.0, 1.0)) {
    return std::format("an atmosphere's ground albedo ({}, {}, {}) is not three finite numbers from 0 to 1", desc.groundAlbedo.x, desc.groundAlbedo.y, desc.groundAlbedo.z);
  }
  if (!(std::isfinite(desc.sunAngularRadius) && desc.sunAngularRadius > 0.0 && desc.sunAngularRadius <= 0.5)) {
    return std::format("an atmosphere's sun has an angular radius of {}, not a finite number above 0 and at most half a radian", desc.sunAngularRadius);
  }
  return std::nullopt;
}

double Shell::horizon() const noexcept { return std::sqrt(std::max(top * top - radius * radius, 0.0)); }

Shell shellOf(AtmosphereDesc const &desc, double planetRadius) noexcept { return Shell{.radius = planetRadius, .top = planetRadius + desc.height}; }

// ---- Profiles ----

Densities densitiesAt(AtmosphereDesc const &desc, double height) noexcept {
  double const h = std::max(height, 0.0);
  return Densities{.rayleigh = std::exp(-h / desc.rayleighScaleHeight),
                   .mie = std::exp(-h / desc.mieScaleHeight),
                   .ozone = std::max(0.0, 1.0 - std::abs(h - desc.ozoneCenter) / desc.ozoneHalfWidth)};
}

Scattering scatteringAt(AtmosphereDesc const &desc, double height) noexcept {
  Densities const density = densitiesAt(desc, height);
  return Scattering{.rayleigh = desc.rayleighScattering * (perMegametre * density.rayleigh), .mie = desc.mieScattering * (perMegametre * density.mie)};
}

glm::dvec3 extinctionAt(AtmosphereDesc const &desc, double height) noexcept {
  Densities const density = densitiesAt(desc, height);
  return desc.rayleighScattering * (perMegametre * density.rayleigh) + (desc.mieScattering + desc.mieAbsorption) * (perMegametre * density.mie) +
         desc.ozoneAbsorption * (perMegametre * density.ozone);
}

double rayleighPhase(double cosTheta) noexcept { return 3.0 / (16.0 * pi) * (1.0 + cosTheta * cosTheta); }

double miePhase(double g, double cosTheta) noexcept {
  double const g2 = g * g;
  double const k = 3.0 / (8.0 * pi) * (1.0 - g2) / (2.0 + g2);
  return k * (1.0 + cosTheta * cosTheta) / std::pow(1.0 + g2 - 2.0 * g * cosTheta, 1.5);
}

// ---- Geometry ----

double distanceToTop(Shell const &shell, double r, double mu) noexcept {
  double const discriminant = r * r * (mu * mu - 1.0) + shell.top * shell.top;
  if (discriminant < 0.0) {
    return -1.0;
  }
  double const t = -r * mu + std::sqrt(discriminant);
  return t >= 0.0 ? t : -1.0;
}

bool hitsPlanet(Shell const &shell, double r, double mu) noexcept { return mu < 0.0 && r * r * (1.0 - mu * mu) < shell.radius * shell.radius; }

double distanceToPlanet(Shell const &shell, double r, double mu) noexcept {
  if (!(mu < 0.0)) {
    return -1.0;
  }
  double const discriminant = r * r * (mu * mu - 1.0) + shell.radius * shell.radius;
  if (discriminant < 0.0) {
    return -1.0;
  }
  return -r * mu - std::sqrt(discriminant);
}

// ---- The two tables ----

glm::dvec2 transmittanceUv(Shell const &shell, double r, double mu) noexcept {
  double const clampedR = std::clamp(r, shell.radius, shell.top);
  double const clampedMu = std::clamp(mu, -1.0, 1.0);
  double const horizon = shell.horizon();
  double const rho = std::sqrt(std::max(clampedR * clampedR - shell.radius * shell.radius, 0.0));
  double const discriminant = clampedR * clampedR * (clampedMu * clampedMu - 1.0) + shell.top * shell.top;
  double const d = std::max(-clampedR * clampedMu + std::sqrt(std::max(discriminant, 0.0)), 0.0);
  double const dMin = shell.top - clampedR;
  double const dMax = rho + horizon;
  double const xMu = dMax > dMin ? (d - dMin) / (dMax - dMin) : 0.0;
  double const xR = horizon > 0.0 ? rho / horizon : 0.0;
  return {unitToSub(std::clamp(xMu, 0.0, 1.0), transmittanceWidth), unitToSub(std::clamp(xR, 0.0, 1.0), transmittanceHeight)};
}

RayState transmittanceFromUv(Shell const &shell, glm::dvec2 uv) noexcept {
  double const xMu = std::clamp(subToUnit(uv.x, transmittanceWidth), 0.0, 1.0);
  double const xR = std::clamp(subToUnit(uv.y, transmittanceHeight), 0.0, 1.0);
  double const horizon = shell.horizon();
  double const rho = xR * horizon;
  double const r = std::sqrt(rho * rho + shell.radius * shell.radius);
  double const dMin = shell.top - r;
  double const dMax = rho + horizon;
  double const d = dMin + xMu * (dMax - dMin);
  double const mu = d == 0.0 ? 1.0 : std::clamp((horizon * horizon - rho * rho - d * d) / (2.0 * r * d), -1.0, 1.0);
  return RayState{.r = r, .mu = mu};
}

glm::dvec2 multiScatterUv(Shell const &shell, double r, double sunMu) noexcept {
  double const x = 0.5 + 0.5 * std::clamp(sunMu, -1.0, 1.0);
  double const y = std::clamp((r - shell.radius) / (shell.top - shell.radius), 0.0, 1.0);
  return {unitToSub(x, multiScatterSize), unitToSub(y, multiScatterSize)};
}

RayState multiScatterFromUv(Shell const &shell, glm::dvec2 uv) noexcept {
  double const x = std::clamp(subToUnit(uv.x, multiScatterSize), 0.0, 1.0);
  double const y = std::clamp(subToUnit(uv.y, multiScatterSize), 0.0, 1.0);
  return RayState{.r = shell.radius + y * (shell.top - shell.radius), .mu = 2.0 * x - 1.0};
}

// ---- The reference ----

glm::dvec3 transmittanceAlong(AtmosphereDesc const &desc, Shell const &shell, double r, double mu, double length, std::uint32_t steps) {
  if (!(length > 0.0) || steps == 0) {
    return glm::dvec3(1.0);
  }
  double const dt = length / static_cast<double>(steps);
  glm::dvec3 depth(0.0);
  for (std::uint32_t i = 0; i < steps; ++i) {
    double const t = (static_cast<double>(i) + 0.5) * dt;
    double const rt = std::sqrt(r * r + 2.0 * r * mu * t + t * t);
    depth += extinctionAt(desc, rt - shell.radius);
  }
  return exponentOf(-depth * dt);
}

glm::dvec3 transmittanceToTop(AtmosphereDesc const &desc, Shell const &shell, double r, double mu, std::uint32_t steps) {
  double const length = distanceToTop(shell, r, mu);
  return length > 0.0 ? transmittanceAlong(desc, shell, r, mu, length, steps) : glm::dvec3(1.0);
}

glm::dvec3 sunLightAt(AtmosphereDesc const &desc, Shell const &shell, double r, double sunMu, std::uint32_t steps) {
  if (hitsPlanet(shell, r, sunMu)) {
    return glm::dvec3(0.0);
  }
  return transmittanceToTop(desc, shell, r, sunMu, steps);
}

glm::dvec3 multiScatterDirection(std::uint32_t k) noexcept {
  double const z = 1.0 - (2.0 * static_cast<double>(k) + 1.0) / static_cast<double>(multiScatterDirections);
  double const ring = std::sqrt(std::max(0.0, 1.0 - z * z));
  double const phi = static_cast<double>(k) * goldenAngle;
  return {ring * std::cos(phi), z, ring * std::sin(phi)};
}

glm::dvec3 multipleScatteringAt(AtmosphereDesc const &desc, Shell const &shell, double r, double sunMu, std::uint32_t steps) {
  glm::dvec3 const origin(0.0, r, 0.0);
  double const sunSide = std::sqrt(std::max(0.0, 1.0 - sunMu * sunMu));
  glm::dvec3 const sun(sunSide, sunMu, 0.0);
  glm::dvec3 const albedo(desc.groundAlbedo);
  glm::dvec3 secondOrder(0.0);
  glm::dvec3 transfer(0.0);
  for (std::uint32_t k = 0; k < multiScatterDirections; ++k) {
    glm::dvec3 const omega = multiScatterDirection(k);
    bool const hitsGround = hitsPlanet(shell, r, omega.y);
    double const length = hitsGround ? distanceToPlanet(shell, r, omega.y) : distanceToTop(shell, r, omega.y);
    if (!(length > 0.0)) {
      continue;
    }
    double const dt = length / static_cast<double>(steps);
    glm::dvec3 throughput(1.0);
    glm::dvec3 radiance(0.0);
    glm::dvec3 again(0.0);
    for (std::uint32_t i = 0; i < steps; ++i) {
      glm::dvec3 const point = origin + omega * ((static_cast<double>(i) + 0.5) * dt);
      double const rp = glm::length(point);
      double const height = rp - shell.radius;
      Scattering const scatter = scatteringAt(desc, height);
      glm::dvec3 const scattering = scatter.rayleigh + scatter.mie;
      glm::dvec3 const extinction = extinctionAt(desc, height);
      glm::dvec3 const stepTransmittance = exponentOf(-extinction * dt);
      glm::dvec3 const sunLight = sunLightAt(desc, shell, rp, glm::dot(point, sun) / rp, transmittanceSteps);
      // The sun's light scattered once, isotropically (1 / 4 pi, which the mean over the sphere's 4 pi of solid angle cancels), and the share of a step's scattering that scatters on.
      radiance += throughput * integrateStep(sunLight * scattering / (4.0 * pi), extinction, stepTransmittance, dt);
      again += throughput * integrateStep(scattering, extinction, stepTransmittance, dt);
      throughput *= stepTransmittance;
    }
    if (hitsGround) {
      glm::dvec3 const ground = origin + omega * length;
      double const sunCos = glm::dot(ground, sun) / glm::length(ground);
      glm::dvec3 const sunLight = sunLightAt(desc, shell, shell.radius, sunCos, transmittanceSteps);
      radiance += throughput * sunLight * std::max(sunCos, 0.0) * albedo / pi;
    }
    secondOrder += radiance;
    transfer += again;
  }
  double const count = static_cast<double>(multiScatterDirections);
  glm::dvec3 const meanTransfer = transfer / count;
  return (secondOrder / count) / (glm::dvec3(1.0) - meanTransfer);
}

Sky skyReference(AtmosphereDesc const &desc, Shell const &shell, SkyQuery const &query) {
  double const r0 = shell.radius + query.height;
  glm::dvec3 const origin(0.0, r0, 0.0);
  glm::dvec3 const view = query.view;
  glm::dvec3 const sun = query.sun;
  Sky sky;
  double const b = glm::dot(origin, view);
  double const discriminant = b * b - (r0 * r0 - shell.top * shell.top);
  if (discriminant < 0.0) {
    return sky;
  }
  double const root = std::sqrt(discriminant);
  double const enter = -b - root;
  double const leave = -b + root;
  if (leave <= 0.0) {
    return sky;
  }
  double const start = std::max(enter, 0.0);
  double end = leave;
  if (hitsPlanet(shell, r0, view.y)) {
    end = std::min(end, distanceToPlanet(shell, r0, view.y));
  }
  if (query.distance) {
    end = std::min(end, *query.distance);
  }
  if (!(end > start) || query.steps == 0) {
    return sky;
  }
  double const dt = (end - start) / static_cast<double>(query.steps);
  double const cosTheta = glm::dot(view, sun);
  double const phaseRayleigh = rayleighPhase(cosTheta);
  double const phaseMie = miePhase(desc.mieAnisotropy, cosTheta);
  glm::dvec3 throughput(1.0);
  glm::dvec3 radiance(0.0);
  for (std::uint32_t i = 0; i < query.steps; ++i) {
    glm::dvec3 const point = origin + view * (start + (static_cast<double>(i) + 0.5) * dt);
    double const rp = glm::length(point);
    double const height = rp - shell.radius;
    double const sunMu = glm::dot(point, sun) / rp;
    Scattering const scatter = scatteringAt(desc, height);
    glm::dvec3 const scattering = scatter.rayleigh + scatter.mie;
    glm::dvec3 const extinction = extinctionAt(desc, height);
    glm::dvec3 const stepTransmittance = exponentOf(-extinction * dt);
    glm::dvec3 source = sunLightAt(desc, shell, rp, sunMu, 128) * (scatter.rayleigh * phaseRayleigh + scatter.mie * phaseMie);
    if (query.multipleScattering) {
      source += multipleScatteringAt(desc, shell, rp, sunMu) * scattering;
    }
    if (query.visible) {
      source *= query.visible(view * (start + (static_cast<double>(i) + 0.5) * dt));
    }
    radiance += throughput * integrateStep(source, extinction, stepTransmittance, dt);
    throughput *= stepTransmittance;
  }
  sky.inScattered = radiance;
  sky.transmittance = throughput;
  return sky;
}

} // namespace atmosphere
