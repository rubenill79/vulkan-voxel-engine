#include "SceneCheck.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Assert/Assert.hpp"
#include "Assets/AssetResources.hpp"
#include "Edit/Document.hpp"
#include "Edit/Walk.hpp"
#include "Gen/Graph.hpp"
#include "Gen/TileMesh.hpp"
#include "Gen/TilePreview.hpp"
#include "Logging/Log.hpp"
#include "Models/ModelBinary.hpp"
#include "Textures/TextureBinary.hpp"
#include "SceneData.hpp"
#include "SceneState.hpp"
#include "Serialization/Access.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Json.hpp"

namespace game {

namespace {

logging::Channel const channel{"scene.check"};

double lengthOf(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/** Where the camera is and where it looks, in the axes of the first frame (the root): what must not change when the camera is handed to another frame. */
struct View {
  glm::dvec3 position;
  glm::dvec3 forward;
};

View viewInRoot(SceneState const &state) {
  scene::Camera const &camera = state.camera();
  universe::FrameTree const &tree = state.tree();
  universe::Pose const toRoot = tree.relativePose(state.locals(), camera.frame, 0);
  glm::dvec3 const forwardInFrame = universe::rotate(camera.orientation, glm::dvec3(0.0, 0.0, -1.0));
  return {tree.transform(state.locals(), camera.position, camera.frame, 0), universe::rotate(toRoot.orientation, forwardInFrame)};
}

/** Counts the checks that failed and says each one on the log. */
struct Checker {
  int problems = 0;
  void operator()(bool ok, std::string const &what) {
    if (ok) {
      logging::info(channel, "ok: {}", what);
    } else {
      ++problems;
      logging::error(channel, "FAILED: {}", what);
    }
  }
};

constexpr double pi = 3.14159265358979323846;
constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }
bool near(glm::dvec3 const &a, glm::dvec3 const &b, double tolerance) { return lengthOf(a - b) <= tolerance; }
bool contains(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

glm::dvec3 forwardOf(SceneState const &state) { return universe::rotate(state.camera().orientation, glm::dvec3(0.0, 0.0, -1.0)); }
glm::dvec3 rightOf(SceneState const &state) { return universe::rotate(state.camera().orientation, glm::dvec3(1.0, 0.0, 0.0)); }

/**
 * Two fixed frames, "a" and "b" (200 m along a's x), a unit cube in each at the frame's origin, the light from "a", and one place: 10 m behind A
 * looking at it. Small enough that every number a check expects can be worked out by hand.
 */
SceneFile tinyScene() {
  SceneFile file;
  universe::FrameEntry a;
  a.name = "a";
  universe::FrameEntry b;
  b.name = "b";
  b.parent = "a";
  b.position = {200.0, 0.0, 0.0};
  file.frames = {a, b};
  file.sun = "a";
  SceneObject first;
  first.name = "A";
  first.frame = "a";
  SceneObject second;
  second.name = "B";
  second.frame = "b";
  file.objects = {first, second};
  ScenePlace place;
  place.name = "p";
  place.frame = "a";
  place.position = {0.0, -10.0, 0.0};
  place.lookAt = {0.0, 0.0, 0.0};
  file.places = {place};
  return file;
}

/** A terrain entry that `buildWorld` accepts, in the tiny scene's frame "a". */
SceneTerrain tinyTerrain() {
  SceneTerrain terrain;
  terrain.graph = "generators/terrain.generator.json";
  terrain.frame = "a";
  terrain.position = {1.0, 2.0, 3.0};
  terrain.origin = {-100.0, 50.0};
  terrain.spacing = 4.0;
  terrain.samples = 64;
  terrain.seed = 7;
  return terrain;
}

SceneState tinyState() {
  SceneState state;
  (void)state.apply(tinyScene());
  return state;
}

} // namespace

namespace {

/** What `buildWorld` refuses, with the sentence that names the entry, and what it resolves. */
void checkWorld(Checker &check) {
  auto const refused = [&](std::string_view what, auto const &change, std::string_view part) {
    SceneFile file = tinyScene();
    change(file);
    std::expected<World, std::string> const built = buildWorld(file);
    bool const ok = !built.has_value() && contains(built.error(), part);
    check(ok, std::format("a scene with {} is refused, saying \"{}\"{}", what, part, ok || built.has_value() ? "" : ": " + built.error()));
  };
  refused("an object in a frame that is not there", [](SceneFile &f) { f.objects[0].frame = "nowhere"; },
          "$.objects[0] (\"A\").frame is \"nowhere\", which is not the name of a frame");
  refused("an object with no model", [](SceneFile &f) { f.objects[1].model.clear(); }, "$.objects[1] (\"B\").model is empty");
  refused("an object at a position that is not a number", [](SceneFile &f) { f.objects[0].position.y = notANumber; },
          "$.objects[0] (\"A\").position has a number that is not finite");
  refused("an object at an infinite position", [](SceneFile &f) { f.objects[1].position.x = infinity; },
          "$.objects[1] (\"B\").position has a number that is not finite");
  refused("a scale of zero", [](SceneFile &f) { f.objects[0].scale = 0.0; }, ".scale is 0, not a positive length");
  refused("a negative scale", [](SceneFile &f) { f.objects[0].scale = -2.5; }, ".scale is -2.5, not a positive length");
  refused("a scale that is not a number", [](SceneFile &f) { f.objects[0].scale = notANumber; }, ".scale is nan");
  refused("an infinite scale", [](SceneFile &f) { f.objects[0].scale = infinity; }, ".scale is inf");
  refused("a turn that is not a number", [](SceneFile &f) { f.objects[0].angle = notANumber; }, ".angle or its axis is not finite");
  refused("an axis that is not finite", [](SceneFile &f) { f.objects[0].axis.z = infinity; }, ".angle or its axis is not finite");
  refused("a turn about no axis", [](SceneFile &f) {
    f.objects[0].angle = 30.0;
    f.objects[0].axis = {0.0, 0.0, 0.0};
  }, ".axis has no direction");
  refused("a tint that is not a number", [](SceneFile &f) { f.objects[0].tint.g = std::numeric_limits<float>::quiet_NaN(); },
          ".tint has a number that is not finite");
  refused("a sun that is not a frame", [](SceneFile &f) { f.sun = "elsewhere"; }, "$.sun is \"elsewhere\", which is not the name of a frame");
  refused("a place in a frame that is not there", [](SceneFile &f) { f.places[0].frame = "nowhere"; },
          "$.places[0] (\"p\").frame is \"nowhere\", which is not the name of a frame");
  refused("a place that looks at its own position", [](SceneFile &f) { f.places[0].lookAt = f.places[0].position; },
          "$.places[0] (\"p\").lookAt is the position");
  refused("a place at a position that is not a number", [](SceneFile &f) { f.places[0].position.x = notANumber; },
          "$.places[0] (\"p\").position or lookAt has a number that is not finite");
  refused("a place that looks at a point that is not a number", [](SceneFile &f) { f.places[0].lookAt.z = infinity; },
          "$.places[0] (\"p\").position or lookAt has a number that is not finite");
  refused("a frame whose parent is not listed before it", [](SceneFile &f) { f.frames[1].parent = "later"; }, "later");
  refused("an axis whose length overflows", [](SceneFile &f) {
    f.objects[0].angle = 30.0;
    f.objects[0].axis = {1e200, 1e200, 0.0};
  }, ".axis has no direction");
  // Every component of every vector is looked at, not only one of them.
  for (int i = 0; i < 3; ++i) {
    refused(std::format("component {} of an object's position not a number", i), [i](SceneFile &f) { f.objects[0].position[i] = notANumber; },
            ".position has a number that is not finite");
    refused(std::format("component {} of an object's axis not finite", i), [i](SceneFile &f) { f.objects[0].axis[i] = infinity; },
            ".angle or its axis is not finite");
    refused(std::format("component {} of an object's tint not a number", i), [i](SceneFile &f) { f.objects[0].tint[i] = std::numeric_limits<float>::quiet_NaN(); },
            ".tint has a number that is not finite");
    refused(std::format("component {} of a place's position not a number", i), [i](SceneFile &f) { f.places[0].position[i] = notANumber; },
            ".position or lookAt has a number that is not finite");
    refused(std::format("component {} of a place's lookAt not a number", i), [i](SceneFile &f) { f.places[0].lookAt[i] = notANumber; },
            ".position or lookAt has a number that is not finite");
  }

  // The terrain entry: every field it has is looked at, and what is accepted is carried into the world as the tile's request and the mesh's place.
  auto const refusedTerrain = [&](std::string_view what, auto const &change, std::string_view part) {
    SceneFile file = tinyScene();
    file.terrain = tinyTerrain();
    change(*file.terrain);
    std::expected<World, std::string> const built = buildWorld(file);
    bool const ok = !built.has_value() && contains(built.error(), part);
    check(ok, std::format("a terrain with {} is refused, saying \"{}\"{}", what, part, ok || built.has_value() ? "" : ": " + built.error()));
  };
  refusedTerrain("no generator document", [](SceneTerrain &t) { t.graph.clear(); }, "$.terrain.graph is empty");
  refusedTerrain("a frame that is not there", [](SceneTerrain &t) { t.frame = "nowhere"; }, "$.terrain.frame is \"nowhere\", which is not the name of a frame");
  refusedTerrain("no frame at all", [](SceneTerrain &t) { t.frame.clear(); }, "$.terrain.frame is \"\"");
  refusedTerrain("one sample along a side", [](SceneTerrain &t) { t.samples = 1; }, "$.terrain.samples is 1, not from 2 to 512");
  refusedTerrain("no samples", [](SceneTerrain &t) { t.samples = 0; }, "$.terrain.samples is 0");
  refusedTerrain("one sample too many", [](SceneTerrain &t) { t.samples = maxTerrainSamples + 1; }, "$.terrain.samples is 513, not from 2 to 512");
  refusedTerrain("a spacing of zero", [](SceneTerrain &t) { t.spacing = 0.0; }, "$.terrain.tile is not one: a tile's spacing is 0");
  refusedTerrain("a negative spacing", [](SceneTerrain &t) { t.spacing = -8.0; }, "a tile's spacing is -8");
  refusedTerrain("a spacing that is not a number", [](SceneTerrain &t) { t.spacing = notANumber; }, "a tile's spacing is nan");
  refusedTerrain("an origin that is not finite", [](SceneTerrain &t) { t.origin.y = infinity; }, "a tile's origin is not a finite place");
  refusedTerrain("an origin that is not a number", [](SceneTerrain &t) { t.origin.x = notANumber; }, "a tile's origin is not a finite place");
  refusedTerrain("a tile that reaches past the largest number", [](SceneTerrain &t) {
    t.origin.x = std::numeric_limits<double>::max();
    t.spacing = std::numeric_limits<double>::max();
  }, "a tile reaches past the largest number the world can name");
  for (int i = 0; i < 3; ++i) {
    refusedTerrain(std::format("component {} of its position not a number", i), [i](SceneTerrain &t) { t.position[i] = notANumber; }, "$.terrain.position has a number that is not finite");
    refusedTerrain(std::format("component {} of its tint not a number", i), [i](SceneTerrain &t) { t.tint[i] = std::numeric_limits<float>::quiet_NaN(); },
                   "$.terrain.tint has a number that is not finite");
  }
  {
    SceneFile file = tinyScene();
    file.terrain = tinyTerrain();
    std::expected<World, std::string> const built = buildWorld(file);
    check(built.has_value() && built->terrain.has_value(), "a scene with a terrain is accepted and has it resolved");
    if (built && built->terrain) {
      ResolvedTerrain const &t = *built->terrain;
      check(t.graph == "generators/terrain.generator.json" && t.ramp == "textures/height-ramp.png" && t.frame == *built->frames.find("a") && t.placement.frame == t.frame,
            "the terrain keeps its paths, its frame is resolved by name, in the entry and in the placement");
      check(t.placement.position == glm::dvec3(1.0, 2.0, 3.0) && t.placement.scale == 1.0 && t.placement.orientation == glm::dquat(1.0, 0.0, 0.0, 0.0),
            "its mesh is placed at the position with no turn and a scale of 1");
      check(t.tile.originX == -100.0 && t.tile.originY == 50.0 && t.tile.spacing == 4.0 && t.tile.count == 64 && t.tile.seed == 7,
            "the tile's request carries the origin, the spacing, the samples and the seed");
      check(t.tint == glm::vec4(1.0f), "the tint is white and opaque");
    }
    SceneFile without = tinyScene();
    std::expected<World, std::string> const none = buildWorld(without);
    check(none.has_value() && !none->terrain.has_value(), "a scene without a terrain entry has none (a file written before the field is the same scene)");
    SceneFile largest = tinyScene();
    largest.terrain = tinyTerrain();
    largest.terrain->samples = maxTerrainSamples;
    check(buildWorld(largest).has_value(), "the largest tile the scene allows is accepted");
    largest.terrain->samples = 2;
    check(buildWorld(largest).has_value(), "and the smallest");
  }
  // The words of a refusal for the frame: a name that is wrong is said as it is, an empty one also says what to do, and a frame that is there is accepted.
  // (The entry that the struct's defaults make names the demo's frame, which this tiny scene does not have; `checkTickedTerrain` holds it to the demo's file.)
  {
    SceneFile named = tinyScene();
    named.terrain = SceneTerrain{};
    std::expected<World, std::string> const absent = buildWorld(named);
    check(!absent.has_value() && absent.error() == "$.terrain.frame is \"earth.surface\", which is not the name of a frame",
          "a frame name that is wrong is said as it is, with no advice to name one");
    named.terrain->frame.clear();
    std::expected<World, std::string> const empty = buildWorld(named);
    check(!empty.has_value() && empty.error() == "$.terrain.frame is \"\", which is not the name of a frame: name the frame the tile sits in",
          std::format("an empty frame name says what to do{}", empty ? "" : ": " + empty.error()));
    named.terrain->frame = "a";
    std::expected<World, std::string> const typed = buildWorld(named);
    check(typed.has_value() && typed->terrain.has_value() && typed->terrain->graph == "generators/terrain.generator.json" && typed->terrain->tile.count == 192 &&
              typed->terrain->tile.spacing == 8.0,
          "with the demo's frame renamed to one this scene has, the entry made from the defaults is a terrain: the demo's document, 192 samples 8 m apart");
  }
  {
    std::expected<World, std::string> const built = buildWorld(tinyScene());
    check(built.has_value(), "the tiny scene is accepted");
    if (built) {
      World const &world = *built;
      check(world.objects.size() == 2 && world.places.size() == 1 && world.frames.tree.size() == 2, "it has its two objects, one place and two frames");
      check(world.sun && *world.sun == *world.frames.find("a"), "its sun is the frame it names");
      check(world.models == std::vector<std::string>{"models/cube.gltf"}, "two objects with one model name hold it once, and the default is the unit cube");
      check(world.objects[1].frame == *world.frames.find("b") && world.objects[1].placement.frame == world.objects[1].frame,
            "an object's frame is resolved by name, in the object and in its placement");
      check(world.objects[0].tint == glm::vec4(1.0f) && world.places[0].frame == *world.frames.find("a"), "the tint is white and opaque, the place is in \"a\"");
      check(world.objects[0].name == "A" && world.objects[1].name == "B" && world.places[0].name == "p" && world.objects[1].model == "models/cube.gltf",
            "the names and the default model are carried into the world");
      check(world.places[0].position == glm::dvec3(0.0, -10.0, 0.0) && world.places[0].lookAt == glm::dvec3(0.0), "a place keeps its position and what it looks at");
      check(world.objects[0].placement.position == glm::dvec3(0.0) && world.objects[0].placement.scale == 1.0, "an object keeps its position and scale");
    }
  }
  {
    SceneFile file = tinyScene();
    file.objects[0].model = "models/other.glb";
    file.objects[0].position = {1.0, 2.0, 3.0};
    file.objects[0].scale = 2.5;
    file.objects[0].axis = {0.0, 0.0, 5.0}; // not a unit vector: the turn makes it one
    file.objects[0].angle = 90.0;
    file.objects[0].tint = {0.5f, 0.25f, 2.0f};
    file.objects[1].axis = {1.0, 0.0, 0.0};
    file.objects[1].angle = 90.0;
    file.objects.push_back(file.objects[0]);
    file.objects.back().name = "C";
    file.sun.clear();
    std::expected<World, std::string> const built = buildWorld(file);
    check(built.has_value(), "a scene with its own models, turns and tints is accepted");
    if (built) {
      World const &world = *built;
      scene::Placement const &first = world.objects[0].placement;
      check(world.models == std::vector<std::string>{"models/other.glb", "models/cube.gltf"}, "the models are listed in the order they first appear, each once");
      check(world.objects[0].model == "models/other.glb" && world.objects[2].model == "models/other.glb" && world.objects[2].name == "C" &&
                world.objects[2].frame == world.objects[0].frame,
            "each object keeps its own model path, name and frame");
      check(first.position == glm::dvec3(1.0, 2.0, 3.0) && first.scale == 2.5, "a position and a scale are kept as they are");
      check(near(universe::rotate(first.orientation, glm::dvec3(1.0, 0.0, 0.0)), glm::dvec3(0.0, 1.0, 0.0), 1e-12),
            "90 degrees about an axis of length 5 is a quarter turn about its direction");
      check(near(universe::rotate(world.objects[1].placement.orientation, glm::dvec3(0.0, 1.0, 0.0)), glm::dvec3(0.0, 0.0, 1.0), 1e-12),
            "90 degrees about x takes +y to +z");
      check(world.objects[0].tint == glm::vec4(0.5f, 0.25f, 2.0f, 1.0f), "the tint has an alpha of 1");
      check(!world.sun, "a scene with no sun named has none");
    }
  }
  {
    SceneFile file = tinyScene();
    file.objects[0].axis = {0.0, 0.0, 0.0};
    file.objects[0].angle = 0.0; // no turn, so no axis is needed
    std::expected<World, std::string> const built = buildWorld(file);
    check(built.has_value() && near(universe::rotate(built->objects[0].placement.orientation, glm::dvec3(1.0, 2.0, 3.0)), glm::dvec3(1.0, 2.0, 3.0), 0.0),
          "no turn needs no axis, and gives the identity");
  }
}

/** What an edit of the scene does to the camera, and that a bad one changes nothing. */
void checkApply(Checker &check) {
  SceneState empty;
  empty.step(Controls{}, 1.0);
  empty.goTo(0);
  check(!empty.hasWorld() && near(glm::dvec3(empty.sunDirection()), glm::dvec3(0.0, 0.0, 1.0), 0.0), "a state with no scene ignores a step and a place, and its light points +z");

  SceneState state;
  check(state.apply(tinyScene()).has_value() && state.hasWorld() && state.frameName() == "a", "a first scene puts the camera at its first place");
  check(near(state.camera().position, glm::dvec3(0.0, -10.0, 0.0), 0.0) && near(forwardOf(state), glm::dvec3(0.0, 1.0, 0.0), 1e-12),
        "10 m behind A, looking along +y");

  state.handOver(*state.world().frames.find("b"));
  glm::dvec3 const where = state.camera().position;
  check(state.apply(tinyScene()).has_value() && state.frameName() == "b" && state.camera().position == where,
        "an edit that keeps the camera's frame leaves the camera where it is");

  SceneFile smaller = tinyScene();
  smaller.frames.pop_back();
  smaller.objects.pop_back();
  check(state.apply(smaller).has_value() && state.frameName() == "a" && state.camera().position == glm::dvec3(0.0, -10.0, 0.0),
        "an edit that drops the camera's frame puts it at the first place");

  // The camera follows its frame by name when an edit moves the frames' numbers: "b" is frame 1, and after "c" is put in front of it, frame 2.
  SceneState named = tinyState();
  named.handOver(*named.world().frames.find("b"));
  SceneFile reordered = tinyScene();
  universe::FrameEntry between;
  between.name = "c";
  between.parent = "a";
  between.position = {0.0, 500.0, 0.0};
  reordered.frames.insert(reordered.frames.begin() + 1, between);
  check(named.apply(reordered).has_value() && named.frameName() == "b" && named.camera().frame == 2, "an edit that renumbers the frames keeps the camera in the frame of the same name");

  // And the distances are measured again against the new scene, also when the camera stays where it is.
  SceneState wider = tinyState();
  SceneFile thick = tinyScene();
  thick.objects[0].scale = 3.0;
  check(wider.apply(thick).has_value() && wider.frameName() == "a" && wider.camera().position == glm::dvec3(0.0, -10.0, 0.0) &&
            near(wider.nearestDistance(), 8.5, 1e-9),
        "an edit that keeps the camera in its frame measures the new scene: A grown to 3 m is 8.5 m away");

  SceneFile bad = tinyScene();
  bad.objects[0].scale = 0.0;
  glm::dvec3 const before = state.camera().position;
  std::size_t const objects = state.world().objects.size();
  std::uint64_t const handovers = state.handovers();
  std::expected<void, std::string> const refusal = state.apply(bad);
  check(!refusal && contains(refusal.error(), "scale") && state.world().objects.size() == objects && state.camera().position == before &&
            state.handovers() == handovers,
        "a bad edit is refused and the last good scene and the camera stay");

  std::expected<void, std::string> const none = state.apply(SceneFile{});
  check(!none && contains(none.error(), "no frames") && state.world().objects.size() == objects, "a scene with no frames is refused");

  SceneFile noPlaces = tinyScene();
  noPlaces.places.clear();
  SceneState bare;
  check(bare.apply(noPlaces).has_value() && bare.frameName() == "a" && near(bare.camera().position, glm::dvec3(0.0, -10.0, 0.0), 0.0) &&
            near(forwardOf(bare), glm::dvec3(0.0, 1.0, 0.0), 1e-12) && bare.camera().nearPlane == 0.05f,
        "a scene with no places starts the camera 10 m behind the first frame's origin, looking at it");
  check(near(glm::dvec3(bare.sunDirection()), glm::dvec3(0.0, 1.0, 0.0), 1e-6), "the sun of the tiny scene is the origin of \"a\": straight ahead from the camera");
  SceneFile dark = tinyScene();
  dark.sun.clear();
  SceneState unlit;
  (void)unlit.apply(dark);
  check(near(glm::dvec3(unlit.sunDirection()), glm::dvec3(0.0, 0.0, 1.0), 0.0), "a scene with no sun points the light +z (only the ambient term matters)");
}

/** The camera's controls: movement, look, the pitch limit, the speed law, the wheel, the clock. */
void checkSteering(Checker &check) {
  SceneState const start = tinyState();
  check(near(start.nearestDistance(), 9.5, 1e-9) && start.nearestObject() == std::size_t{0},
        "at the place the nearest object is A, 9.5 m away (10 m to its centre, less half its side)");
  check(near(start.speed(), 4.75, 1e-9), "and the speed is half the distance a second: 4.75 m/s");
  check(start.camera().nearPlane == 0.05f && start.speedFactor() == 0.5, "the near plane is 5 cm and the speed factor starts at 0.5");
  {
    SceneState state = tinyState();
    state.lookAt({10.0, -10.0, 0.0});
    check(near(forwardOf(state), glm::dvec3(1.0, 0.0, 0.0), 1e-12) && std::abs(rightOf(state).z) < 1e-12, "lookAt turns toward a point of the camera's frame, with the horizon level");
    glm::dquat const turned = state.camera().orientation;
    state.lookAt(state.camera().position);
    check(state.camera().orientation == turned, "and a point at the camera is ignored");
    SceneState at = tinyState();
    at.goTo(ResolvedPlace{"sun", 0, {0.0, 0.0, 0.0}, {0.0, 1.0, 0.0}});
    check(near(glm::dvec3(at.sunDirection()), glm::dvec3(0.0, 0.0, 1.0), 0.0), "with the camera at the sun the light points +z (not a NaN)");
  }
  check(near(forwardOf(start), glm::dvec3(0.0, 1.0, 0.0), 1e-12) && std::abs(rightOf(start).z) < 1e-12, "the camera looks along +y with its right level");
  check(near(start.sunDirection().x, 0.0, 1e-6) && near(start.sunDirection().y, 1.0, 1e-6) && near(start.sunDirection().z, 0.0, 1e-6),
        "the sun is the origin of \"a\", straight ahead (a unit vector in the camera's frame)");

  auto const moved = [](Controls const &controls, double dt) {
    SceneState state = tinyState();
    glm::dvec3 const before = state.camera().position;
    state.step(controls, dt);
    return state.camera().position - before;
  };
  Controls forward;
  forward.move.z = 1.0;
  check(near(moved(forward, 1.0), glm::dvec3(0.0, 4.75, 0.0), 1e-9), "forward for a second moves 4.75 m along the view");
  check(near(moved(forward, 0.0), glm::dvec3(0.0), 0.0), "a frame of no time moves nothing");
  {
    SceneState state = tinyState();
    state.step(forward, 1.0);
    check(near(state.nearestDistance(), 4.75, 1e-9) && near(state.speed(), 2.375, 1e-9),
          "after a step the nearest distance and the speed are those of the new place (5.25 m from A's centre: 4.75 m, and half of it a second)");
  }
  Controls back;
  back.move.z = -1.0;
  check(near(moved(back, 1.0), glm::dvec3(0.0, -4.75, 0.0), 1e-9), "back moves the other way");
  Controls right;
  right.move.x = 1.0;
  check(near(moved(right, 1.0), glm::dvec3(4.75, 0.0, 0.0), 1e-9), "right is the camera's right (+x when looking along +y)");
  Controls left;
  left.move.x = -1.0;
  check(near(moved(left, 1.0), glm::dvec3(-4.75, 0.0, 0.0), 1e-9), "left is the other way");
  Controls rising;
  rising.move.y = 1.0;
  check(near(moved(rising, 1.0), glm::dvec3(0.0, 0.0, 4.75), 1e-9), "up is the camera's up (+z)");
  Controls sinking;
  sinking.move.y = -1.0;
  check(near(moved(sinking, 1.0), glm::dvec3(0.0, 0.0, -4.75), 1e-9), "down is the other way");
  Controls diagonal;
  diagonal.move = {1.0, 0.0, 1.0};
  check(near(moved(diagonal, 1.0), glm::dvec3(4.75 * std::sqrt(0.5), 4.75 * std::sqrt(0.5), 0.0), 1e-9), "a diagonal is not faster than a straight line");
  Controls strong;
  strong.move.z = 3.0;
  check(near(moved(strong, 1.0), glm::dvec3(0.0, 4.75, 0.0), 1e-9), "a movement above 1 is made a unit one");
  Controls boosted = forward;
  boosted.boost = true;
  check(near(moved(boosted, 0.1), glm::dvec3(0.0, 4.75 * 5.0 * 0.1, 0.0), 1e-9), "boost is five times the speed");

  {
    SceneState state = tinyState();
    Controls turn;
    turn.yaw = pi / 2.0;
    state.step(turn, 0.0);
    check(near(forwardOf(state), glm::dvec3(-1.0, 0.0, 0.0), 1e-12) && std::abs(rightOf(state).z) < 1e-12,
          "a quarter turn of positive yaw turns the view to the left, about +z");
    Controls look;
    look.pitch = 0.3;
    SceneState up = tinyState();
    up.step(look, 0.0);
    check(near(forwardOf(up), glm::dvec3(0.0, std::cos(0.3), std::sin(0.3)), 1e-12), "positive pitch looks up, about the camera's own right");
    look.pitch = -0.3;
    SceneState down = tinyState();
    down.step(look, 0.0);
    check(near(forwardOf(down), glm::dvec3(0.0, std::cos(0.3), -std::sin(0.3)), 1e-12), "negative pitch looks down");
  }
  {
    SceneState state = tinyState();
    Controls mixed;
    mixed.yaw = 1.0;
    mixed.pitch = 0.4;
    state.step(mixed, 0.0);
    mixed.yaw = -0.3;
    mixed.pitch = -0.1;
    state.step(mixed, 0.0);
    check(std::abs(rightOf(state).z) < 1e-12 && near(lengthOf(forwardOf(state)), 1.0, 1e-12), "yaw and pitch together never roll the horizon, and keep the view a unit vector");
  }
  {
    SceneState state = tinyState();
    Controls up;
    up.pitch = 0.05;
    for (int i = 0; i < 400; ++i) {
      state.step(up, 0.0);
    }
    double const top = forwardOf(state).z;
    check(near(top, 0.9995, 1e-9), "looking up stops at the limit, 88.2 degrees above the horizon");
    Controls down;
    down.pitch = -0.05;
    state.step(down, 0.0);
    check(forwardOf(state).z < top, "and from the limit it can look back down");
    SceneState low = tinyState();
    for (int i = 0; i < 400; ++i) {
      low.step(down, 0.0);
    }
    check(near(forwardOf(low).z, -0.9995, 1e-9), "and likewise looking down");
  }
  {
    // One large input, a fling of the mouse, cannot carry the view over the pole: the view stops at the limit and the camera is never upside down.
    struct Fling {
      double pitch;
      double z;
    };
    for (Fling const &fling : {Fling{3.0, 0.9995}, Fling{-3.0, -0.9995}, Fling{100.0, 0.9995}, Fling{1.5, std::sin(1.5)}, Fling{-1.5, -std::sin(1.5)}}) {
      SceneState state = tinyState();
      Controls controls;
      controls.pitch = fling.pitch;
      state.step(controls, 0.0);
      glm::dvec3 const cameraUp = universe::rotate(state.camera().orientation, glm::dvec3(0.0, 1.0, 0.0));
      check(near(forwardOf(state).z, fling.z, 1e-12) && cameraUp.z > 0.0 && std::abs(rightOf(state).z) < 1e-12,
            std::format("a pitch of {} radians in one input ends at {:.4f} up, right side up, horizon level", fling.pitch, fling.z));
    }
    // A place that looks straight up: a pitch toward the horizon works, and a pitch further up is brought back to the limit, not carried over.
    SceneState vertical = tinyState();
    vertical.goTo(ResolvedPlace{"up", 0, {0.0, -10.0, 0.0}, {0.0, -10.0, 5.0}});
    check(near(forwardOf(vertical).z, 1.0, 1e-12), "a place can look straight up");
    Controls over;
    over.pitch = 0.05;
    vertical.step(over, 0.0);
    check(near(forwardOf(vertical).z, 0.9995, 1e-12) && universe::rotate(vertical.camera().orientation, glm::dvec3(0.0, 1.0, 0.0)).z > 0.0,
          "pitching up from there goes back to the limit and does not flip the camera");
    SceneState vertical2 = tinyState();
    vertical2.goTo(ResolvedPlace{"up", 0, {0.0, -10.0, 0.0}, {0.0, -10.0, 5.0}});
    Controls toward;
    toward.pitch = -0.05;
    vertical2.step(toward, 0.0);
    check(near(forwardOf(vertical2).z, std::sin(pi / 2.0 - 0.05), 1e-12) && near(forwardOf(vertical2).y, -std::sin(0.05), 1e-12),
          "and pitching down from there looks 0.05 radians below the pole, toward -y: a view straight up has +y as its up");
    // Round-off must never make the view's z a hair over 1, whose arcsine is not a number: turn a vertical view about the pole in many small steps
    // and nudge its pitch each time; the orientation stays a number and its forward stays a unit vector's.
    SceneState spun = tinyState();
    spun.goTo(ResolvedPlace{"up", 0, {0.0, -10.0, 0.0}, {0.0, -10.0, 5.0}});
    bool stayedNumbers = true;
    for (int step = 0; step < 2000; ++step) {
      Controls nudge;
      nudge.yaw = 0.0137 + 0.001 * static_cast<double>(step % 7);
      nudge.pitch = (step % 2 == 0 ? 1.0 : -1.0) * 1e-9;
      spun.step(nudge, 0.0);
      glm::dquat const q = spun.camera().orientation;
      stayedNumbers = stayedNumbers && std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
    }
    check(stayedNumbers, "2000 small turns about the pole of a view that looks straight up never make the orientation not a number");
  }
  {
    SceneState state = tinyState();
    Controls wheel;
    wheel.wheel = 4.0;
    state.step(wheel, 0.0);
    check(near(state.speedFactor(), 0.5 * 2.44140625, 1e-12) && near(state.speed(), 0.5 * 2.44140625 * 9.5, 1e-9), "four notches of the wheel multiply the factor by 1.25 each");
    SceneState twice = tinyState();
    Controls notch;
    notch.wheel = 1.0;
    twice.step(notch, 0.0);
    twice.step(notch, 0.0);
    check(near(twice.speedFactor(), 0.5 * 1.25 * 1.25, 1e-12), "two notches in two frames compound: the factor is changed, not set");
    // The new factor is the speed of the movement of the very step that turned the wheel, and at the smallest factor the camera still crawls.
    SceneState quick = tinyState();
    Controls quickMove;
    quickMove.wheel = 4.0;
    quickMove.move.z = 1.0;
    glm::dvec3 const quickFrom = quick.camera().position;
    quick.step(quickMove, 1.0);
    check(near(quick.camera().position - quickFrom, glm::dvec3(0.0, 0.5 * 2.44140625 * 9.5, 0.0), 1e-9),
          "a step that turns the wheel and moves uses the new factor: 11.6 m in a second");
    SceneState slow = tinyState();
    Controls crawl;
    crawl.wheel = -1000.0;
    crawl.move.z = 1.0;
    glm::dvec3 const slowFrom = slow.camera().position;
    slow.step(crawl, 1.0);
    check(near(slow.camera().position - slowFrom, glm::dvec3(0.0, 0.5, 0.0), 1e-9), "at the smallest factor the camera still moves the least speed, 0.5 m a second");
    wheel.wheel = 1000.0;
    state.step(wheel, 0.0);
    check(state.speedFactor() == 1000.0, "the factor stops at its largest, 1000 times the distance a second");
    wheel.wheel = -1000.0;
    state.step(wheel, 0.0);
    check(state.speedFactor() == 0.01 && state.speed() == 0.5,
          "and at its smallest, where the speed is the least speed (0.5 m/s) and no lower");
  }
  {
    SceneState state = tinyState();
    Controls faster;
    faster.warpStep = 1;
    std::vector<std::int64_t> ladder;
    for (int i = 0; i < 6; ++i) {
      state.step(faster, 0.0);
      ladder.push_back(state.warp());
    }
    check(ladder == std::vector<std::int64_t>{10, 100, 1'000, 10'000, 100'000, 1'000'000}, "the warp steps up by powers of ten from real time");
    for (int i = 0; i < 20; ++i) {
      state.step(faster, 0.0);
    }
    check(state.warp() == 1'000'000, "the warp steps up through the powers of ten and stops at 1,000,000");
    Controls slower;
    slower.warpStep = -1;
    state.step(slower, 0.0);
    check(state.warp() == 100'000, "one step down from there is 100,000");
    SceneState stopped = tinyState();
    stopped.step(slower, 0.0);
    double const at = universe::toSeconds(stopped.clock());
    stopped.step(Controls{}, 5.0);
    check(stopped.warp() == 0 && universe::toSeconds(stopped.clock()) == at, "a stopped clock does not move");
  }
  {
    SceneState state = tinyState();
    state.step(forward, 1.0);
    glm::dvec3 const there = state.camera().position;
    for (std::size_t index : {std::size_t{1}, std::size_t{99}}) {
      Controls nowhere;
      nowhere.goTo = index;
      state.step(nowhere, 0.0);
      check(state.camera().position == there, std::format("place {} of a scene with one place is ignored", index));
    }
    Controls home;
    home.goTo = 0;
    state.step(home, 0.0);
    check(near(state.camera().position, glm::dvec3(0.0, -10.0, 0.0), 0.0), "and place 0 takes the camera back to the first place");
  }
}

/** The distance to an object's surface, and how big an object looks, for a box of any turn, size and place, also from another frame. */
void checkDistances(Checker &check) {
  auto const distance = [](glm::dvec3 camera, double scale, double angle, glm::dvec3 position) {
    SceneFile file = tinyScene();
    file.frames.pop_back();
    file.objects.resize(1);
    file.objects[0].scale = scale;
    file.objects[0].angle = angle;
    file.objects[0].position = position;
    SceneState state;
    (void)state.apply(file);
    state.goTo(ResolvedPlace{"t", 0, camera, camera + glm::dvec3(0.0, 1.0, 0.0)});
    return state.distanceToObject(state.world().objects[0]);
  };
  glm::dvec3 const origin(0.0);
  check(near(distance({3.0, 0.0, 0.0}, 2.0, 0.0, origin), 2.0, 1e-12), "3 m from the middle of a cube 2 m on a side is 2 m from its face");
  check(near(distance({4.0, 5.0, 0.0}, 2.0, 0.0, origin), 5.0, 1e-12), "beside an edge-on corner it is the distance to the corner (3, 4, 5)");
  check(near(distance({3.0, 3.0, 3.0}, 2.0, 0.0, origin), std::sqrt(12.0), 1e-12), "from a diagonal, the distance to the corner in all three axes");
  check(near(distance({0.0, 0.0, 3.0}, 2.0, 0.0, origin), 2.0, 1e-12), "above it, the same 2 m");
  check(distance({0.3, 0.2, 0.1}, 2.0, 0.0, origin) == 0.0 && distance({1.0, 0.0, 0.0}, 2.0, 0.0, origin) == 0.0, "inside it, or on its face, it is 0");
  check(near(distance({3.0, 0.0, 0.0}, 2.0, 45.0, origin), 3.0 - std::sqrt(2.0), 1e-12), "turned 45 degrees about z its corner reaches out 1.414 m");
  check(near(distance({3.0, 0.0, 0.0}, 2.0, 90.0, origin), 2.0, 1e-12), "turned a quarter, the same box");
  // A point off the axis tells a turn from its opposite: (4, 2) in the axes of a box turned 30 degrees is (2 sqrt 3 + 1, -0.27), 2 sqrt 3 from its face.
  check(near(distance({4.0, 2.0, 0.0}, 2.0, 30.0, origin), 2.0 * std::sqrt(3.0), 1e-12), "turned 30 degrees, seen from off its axis, so a turn the wrong way would show");
  check(near(distance({8.0, 0.0, 0.0}, 10.0, 0.0, origin), 3.0, 1e-12), "a cube of 10 m reaches out 5 m");
  check(near(distance({9.0, 0.0, 0.0}, 2.0, 0.0, {5.0, 0.0, 0.0}), 3.0, 1e-12), "an object away from the origin of its frame: its faces are 4 and 6");

  auto const size = [](glm::dvec3 camera, double scale) {
    SceneFile file = tinyScene();
    file.frames.pop_back();
    file.objects.resize(1);
    file.objects[0].scale = scale;
    SceneState state;
    (void)state.apply(file);
    state.goTo(ResolvedPlace{"t", 0, camera, camera + glm::dvec3(0.0, 1.0, 0.0)});
    return state.apparentSize(state.world().objects[0]);
  };
  check(near(size({0.0, -10.0, 0.0}, 2.0), 0.2, 1e-12), "an object of 2 m seen from 10 m away looks 0.2 big (scale over distance)");
  check(near(size({0.0, 0.0, 0.0}, 2.0), 2.0, 1e-12) && near(size({0.0, 0.5, 0.0}, 2.0), 2.0, 1e-12), "inside it, or within half its side of its centre, it looks 2");

  {
    SceneState state = tinyState();
    state.goTo(ResolvedPlace{"t", 0, {200.0, 5.0, 0.0}, {200.0, 6.0, 0.0}});
    check(near(state.distanceToObject(state.world().objects[1]), 4.5, 1e-9) && state.nearestObject() == std::size_t{1} && near(state.nearestDistance(), 4.5, 1e-9),
          "an object in another frame: from (200, 5, 0) of \"a\", B in \"b\" is 4.5 m away and the nearest");
  }
}

/** The camera is handed to another frame only when that frame's object looks 1.25 times as big as the best in the camera's own. */
void checkHandover(Checker &check) {
  auto const at = [](double ratio) {
    double const x = 200.0 * ratio / (1.0 + ratio); // x / (200 - x) is the ratio of the two distances, B's size over A's
    SceneState state = tinyState();
    state.goTo(ResolvedPlace{"t", 0, {x, 0.0, 0.0}, {x, 1.0, 0.0}});
    state.step(Controls{}, 0.0);
    return state;
  };
  SceneState const near12 = at(1.2);
  check(near12.frameName() == "a" && near12.handovers() == 0, "an object that looks 1.2 times as big as the best of the camera's frame does not take the camera");
  SceneState past = at(1.3);
  check(past.frameName() == "b" && past.handovers() == 1, "one that looks 1.3 times as big does");
  past.step(Controls{}, 0.0);
  check(past.frameName() == "b" && past.handovers() == 1, "and then it stays: the camera does not go back and forth");
  double const x = 200.0 * 1.3 / 2.3;
  check(near(viewInRoot(past).position, glm::dvec3(x, 0.0, 0.0), 1e-9) && near(viewInRoot(past).forward, glm::dvec3(0.0, 1.0, 0.0), 1e-12),
        "and the handover moved nothing: the same point, the same view");
  SceneState same = tinyState();
  same.handOver(0);
  check(same.handovers() == 0 && same.frameName() == "a", "a handover to the frame the camera is in does nothing");
  same.handOver(99);
  check(same.handovers() == 0 && same.frameName() == "a", "and one to a frame that does not exist does nothing");
  same.handOver(2); // the tree has frames 0 and 1: 2 is the first number that is not one
  check(same.handovers() == 0 && same.frameName() == "a", "also the first number past the last frame");

  // The light is seen from the camera's own frame: with "b" turned a quarter about z, the sun (the origin of "a") is along b's +x from a camera at (0, -10, 0) of "a".
  SceneFile turned = tinyScene();
  turned.frames[1].angle = 90.0;
  SceneState rotated;
  (void)rotated.apply(turned);
  rotated.handOver(1);
  check(near(glm::dvec3(rotated.sunDirection()), glm::dvec3(1.0, 0.0, 0.0), 1e-6), "the sun's direction is in the axes of the camera's frame, also after a handover into a turned one");

  // A scene with no objects has nothing near and nothing to hand the camera to.
  SceneFile emptyScene = tinyScene();
  emptyScene.objects.clear();
  SceneState lonely;
  (void)lonely.apply(emptyScene);
  Controls ahead;
  ahead.move.z = 1.0;
  lonely.step(ahead, 1.0);
  check(!lonely.nearestObject().has_value() && lonely.nearestDistance() == 0.0 && lonely.frameName() == "a" && lonely.handovers() == 0 &&
            near(lonely.camera().position, glm::dvec3(0.0, -9.5, 0.0), 1e-9),
        "a scene with no objects has no nearest one, moves at the least speed and hands the camera to nothing");
}

} // namespace

/** Counts the rows of each kind that the inspector would be given for a value (every group open, a page of rows at most). */
struct RowCounter final : edit::Visitor {
  std::array<std::size_t, 16> counts{};
  std::size_t rows = 0;
  void leaf(edit::Row const &row) override {
    ++rows;
    ++counts[static_cast<std::size_t>(row.widget)];
  }
  bool beginGroup(edit::Row const &row) override {
    ++rows;
    ++counts[static_cast<std::size_t>(row.widget)];
    return true;
  }
  void endGroup(edit::Row const &) override {}
  std::size_t of(edit::Widget widget) const { return counts[static_cast<std::size_t>(widget)]; }
};

serialization::Path pathOf(std::string_view text) {
  auto parsed = serialization::parsePath(text);
  ENGINE_CHECK(parsed.has_value(), "a path of the check does not parse");
  return std::move(*parsed);
}

/**
 * The scene file as a document (Docs/adr/013-inspector-and-undo.md, section H): the rows the inspector would draw for it, an edit that goes through the same
 * `buildWorld` the file does, an edit that does not (the last good scene stays), undo, and the text a save writes reading back to the same scene.
 */
void checkDocument(Checker &check, SceneFile const &file) {
  std::unique_ptr<edit::Document> document = edit::Document::make<SceneFile>("demo.scene.json", file, "scenes/demo.scene.json", 1);
  check(!document->dirty() && document->revision() == 0, "the scene's working copy starts clean at revision 0");

  RowCounter counter;
  edit::walk(document->type(), document->object(), counter);
  logging::info(channel, "the inspector would be given {} rows (text {}, real {}, vector {}, color {}, choice {}, sequence {}, struct {}, optional {})", counter.rows,
                counter.of(edit::Widget::Text), counter.of(edit::Widget::Real), counter.of(edit::Widget::Vector), counter.of(edit::Widget::Color),
                counter.of(edit::Widget::Choice), counter.of(edit::Widget::Sequence), counter.of(edit::Widget::Struct), counter.of(edit::Widget::Optional));
  check(counter.of(edit::Widget::Sequence) >= 3 && counter.of(edit::Widget::Text) > file.objects.size() && counter.of(edit::Widget::Vector) > file.objects.size() &&
            counter.of(edit::Widget::Color) == file.objects.size() + (file.terrain ? 1 : 0) && counter.of(edit::Widget::Choice) >= file.frames.size(),
        "the scene's frames, objects and places are rows of the kinds a person edits (names, vectors, a colour for each object, a motion for each frame)");

  // A good edit: the first cube-sized object moves, through the document, and the world built from it has the new place.
  auto const cube = std::ranges::find(file.objects, "cube 1 m", &SceneObject::name);
  check(cube != file.objects.end(), "the scene has the cube of 1 m");
  if (cube == file.objects.end()) {
    return;
  }
  std::size_t const index = static_cast<std::size_t>(cube - file.objects.begin());
  std::string const where = std::format("$.objects[{}].position", index);
  serialization::Value const moved = serialization::Value::array({serialization::Value::real(3.0), serialization::Value::real(8.0), serialization::Value::real(0.5)});
  edit::SetOutcome const outcome = document->set(pathOf(where), moved, "cube 1 m position");
  check(outcome.applied && outcome.changed && document->dirty() && document->revision() == 1, "an edit of a position is applied, changes the copy and makes it dirty");
  SceneState edited;
  (void)edited.apply(file);
  check(edited.apply(document->get<SceneFile>()).has_value(), "and the edited scene is built by the same reader as the file");
  auto const movedObject = std::ranges::find(edited.world().objects, "cube 1 m", &ResolvedObject::name);
  check(movedObject != edited.world().objects.end() && movedObject->placement.position == glm::dvec3(3.0, 8.0, 0.5), "the object is where the edit put it");
  check(document->undoLabel() == "cube 1 m position", "the menu would say what undo takes back");

  // A refused edit: a frame that does not exist is a good string for the document and a bad scene for the reader. The scene stays as it was.
  std::size_t const objectsBefore = edited.world().objects.size();
  std::string const frameBefore = edited.frameName();
  document->set(pathOf(std::format("$.objects[{}].frame", index)), serialization::Value::string("nowhere"), "frame");
  std::expected<void, std::string> const refused = edited.apply(document->get<SceneFile>());
  check(!refused.has_value() && contains(refused.error(), "cube 1 m") && contains(refused.error(), "nowhere"),
        std::format("a scene that names a frame that does not exist is refused, naming the object and the frame{}", refused ? "" : ": " + refused.error()));
  check(edited.world().objects.size() == objectsBefore && edited.frameName() == frameBefore &&
            std::ranges::find(edited.world().objects, "cube 1 m", &ResolvedObject::name)->placement.position == glm::dvec3(3.0, 8.0, 0.5),
        "and the scene keeps the last good one, camera and objects");

  // Undo takes both edits back, one at a time, to the file's own scene and a clean copy.
  check(document->undo() && document->undo() && !document->dirty() && document->canRedo(), "undo twice takes the copy back to the file's, clean, with redo ready");
  SceneState original;
  (void)original.apply(file);
  SceneState undone;
  check(undone.apply(document->get<SceneFile>()).has_value() &&
            std::ranges::find(undone.world().objects, "cube 1 m", &ResolvedObject::name)->placement.position ==
                std::ranges::find(original.world().objects, "cube 1 m", &ResolvedObject::name)->placement.position,
        "and the scene built from it is the file's scene");

  // What a save writes: text that the engine's own reader takes back to the same scene, with the format's version in it.
  document->redo();
  std::expected<edit::SaveSnapshot, std::string> const snapshot = document->prepareSave();
  check(snapshot.has_value(), "the scene can be saved");
  if (snapshot) {
    check(contains(snapshot->text, "\"$version\""), "the text of a save carries the version of the format");
    SceneFile reread;
    std::expected<serialization::ReadReport, serialization::Issue> const read = serialization::loadJson(snapshot->text, reread);
    SceneState fromText;
    check(read.has_value() && read->ok() && fromText.apply(reread).has_value() &&
              std::ranges::find(fromText.world().objects, "cube 1 m", &ResolvedObject::name)->placement.position == glm::dvec3(3.0, 8.0, 0.5),
          "and it reads back, through the file's reader, to the edited scene");
  }
}

/**
 * Ticking `terrain` in the Inspector, as the owner's first run of `--scene` did (Docs/adr/014-generation-graph.md, "Found in the owner's first `--scene` run"):
 * the checkbox sets the optional to the default of its element, which is made from the struct's defaults. Through a document, as the Inspector does it, the
 * scene is built without a tile when it is off and with one when it is on, and **the tile it gets is the demo's own, field by field**, so that a ticked box shows
 * the terrain and a change to the demo's entry that is not made to the defaults too fails here.
 */
void checkTickedTerrain(Checker &check, SceneFile const &file) {
  if (!file.terrain) {
    check(false, "the demo scene has a terrain entry to hold the defaults to");
    return;
  }
  SceneState original;
  (void)original.apply(file);
  std::unique_ptr<edit::Document> document = edit::Document::make<SceneFile>("demo.scene.json", file, "scenes/demo.scene.json", 1);

  edit::SetOutcome const off = document->set(pathOf("$.terrain"), serialization::Value(), "terrain");
  SceneState without;
  check(off.applied && !document->get<SceneFile>().terrain.has_value() && without.apply(document->get<SceneFile>()).has_value() && !without.world().terrain.has_value(),
        "unticking terrain in the Inspector gives a scene with no tile");

  edit::SetOutcome const on = document->set(pathOf("$.terrain"), edit::defaultValue(serialization::typeOf<SceneTerrain>()), "terrain");
  SceneState with;
  std::expected<void, std::string> const applied = with.apply(document->get<SceneFile>());
  check(on.applied && applied.has_value() && with.world().terrain.has_value(),
        std::format("and ticking it again gives a scene with a tile, not a refusal{}", applied ? "" : ": " + applied.error()));
  if (!applied || !with.world().terrain || !original.world().terrain) {
    return;
  }
  ResolvedTerrain const &ticked = *with.world().terrain;
  ResolvedTerrain const &demo = *original.world().terrain;
  check(ticked.graph == demo.graph && ticked.ramp == demo.ramp && ticked.frame == demo.frame && ticked.placement.frame == demo.placement.frame &&
            ticked.placement.position == demo.placement.position && ticked.tint == demo.tint,
        "the tile that ticking gives is in the demo's frame at the demo's place, with the demo's generator, ramp and tint");
  check(ticked.tile.originX == demo.tile.originX && ticked.tile.originY == demo.tile.originY && ticked.tile.spacing == demo.tile.spacing && ticked.tile.count == demo.tile.count &&
            ticked.tile.seed == demo.tile.seed,
        "and asks for the demo's tile: its origin, spacing, samples and seed");
}

/**
 * The scene's terrain through the real importers (Docs/adr/014-generation-graph.md, section E): the generator document is read as an asset, compiled, sampled and
 * meshed; the ramp is a picture the texture importer takes; the tile shows every kind of ground the ramp has a colour for; and an edit of one number of the
 * document, through the same `TilePreview` the scene uses, makes another tile, while an edit that does not compile keeps the last one.
 */
void checkTerrain(Checker &check, app::Application &application, World const &world) {
  if (!world.terrain) {
    check(false, "the scene has a terrain entry (the tile of the generator)");
    return;
  }
  ResolvedTerrain const &terrain = *world.terrain;
  logging::info(channel, "terrain: {} in frame {}, {} x {} samples {} m apart from ({}, {}), ramp {}", terrain.graph, world.frames.names[terrain.frame], terrain.tile.count,
                terrain.tile.count, terrain.tile.spacing, terrain.tile.originX, terrain.tile.originY, terrain.ramp);

  assets::AssetResources<gen::GraphFile> graphs(application.assets(), application.bus(), assets::typedJsonDecoder<gen::GraphFile>());
  resources::Ref<gen::GraphFile> const graph = graphs.acquire(terrain.graph);
  check(graph.isReady(), std::format("the generator {} imports{}", terrain.graph, graph.isReady() ? "" : ": " + graph.error()));
  if (!graph.isReady()) {
    return;
  }
  gen::Palette palette;
  std::uint32_t id = 0;
  for (char const *name : {"air", "stone", "grass", "dirt", "sand", "snow", "water", "tallgrass", "gravel"}) {
    palette.add(name, id++);
  }
  std::expected<gen::Generator, gen::Diagnostics> compiled = gen::compileGenerator(*graph, palette);
  check(compiled.has_value(), std::format("the generator compiles with the preview's palette{}", compiled ? "" : ": " + compiled.error().text()));
  if (!compiled) {
    return;
  }
  check(compiled->hasSea && compiled->seaLevel == 36 && compiled->surfaceLowest == 2 && compiled->surfaceHighest == 124,
        "its rules say a sea at 36 and a surface from 2 to 124, the range the ramp picture is drawn over");

  gen::TileSamples const samples = gen::sampleTile(*compiled, terrain.tile);
  gen::TileMeshData const mesh = gen::buildTileMesh(*compiled, samples);
  std::size_t const count = terrain.tile.count;
  check(mesh.vertices.size() == count * count && mesh.indices.size() == 6 * (count - 1) * (count - 1), "the tile's mesh has a vertex for each sample and two triangles for each cell");
  // The ramp's x is the height over the surface's range: each kind of ground the picture has a colour for is in the tile.
  std::array<std::size_t, 5> ground{};
  for (gen::TileVertex const &vertex : mesh.vertices) {
    float const height = 2.0f + vertex.texcoord[0] * 122.0f;
    ++ground[height <= 36.01f ? 0 : height < 40.0f ? 1 : height < 70.0f ? 2 : height < 92.0f ? 3 : 4];
  }
  logging::info(channel, "the tile's ground: sea {}, beach {}, grass {}, rock {}, snow {} of {} vertices", ground[0], ground[1], ground[2], ground[3], ground[4], mesh.vertices.size());
  check(std::ranges::all_of(ground, [](std::size_t n) { return n > 0; }), "the tile at the scene's place shows the sea, a beach, grass, rock and snow");

  assets::AssetResources<textures::TextureBinary> pictures(application.assets(), application.bus(), textures::textureDecoder());
  resources::Ref<textures::TextureBinary> const ramp = pictures.acquire(terrain.ramp);
  check(ramp.isReady() && ramp->width == 256 && ramp->height == 1 && ramp->layers == 1,
        std::format("the ramp {} imports as a picture of 256 x 1{}", terrain.ramp, ramp.isReady() ? "" : ": " + ramp.error()));

  // The document as the scene holds it: one number moves, and the tile that comes out is another one; a document that does not compile keeps the last tile.
  std::unique_ptr<edit::Document> document = edit::Document::make<gen::GraphFile>("terrain.generator.json", *graph, terrain.graph, graph.version());
  gen::TilePreview preview(application.jobs(), palette);
  auto const settle = [&] {
    preview.waitIdle();
    return preview.collect();
  };
  check(preview.update(*document, terrain.tile) == gen::TilePreview::Outcome::Requested, "a first update of the document asks for a tile");
  std::optional<gen::TileResult> first = settle();
  check(first && first->samples && first->samples->heights == samples.heights, "and the tile that comes back is the one made here from the same document, sample for sample");
  check(preview.update(*document, terrain.tile) == gen::TilePreview::Outcome::Unchanged, "the same document and tile again asks for nothing");

  auto const mountains = std::ranges::find(graph->nodes, "c80", &gen::Node::name);
  check(mountains != graph->nodes.end(), "the document has the node c80, the height of the mountains");
  if (mountains != graph->nodes.end()) {
    std::string const node = std::format("$.nodes[{}]", mountains - graph->nodes.begin());
    edit::SetOutcome const lowered = document->set(pathOf(node + ".params[\"value\"]"), serialization::Value::real(40.0), "mountains");
    check(lowered.applied && lowered.changed, std::format("an edit of the mountains height is applied{}", lowered.applied ? "" : ": " + lowered.message));
    check(preview.update(*document, terrain.tile) == gen::TilePreview::Outcome::Requested, "the edit asks for another tile");
    std::optional<gen::TileResult> lower = settle();
    float highest = 0.0f;
    if (lower && lower->samples) {
      highest = *std::ranges::max_element(lower->samples->heights);
    }
    check(lower && lower->samples && lower->samples->heights != samples.heights && highest < 124.0f,
          std::format("and the tile is different, with lower peaks (the highest field value is now {:.1f})", highest));
    document->undo();
    check(preview.update(*document, terrain.tile) == gen::TilePreview::Outcome::Requested, "an undo asks for the tile again");
    std::optional<gen::TileResult> back = settle();
    check(back && back->samples && back->samples->heights == samples.heights, "and the undone tile is the first one, bit for bit");

    // A document that does not compile: a node whose operation does not exist.
    check(document->set(pathOf(node + ".op"), serialization::Value::string("f32.nothing"), "op").applied, "an edit of a node to an operation that does not exist is applied to the copy");
    gen::TilePreview::Outcome const outcome = preview.update(*document, terrain.tile);
    check(outcome == gen::TilePreview::Outcome::Refused && !preview.problem().empty(), std::format("but the preview refuses it and says why: {}", preview.problem()));
    check(!settle().has_value(), "and no tile comes of it: the last one stays on show");
  }
}

int runSceneCheck(app::Application &application, std::string const &scenePath) {
  Checker check;

  assets::AssetResources<SceneFile> sceneResources(application.assets(), application.bus(), assets::typedJsonDecoder<SceneFile>());
  resources::Ref<SceneFile> const file = sceneResources.acquire(scenePath);
  if (!file.isReady()) {
    logging::error(channel, "FAILED: cannot read the scene {}: {}", scenePath, file.error());
    return 1;
  }
  SceneState state;
  if (std::expected<void, std::string> const applied = state.apply(*file); !applied) {
    logging::error(channel, "FAILED: the scene {} is not usable: {}", scenePath, applied.error());
    return 1;
  }
  World const &world = state.world();
  logging::info(channel, "{}: {} frames, {} objects, {} places, {} models", scenePath, state.tree().size(), world.objects.size(), world.places.size(),
                world.models.size());

  // ---- The models the scene names go through the importers (the committed glTF and picture) ----
  assets::AssetResources<models::ModelBinary> modelResources(application.assets(), application.bus(), models::modelDecoder());
  for (std::string const &path : world.models) {
    resources::Ref<models::ModelBinary> const model = modelResources.acquire(path);
    check(model.isReady(), std::format("the model {} imports{}", path, model.isReady() ? "" : ": " + model.error()));
    if (model.isReady() && path == "models/cube.gltf") {
      bool const shape = model->meshes.size() == 1 && model->meshes[0].primitives.size() == 1 && model->meshes[0].primitives[0].vertexCount == 24 &&
                         model->meshes[0].primitives[0].indexCount == 36 && model->images.size() == 1;
      check(shape, "the unit cube has 24 vertices, 36 indices and the checkerboard picture inside it");
    }
  }

  // ---- The tile of the generator ----
  checkTerrain(check, application, world);

  // ---- Each place: a camera somewhere, with numbers a person can use ----
  check(world.places.size() >= 5, "the scene has the five places of the plan (the star, 1 AU, the planet, the moon's beacon, the ground)");
  for (std::size_t i = 0; i < world.places.size(); ++i) {
    state.goTo(i);
    glm::vec3 const sun = state.sunDirection();
    double const sunLength = lengthOf(glm::dvec3(sun));
    std::string const nearest = state.nearestObject() ? world.objects[*state.nearestObject()].name : "nothing";
    logging::info(channel, "place {} \"{}\": frame {}, nearest {} at {:.6g} m, speed {:.6g} m/s, sun ({:.3f}, {:.3f}, {:.3f})", i + 1, world.places[i].name,
                  state.frameName(), nearest, state.nearestDistance(), state.speed(), sun.x, sun.y, sun.z);
    check(std::isfinite(state.speed()) && state.speed() >= SceneState::minSpeed && std::abs(sunLength - 1.0) < 1e-5 && state.nearestObject().has_value(),
          std::format("place {} has a finite speed, a nearest object and a unit sun direction", i + 1));
  }

  {
    SceneState first;
    (void)first.apply(*file);
    check(world.places.size() >= 2 && first.frameName() == world.frames.names[world.places.front().frame] &&
              first.frameName() != world.frames.names[world.places.back().frame],
          "a scene applied for the first time puts the camera at its first place");
  }

  // ---- Handing the camera to any frame moves nothing on the screen ----
  if (world.places.size() > 2) {
    state.goTo(2);
    double worstPosition = 0.0;
    double worstDirection = 0.0;
    double worstRoll = 0.0;
    for (universe::FrameId frame = 0; frame < state.tree().size(); ++frame) {
      View const before = viewInRoot(state);
      state.handOver(frame);
      View const after = viewInRoot(state);
      worstPosition = std::max(worstPosition, lengthOf(after.position - before.position));
      worstDirection = std::max(worstDirection, lengthOf(after.forward - before.forward));
      if (std::abs(forwardOf(state).z) < 0.99) {
        worstRoll = std::max(worstRoll, std::abs(rightOf(state).z)); // a view that is not near vertical has its horizon level in the new frame
      }
    }
    logging::info(channel, "handing the camera to every frame: at most {:.3g} m and {:.3g} of direction off, {:.3g} of roll", worstPosition, worstDirection, worstRoll);
    check(worstPosition < 1e-3 && worstDirection < 1e-9, "a handover to any frame keeps the camera's place (under a millimetre) and its view");
    check(worstRoll < 1e-12, "and in the new frame the horizon is level again, whatever the frame's tilt");
  }

  // ---- The clock's warp ----
  {
    SceneState clocked;
    (void)clocked.apply(*file);
    check(clocked.warp() == 1, "the clock starts at real time");
    Controls faster;
    faster.warpStep = 1;
    clocked.step(faster, 1.0);
    check(clocked.warp() == 10, "one step faster is x10");
    double const afterOneSecond = universe::toSeconds(clocked.clock());
    glm::dvec3 const earthBefore = clocked.locals()[1].position; // the planet's orbit frame
    clocked.step(Controls{}, 1.0);
    check(std::abs((universe::toSeconds(clocked.clock()) - afterOneSecond) - 10.0) < 1e-5, "a second at x10 is ten seconds of the universe's time");
    double const moved = lengthOf(clocked.locals()[1].position - earthBefore);
    check(moved > 1.0e5 && moved < 1.0e6, std::format("and the frames move with it: the planet went {:.0f} km in those ten seconds (about 298)", moved / 1000.0));
    Controls slower;
    slower.warpStep = -1;
    clocked.step(slower, 0.0);
    clocked.step(slower, 0.0);
    clocked.step(slower, 0.0);
    check(clocked.warp() == 0, "the warp stops at 0 and no lower");
  }

  // ---- A flight from 1 AU out to the beacon on the moon, at the speed the law gives ----
  auto const beacon = std::ranges::find(world.objects, "moon beacon", &ResolvedObject::name);
  if (beacon == world.objects.end() || world.places.size() < 2) {
    check(false, "the scene has a \"moon beacon\" and a second place to fly from");
  } else {
    SceneState flight;
    (void)flight.apply(*file);
    flight.goTo(1);
    std::vector<std::string> frames{flight.frameName()};
    double fastest = 0.0;
    bool arrived = false;
    std::size_t steps = 0;
    constexpr std::size_t limit = 30'000;
    constexpr double dt = 1.0 / 60.0;
    for (; steps < limit; ++steps) {
      flight.lookAt(flight.tree().transform(flight.locals(), beacon->placement.position, beacon->frame, flight.camera().frame));
      Controls controls;
      controls.move.z = 1.0;
      flight.step(controls, dt);
      fastest = std::max(fastest, flight.speed());
      if (frames.back() != flight.frameName()) {
        frames.push_back(flight.frameName());
      }
      if (flight.distanceToObject(*beacon) < 100.0) {
        arrived = true;
        break;
      }
    }
    std::string path;
    for (std::string const &name : frames) {
      path += (path.empty() ? "" : " -> ") + name;
    }
    logging::info(channel, "the flight: {} in {} steps ({:.1f} s), fastest {:.4g} m/s, {} handovers, through {}", arrived ? "arrived" : "did not arrive", steps,
                  static_cast<double>(steps) * dt, fastest, flight.handovers(), path);
    check(arrived, std::format("a flight from 1 AU out gets within 100 m of the beacon in under {} s", static_cast<int>(limit * dt)));
    check(frames == std::vector<std::string>{"sol", "earth.body", "moon"}, "it is handed from the star to the planet to the moon, in that order and once each");
    check(fastest > 1.0e9, "and it was fast far out (a law that follows the distance, not a walking pace)");
    check(flight.speed() < 100.0, "and slow near the beacon (it slowed by itself)");
  }

  // ---- What the scene file's reader refuses, and how the camera is steered, on a scene small enough to know every number ----
  checkWorld(check);
  checkApply(check);
  checkSteering(check);
  checkDistances(check);
  checkHandover(check);
  checkDocument(check, *file);
  checkTickedTerrain(check, *file);

  logging::info(channel, "{}", check.problems == 0 ? "all checks passed" : std::format("{} checks failed", check.problems));
  return check.problems == 0 ? 0 : 1;
}

} // namespace game
