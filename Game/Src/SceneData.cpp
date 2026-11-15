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
  return world;
}

} // namespace game
