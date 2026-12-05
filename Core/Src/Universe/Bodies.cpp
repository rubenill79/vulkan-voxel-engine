#include "Universe/Bodies.hpp"

#include <cmath>
#include <format>
#include <map>
#include <set>

#include "Math/TrigDouble.hpp"
#include "Universe/BodyPhysics.hpp"
#include "Universe/Clock.hpp"
#include "Universe/Pose.hpp"

namespace universe {

namespace {

constexpr double degreesToRadians = detail::bodyPi / 180.0;
constexpr double radiansToDegrees = 180.0 / detail::bodyPi;
/** A given period may differ from Kepler's by this much (a share of it) before the system says so. */
constexpr double periodTolerance = 0.01;

bool finite(glm::vec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

/** The front half of every message: `$.bodies[3] ("moon")` and, when there is one, `.field`. */
std::string where(std::size_t index, BodyEntry const &body, std::string_view field) {
  return std::format("$.bodies[{}] (\"{}\"){}{}", index, body.name, field.empty() ? "" : ".", field);
}

/** Whether `seconds` is a period the clock can count: finite and at least one tick (a zero or a negative length is under it). */
bool isUsablePeriod(double seconds) noexcept { return std::isfinite(seconds) && durationFromSeconds(seconds).ticks > 0; }

/** The turn of an `Rz` about +z by `degrees`. */
glm::dquat turnAboutZ(double degrees) noexcept { return axisAngle(glm::dvec3(0.0, 0.0, 1.0), degrees * degreesToRadians); }
glm::dquat turnAboutX(double degrees) noexcept { return axisAngle(glm::dvec3(1.0, 0.0, 0.0), degrees * degreesToRadians); }

/** A `FrameEntry` whose turn is `q`. */
void setTurn(FrameEntry &entry, glm::dquat const &q) noexcept {
  AxisAngleDegrees const turn = axisAngleOf(q);
  entry.axis = turn.axis;
  entry.angle = turn.degrees;
}

/** A body frame: a `Spin` frame that puts +z at the pole, in the axes of its parent, and turns from W0 at the period (about -z, with the phase negated, when the period is negative). */
FrameEntry bodyFrameOf(BodyEntry const &body, std::string parent, glm::dquat const &orientationInParent) {
  BodyRotation const &rotation = *body.rotation;
  FrameEntry frame;
  frame.name = body.name + ".body";
  frame.parent = std::move(parent);
  frame.motion = FrameMotion::Spin;
  setTurn(frame, orientationInParent);
  bool const retrograde = rotation.periodSeconds < 0.0;
  frame.spin.axis = glm::dvec3(0.0, 0.0, retrograde ? -1.0 : 1.0);
  frame.spin.phaseAtEpoch = retrograde ? -rotation.primeMeridianAtEpoch : rotation.primeMeridianAtEpoch;
  frame.spin.periodSeconds = retrograde ? -rotation.periodSeconds : rotation.periodSeconds;
  return frame;
}

/** The first thing wrong with a body's photometry: the field (from `photometry`) and why; none when it is usable. */
std::optional<std::pair<std::string, std::string>> checkPhotometry(BodyEntry const &body) {
  BodyPhotometry const &photometry = *body.photometry;
  auto const wrong = [](std::string field, std::string what) { return std::optional(std::pair(std::move(field), std::move(what))); };
  if (body.kind == BodyKind::Star) {
    return wrong("photometry", "is set: a star's light is its luminosity");
  }
  if (photometry.segments.empty() || photometry.segments.size() > maxPhaseSegments) {
    return wrong("photometry.segments", std::format("has {} segments, not from 1 to {} (leave `photometry` out for a Lambert sphere)", photometry.segments.size(), maxPhaseSegments));
  }
  double before = 0.0;
  for (std::size_t i = 0; i < photometry.segments.size(); ++i) {
    PhaseSegment const &segment = photometry.segments[i];
    std::string const at = std::format("photometry.segments[{}]", i);
    if (!(segment.upTo > before && segment.upTo <= 180.0)) {
      return wrong(at + ".upTo", std::format("is {}, not above {} (where the segment starts) and at most 180 degrees", segment.upTo, before));
    }
    before = segment.upTo;
    if (!std::isfinite(segment.magnitude)) {
      return wrong(at + ".magnitude", "is not finite");
    }
    auto const terms = [&](char const *name, std::vector<double> const &polynomial) -> std::optional<std::pair<std::string, std::string>> {
      if (polynomial.size() > maxPhaseTerms) {
        return wrong(std::format("{}.{}", at, name), std::format("has {} terms, over {}", polynomial.size(), maxPhaseTerms));
      }
      for (std::size_t term = 0; term < polynomial.size(); ++term) {
        if (!std::isfinite(polynomial[term])) {
          return wrong(std::format("{}.{}[{}]", at, name, term), "is not finite");
        }
      }
      return std::nullopt;
    };
    if (auto const problem = terms("coefficients", segment.coefficients)) {
      return problem;
    }
    if (auto const problem = terms("flux", segment.flux)) {
      return problem;
    }
    if (segment.rings) {
      RingLight const &rings = *segment.rings;
      if (!std::isfinite(rings.perSineTilt) || !std::isfinite(rings.surge)) {
        return wrong(at + ".rings", "has a magnitude that is not finite");
      }
      if (!(std::isfinite(rings.surgeRate) && rings.surgeRate >= 0.0)) {
        return wrong(at + ".rings.surgeRate", std::format("is {}, not a rate of 0 or more for each degree", rings.surgeRate));
      }
      if (!body.rotation) {
        return wrong(at + ".rings", "needs a `rotation`: the rings' tilt is measured from the pole");
      }
    }
  }
  if (!std::isfinite(photometry.perDegreeOfSubLatitude)) {
    return wrong("photometry.perDegreeOfSubLatitude", "is not finite");
  }
  if (photometry.perDegreeOfSubLatitude != 0.0 && !body.rotation) {
    return wrong("photometry.perDegreeOfSubLatitude", "needs a `rotation`: the latitudes are measured from the pole");
  }
  return std::nullopt;
}

/** The first thing wrong with a body's rings: the field (from `rings`) and why; none when they are usable. */
std::optional<std::pair<std::string, std::string>> checkRings(BodyEntry const &body) {
  auto const wrong = [](std::string field, std::string what) { return std::optional(std::pair(std::move(field), std::move(what))); };
  if (body.kind == BodyKind::Star) {
    return wrong("rings", "are set: a star has none");
  }
  if (body.rings.size() > maxRingBands) {
    return wrong("rings", std::format("has {} bands, over {}", body.rings.size(), maxRingBands));
  }
  if (!body.rotation) {
    return wrong("rings", "needs a `rotation`: the rings lie in the plane of the equator");
  }
  double before = body.radius;
  for (std::size_t i = 0; i < body.rings.size(); ++i) {
    RingBand const &band = body.rings[i];
    std::string const at = std::format("rings[{}]", i);
    if (!(band.inner >= before)) {
      return wrong(at + ".inner", std::format("is {:.15g} m, not at least {:.15g} m ({})", band.inner, before, i == 0 ? "the body's surface" : "the outer edge of the band before"));
    }
    if (!(band.outer > band.inner && std::isfinite(band.outer))) {
      return wrong(at + ".outer", std::format("is {:.15g} m, not above the inner edge at {:.15g} m", band.outer, band.inner));
    }
    before = band.outer;
    if (!(band.opticalDepth > 0.0 && band.opticalDepth <= maxRingOpticalDepth)) {
      return wrong(at + ".opticalDepth", std::format("is {}, not above 0 and at most {}", band.opticalDepth, maxRingOpticalDepth));
    }
    if (!(band.albedo >= 0.0 && band.albedo <= 1.0)) {
      return wrong(at + ".albedo", std::format("is {}, not from 0 to 1", band.albedo));
    }
  }
  return std::nullopt;
}

/** The pole of an IAU right ascension and declination (degrees) as a unit vector in the ICRF. */
glm::dvec3 poleVector(double rightAscensionDegrees, double declinationDegrees) noexcept {
  double sineA = 0.0;
  double cosineA = 0.0;
  double sineD = 0.0;
  double cosineD = 0.0;
  math::sincos(rightAscensionDegrees * degreesToRadians, sineA, cosineA);
  math::sincos(declinationDegrees * degreesToRadians, sineD, cosineD);
  return {cosineD * cosineA, cosineD * sineA, sineD};
}

} // namespace

BodyInfo const *BuiltSystem::find(std::string_view name) const noexcept {
  for (BodyInfo const &body : bodies) {
    if (body.name == name) {
      return &body;
    }
  }
  return nullptr;
}

glm::dquat poleOrientation(double rightAscensionDegrees, double declinationDegrees) noexcept {
  return multiply(turnAboutZ(rightAscensionDegrees + 90.0), turnAboutX(90.0 - declinationDegrees));
}

AxisAngleDegrees axisAngleOf(glm::dquat const &q) noexcept {
  glm::dquat r = normalized(q);
  if (r.w < 0.0) {
    r = {-r.w, -r.x, -r.y, -r.z};
  }
  double const sine = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
  if (!(sine > 0.0)) {
    return {};
  }
  return {{r.x / sine, r.y / sine, r.z / sine}, 2.0 * math::atan2(sine, r.w) * radiansToDegrees};
}

std::expected<BuiltSystem, std::string> buildSystem(SystemFile const &file) {
  BuiltSystem built;
  std::vector<BodyEntry> const &bodies = file.bodies;
  auto const failAt = [](std::string const &place, std::string const &what) -> std::unexpected<std::string> { return std::unexpected(std::format("{} {}", place, what)); };

  if (!std::isfinite(file.plane.poleRightAscension)) {
    return failAt("$.plane.poleRightAscension", "is not finite");
  }
  if (!(file.plane.poleDeclination >= -90.0 && file.plane.poleDeclination <= 90.0)) {
    return failAt("$.plane.poleDeclination", std::format("is {}, not from -90 to 90 degrees", file.plane.poleDeclination));
  }
  if (bodies.empty()) {
    return failAt("$.bodies", "is empty: a system has at least its star");
  }

  std::map<std::string, std::size_t, std::less<>> indexOf;
  std::set<std::string, std::less<>> frameNames;
  std::vector<double> distances(bodies.size(), 0.0);

  for (std::size_t index = 0; index < bodies.size(); ++index) {
    BodyEntry const &body = bodies[index];
    auto const fail = [&](std::string_view field, std::string const &what) -> std::unexpected<std::string> { return failAt(where(index, body, field), what); };

    if (body.name.empty()) {
      return fail("name", "is empty");
    }
    if (body.name.size() > maxBodyNameBytes) {
      return fail("name", std::format("is {} bytes long, over the most a body's name may be ({})", body.name.size(), maxBodyNameBytes));
    }
    if (indexOf.contains(body.name)) {
      return fail("name", "is used by an earlier body");
    }
    // The frames this body makes must not be another body's: a body called "earth.body" beside an earth that turns would be.
    std::vector<std::string> frames{body.name};
    if (body.rotation) {
      frames.push_back(body.name + ".body");
    }
    if (index == 0) {
      frames.push_back(body.name + ".plane");
    }
    for (std::string const &frame : frames) {
      if (!frameNames.insert(frame).second) {
        return fail("name", std::format("makes the frame \"{}\", which another body's frame already is", frame));
      }
    }

    if (!(std::isfinite(body.radius) && body.radius > 0.0)) {
      return fail("radius", std::format("is {}, not a length above zero in metres", body.radius));
    }
    if (!(std::isfinite(body.gm) && body.gm > 0.0)) {
      return fail("gm", std::format("is {}, not a gravitational parameter above zero in m^3/s^2", body.gm));
    }
    if (!(body.bondAlbedo >= 0.0 && body.bondAlbedo <= 1.0)) {
      return fail("bondAlbedo", std::format("is {}, not from 0 to 1", body.bondAlbedo));
    }
    if (!finite(body.colour) || body.colour.x < 0.0f || body.colour.y < 0.0f || body.colour.z < 0.0f) {
      return fail("colour", "has a component that is not finite or is negative");
    }
    bool const isStar = body.kind == BodyKind::Star;
    if (isStar && !(std::isfinite(body.luminosity) && body.luminosity > 0.0)) {
      return fail("luminosity", std::format("is {}, not a power above zero in watts: a star shines", body.luminosity));
    }
    if (!isStar && body.luminosity != 0.0) {
      return fail("luminosity", std::format("is {}, not 0: only a star has a luminosity", body.luminosity));
    }

    if (body.rotation) {
      BodyRotation const &rotation = *body.rotation;
      if (!std::isfinite(rotation.poleRightAscension)) {
        return fail("rotation.poleRightAscension", "is not finite");
      }
      if (!(rotation.poleDeclination >= -90.0 && rotation.poleDeclination <= 90.0)) {
        return fail("rotation.poleDeclination", std::format("is {}, not from -90 to 90 degrees", rotation.poleDeclination));
      }
      if (!std::isfinite(rotation.primeMeridianAtEpoch)) {
        return fail("rotation.primeMeridianAtEpoch", "is not finite");
      }
      if (!isUsablePeriod(std::abs(rotation.periodSeconds))) {
        return fail("rotation.periodSeconds", std::format("is {}, not a number of seconds that is not zero and at least a tick of the clock in size (negative turns the other way)", rotation.periodSeconds));
      }
    }
    if (std::optional<std::string> const problem = body.atmosphere ? atmosphere::checkAtmosphere(*body.atmosphere, body.radius) : std::nullopt) {
      return fail("atmosphere", std::format("is not usable: {}", *problem));
    }
    if (body.photometry) {
      if (std::optional<std::pair<std::string, std::string>> const problem = checkPhotometry(body)) {
        return fail(problem->first, problem->second);
      }
    }
    if (!body.rings.empty()) {
      if (std::optional<std::pair<std::string, std::string>> const problem = checkRings(body)) {
        return fail(problem->first, problem->second);
      }
    }

    BodyInfo info;
    info.name = body.name;
    info.parent = body.parent;
    info.kind = body.kind;
    info.orbitFrame = body.name;
    info.bodyFrame = body.rotation ? body.name + ".body" : std::string();
    info.radius = body.radius;
    info.gm = body.gm;
    info.bondAlbedo = body.bondAlbedo;
    info.colour = body.colour;
    info.luminosity = body.luminosity;
    info.atmosphere = body.atmosphere;
    info.photometry = body.photometry;
    info.rings = body.rings;
    if (body.rotation) {
      info.pole = poleVector(body.rotation->poleRightAscension, body.rotation->poleDeclination);
    }
    info.surfaceGravity = surfaceGravity(body.gm, body.radius);
    info.escapeSpeed = escapeSpeed(body.gm, body.radius);

    if (index == 0) {
      if (!body.parent.empty()) {
        return fail("parent", std::format("is \"{}\": the first body is the root and has no parent", body.parent));
      }
      if (!isStar) {
        return fail("kind", "is not Star: the first body is the root, and the light comes from it");
      }
      if (body.orbit) {
        return fail("orbit", "is set: the root has no orbit");
      }
    } else {
      if (body.parent.empty()) {
        return fail("parent", "is empty: only the first body is the root");
      }
      auto const parentIt = indexOf.find(body.parent);
      if (parentIt == indexOf.end()) {
        return fail("parent", std::format("is \"{}\", which is not the name of an earlier body", body.parent));
      }
      std::size_t const parentIndex = parentIt->second;
      BodyEntry const &parent = bodies[parentIndex];
      if (body.kind == BodyKind::Planet && parent.kind != BodyKind::Star) {
        return fail("parent", std::format("is \"{}\", which is not a star: a planet orbits a star", body.parent));
      }
      if (body.kind == BodyKind::Moon && parent.kind == BodyKind::Star) {
        return fail("parent", std::format("is \"{}\", which is a star: a moon orbits a planet or another moon", body.parent));
      }
      if (!body.orbit) {
        return fail("orbit", "is missing: only the first body has none");
      }
      BodyOrbit const &orbit = *body.orbit;
      if (!(std::isfinite(orbit.semiMajorAxis) && orbit.semiMajorAxis > 0.0)) {
        return fail("orbit.semiMajorAxis", std::format("is {}, not a positive length in metres", orbit.semiMajorAxis));
      }
      if (!(orbit.eccentricity >= 0.0 && orbit.eccentricity <= 0.99)) {
        return fail("orbit.eccentricity", std::format("is {}, not from 0 to 0.99", orbit.eccentricity));
      }
      if (!std::isfinite(orbit.inclination)) {
        return fail("orbit.inclination", "is not finite");
      }
      if (!std::isfinite(orbit.longitudeOfAscendingNode)) {
        return fail("orbit.longitudeOfAscendingNode", "is not finite");
      }
      if (!std::isfinite(orbit.argumentOfPeriapsis)) {
        return fail("orbit.argumentOfPeriapsis", "is not finite");
      }
      if (!std::isfinite(orbit.meanAnomalyAtEpoch)) {
        return fail("orbit.meanAnomalyAtEpoch", "is not finite");
      }
      OrbitRatesData const &rates = orbit.rates;
      if (!std::isfinite(rates.semiMajorAxis)) {
        return fail("orbit.rates.semiMajorAxis", "is not finite");
      }
      if (!std::isfinite(rates.eccentricity)) {
        return fail("orbit.rates.eccentricity", "is not finite");
      }
      if (!std::isfinite(rates.inclination)) {
        return fail("orbit.rates.inclination", "is not finite");
      }
      if (!std::isfinite(rates.longitudeOfAscendingNode)) {
        return fail("orbit.rates.longitudeOfAscendingNode", "is not finite");
      }
      if (!std::isfinite(rates.argumentOfPeriapsis)) {
        return fail("orbit.rates.argumentOfPeriapsis", "is not finite");
      }
      if (!(std::isfinite(orbit.periodSeconds) && (orbit.periodSeconds == 0.0 || isUsablePeriod(orbit.periodSeconds)))) {
        return fail("orbit.periodSeconds", std::format("is {}, not 0 (derive it) or a number of seconds of at least a tick of the clock", orbit.periodSeconds));
      }
      double const periapsis = orbit.semiMajorAxis * (1.0 - orbit.eccentricity);
      if (!(periapsis > parent.radius + body.radius)) {
        return fail("orbit.semiMajorAxis", std::format("gives a periapsis of {} m, not outside the radius of \"{}\" ({} m) plus its own ({} m)", periapsis, parent.name, parent.radius, body.radius));
      }
      double const derived = orbitalPeriod(orbit.semiMajorAxis, parent.gm + body.gm);
      if (!isUsablePeriod(derived)) {
        return fail("orbit.semiMajorAxis", std::format("and the gravitational parameters give a period of {} s, not one the clock can count", derived));
      }
      double const period = orbit.periodSeconds == 0.0 ? derived : orbit.periodSeconds;
      if (orbit.periodSeconds != 0.0 && std::abs(orbit.periodSeconds - derived) > periodTolerance * derived) {
        built.warnings.push_back(std::format("{} is {} s, not the {} s that Kepler's third law gives for its semi-major axis and the gravitational parameters (more than {}% apart)",
                                             where(index, body, "orbit.periodSeconds"), orbit.periodSeconds, derived, periodTolerance * 100.0));
      }

      if (orbit.periodSeconds == 0.0 && orbit.rates.argumentOfPeriapsis != 0.0) {
        built.warnings.push_back(std::format("{} is derived from Kepler's third law while the argument of periapsis has a rate: the period of the mean anomaly is then the anomalistic one, "
                                             "which that law does not give (give `periodSeconds`)", where(index, body, "orbit.periodSeconds")));
      }

      info.semiMajorAxis = orbit.semiMajorAxis;
      info.eccentricity = orbit.eccentricity;
      info.orbitalPeriod = period;
      info.derivedPeriod = derived;
      info.hillRadius = hillRadius(orbit.semiMajorAxis, orbit.eccentricity, body.gm, parent.gm);
      // The light a body gets is its planet's: a moon is as far from the star as the planet it orbits (to within its own orbit).
      info.distanceFromStar = parentIndex == 0 ? orbit.semiMajorAxis : distances[parentIndex];
      info.solarFlux = solarFlux(bodies[0].luminosity, info.distanceFromStar);
      info.equilibriumTemperature = equilibriumTemperature(info.solarFlux, body.bondAlbedo);
      distances[index] = info.distanceFromStar;

      // A moon keeps its orbit inside its parent's Hill sphere: the parent's, about its own parent (the kinds are checked above: the only body whose parent is not the root is a moon).
      if (parentIndex != 0) {
        double const parentHill = built.bodies[parentIndex].hillRadius;
        double const apoapsis = orbit.semiMajorAxis * (1.0 + orbit.eccentricity);
        if (apoapsis > parentHill) {
          built.warnings.push_back(std::format("{} gives an apoapsis of {} m, outside the Hill sphere of \"{}\" ({} m): a moon there would not stay", where(index, body, "orbit.semiMajorAxis"),
                                               apoapsis, parent.name, parentHill));
        }
      }
    }

    indexOf.emplace(body.name, index);
    built.bodies.push_back(std::move(info));
  }

  // The frames: the root, its body frame, the plane; then each body's orbit frame and body frame. A parent's frames come before its children's.
  glm::dquat const planeToIcrf = poleOrientation(file.plane.poleRightAscension, file.plane.poleDeclination);
  glm::dquat const icrfToPlane = conjugate(planeToIcrf);
  std::string const &root = bodies[0].name;
  {
    FrameEntry frame;
    frame.name = root;
    built.frames.push_back(frame);
  }
  if (bodies[0].rotation) {
    BodyRotation const &rotation = *bodies[0].rotation;
    built.frames.push_back(bodyFrameOf(bodies[0], root, poleOrientation(rotation.poleRightAscension, rotation.poleDeclination)));
  }
  {
    FrameEntry plane;
    plane.name = root + ".plane";
    plane.parent = root;
    setTurn(plane, planeToIcrf);
    built.frames.push_back(plane);
  }
  for (std::size_t index = 1; index < bodies.size(); ++index) {
    BodyEntry const &body = bodies[index];
    BodyOrbit const &orbit = *body.orbit;
    FrameEntry frame;
    frame.name = body.name;
    frame.parent = bodies[indexOf.find(body.parent)->second].name;
    if (indexOf.find(body.parent)->second == 0) {
      frame.parent = root + ".plane";
    }
    frame.motion = FrameMotion::Orbit;
    frame.orbit.semiMajorAxis = orbit.semiMajorAxis;
    frame.orbit.eccentricity = orbit.eccentricity;
    frame.orbit.inclination = orbit.inclination;
    frame.orbit.longitudeOfAscendingNode = orbit.longitudeOfAscendingNode;
    frame.orbit.argumentOfPeriapsis = orbit.argumentOfPeriapsis;
    frame.orbit.meanAnomalyAtEpoch = orbit.meanAnomalyAtEpoch;
    frame.orbit.periodSeconds = built.bodies[index].orbitalPeriod;
    frame.orbit.rates = orbit.rates;
    built.frames.push_back(frame);
    if (body.rotation) {
      BodyRotation const &rotation = *body.rotation;
      built.frames.push_back(bodyFrameOf(body, body.name, multiply(icrfToPlane, poleOrientation(rotation.poleRightAscension, rotation.poleDeclination))));
    }
  }
  return built;
}

namespace {

constexpr double secondsPerDay = 86400.0;
/** The light of the Earth's distance from the Sun at its mean distance, the solar constant of the IAU's nominal values, W/m^2: the unit of the table's "light" column. */
constexpr double earthLight = 1361.0;

std::string_view kindName(BodyKind kind) noexcept {
  switch (kind) {
  case BodyKind::Star:
    return "star";
  case BodyKind::Planet:
    return "planet";
  case BodyKind::Moon:
    return "moon";
  }
  return "?";
}

} // namespace

std::string formatSystem(BuiltSystem const &system) {
  std::string text = std::format("{:<12} {:<6} {:>12} {:>8} {:>11} {:>13} {:>8} {:>7}\n", "body", "kind", "radius km", "g m/s^2", "period d", "distance", "light", "Teq K");
  for (BodyInfo const &body : system.bodies) {
    std::string const distance = body.kind == BodyKind::Star ? "-" : body.kind == BodyKind::Planet ? std::format("{:.4f} AU", body.semiMajorAxis / astronomicalUnit) : std::format("{:.0f} km", body.semiMajorAxis / 1000.0);
    std::string const period = body.kind == BodyKind::Star ? "-" : std::format("{:.4f}", body.orbitalPeriod / secondsPerDay);
    std::string const light = body.kind == BodyKind::Star ? "-" : std::format("{:.4g}", body.solarFlux / earthLight);
    std::string const temperature = body.kind == BodyKind::Star ? "-" : std::format("{:.0f}", body.equilibriumTemperature);
    text += std::format("{:<12} {:<6} {:>12.1f} {:>8.2f} {:>11} {:>13} {:>8} {:>7}\n", body.name, kindName(body.kind), body.radius / 1000.0, body.surfaceGravity, period, distance, light, temperature);
  }
  for (std::string const &warning : system.warnings) {
    text += std::format("warning: {}\n", warning);
  }
  return text;
}

std::string formatBody(BodyInfo const &body) {
  std::string text = std::format("{} ({}{}{})\n", body.name, kindName(body.kind), body.parent.empty() ? "" : " of ", body.parent);
  text += std::format("  radius {:.3f} km, GM {:.6e} m^3/s^2, surface gravity {:.3f} m/s^2, escape speed {:.3f} km/s\n", body.radius / 1000.0, body.gm, body.surfaceGravity, body.escapeSpeed / 1000.0);
  if (body.kind == BodyKind::Star) {
    text += std::format("  luminosity {:.4e} W, colour {:.2f} {:.2f} {:.2f}\n", body.luminosity, body.colour.r, body.colour.g, body.colour.b);
  } else {
    text += std::format("  bond albedo {:.3f}, colour {:.2f} {:.2f} {:.2f}, {}\n", body.bondAlbedo, body.colour.r, body.colour.g, body.colour.b, body.atmosphere ? "with an atmosphere" : "no atmosphere");
    text += std::format("  orbit: a {:.6e} m, e {:.5f}, period {:.5f} d (Kepler's third law: {:.5f} d), Hill sphere {:.4e} m\n", body.semiMajorAxis, body.eccentricity, body.orbitalPeriod / secondsPerDay,
                        body.derivedPeriod / secondsPerDay, body.hillRadius);
    text += std::format("  the star's light here {:.2f} W/m^2 ({:.4g} of the Earth's, at {:.6e} m), equilibrium temperature {:.1f} K\n", body.solarFlux, body.solarFlux / earthLight, body.distanceFromStar,
                        body.equilibriumTemperature);
  }
  if (body.photometry && !body.photometry->segments.empty()) {
    BodyPhotometry const &photometry = *body.photometry;
    bool rings = false;
    for (PhaseSegment const &segment : photometry.segments) {
      rings = rings || segment.rings.has_value();
    }
    text += std::format("  brightness (V): V(1,0) {:.3f}, phase segments {} to {:.1f} degrees{}{}\n", photometry.segments.front().magnitude, photometry.segments.size(),
                        photometry.segments.back().upTo, rings ? ", rings" : "", photometry.perDegreeOfSubLatitude != 0.0 ? ", sub-latitude term" : "");
  }
  if (!body.rings.empty()) {
    text += std::format("  rings: {} bands from {:.0f} to {:.0f} km\n", body.rings.size(), body.rings.front().inner / 1000.0, body.rings.back().outer / 1000.0);
  }
  text += std::format("  frames: \"{}\"{}\n", body.orbitFrame, body.bodyFrame.empty() ? "" : std::format(" and \"{}\"", body.bodyFrame));
  return text;
}

} // namespace universe
