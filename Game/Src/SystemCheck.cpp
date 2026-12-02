#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "App/Application.hpp"
#include "Assets/AssetResources.hpp"
#include "Atmosphere/Atmosphere.hpp"
#include "Gen/Evaluate.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Logging/Log.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Models/ModelBinary.hpp"
#include "Planet/Planet.hpp"
#include "SceneCheck.hpp"
#include "SceneData.hpp"
#include "SceneState.hpp"
#include "Universe/Bodies.hpp"
#include "Universe/Clock.hpp"
#include "Universe/Pose.hpp"

/**
 * @file
 * `Game --scene-check`, the bodies' half (Docs/adr/022-bodies-as-data.md, section E): the two scenes that name a system, `scenes/sol.scene.json` and `scenes/aurelia.scene.json`, with no
 * window and no GPU. The scene, the system document and the sphere model go through the importers; the scene is built from the system (a proxy for every body but the one whose tiles are
 * drawn, a place for every body, the planet entry's frame, radius and air the body's); the colony is lit at the start and the far side is not; the camera flies to Jupiter and the offset of
 * its centre is as exact as the Moon's; an edit of the system builds the scene again and a broken one keeps the last good; and each refusal of the scene's reader names its field.
 */
namespace game {

namespace {

logging::Channel const channel{"scene.check"};

/** Counts the checks that failed and says each one on the log (a tiny helper that `SceneCheck.cpp` and `PlanetCheck.cpp` have too). */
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
constexpr double degrees = pi / 180.0;

double lengthOf(glm::dvec3 const &v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
bool contains(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

/** The generator's height at points of the sphere, the way the tiles and `PlanetView::groundHeight` take it. */
struct Ground {
  std::shared_ptr<gen::Program const> program;
  std::size_t entry = 0;
  planet::Shape shape;

  float field(glm::dvec3 const &point) const {
    double const x = point.x;
    double const y = point.y;
    double const z = point.z;
    gen::Batch batch;
    batch.count = 1;
    batch.x = &x;
    batch.y = &y;
    batch.z = &z;
    batch.seed = shape.seed;
    float out = 0.0f;
    memory::ScratchScope scratch;
    gen::evaluate(*program, entry, batch, std::span<float>(&out, 1), memory::threadScratch());
    return out;
  }
  /** The height as it is drawn (the sea held at its level) in the direction. */
  double shownAt(glm::dvec3 const &direction) const { return static_cast<double>(planet::shownHeight(shape, field(direction * shape.radius))); }
};

/** The sun's height over the horizon in degrees as seen at the camera: the light's direction (in the axes of the camera's frame, which is a body's) against the vertical there. */
double sunElevation(SceneState const &state) {
  glm::dvec3 const up = state.camera().position / lengthOf(state.camera().position);
  glm::vec3 const sun = state.sunDirection();
  glm::dvec3 const toSun = glm::dvec3(sun) / lengthOf(glm::dvec3(sun));
  return std::asin(std::clamp(toSun.x * up.x + toSun.y * up.y + toSun.z * up.z, -1.0, 1.0)) / degrees;
}

std::size_t placeIndex(World const &world, std::string_view name) {
  auto const found = std::ranges::find(world.places, name, &ResolvedPlace::name);
  return found == world.places.end() ? world.places.size() : static_cast<std::size_t>(found - world.places.begin());
}

/** What one system scene is held to: the checks that are the same for both. */
void checkScene(Checker &check, SceneFile const &file, universe::SystemFile const &system, SceneState &state, std::string_view label) {
  World const &world = state.world();
  check(world.system.has_value() && world.system->bodies.size() == system.bodies.size(), std::format("{}: the scene holds the system's {} bodies", label, system.bodies.size()));
  if (!world.system) {
    return;
  }
  universe::BuiltSystem const &built = *world.system;
  std::string const drawn = file.planet ? file.planet->body : std::string();
  std::size_t const proxies = built.bodies.size() - (drawn.empty() ? 0 : 1);
  check(world.fileObjects == file.objects.size() && world.objects.size() == file.objects.size() + proxies,
        std::format("{}: a proxy sphere for every body but the one whose tiles are drawn ({} of {})", label, proxies, built.bodies.size()));
  check(std::ranges::none_of(world.objects, [&](ResolvedObject const &object) { return !drawn.empty() && object.name == drawn && object.round; }),
        std::format("{}: and none for \"{}\", which the far terrain draws", label, drawn));
  bool sizes = true;
  bool tints = true;
  for (universe::BodyInfo const &body : built.bodies) {
    auto const proxy = std::ranges::find_if(world.objects, [&](ResolvedObject const &object) { return object.round && object.name == body.name; });
    if (proxy == world.objects.end()) {
      continue;
    }
    sizes = sizes && proxy->placement.scale == 2.0 * body.radius && proxy->model == "models/sphere.gltf" && world.frames.names[proxy->frame] == body.orbitFrame;
    tints = tints && proxy->tint == glm::vec4(body.colour, 1.0f);
  }
  check(sizes, std::format("{}: each proxy is a sphere of the body's diameter in the body's orbit frame", label));
  check(tints, std::format("{}: tinted by the body's colour (a star's is above 1)", label));
  check(std::ranges::find(world.models, std::string("models/sphere.gltf")) != world.models.end(), std::format("{}: the scene holds the sphere model", label));
  check(world.places.size() == file.places.size() + built.bodies.size() && world.filePlaces == file.places.size(),
        std::format("{}: the file's {} places, then a place for each of the {} bodies", label, file.places.size(), built.bodies.size()));
  check(world.sun.has_value() && world.frames.names[*world.sun] == built.bodies.front().orbitFrame, std::format("{}: the light is the system's star", label));
  check(state.clock().ticks == universe::durationFromSeconds(file.startSeconds).ticks, std::format("{}: the clock starts at {} s", label, file.startSeconds));

  // Every body's place looks at it from four radii out on the star's side (a little above the plane).
  bool placed = true;
  for (std::size_t i = 0; i < built.bodies.size(); ++i) {
    universe::BodyInfo const &body = built.bodies[i];
    ResolvedPlace const &place = world.places[world.filePlaces + i];
    double const distance = lengthOf(place.position);
    // 4.079 radii when the star is in the plane of the orbits, up to 0.8 more or less where the orbit is tilted to it (an inclination of 7 degrees moves it by 0.07).
    placed = placed && place.name == body.name && world.frames.names[place.frame] == body.orbitFrame && std::abs(distance / body.radius - std::sqrt(16.0 + 0.64)) < 0.2 &&
             place.lookAt == glm::dvec3(0.0);
  }
  check(placed, std::format("{}: each body's place is about {:.2f} of its radii from its centre, in its orbit frame, looking at it", label, std::sqrt(16.64)));

  // The planet entry takes its frame, radius and air from the body.
  if (file.planet && !file.planet->body.empty()) {
    universe::BodyInfo const *const body = built.find(file.planet->body);
    check(body != nullptr && world.planet && world.frames.names[world.planet->frame] == body->bodyFrame && world.planet->shape.radius == body->radius,
          std::format("{}: the planet entry's frame is \"{}\" and its radius the body's {} m", label, body ? body->bodyFrame : "?", body ? body->radius : 0.0));
    check(body != nullptr && world.planet && world.planet->atmosphere.has_value() == body->atmosphere.has_value() &&
              (!body->atmosphere || *world.planet->atmosphere == *body->atmosphere),
          std::format("{}: and its air is the body's", label));
  }
}

/** A scene file with the entry's `system` replaced, applied the way `SceneView` does: the document through `SceneState::apply`. */
std::expected<void, std::string> applyWith(SceneState &state, SceneFile const &file, universe::SystemFile const &system) { return state.apply(file, &system); }

void checkSol(Checker &check, SceneFile const &file, universe::SystemFile const &system) {
  SceneState state;
  if (std::expected<void, std::string> const applied = applyWith(state, file, system); !applied) {
    check(false, "sol: the scene applies: " + applied.error());
    return;
  }
  checkScene(check, file, system, state, "sol");
  World const &world = state.world();
  check(world.system && world.system->bodies.size() == 10 && world.system->find("neptune") != nullptr, "sol: ten bodies, the Sun to Neptune and the Moon");

  // The colony is lit at the start (local noon, in the northern summer) and the far side is not: numbers that nobody put in the file, which follow from the Earth's real pole, orbit and day.
  state.goTo(placeIndex(world, "On the ground"));
  double const day = sunElevation(state);
  check(day > 52.0 && day < 60.0, std::format("sol: the Sun is {:.1f} degrees over the colony's horizon at the start (local noon in July at 56.8 north: 56)", day));
  state.goTo(placeIndex(world, "Night, 30 km up"));
  double const night = sunElevation(state);
  check(night < -50.0, std::format("sol: and {:.1f} degrees under it on the far side", night));

  // The Sun's declination at the start comes out of the tilt, the pole and the orbit together: +22.9 degrees (the clock starts 183.67 days after J2000).
  universe::FrameTree const &tree = state.tree();
  universe::FrameId const earthBody = *world.frames.find("earth.body");
  universe::FrameId const root = *world.frames.find("sol");
  glm::dvec3 const earthInRoot = tree.transform(state.locals(), glm::dvec3(0.0), earthBody, root);
  // (The turn of the frame in the root, applied to +z: not the difference of two transformed points, which at 1.5e11 m is rounded to 1e-5 m, a few ULPs of the Earth's place, and was within 1e-12 only by luck.)
  glm::dvec3 const poleInRoot = universe::rotate(tree.relativePose(state.locals(), earthBody, root).orientation, glm::dvec3(0.0, 0.0, 1.0));
  check(std::abs(poleInRoot.z - 1.0) < 1e-12 && lengthOf(poleInRoot) > 1.0 - 1e-12, "sol: the Earth's pole is the root frame's +z, the celestial pole (the IAU's alpha0 0, delta0 90)");
  double const declination = std::asin(-earthInRoot.z / lengthOf(earthInRoot)) / degrees;
  check(std::abs(declination - 22.94) < 0.4, std::format("sol: the Sun's declination at the start is {:.2f} degrees (22.9: the Earth's tilt, its orbit and the date, none of them said in the file)", declination));
  check(std::abs(lengthOf(earthInRoot) / 1.495978707e11 - 1.0167) < 0.001, std::format("sol: and the Earth is {:.4f} AU from the Sun, near the aphelion's 1.0167", lengthOf(earthInRoot) / 1.495978707e11));

  // A flight to Jupiter, 7.8e11 m away: its place puts the camera 4.08 radii from its centre in its own frame, the camera's frame is handed to it, and the offset of its centre seen from the
  // Earth's surface is as exact as a float allows (the camera-relative arithmetic of ADR 008).
  state.goTo(placeIndex(world, "jupiter"));
  state.step(Controls{}, 0.0);
  check(state.frameName() == "jupiter", std::format("sol: at Jupiter's place the camera is in Jupiter's frame (\"{}\")", state.frameName()));
  check(state.nearestObject() && world.objects[*state.nearestObject()].name == "jupiter", "sol: and Jupiter's proxy is the nearest thing");
  double const radius = world.system->find("jupiter")->radius;
  check(std::abs(state.nearestDistance() / radius - (std::sqrt(16.64) - 1.0)) < 0.2, std::format("sol: {:.3f} radii from its surface", state.nearestDistance() / radius));
  state.goTo(placeIndex(world, "On the ground"));
  universe::FrameId const jupiter = *world.frames.find("jupiter");
  // The offset is made in the camera's frame (its axes); the reference goes by way of the root, in `double`: Jupiter's centre in the root's axes, and from there into the camera's frame.
  glm::vec3 const offset = tree.relative(state.locals(), jupiter, glm::dvec3(0.0), state.camera().frame, state.camera().position);
  glm::dvec3 const jupiterInRoot = tree.transform(state.locals(), glm::dvec3(0.0), jupiter, root);
  glm::dvec3 const exact = tree.transform(state.locals(), jupiterInRoot, root, state.camera().frame) - state.camera().position;
  check(lengthOf(glm::dvec3(offset) - exact) < 1e-6 * lengthOf(exact), std::format("sol: Jupiter's centre seen from the Earth's ground, {:.4e} m away, is exact to {:.1e} of the distance",
                                                                                   lengthOf(exact), lengthOf(glm::dvec3(offset) - exact) / lengthOf(exact)));
  check(lengthOf(exact) > 5.0e11 && lengthOf(exact) < 1.0e12, "sol: and the distance is Jupiter's (between 3.3 and 6.7 AU)");

  // An edit of the system builds the scene again: a bigger Earth is a bigger planet entry; a system that is wrong is refused and the last good scene stays.
  universe::SystemFile bigger = system;
  for (universe::BodyEntry &body : bigger.bodies) {
    if (body.name == "earth") {
      body.radius = 6.5e6;
    }
  }
  check(applyWith(state, file, bigger).has_value() && state.world().planet && state.world().planet->shape.radius == 6.5e6, "sol: a larger Earth in the system is a larger planet in the scene");
  universe::SystemFile broken = system;
  broken.bodies[3].gm = -1.0;
  std::expected<void, std::string> const refused = applyWith(state, file, broken);
  check(!refused && contains(refused.error(), "$.bodies[3] (\"earth\").gm"), std::format("sol: a system with a negative GM is refused with the body and the field: {}", refused ? "" : refused.error()));
  check(state.world().planet && state.world().planet->shape.radius == 6.5e6, "sol: and the last good scene is the one that stays");
}

void checkRefusals(Checker &check, SceneFile const &file, universe::SystemFile const &system) {
  auto const refusedWith = [&](SceneFile const &edited, universe::SystemFile const *document, std::string_view part, std::string const &what) {
    std::expected<World, std::string> const built = buildWorld(edited, document);
    check(!built && contains(built.error(), std::string(part)), std::format("refused: {}: {}", what, built ? "built" : built.error()));
  };
  SceneFile named = file;
  named.planet->body = "nowhere";
  refusedWith(named, &system, "$.planet.body", "a planet entry that names a body the system does not have");
  named.planet->body = "sol";
  refusedWith(named, &system, "a star", "and one that names the star");
  universe::SystemFile stopped = system;
  for (universe::BodyEntry &body : stopped.bodies) {
    if (body.name == "moon") {
      body.rotation.reset();
    }
  }
  named.planet->body = "moon";
  refusedWith(named, &stopped, "no `rotation`", "and one that names a body that does not turn");
  SceneFile noSystem = file;
  noSystem.system.clear();
  noSystem.places.clear();
  noSystem.objects.clear();
  refusedWith(noSystem, nullptr, "has no `system`", "a planet entry with a body and no system in the scene");
  refusedWith(file, nullptr, "not available", "a scene that names a system and is given none");
  SceneFile clash = file;
  universe::FrameEntry frame;
  frame.name = "earth";
  clash.frames.push_back(frame);
  refusedWith(clash, &system, "$.frames[0]", "a frame of the scene with a name the system's frames use (the scene's own index, not the list's)");
  SceneFile child = file;
  universe::FrameEntry rig;
  rig.name = "rig";
  rig.parent = "earth.body";
  rig.position = {0.0, 0.0, 6.4e6};
  child.frames.push_back(rig);
  std::expected<World, std::string> const built = buildWorld(child, &system);
  check(built.has_value() && built->frames.find("rig").has_value(), "a frame of the scene may have one of the system's for its parent");
  SceneFile lonely = file;
  lonely.frames.clear();
  lonely.planet.reset();
  check(buildWorld(lonely, &system).has_value(), "a scene with a system and no frames of its own is a scene");
  SceneFile sunless = file;
  sunless.sun = "earth";
  std::expected<World, std::string> const chosen = buildWorld(sunless, &system);
  check(chosen && chosen->sun && chosen->frames.names[*chosen->sun] == "earth", "a `sun` the file names is kept over the system's star");
  std::string const table = universe::formatSystem(*buildWorld(file, &system)->system);
  check(contains(table, "neptune") && contains(table, "earth") && contains(table, "Teq K"), "the `system` command's table has a row for each body");
}

/** Describe where the Aurelia scene's colony is, for the places of its file: the direction, the ground there, and the Sun over a day. A diagnostic, off unless `ENGINE_SYSTEM_SEARCH` is set. */
void searchSite(Ground const &ground, SceneFile const &file) {
  math::Stream stream(77, 5);
  struct Site {
    double score = 1e300;
    glm::dvec3 direction{0.0};
    double height = 0.0;
  };
  std::vector<Site> best;
  for (int i = 0; i < 40000; ++i) {
    glm::dvec3 v(stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0);
    double const length = lengthOf(v);
    if (length < 0.1 || length > 1.0) {
      continue;
    }
    v /= length;
    double const h = ground.shownAt(v);
    if (h < 300.0 || h > 1800.0) {
      continue;
    }
    glm::dvec3 const east = glm::normalize(glm::cross(glm::dvec3(0, 0, 1), v));
    glm::dvec3 const north = glm::cross(v, east);
    double relief = 0.0;
    for (double const step : {150.0 / ground.shape.radius, 600.0 / ground.shape.radius}) {
      for (glm::dvec3 const &t : {east, -east, north, -north}) {
        glm::dvec3 const w = glm::normalize(v + t * step);
        relief = std::max(relief, std::abs(ground.shownAt(w) - h));
      }
    }
    best.push_back(Site{relief, v, h});
  }
  std::ranges::sort(best, {}, &Site::score);
  for (std::size_t i = 0; i < std::min<std::size_t>(best.size(), 5); ++i) {
    logging::info(channel, "site {}: direction ({:.9f}, {:.9f}, {:.9f}), ground {:.1f} m, relief within 600 m {:.1f} m", i, best[i].direction.x, best[i].direction.y, best[i].direction.z, best[i].height, best[i].score);
  }
  (void)file;
}

void checkAurelia(Checker &check, app::Application &application, SceneFile const &file, universe::SystemFile const &system) {
  SceneState state;
  if (std::expected<void, std::string> const applied = applyWith(state, file, system); !applied) {
    check(false, "aurelia: the scene applies: " + applied.error());
    return;
  }
  checkScene(check, file, system, state, "aurelia");
  World const &world = state.world();
  check(world.system && world.system->bodies.size() == 3, "aurelia: three bodies, Tyr, Aurelia and Cinder");
  check(world.planet && world.planet->atmosphere && !(*world.planet->atmosphere == atmosphere::earthAtmosphere()), "aurelia: the air is Aurelia's own and not the Earth's default");

  // The ground of this generator at this radius and seed, from the document the scene names.
  assets::AssetResources<gen::GraphFile> graphs(application.assets(), application.bus(), assets::typedJsonDecoder<gen::GraphFile>());
  resources::Ref<gen::GraphFile> const graph = graphs.acquire(world.planet->graph);
  check(graph.isReady(), std::format("aurelia: the generator {} imports{}", world.planet->graph, graph.isReady() ? "" : ": " + graph.error()));
  if (!graph.isReady()) {
    return;
  }
  std::vector<std::string> const outputs = {world.planet->output};
  std::expected<gen::Program, gen::Diagnostics> compiled = gen::compile(*graph, outputs);
  check(compiled.has_value(), "aurelia: and compiles");
  if (!compiled) {
    return;
  }
  Ground ground;
  ground.program = std::make_shared<gen::Program const>(std::move(*compiled));
  ground.entry = ground.program->find(world.planet->output);
  ground.shape = world.planet->shape;
  if (std::getenv("ENGINE_SYSTEM_SEARCH") != nullptr) {
    searchSite(ground, file);
  }

  // The places that stand over the ground are above it, and the colony is above it by a person's height.
  bool above = true;
  double lowest = 1e300;
  for (std::size_t i = 0; i < world.filePlaces; ++i) {
    ResolvedPlace const &place = world.places[i];
    if (world.frames.names[place.frame] != "aurelia.body") {
      continue;
    }
    double const height = lengthOf(place.position) - (ground.shape.radius + ground.shownAt(place.position / lengthOf(place.position)));
    lowest = std::min(lowest, height);
    above = above && height > 1.0;
  }
  check(above, std::format("aurelia: every place over the planet is above its ground (the lowest by {:.2f} m)", lowest));
  std::size_t const onTheGround = placeIndex(world, "On the ground");
  check(onTheGround < world.places.size(), "aurelia: the scene has a place \"On the ground\"");
  if (onTheGround < world.places.size()) {
    ResolvedPlace const &place = world.places[onTheGround];
    double const height = lengthOf(place.position) - (ground.shape.radius + ground.shownAt(place.position / lengthOf(place.position)));
    check(height > 1.0 && height < 5.0, std::format("aurelia: \"On the ground\" is {:.2f} m over the ground", height));
    state.goTo(onTheGround);
    double const sun = sunElevation(state);
    check(sun > 50.0 && sun < 70.0, std::format("aurelia: the colony is lit at the start: the star is {:.1f} degrees over the horizon (the file starts 4 hours in, 2 before local noon)", sun));
    std::size_t const night = placeIndex(world, "Night, 30 km up");
    if (night < world.places.size()) {
      state.goTo(night);
      double const dark = sunElevation(state);
      check(dark < -40.0, std::format("aurelia: and the star is {:.1f} degrees under the horizon on the far side", dark));
      state.goTo(onTheGround);
    }
    if (std::getenv("ENGINE_SYSTEM_SEARCH") != nullptr) {
      // The star's height over the colony's horizon through one day of Aurelia, from the file's start: the numbers to choose `startSeconds` from.
      for (int hour = 0; hour < 32; ++hour) {
        SceneFile moved = file;
        moved.startSeconds = file.startSeconds + hour * 3600.0;
        SceneState later;
        (void)later.apply(moved, &system);
        later.goTo(placeIndex(later.world(), "On the ground"));
        logging::info(channel, "aurelia: hour {}: the star at {:.1f} degrees", hour, sunElevation(later));
      }
    }
  }
}

} // namespace

int runSystemCheck(app::Application &application, std::string const &solScene, std::string const &aureliaScene) {
  Checker check;
  logging::info(channel, "---- the system scenes {} and {} ----", solScene, aureliaScene);
  assets::AssetResources<SceneFile> scenes(application.assets(), application.bus(), assets::typedJsonDecoder<SceneFile>());
  assets::AssetResources<universe::SystemFile> systems(application.assets(), application.bus(), assets::typedJsonDecoder<universe::SystemFile>());

  // The sphere the proxies are: a glTF through the importer, 642 vertices and 1,280 triangles, of radius 0.5.
  assets::AssetResources<models::ModelBinary> modelResources(application.assets(), application.bus(), models::modelDecoder());
  resources::Ref<models::ModelBinary> const sphere = modelResources.acquire("models/sphere.gltf");
  check(sphere.isReady(), std::format("models/sphere.gltf imports{}", sphere.isReady() ? "" : ": " + sphere.error()));
  if (sphere.isReady()) {
    bool one = sphere->meshes.size() == 1 && sphere->meshes[0].primitives.size() == 1;
    check(one && sphere->meshes[0].primitives[0].vertexCount == 642 && sphere->meshes[0].primitives[0].indexCount == 3840,
          "the sphere is one mesh of 642 vertices and 1,280 triangles");
    if (one) {
      models::ModelPrimitive const &primitive = sphere->meshes[0].primitives[0];
      bool const bounded = std::abs(primitive.boundsMax.x - 0.5f) < 1e-6f && std::abs(primitive.boundsMin.z + 0.5f) < 1e-6f;
      check(bounded, "of radius 0.5: its scene scale is its diameter, as the cube's is its side");
    }
  }

  std::optional<SceneFile> sol;
  std::optional<universe::SystemFile> solSystem;
  for (std::string const &path : {solScene, aureliaScene}) {
    resources::Ref<SceneFile> const file = scenes.acquire(path);
    if (!file.isReady()) {
      check(false, std::format("the scene {} reads: {}", path, file.error()));
      continue;
    }
    resources::Ref<universe::SystemFile> const system = systems.acquire(file->system);
    check(system.isReady(), std::format("the system {} of {} reads{}", file->system, path, system.isReady() ? "" : ": " + system.error()));
    if (!system.isReady()) {
      continue;
    }
    if (path == solScene) {
      sol = *file;
      solSystem = *system;
      checkSol(check, *file, *system);
    } else {
      checkAurelia(check, application, *file, *system);
    }
  }
  if (sol && solSystem) {
    checkRefusals(check, *sol, *solSystem);
  }
  logging::info(channel, "{}", check.problems == 0 ? "all system checks passed" : std::format("{} system checks failed", check.problems));
  return check.problems == 0 ? 0 : 1;
}

} // namespace game
