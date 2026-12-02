#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Universe/Frames.hpp"

/**
 * @file
 * A frame tree as data (Docs/adr/012-input-ui-and-gpu-timing.md, section H, and ADR 008's "a mod's bodies as data"): a list of frames by name, each
 * with its parent's name and how it moves, written in the units a person writes (metres, seconds, **degrees**), and the function that checks the
 * list and builds a `FrameTree` from it. `FrameTree::add` stops the program on a frame it cannot evaluate (an `ENGINE_CHECK`); a file written by a
 * person or a mod must not, so every condition of `add` is checked here first and comes back as a sentence that names the frame and the field.
 */
namespace universe {

enum class FrameMotion : std::uint8_t { Fixed, Orbit, Spin };
ENGINE_ENUM(FrameMotion, "universe.FrameMotion", ENGINE_ENUMERATOR(Fixed), ENGINE_ENUMERATOR(Orbit), ENGINE_ENUMERATOR(Spin))

/** @brief The change of an orbit's elements per Julian century (36,525 days of 86,400 s): metres and degrees (ADR 023). All zero is a fixed orbit. */
struct OrbitRatesData {
  double semiMajorAxis = 0.0;
  double eccentricity = 0.0;
  double inclination = 0.0;
  double longitudeOfAscendingNode = 0.0;
  double argumentOfPeriapsis = 0.0;
};
ENGINE_TYPE(OrbitRatesData, "universe.OrbitRates", 1, ENGINE_FIELD(semiMajorAxis).unit("m/century"), ENGINE_FIELD(eccentricity).unit("1/century"),
            ENGINE_FIELD(inclination).unit("deg/century"), ENGINE_FIELD(longitudeOfAscendingNode).unit("deg/century"),
            ENGINE_FIELD(argumentOfPeriapsis).unit("deg/century"))

/** @brief Kepler elements as a file gives them: metres, degrees and seconds. */
struct OrbitData {
  double semiMajorAxis = 1.0e9;
  /** 0 to 0.99: above that the solver's eight steps are not enough (ADR 008). */
  double eccentricity = 0.0;
  double inclination = 0.0;
  double longitudeOfAscendingNode = 0.0;
  double argumentOfPeriapsis = 0.0;
  double meanAnomalyAtEpoch = 0.0;
  /** One revolution, at least one tick of the clock (about a microsecond): the anomalistic period when `rates` has a rate for the argument of periapsis. */
  double periodSeconds = 86'400.0;
  /** The elements above are for the clock's zero; these move them (linear, per century). */
  OrbitRatesData rates;
};
ENGINE_TYPE(OrbitData, "universe.OrbitData", 1, ENGINE_FIELD(semiMajorAxis).unit("m"), ENGINE_FIELD(eccentricity).range(0, 0.99),
            ENGINE_FIELD(inclination).unit("deg"), ENGINE_FIELD(longitudeOfAscendingNode).unit("deg"),
            ENGINE_FIELD(argumentOfPeriapsis).unit("deg"), ENGINE_FIELD(meanAnomalyAtEpoch).unit("deg"), ENGINE_FIELD(periodSeconds).unit("s"),
            ENGINE_FIELD(rates))

/** @brief A body's turn about its own axis, as a file gives it. The axis is in the frame's own axes (after its orientation) and is made a unit vector. */
struct SpinData {
  glm::dvec3 axis{0.0, 0.0, 1.0};
  double phaseAtEpoch = 0.0;
  double periodSeconds = 86'400.0;
};
ENGINE_TYPE(SpinData, "universe.SpinData", 1, ENGINE_FIELD(axis), ENGINE_FIELD(phaseAtEpoch).unit("deg"), ENGINE_FIELD(periodSeconds).unit("s"))

/** @brief One frame of a file. */
struct FrameEntry {
  std::string name;
  /** The name of a frame listed before this one; empty for the root, which is the first entry and the only one with no parent. */
  std::string parent;
  FrameMotion motion = FrameMotion::Fixed;
  /** `Fixed` and `Spin`: where the frame's origin is in its parent. An `Orbit` frame's position comes from the orbit. */
  glm::dvec3 position{0.0};
  /** The frame's fixed orientation in its parent: a turn of `angle` degrees about `axis` (any length but zero; made a unit vector). */
  glm::dvec3 axis{0.0, 0.0, 1.0};
  double angle = 0.0;
  OrbitData orbit;
  SpinData spin;
};
ENGINE_TYPE(FrameEntry, "universe.FrameEntry", 1, ENGINE_FIELD(name), ENGINE_FIELD(parent), ENGINE_FIELD(motion), ENGINE_FIELD(position).unit("m"),
            ENGINE_FIELD(axis), ENGINE_FIELD(angle).unit("deg"), ENGINE_FIELD(orbit), ENGINE_FIELD(spin))

/** @brief A tree built from entries, and the names of its frames. The frame ids are the entries' positions. */
struct BuiltFrames {
  FrameTree tree;
  /** The name of each frame, by id. */
  std::vector<std::string> names;
  std::map<std::string, FrameId, std::less<>> byName;

  std::optional<FrameId> find(std::string_view name) const {
    auto const found = byName.find(name);
    return found == byName.end() ? std::nullopt : std::optional<FrameId>(found->second);
  }
};

/** @brief The longest a frame's name may be, in bytes. */
inline constexpr std::size_t maxFrameNameBytes = 128;

/**
 * @brief Check `entries` and build the tree. Nothing is built when anything is wrong: the error is the first problem, a sentence of the form
 * `$.frames[2] ("moon").orbit.eccentricity is 1.2, not from 0 to 0.99` (the path is the one a file's reader would give if the entries were the
 * `frames` array of a document). Checked: the first entry is the root and has no parent and no other has none; a parent is the name of an earlier
 * entry (so no cycle and no forward reference); names are not empty, not over `maxFrameNameBytes` and unique; the tree is under `FrameTree::maxDepth`;
 * every number is finite; an orbit has a positive axis, an eccentricity from 0 to 0.99 and a period of at least one tick; a spin has an axis of
 * length above zero and a period of at least one tick; a turn has an axis of length above zero.
 */
std::expected<BuiltFrames, std::string> buildFrames(std::span<FrameEntry const> entries);

} // namespace universe
