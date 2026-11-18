#include "SceneData.hpp"

#include <algorithm>
#include <cmath>
#include <format>

#include "Universe/Pose.hpp"

namespace game {

namespace {

constexpr double degrees = 3.14159265358979323846 / 180.0;

bool finite(glm::dvec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(glm::vec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

std::string where(char const *array, std::size_t index, std::string const &name) { return std::format("$.{}[{}] (\"{}\")", array, index, name); }

} // namespace

std::expected<World, std::string> buildWorld(SceneFile const &file) {
  World world;
  std::expected<universe::BuiltFrames, std::string> frames = universe::buildFrames(file.frames);
  if (!frames) {
    return std::unexpected(std::move(frames.error()));
  }
  world.frames = std::move(*frames);

  if (!file.sun.empty()) {
    world.sun = world.frames.find(file.sun);
    if (!world.sun) {
      return std::unexpected(std::format("$.sun is \"{}\", which is not the name of a frame", file.sun));
    }
  }

  for (std::size_t index = 0; index < file.objects.size(); ++index) {
    SceneObject const &object = file.objects[index];
    auto const fail = [&](std::string_view field, std::string const &what) {
      return std::unexpected(std::format("{}.{} {}", where("objects", index, object.name), field, what));
    };
    std::optional<universe::FrameId> const frame = world.frames.find(object.frame);
    if (!frame) {
      return fail("frame", std::format("is \"{}\", which is not the name of a frame", object.frame));
    }
    if (object.model.empty()) {
      return fail("model", "is empty");
    }
    if (!finite(object.position)) {
      return fail("position", "has a number that is not finite");
    }
    if (!std::isfinite(object.scale) || !(object.scale > 0.0)) {
      return fail("scale", std::format("is {}, not a positive length", object.scale));
    }
    if (!std::isfinite(object.angle) || !finite(object.axis)) {
      return fail("angle", "or its axis is not finite");
    }
    if (!finite(object.tint)) {
      return fail("tint", "has a number that is not finite");
    }
    glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
    if (object.angle != 0.0) {
      double const length = std::sqrt(object.axis.x * object.axis.x + object.axis.y * object.axis.y + object.axis.z * object.axis.z);
      if (!(length > 0.0) || !std::isfinite(length)) {
        return fail("axis", "has no direction, so the turn has no axis");
      }
      orientation = universe::axisAngle(object.axis / length, object.angle * degrees);
    }
    ResolvedObject resolved;
    resolved.name = object.name;
    resolved.frame = *frame;
    resolved.model = object.model;
    resolved.placement = scene::Placement{*frame, object.position, orientation, object.scale};
    resolved.tint = glm::vec4(object.tint, 1.0f);
    world.objects.push_back(std::move(resolved));
    if (std::ranges::find(world.models, object.model) == world.models.end()) {
      world.models.push_back(object.model);
    }
  }

  for (std::size_t index = 0; index < file.places.size(); ++index) {
    ScenePlace const &place = file.places[index];
    auto const fail = [&](std::string_view field, std::string const &what) {
      return std::unexpected(std::format("{}.{} {}", where("places", index, place.name), field, what));
    };
    std::optional<universe::FrameId> const frame = world.frames.find(place.frame);
    if (!frame) {
      return fail("frame", std::format("is \"{}\", which is not the name of a frame", place.frame));
    }
    if (!finite(place.position) || !finite(place.lookAt)) {
      return fail("position", "or lookAt has a number that is not finite");
    }
    if (place.position == place.lookAt) {
      return fail("lookAt", "is the position: the camera would look at nothing");
    }
    world.places.push_back(ResolvedPlace{place.name, *frame, place.position, place.lookAt});
  }

  if (file.terrain) {
    SceneTerrain const &terrain = *file.terrain;
    auto const fail = [&](std::string_view field, std::string const &what) { return std::unexpected(std::format("$.terrain.{} {}", field, what)); };
    if (terrain.graph.empty()) {
      return fail("graph", "is empty: a terrain needs a generator document");
    }
    std::optional<universe::FrameId> const frame = world.frames.find(terrain.frame);
    if (!frame) {
      // An empty name is what the Inspector makes when `terrain` is ticked: say what to do, not only what is wrong.
      return fail("frame", std::format("is \"{}\", which is not the name of a frame{}", terrain.frame, terrain.frame.empty() ? ": name the frame the tile sits in" : ""));
    }
    if (!finite(terrain.position)) {
      return fail("position", "has a number that is not finite");
    }
    if (!finite(terrain.tint)) {
      return fail("tint", "has a number that is not finite");
    }
    if (terrain.samples < 2 || terrain.samples > maxTerrainSamples) {
      return fail("samples", std::format("is {}, not from 2 to {}", terrain.samples, maxTerrainSamples));
    }
    ResolvedTerrain resolved;
    resolved.graph = terrain.graph;
    resolved.ramp = terrain.ramp;
    resolved.frame = *frame;
    resolved.placement = scene::Placement{*frame, terrain.position, glm::dquat{1.0, 0.0, 0.0, 0.0}, 1.0};
    resolved.tile.originX = terrain.origin.x;
    resolved.tile.originY = terrain.origin.y;
    resolved.tile.spacing = terrain.spacing;
    resolved.tile.count = terrain.samples;
    resolved.tile.seed = terrain.seed;
    resolved.tint = glm::vec4(terrain.tint, 1.0f);
    if (std::optional<std::string> const problem = gen::checkTile(resolved.tile)) {
      return fail("tile", std::format("is not one: {}", *problem));
    }
    world.terrain = std::move(resolved);
  }
  return world;
}

} // namespace game
