#pragma once

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Scene/SceneTypes.hpp"
#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Universe/FrameData.hpp"
#include "Universe/Frames.hpp"

/**
 * @file
 * The first scene's data (Docs/adr/012-input-ui-and-gpu-timing.md, section H): `scenes/demo.scene.json` is a frame tree (`universe/FrameData.hpp`), the
 * objects placed in its frames, the places a key takes the camera to and the frame the light comes from. This is the game's, not the engine's: the engine
 * knows frames and models, and a scene file is how this program says which. `buildWorld` checks a file and resolves its names, so that a file that is
 * wrong is a sentence on the log and the scene keeps the last good one.
 */
namespace game {

/** @brief A model placed in a frame: lengths in metres, the turn in degrees, one scale for all three axes. */
struct SceneObject {
  std::string name;
  std::string frame;
  /** The virtual path of the glTF model; the unit cube of `models/cube.gltf` by default (so `scale` is the cube's side). */
  std::string model = "models/cube.gltf";
  glm::dvec3 position{0.0};
  double scale = 1.0;
  glm::dvec3 axis{0.0, 0.0, 1.0};
  double angle = 0.0;
  /** Multiplied into the material's base colour; above 1 is brighter than the picture. */
  glm::vec3 tint{1.0f};
};
ENGINE_TYPE(SceneObject, "game.SceneObject", 1, ENGINE_FIELD(name), ENGINE_FIELD(frame), ENGINE_FIELD(model), ENGINE_FIELD(position).unit("m"),
            ENGINE_FIELD(scale).unit("m"), ENGINE_FIELD(axis), ENGINE_FIELD(angle).unit("deg"), ENGINE_FIELD(tint).color())

/** @brief A place the camera can be taken to: a point of a frame, looking at another point of the same frame. */
struct ScenePlace {
  std::string name;
  std::string frame;
  glm::dvec3 position{0.0};
  glm::dvec3 lookAt{0.0};
};
ENGINE_TYPE(ScenePlace, "game.ScenePlace", 1, ENGINE_FIELD(name), ENGINE_FIELD(frame), ENGINE_FIELD(position).unit("m"), ENGINE_FIELD(lookAt).unit("m"))

struct SceneFile {
  std::vector<universe::FrameEntry> frames;
  /** The frame whose origin the light comes from; empty is no sun (only the ambient light). */
  std::string sun;
  std::vector<SceneObject> objects;
  std::vector<ScenePlace> places;
};
ENGINE_TYPE(SceneFile, "game.Scene", 1, ENGINE_FIELD(frames), ENGINE_FIELD(sun), ENGINE_FIELD(objects), ENGINE_FIELD(places))

struct ResolvedObject {
  std::string name;
  universe::FrameId frame = universe::noFrame;
  std::string model;
  scene::Placement placement;
  glm::vec4 tint{1.0f};
};

struct ResolvedPlace {
  std::string name;
  universe::FrameId frame = universe::noFrame;
  glm::dvec3 position{0.0};
  glm::dvec3 lookAt{0.0};
};

/** @brief A scene file with its names resolved to frame ids and its numbers checked. */
struct World {
  universe::BuiltFrames frames;
  /** The frame the light comes from, if the file names one. */
  std::optional<universe::FrameId> sun;
  std::vector<ResolvedObject> objects;
  std::vector<ResolvedPlace> places;
  /** The distinct model paths of the objects, in the order they first appear: what the scene has to hold. */
  std::vector<std::string> models;
};

/** @brief Check a file and make a world of it. Nothing is built on an error; the message is the first problem, with the path of the entry. */
std::expected<World, std::string> buildWorld(SceneFile const &file);

} // namespace game
