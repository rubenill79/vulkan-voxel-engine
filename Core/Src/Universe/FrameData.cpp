#include "Universe/FrameData.hpp"

#include <cmath>
#include <format>

#include "Universe/Clock.hpp"
#include "Universe/Pose.hpp"

namespace universe {

namespace {

static_assert(static_cast<int>(FrameMotion::Fixed) == static_cast<int>(Motion::Fixed) && static_cast<int>(FrameMotion::Orbit) == static_cast<int>(Motion::Orbit) &&
              static_cast<int>(FrameMotion::Spin) == static_cast<int>(Motion::Spin));

constexpr double pi = 3.14159265358979323846;
constexpr double degrees = pi / 180.0;

bool finite(glm::dvec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/** The one place a message's front half is made, so that each names its frame the same way. */
std::string where(std::size_t index, FrameEntry const &entry, std::string_view field) {
  return std::format("$.frames[{}] (\"{}\"){}{}", index, entry.name, field.empty() ? "" : ".", field);
}

/** A period in seconds as the clock's ticks, or the reason it cannot be one. */
std::expected<Duration, std::string> periodOf(double seconds, std::string const &place) {
  if (!std::isfinite(seconds) || seconds <= 0.0) {
    return std::unexpected(std::format("{} is {}, not a positive number of seconds", place, seconds));
  }
  Duration const period = durationFromSeconds(seconds);
  if (period.ticks <= 0) {
    return std::unexpected(std::format("{} is {} s, which is less than a tick of the clock", place, seconds));
  }
  return period;
}

} // namespace

std::expected<BuiltFrames, std::string> buildFrames(std::span<FrameEntry const> entries) {
  BuiltFrames built;
  built.names.reserve(entries.size());
  for (std::size_t index = 0; index < entries.size(); ++index) {
    FrameEntry const &entry = entries[index];
    auto const fail = [&](std::string_view field, std::string const &what) -> std::unexpected<std::string> {
      return std::unexpected(std::format("{} {}", where(index, entry, field), what));
    };

    if (entry.name.empty()) {
      return fail("name", "is empty");
    }
    if (entry.name.size() > maxFrameNameBytes) {
      return fail("name", std::format("is {} bytes long, over the most a name may be ({})", entry.name.size(), maxFrameNameBytes));
    }
    if (built.byName.contains(entry.name)) {
      return fail("name", "is used by an earlier frame");
    }

    FrameDesc desc;
    if (index == 0) {
      if (!entry.parent.empty()) {
        return fail("parent", std::format("is \"{}\": the first frame is the root and has no parent", entry.parent));
      }
    } else {
      if (entry.parent.empty()) {
        return fail("parent", "is empty: only the first frame is the root");
      }
      std::optional<FrameId> const parent = built.find(entry.parent);
      if (!parent) {
        return fail("parent", std::format("is \"{}\", which is not the name of an earlier frame", entry.parent));
      }
      if (built.tree.depth(*parent) + 1 >= FrameTree::maxDepth) {
        return fail("parent", std::format("is \"{}\", which makes the tree deeper than {} levels", entry.parent, FrameTree::maxDepth));
      }
      desc.parent = *parent;
    }

    if (!finite(entry.position)) {
      return fail("position", "has a number that is not finite");
    }
    if (!std::isfinite(entry.angle)) {
      return fail("angle", "is not finite");
    }
    if (!finite(entry.axis)) {
      return fail("axis", "has a number that is not finite");
    }
    // A turn of zero degrees needs no axis (a zero one is fine then); any other needs a direction.
    glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
    if (entry.angle != 0.0) {
      double const length = lengthOf(entry.axis);
      if (!(length > 0.0) || !std::isfinite(length)) {
        return fail("axis", "has no direction (its length is zero), so the turn has no axis");
      }
      orientation = axisAngle(entry.axis / length, entry.angle * degrees);
    }

    desc.motion = static_cast<Motion>(static_cast<std::uint8_t>(entry.motion)); // Fixed, Orbit and Spin have the same numbers in both enums
    desc.fixed.position = entry.position;
    desc.fixed.orientation = orientation;

    if (entry.motion == FrameMotion::Orbit) {
      OrbitData const &o = entry.orbit;
      if (!std::isfinite(o.semiMajorAxis) || !(o.semiMajorAxis > 0.0)) {
        return fail("orbit.semiMajorAxis", std::format("is {}, not a positive length in metres", o.semiMajorAxis));
      }
      if (!(o.eccentricity >= 0.0 && o.eccentricity <= 0.99)) {
        return fail("orbit.eccentricity", std::format("is {}, not from 0 to 0.99", o.eccentricity));
      }
      if (!std::isfinite(o.inclination)) {
        return fail("orbit.inclination", "is not finite");
      }
      if (!std::isfinite(o.longitudeOfAscendingNode)) {
        return fail("orbit.longitudeOfAscendingNode", "is not finite");
      }
      if (!std::isfinite(o.argumentOfPeriapsis)) {
        return fail("orbit.argumentOfPeriapsis", "is not finite");
      }
      if (!std::isfinite(o.meanAnomalyAtEpoch)) {
        return fail("orbit.meanAnomalyAtEpoch", "is not finite");
      }
      std::expected<Duration, std::string> const period = periodOf(o.periodSeconds, where(index, entry, "orbit.periodSeconds"));
      if (!period) {
        return std::unexpected(period.error());
      }
      OrbitRatesData const &r = o.rates;
      if (!std::isfinite(r.semiMajorAxis)) {
        return fail("orbit.rates.semiMajorAxis", "is not finite");
      }
      if (!std::isfinite(r.eccentricity)) {
        return fail("orbit.rates.eccentricity", "is not finite");
      }
      if (!std::isfinite(r.inclination)) {
        return fail("orbit.rates.inclination", "is not finite");
      }
      if (!std::isfinite(r.longitudeOfAscendingNode)) {
        return fail("orbit.rates.longitudeOfAscendingNode", "is not finite");
      }
      if (!std::isfinite(r.argumentOfPeriapsis)) {
        return fail("orbit.rates.argumentOfPeriapsis", "is not finite");
      }
      desc.orbit.rates = {r.semiMajorAxis, r.eccentricity, r.inclination * degrees, r.longitudeOfAscendingNode * degrees, r.argumentOfPeriapsis * degrees};
      desc.orbit.semiMajorAxis = o.semiMajorAxis;
      desc.orbit.eccentricity = o.eccentricity;
      desc.orbit.inclination = o.inclination * degrees;
      desc.orbit.longitudeOfAscendingNode = o.longitudeOfAscendingNode * degrees;
      desc.orbit.argumentOfPeriapsis = o.argumentOfPeriapsis * degrees;
      desc.orbit.meanAnomalyAtEpoch = o.meanAnomalyAtEpoch * degrees;
      desc.orbit.period = *period;
    } else if (entry.motion == FrameMotion::Spin) {
      SpinData const &s = entry.spin;
      if (!finite(s.axis)) {
        return fail("spin.axis", "has a number that is not finite");
      }
      double const length = lengthOf(s.axis);
      if (!(length > 0.0) || !std::isfinite(length)) {
        return fail("spin.axis", "has no direction (its length is zero)");
      }
      if (!std::isfinite(s.phaseAtEpoch)) {
        return fail("spin.phaseAtEpoch", "is not finite");
      }
      std::expected<Duration, std::string> const period = periodOf(s.periodSeconds, where(index, entry, "spin.periodSeconds"));
      if (!period) {
        return std::unexpected(period.error());
      }
      desc.spin.axis = s.axis / length;
      desc.spin.phaseAtEpoch = s.phaseAtEpoch * degrees;
      desc.spin.period = *period;
    }

    FrameId const id = built.tree.add(desc);
    if (id == noFrame) {
      // Every condition of `add` was checked above, so this is a hole in these checks and not in the file: say so and stop, with no tree.
      return fail("", "was refused by the frame tree for a reason this check did not foresee");
    }
    built.names.push_back(entry.name);
    built.byName.emplace(entry.name, id);
  }
  return built;
}

} // namespace universe
