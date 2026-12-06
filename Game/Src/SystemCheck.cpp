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
#include "SceneBodies.hpp"
#include "SceneCheck.hpp"
#include "SceneAtmosphere.hpp"
#include "SceneData.hpp"
#include "SceneEclipses.hpp"
#include "SceneState.hpp"
#include "Stars/BodyLight.hpp"
#include "Stars/Eclipse.hpp"
#include "Stars/Photometry.hpp"
#include "Stars/Rings.hpp"
#include "Universe/Bodies.hpp"
#include "Universe/BodyPhysics.hpp"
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
    glm::vec3 const expected = body.kind == universe::BodyKind::Star ? body.colour : glm::vec3(bodyPointColour(body) * stars::lambertReflectance(body));
    tints = tints && proxy->tint == glm::vec4(expected, 1.0f);
  }
  check(sizes, std::format("{}: each proxy is a sphere of the body's diameter in the body's orbit frame", label));
  check(tints, std::format("{}: a planet's or moon's in the hue of its colour with its reflectance, a star's its colour", label));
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

/** The two pure halves of the points (ADR 024) with numbers that can be done by hand: what a sphere hides, which views are drawn, and the frame they are drawn with. */
void checkPointArithmetic(Checker &check) {
  // A sphere of radius 1 two radii away straight down: the ray to it meets it after 1, and its limb is 30 degrees off the way to its centre.
  glm::dvec3 const below(0.0, -2.0, 0.0);
  glm::dvec3 const down(0.0, -1.0, 0.0);
  check(game::hiddenBySphere(below, 1.0, down, 10.0) && game::hiddenBySphere(below, 1.0, down, 1.01), "occlusion: what is behind the sphere, or inside it, is hidden");
  check(!game::hiddenBySphere(below, 1.0, down, 0.5) && !game::hiddenBySphere(below, 1.0, down, 1.0), "occlusion: what is in front of it, or just on it, is not");
  auto const off = [](double degreesFromDown) { return glm::dvec3(std::sin(degreesFromDown * degrees), -std::cos(degreesFromDown * degrees), 0.0); };
  check(game::hiddenBySphere(below, 1.0, off(29.0), 10.0) && !game::hiddenBySphere(below, 1.0, off(31.0), 10.0), "occlusion: the limb is 30 degrees from the way to the centre");
  // Along a ray 20 degrees from the centre the sphere begins 2 cos 20 - sqrt(1 - 4 sin^2 20) = 1.150 away.
  double const first = 2.0 * std::cos(20.0 * degrees) - std::sqrt(1.0 - 4.0 * std::sin(20.0 * degrees) * std::sin(20.0 * degrees));
  check(!game::hiddenBySphere(below, 1.0, off(20.0), first - 0.001) && game::hiddenBySphere(below, 1.0, off(20.0), first + 0.001), std::format("occlusion: off the middle too, past {:.3f} and not before", first));
  // A quarter of a radius over it the horizon is at a cosine of -0.6 to the vertical: a ray just over it passes, the one that touches it too.
  glm::dvec3 const under(0.0, -1.25, 0.0);
  check(!game::hiddenBySphere(under, 1.0, glm::dvec3(std::sqrt(1.0 - 0.56 * 0.56), -0.56, 0.0), 10.0) && game::hiddenBySphere(under, 1.0, glm::dvec3(0.6, -0.8, 0.0), 10.0),
        "occlusion: a quarter of a radius up a ray 34 degrees under the horizontal passes and one 53 degrees under does not");
  check(!game::hiddenBySphere(under, 1.0, glm::dvec3(0.8, -0.6, 0.0), 10.0), "occlusion: the ray that just touches the horizon is not hidden");
  // On it and under it the horizon is the horizontal.
  for (double const r : {1.0, 0.9}) {
    glm::dvec3 const at(0.0, -r, 0.0);
    check(game::hiddenBySphere(at, 1.0, glm::dvec3(std::sqrt(1.0 - 0.01 * 0.01), -0.01, 0.0), 10.0) && !game::hiddenBySphere(at, 1.0, glm::dvec3(std::sqrt(1.0 - 0.01 * 0.01), 0.01, 0.0), 10.0),
          std::format("occlusion: {} radii from the centre, what is under the horizontal is hidden and what is over it is not", r));
  }

  // The views that are drawn are the points that are not hidden, that give light and are somewhere.
  universe::BuiltSystem system;
  universe::BodyInfo body;
  body.kind = universe::BodyKind::Planet;
  body.colour = glm::vec3(1.0f);
  system.bodies.assign(6, body);
  BodyView good;
  good.offset = {0.0, 0.0, -2.0};
  good.distance = 2.0;
  good.point = true;
  good.ratio = 0.5;
  good.magnitude = 1.0;
  std::vector<BodyView> views(6, good);
  for (std::size_t i = 0; i < views.size(); ++i) {
    views[i].body = i;
  }
  views[1].point = false;
  views[2].hidden = true;
  views[3].ratio = 0.0;
  views[4].distance = 0.0;
  views[5].body = 6;
  std::vector<stars::GpuStar> const drawn = bodyPoints(system, views);
  check(drawn.size() == 1 && drawn[0].direction == glm::vec4(0.0f, 0.0f, -1.0f, 1.0f) && drawn[0].light == glm::vec4(0.5f, 0.5f, 0.5f, 0.0f),
        std::format("points: a sphere, a hidden one, one with no light, one at the camera and one past the system's bodies are not drawn ({} of 6 are)", drawn.size()));

  // The frame the points are drawn with holds what it was given and no planet.
  SkyPlace place;
  place.frameToRoot = universe::axisAngle(glm::dvec3(0.0, 1.0, 0.0), 0.5);
  place.hasPlanet = true;
  place.planetRadius = 6.0e6;
  place.height = 100.0;
  scene::Camera camera;
  camera.position = {1.0, 2.0, 3.0};
  camera.verticalFov = 0.7f;
  camera.orientation = universe::axisAngle(glm::dvec3(1.0, 0.0, 0.0), 0.25);
  stars::StarFrame const frame = makeBodyFrame(place, 1.5f, camera, 2.0f, vk::Extent2D{800, 400}, glm::vec3(1.0f, 2.0f, 3.0f));
  check(frame.camera.position == camera.position && frame.camera.verticalFov == camera.verticalFov && frame.camera.orientation == camera.orientation && frame.frameToRoot == place.frameToRoot &&
            frame.aspect == 2.0f && frame.extent == vk::Extent2D{800, 400} && frame.psfSigma == 1.5f && frame.sunColor == glm::vec3(1.0f, 2.0f, 3.0f) && frame.planetRadius == 0.0,
        "points: their frame has the camera, the turn among the stars, the picture, the width and the sun's colour, and no planet");
}

/** The bodies' own light (ADR 025): sunlight by distance and from their own direction, a star that shines, and proxies as bright as their points at full phase. */
void checkBodyLight(Checker &check, SceneFile const &file, universe::SystemFile const &system) {
  SceneState state;
  if (std::expected<void, std::string> const applied = applyWith(state, file, system); !applied) {
    check(false, "light: the scene applies: " + applied.error());
    return;
  }
  World const &world = state.world();
  universe::BuiltSystem const &built = *world.system;
  auto const indexOf = [&](std::string_view name) { return static_cast<std::size_t>(built.find(name) - built.bodies.data()); };
  state.goTo(placeIndex(world, "On the ground"));
  scene::Camera const camera = state.camera();
  std::vector<BodyView> const views = viewBodies(world, state.tree(), state.locals(), camera, 1440);
  double const atCamera = sunlightAtCamera(world, state.tree(), state.locals(), camera);
  universe::FrameId const root = *world.frames.find(built.bodies.front().orbitFrame);
  auto const rootPlace = [&](std::string_view frame) { return state.tree().transform(state.locals(), glm::dvec3(0.0), *world.frames.find(frame), root); };
  glm::dvec3 const sunPlace = rootPlace(built.bodies.front().orbitFrame);

  // The Earth is 1.0167 AU from the Sun at the start (ADR 022), and so is the colony on it.
  check(std::abs(atCamera - 1.0 / (1.0167 * 1.0167)) < 2e-4, std::format("light: at the colony the Sun is {:.4f} of what it is at 1 AU", atCamera));
  scene::Camera inside = camera;
  inside.frame = *world.frames.find(built.bodies.front().orbitFrame);
  inside.position = glm::dvec3(0.0);
  double const within = sunlightAtCamera(world, state.tree(), state.locals(), inside);
  double const surface = universe::astronomicalUnit / built.bodies.front().radius;
  check(std::abs(within / (surface * surface) - 1.0) < 1e-12, std::format("light: a camera at the Sun's centre counts as on its surface ({:.0f} times 1 AU's)", within));
  check(sunlightAtCamera(World{}, state.tree(), state.locals(), camera) == 1.0, "light: a world with no system has the light of 1 AU");
  // Halfway from the Earth's centre to the Sun, said as a place in the Earth's frame: four times the Earth's light.
  scene::Camera halfway = camera;
  halfway.frame = *world.frames.find("earth");
  halfway.position = state.tree().transform(state.locals(), glm::dvec3(0.0), root, halfway.frame) * 0.5;
  double const half = universe::astronomicalUnit / (0.5 * std::sqrt(glm::dot(sunPlace - rootPlace("earth"), sunPlace - rootPlace("earth"))));
  double const there = sunlightAtCamera(world, state.tree(), state.locals(), halfway);
  check(std::abs(there / (half * half) - 1.0) < 1e-9, std::format("light: halfway to the Sun from the Earth it is {:.4f} of what it is at 1 AU", there));

  // Each body's light and direction, against the places by way of the root.
  bool lit = true;
  bool aimed = true;
  double worstAim = 0.0;
  universe::Pose const cameraInRoot = state.tree().relativePose(state.locals(), camera.frame, root);
  for (std::size_t i = 1; i < built.bodies.size(); ++i) {
    glm::dvec3 const toSun = sunPlace - rootPlace(built.bodies[i].orbitFrame);
    double const away = std::sqrt(glm::dot(toSun, toSun));
    double const expected = (universe::astronomicalUnit / away) * (universe::astronomicalUnit / away);
    lit = lit && std::abs(views[i].sunlight / expected - 1.0) < 1e-6;
    glm::dvec3 const turned = universe::rotate(cameraInRoot.orientation, glm::dvec3(views[i].toStar));
    double const miss = std::sqrt(glm::dot(turned - toSun / away, turned - toSun / away));
    worstAim = std::max(worstAim, miss);
    aimed = aimed && miss < 1e-5;
  }
  check(lit && views[0].sunlight == 0.0 && views[0].toStar == glm::vec3(0.0f), "light: each body has the Sun's light at its own distance, and the Sun none of its own");
  check(aimed, std::format("light: and the direction from itself to the Sun (the worst {:.1e} out)", worstAim));
  BodyView const &jupiter = views[indexOf("jupiter")];
  BodyView const &neptune = views[indexOf("neptune")];
  BodyView const &mercury = views[indexOf("mercury")];
  double const apart = std::acos(std::clamp(static_cast<double>(glm::dot(jupiter.toStar, state.sunDirection())), -1.0, 1.0)) / degrees;
  check(apart > 1.0, std::format("light: Jupiter is lit from {:.1f} degrees off the camera's sun", apart));
  check(neptune.sunlight / atCamera > 0.0008 && neptune.sunlight / atCamera < 0.0015 && mercury.sunlight / atCamera > 4.0 && mercury.sunlight / atCamera < 11.0,
        std::format("light: Neptune has {:.5f} of the camera's sunlight and Mercury {:.2f} times it", neptune.sunlight / atCamera, mercury.sunlight / atCamera));

  // The draws' lights.
  glm::vec3 const sun(3.0f, 2.85f, 2.6f);
  auto const same = [](scene::DrawLight const &a, scene::DrawLight const &b) {
    return a.toStar == b.toStar && a.scale == b.scale && a.ambient == b.ambient && a.sunColor == b.sunColor && a.emission == b.emission;
  };
  bool picked = true;
  std::size_t proxies = 0;
  for (ResolvedObject const &object : world.objects) {
    scene::DrawLight const light = objectLight(world, views, object, atCamera, sun);
    proxies += object.body ? 1 : 0;
    picked = picked && same(light, object.body ? bodyProxyLight(built, views[*object.body], atCamera, sun) : scene::DrawLight{});
  }
  check(picked && proxies == built.bodies.size() - 1 && same(objectLight(world, views, ResolvedObject{}, atCamera, sun), {}),
        std::format("light: each of the {} proxies takes its body's light, and an object that is no body's the frame's", proxies));
  check(same(planetLight(world, views, atCamera), bodyGroundLight(views[indexOf("earth")], atCamera)), "light: the planet entry's tiles take its body's, the Earth's");
  World bare;
  bare.planet = world.planet;
  bare.planet->body.reset();
  std::span<BodyView const> const shorter = std::span<BodyView const>(views).first(indexOf("earth"));
  check(same(planetLight(bare, views, atCamera), {}) && same(planetLight(World{}, views, atCamera), {}) && same(planetLight(world, {}, atCamera), {}) && same(planetLight(world, shorter, atCamera), {}),
        "light: tiles of an entry that names no body, and of a world with none, take the frame's");
  auto const aProxy = std::ranges::find_if(world.objects, [](ResolvedObject const &object) { return object.body.has_value(); });
  check(aProxy != world.objects.end() && same(objectLight(world, {}, *aProxy, atCamera, sun), {}), "light: and a proxy with no views of the bodies takes the frame's");
  scene::DrawLight const distant = bodyProxyLight(built, jupiter, atCamera, sun);
  check(distant.toStar == jupiter.toStar && distant.scale == static_cast<float>(jupiter.sunlight / atCamera) &&
            distant.sunColor == std::optional<glm::vec3>(sun * static_cast<float>(jupiter.phaseFactor)) && distant.ambient == 0.0f && distant.emission == glm::vec3(0.0f),
        "light: a planet's proxy is lit from its own direction, by the sun before the air times its phase factor, its sunlight over the camera's, and no ambient");
  scene::DrawLight const ground = bodyGroundLight(views[indexOf("earth")], atCamera);
  double const offGround = std::acos(std::clamp(static_cast<double>(glm::dot(ground.toStar, state.sunDirection())), -1.0, 1.0));
  check(!ground.sunColor && ground.ambient == 1.0f && ground.emission == glm::vec3(0.0f) && std::abs(ground.scale - 1.0f) < 2e-4f && offGround < 1e-3,
        std::format("light: the tiles under the camera keep the frame's sun, from {:.1e} radians off, times {:.5f}", offGround, ground.scale));
  scene::DrawLight const glare = bodyProxyLight(built, views[0], atCamera, sun);
  check(glare.scale == 0.0f && !glare.sunColor && glare.emission == glm::vec3(scene::maxSceneRadiance), "light: the Sun's disk gives off more than the picture holds, and reflects nothing");
  // With a pre-exposure small enough to fit: the disk's radiance over its solid angle is the light of the Sun's point there.
  glm::vec3 const faint = sun * 1.0e-3f;
  scene::DrawLight const disk = bodyProxyLight(built, views[0], atCamera, faint);
  double const size = built.bodies.front().radius / views[0].distance;
  double const fromDisk = disk.emission.g * size * size;
  double const fromPoint = faint.g / atCamera * views[0].ratio;
  check(disk.emission.g < scene::maxSceneRadiance && std::abs(fromDisk / fromPoint - 1.0) < 1e-5,
        std::format("light: the Sun's disk ({:.1f}) and its point give the same light ({:.6e} and {:.6e})", disk.emission.g, fromDisk, fromPoint));

  // Each proxy, lit, is as bright as its point at full phase: a Lambert sphere of its tint at a distance, its sunlight over the camera's.
  bool agree = true;
  double worst = 0.0;
  for (std::size_t i = 1; i < built.bodies.size(); ++i) {
    universe::BodyInfo const &body = built.bodies[i];
    auto const proxy = std::ranges::find_if(world.objects, [&](ResolvedObject const &object) { return object.body == i; });
    if (proxy == world.objects.end()) {
      continue;
    }
    glm::dvec3 const tint(proxy->tint);
    double const reflectance = 0.2126 * tint.r + 0.7152 * tint.g + 0.0722 * tint.b;
    double const distance = 400.0 * body.radius;
    stars::BodyGeometry full;
    full.starDistance = universe::astronomicalUnit * std::sqrt(1.0 / views[i].sunlight);
    full.observerDistance = distance;
    double const sphere = (2.0 / 3.0) * reflectance * (body.radius / distance) * (body.radius / distance) * (views[i].sunlight / atCamera);
    double const point = stars::bodyIrradianceRatio(body, built.bodies.front().luminosity, full) / atCamera;
    worst = std::max(worst, std::abs(sphere / point - 1.0));
    agree = agree && std::abs(sphere / point - 1.0) < 1e-5;
  }
  check(agree, std::format("light: each proxy at full phase is as bright as its point (the worst {:.1e} apart)", worst));

  // The phase factor of each view (ADR 026), against the angle and the latitudes made from the places by way of the root; and each proxy as it is lit, seen from the colony, as bright as its
  // point there, rings aside.
  glm::dvec3 const cameraPlace = state.tree().transform(state.locals(), camera.position, camera.frame, root);
  bool factored = views[0].phaseFactor == 1.0;
  bool same_there = true;
  double worstFactor = 0.0;
  double worstThere = 0.0;
  double rings = 0.0;
  for (std::size_t i = 1; i < built.bodies.size(); ++i) {
    universe::BodyInfo const &body = built.bodies[i];
    glm::dvec3 const here = rootPlace(body.orbitFrame);
    stars::BodyGeometry const geometry = stars::bodyGeometry(sunPlace - here, cameraPlace - here, body.pole);
    double const factor = stars::phaseFactor(body, geometry);
    worstFactor = std::max(worstFactor, std::abs(views[i].phaseFactor / factor - 1.0));
    factored = factored && std::abs(views[i].phaseFactor / factor - 1.0) < 1e-6;
    auto const proxy = std::ranges::find_if(world.objects, [&](ResolvedObject const &object) { return object.body == i; });
    if (proxy == world.objects.end()) {
      continue;
    }
    scene::DrawLight const light = objectLight(world, views, *proxy, atCamera, sun);
    glm::dvec3 const tint(proxy->tint);
    double const reflectance = 0.2126 * tint.r + 0.7152 * tint.g + 0.0722 * tint.b;
    double const spread = body.radius / geometry.observerDistance;
    double const sunShare = light.sunColor ? static_cast<double>(light.sunColor->g) / sun.g * light.scale : 0.0;
    double const fromSphere = (2.0 / 3.0) * reflectance * spread * spread * stars::lambertPhase(geometry.phaseAngle) * sunShare;
    universe::BodyInfo globe = body;
    if (globe.photometry) {
      for (universe::PhaseSegment &segment : globe.photometry->segments) {
        segment.rings.reset();
      }
    }
    double const point = stars::bodyIrradianceRatio(globe, built.bodies.front().luminosity, geometry) / atCamera;
    worstThere = std::max(worstThere, std::abs(fromSphere / point - 1.0));
    same_there = same_there && std::abs(fromSphere / point - 1.0) < 1e-5;
    if (body.name == "saturn") {
      rings = views[i].ratio / stars::bodyIrradianceRatio(globe, built.bodies.front().luminosity, geometry);
    }
    logging::info(channel, "light: from the colony {} is {:.1f} degrees from full, with a phase factor of {:.3f}", body.name, geometry.phaseAngle / degrees, views[i].phaseFactor);
  }
  check(factored, std::format("light: each body's view has the phase factor of the angle it is seen at (the worst {:.1e} out)", worstFactor));
  check(same_there, std::format("light: and each proxy, lit as it is, is as bright there as its point (the worst {:.1e} apart)", worstThere));
  check(rings > 1.0 && rings < 2.6, std::format("light: but for Saturn's rings, which its point counts and its ring pass draws ({:.3f} times its globe from the colony)", rings));
  BodyView const &moon = views[indexOf("moon")];
  check(std::abs(moon.phaseFactor - 1.0) > 0.05, std::format("light: the Moon's sphere, seen from the colony, has a factor of {:.3f}", moon.phaseFactor));

  // What the photometry says each reflects, against the geometric albedos of NASA's planetary fact sheets (read 2026-12-04; Mercury and Neptune: see BodyLightTests).
  struct Albedo {
    char const *name;
    double value;
  };
  bool published = true;
  double furthest = 0.0;
  for (Albedo const &albedo : {Albedo{"mercury", 0.142}, Albedo{"venus", 0.689}, Albedo{"earth", 0.434}, Albedo{"moon", 0.12}, Albedo{"mars", 0.170}, Albedo{"jupiter", 0.538},
                               Albedo{"saturn", 0.499}, Albedo{"uranus", 0.488}, Albedo{"neptune", 0.442}}) {
    double const got = stars::geometricAlbedo(built.bodies[indexOf(albedo.name)]);
    furthest = std::max(furthest, std::abs(got / albedo.value - 1.0));
    logging::info(channel, "light: the geometric albedo of {} from its photometry is {:.3f} (published {:.3f})", albedo.name, got, albedo.value);
    published = published && std::abs(got / albedo.value - 1.0) < 0.1;
  }
  check(published, std::format("light: the albedos the photometry gives are the published ones to {:.1f}%", 100.0 * furthest));
}

/** The bodies as points of light (ADR 024): what is a point from the colony and from far away, what the planet hides, and how bright each is. */
void checkBodyPoints(Checker &check, SceneFile const &file, universe::SystemFile const &system) {
  SceneState state;
  if (std::expected<void, std::string> const applied = applyWith(state, file, system); !applied) {
    check(false, "points: the scene applies: " + applied.error());
    return;
  }
  World const &world = state.world();
  universe::BuiltSystem const &built = *world.system;
  auto const indexOf = [&](std::string_view name) { return static_cast<std::size_t>(built.find(name) - built.bodies.data()); };
  bool proxies = true;
  for (ResolvedObject const &object : world.objects) {
    proxies = proxies && (object.round ? object.body && built.bodies[*object.body].name == object.name : !object.body);
  }
  check(proxies && world.planet && world.planet->body == indexOf("earth"), "points: each proxy knows its body, and the planet entry knows the Earth is its own");

  constexpr std::uint32_t height = 1440;
  state.goTo(placeIndex(world, "On the ground"));
  std::vector<BodyView> const views = viewBodies(world, state.tree(), state.locals(), state.camera(), height);
  check(views.size() == built.bodies.size(), std::format("points: a view of each of the {} bodies", built.bodies.size()));
  if (views.size() != built.bodies.size()) {
    return;
  }
  BodyView const &sun = views[indexOf("sol")];
  BodyView const &moon = views[indexOf("moon")];
  BodyView const &earth = views[indexOf("earth")];
  check(!sun.point && sun.pixels > 10.0 && sun.pixels < 13.0 && !moon.point && moon.pixels > 9.0 && moon.pixels < 13.0 && !earth.point && earth.pixels > 3000.0,
        std::format("points: from the colony the Sun ({:.1f} px of {} high), the Moon ({:.1f} px) and the Earth under the camera ({:.0f} px) are spheres", sun.pixels, height, moon.pixels, earth.pixels));
  bool planetsArePoints = true;
  double widest = 0.0;
  for (char const *name : {"mercury", "venus", "mars", "jupiter", "saturn", "uranus", "neptune"}) {
    BodyView const &view = views[indexOf(name)];
    planetsArePoints = planetsArePoints && view.point;
    widest = std::max(widest, view.pixels);
  }
  check(planetsArePoints, std::format("points: and every other planet is a point (the widest {:.2f} px)", widest));

  // How bright they are on 3 July 2000, which nobody put in the file: Venus just past superior conjunction, Mars at conjunction beyond the Sun, Mercury near inferior conjunction.
  struct Expected {
    char const *name;
    double from;
    double to;
  };
  for (Expected const &expected : {Expected{"sol", -26.75, -26.69}, Expected{"mercury", 2.0, 6.0}, Expected{"venus", -4.0, -3.8}, Expected{"mars", 1.4, 1.9}, Expected{"jupiter", -2.2, -1.9},
                                   Expected{"saturn", -0.1, 0.5}, Expected{"uranus", 5.6, 5.9}, Expected{"neptune", 7.7, 7.9}}) {
    BodyView const &view = views[indexOf(expected.name)];
    check(view.magnitude > expected.from && view.magnitude < expected.to, std::format("points: {} is of magnitude {:.2f} from the colony (from {} to {})", expected.name, view.magnitude, expected.from, expected.to));
  }
  // The same numbers made from the Earth's centre by way of the root (the colony is 6,371 km from it: under a thousandth of a magnitude at a planet's distance).
  double worst = 0.0;
  universe::FrameTree const &tree = state.tree();
  universe::FrameId const root = *world.frames.find("sol");
  auto const inRoot = [&](std::string_view name) { return tree.transform(state.locals(), glm::dvec3(0.0), *world.frames.find(name), root); };
  for (char const *name : {"mercury", "venus", "mars", "jupiter", "saturn", "uranus", "neptune"}) {
    universe::BodyInfo const &body = *built.find(name);
    glm::dvec3 const here = inRoot(name);
    stars::BodyGeometry const geometry = stars::bodyGeometry(inRoot("sol") - here, inRoot("earth") - here, body.pole);
    worst = std::max(worst, std::abs(stars::bodyMagnitude(body, built.bodies.front().luminosity, geometry) - views[indexOf(name)].magnitude));
  }
  check(worst < 0.001, std::format("points: and the same as from the Earth's centre by way of the root, within {:.1e} magnitudes", worst));

  // The planet under the camera hides what is under its horizon (the camera here stands a few metres over the ground, so the horizon is the plane), and never itself.
  auto const elevation = [&](SceneState const &at, BodyView const &view) {
    glm::dquat const frameToRoot = tree.relativePose(at.locals(), at.camera().frame, root).orientation;
    glm::dvec3 const up = universe::rotate(frameToRoot, at.camera().position / lengthOf(at.camera().position));
    glm::dvec3 const toward = view.offset / view.distance;
    return std::asin(std::clamp(up.x * toward.x + up.y * toward.y + up.z * toward.z, -1.0, 1.0)) / degrees;
  };
  auto const horizonHides = [&](std::string_view place) {
    state.goTo(placeIndex(world, place));
    std::vector<BodyView> const here = viewBodies(world, state.tree(), state.locals(), state.camera(), height);
    double const r = world.planet->shape.radius;
    double const dip = std::acos(std::min(r / lengthOf(state.camera().position), 1.0)) / degrees;
    bool right = !here[indexOf("earth")].hidden;
    std::size_t hidden = 0;
    for (BodyView const &view : here) {
      if (view.body == indexOf("earth")) {
        continue;
      }
      right = right && view.hidden == (elevation(state, view) < -dip);
      hidden += view.hidden ? 1 : 0;
    }
    check(right && hidden > 0 && hidden < here.size() - 1,
          std::format("points: at \"{}\" the {} of {} bodies more than {:.2f} degrees under the horizontal are hidden by the Earth, and no other", place, hidden, here.size() - 1, dip));
  };
  horizonHides("On the ground");
  horizonHides("Night, 30 km up");

  // At the planet's very centre there is no vertical, and nothing is hidden (a camera under the ground is taken to be on it, and the centre is under it every way).
  state.goTo(placeIndex(world, "On the ground"));
  scene::Camera centre = state.camera();
  centre.frame = world.planet->frame;
  centre.position = glm::dvec3(0.0);
  std::vector<BodyView> const inside = viewBodies(world, state.tree(), state.locals(), centre, height);
  check(inside.size() == built.bodies.size() && std::ranges::none_of(inside, [](BodyView const &view) { return view.hidden; }), "points: from the planet's very centre nothing is hidden");

  // The points are the bodies that are points, not hidden and lit: their direction, magnitude and colour.
  state.goTo(placeIndex(world, "On the ground"));
  std::vector<stars::GpuStar> const points = bodyPoints(built, views);
  std::size_t wanted = 0;
  for (BodyView const &view : views) {
    wanted += view.point && !view.hidden && view.ratio > 0.0 ? 1 : 0;
  }
  check(wanted > 0 && points.size() == wanted, std::format("points: {} are drawn from the colony", points.size()));
  bool shaped = true;
  std::size_t next = 0;
  for (BodyView const &view : views) {
    if (!(view.point && !view.hidden && view.ratio > 0.0) || next >= points.size()) {
      continue;
    }
    stars::GpuStar const &point = points[next++];
    glm::dvec3 const colour = bodyPointColour(built.bodies[view.body]);
    double const luminance = 0.2126 * colour.r + 0.7152 * colour.g + 0.0722 * colour.b;
    shaped = shaped && std::abs(glm::length(glm::vec3(point.direction)) - 1.0f) < 1e-6f && std::abs(point.direction.w - static_cast<float>(view.magnitude)) < 1e-5f &&
             std::abs(luminance - 1.0) < 1e-6 && lengthOf(glm::dvec3(point.light) - colour * view.ratio) < 1e-6 * view.ratio &&
             lengthOf(glm::dvec3(point.direction) - view.offset / view.distance) < 1e-6;
  }
  check(shaped && next == points.size(), "points: each a unit direction in the root's axes, its magnitude, and its colour (a luminance of 1) times its light");
  universe::BodyInfo black = *built.find("mars");
  black.colour = glm::vec3(0.0f);
  check(bodyPointColour(*built.find("sol")) == glm::dvec3(1.0) && bodyPointColour(black) == glm::dvec3(1.0) && bodyPointColour(*built.find("mars")).r > 1.0,
        "points: a star's is white, a black body's too, and Mars's is red");
  SkyPlace const place = makeSkyPlace(world.planet, state.tree(), state.locals(), state.camera(), state.sunDirection());
  stars::StarConstants const constants = stars::makeStarConstants(makeBodyFrame(place, bodyPointSigma, state.camera(), 16.0f / 9.0f, vk::Extent2D{2560, height}, glm::vec3(3.0f)));
  check(constants.shape.z == -2.0f && constants.shape.x == bodyPointSigma && std::abs(constants.light.x - 3.0f * static_cast<float>(pi)) < 1e-5f,
        "points: their constants hide nothing behind a horizon (the views do that) and light them with the sun's illuminance");

  // A lower view makes the Moon a point, and one from Jupiter makes the Earth one: the tiles of the planet entry are then not drawn.
  std::vector<BodyView> const low = viewBodies(world, state.tree(), state.locals(), state.camera(), 200);
  check(low[indexOf("moon")].point && !low[indexOf("earth")].point, std::format("points: on a view 200 pixels high the Moon is a point ({:.2f} px)", low[indexOf("moon")].pixels));
  state.goTo(placeIndex(world, "jupiter"));
  state.step(Controls{}, 0.0);
  std::vector<BodyView> const away = viewBodies(world, state.tree(), state.locals(), state.camera(), height);
  check(away[indexOf("earth")].point && drawnAsPoint(away, indexOf("earth")) && !away[indexOf("jupiter")].point && !away[indexOf("sol")].point,
        std::format("points: from Jupiter the Earth is a point ({:.3f} px), Jupiter a sphere and the Sun still one ({:.2f} px)", away[indexOf("earth")].pixels, away[indexOf("sol")].pixels));
  state.goTo(placeIndex(world, "saturn"));
  state.step(Controls{}, 0.0);
  std::vector<BodyView> const farther = viewBodies(world, state.tree(), state.locals(), state.camera(), height);
  check(farther[indexOf("sol")].point && !farther[indexOf("sol")].hidden, std::format("points: and from Saturn the Sun is a point ({:.2f} px, magnitude {:.2f})", farther[indexOf("sol")].pixels, farther[indexOf("sol")].magnitude));
  check(!drawnAsPoint(farther, built.bodies.size()), "points: an index past the bodies is no point");
}

/** The rings the pass is given (ADR 027): none from the colony, where Saturn is a point; Saturn's from its place, aimed and lit as its proxy is; and the order and the limit of many. */
void checkBodyRings(Checker &check, SceneFile const &file, universe::SystemFile const &system) {
  SceneState state;
  if (std::expected<void, std::string> const applied = applyWith(state, file, system); !applied) {
    check(false, "rings: the scene applies: " + applied.error());
    return;
  }
  World const &world = state.world();
  universe::BuiltSystem const &built = *world.system;
  auto const indexOf = [&](std::string_view name) { return static_cast<std::size_t>(built.find(name) - built.bodies.data()); };
  constexpr std::uint32_t height = 1440;
  vk::Extent2D const extent{2560, height};
  glm::vec3 const sun(3.0f, 2.85f, 2.6f);
  auto const ringsOf = [&](universe::BuiltSystem const &of, std::span<BodyView const> views, double atCamera) {
    SkyPlace const place = makeSkyPlace(world.planet, state.tree(), state.locals(), state.camera(), state.sunDirection());
    return bodyRings(of, views, atCamera, sun, place.frameToRoot, state.camera(), 16.0f / 9.0f, extent);
  };
  state.goTo(placeIndex(world, "On the ground"));
  std::vector<BodyView> const colony = viewBodies(world, state.tree(), state.locals(), state.camera(), height);
  check(colony[indexOf("saturn")].point && ringsOf(built, colony, 1.0).empty(), "rings: from the colony Saturn is a point and no ring is drawn");

  state.goTo(placeIndex(world, "saturn"));
  state.step(Controls{}, 0.0);
  std::vector<BodyView> const views = viewBodies(world, state.tree(), state.locals(), state.camera(), height);
  double const atCamera = sunlightAtCamera(world, state.tree(), state.locals(), state.camera());
  std::vector<rings::RingFrame> const drawn = ringsOf(built, views, atCamera);
  BodyView const &saturn = views[indexOf("saturn")];
  universe::BodyInfo const &body = built.bodies[indexOf("saturn")];
  check(drawn.size() == 1 && !saturn.point, std::format("rings: from Saturn's place its rings are drawn ({:.0f} px across)", saturn.pixels));
  if (drawn.size() != 1) {
    return;
  }
  rings::RingFrame const &ring = drawn.front();
  check(ring.offset == saturn.offset && ring.radius == body.radius && body.pole && ring.pole == *body.pole && ring.bands.data() == body.rings.data() && ring.bands.size() == 4,
        "rings: they are Saturn's: its place, its radius, its pole and its four bands");
  check(ring.camera.position == state.camera().position && ring.camera.frame == state.camera().frame && ring.aspect == 16.0f / 9.0f && ring.extent == extent,
        "rings: seen by the camera on the view it is drawn on");
  // The way to the Sun, and the frame's turn, by way of the root.
  universe::FrameId const root = *world.frames.find(built.bodies.front().orbitFrame);
  glm::dvec3 const sunPlace = state.tree().transform(state.locals(), glm::dvec3(0.0), root, root);
  glm::dvec3 const saturnPlace = state.tree().transform(state.locals(), glm::dvec3(0.0), *world.frames.find(body.orbitFrame), root);
  glm::dvec3 const cameraPlace = state.tree().transform(state.locals(), state.camera().position, state.camera().frame, root);
  double const miss = lengthOf(glm::normalize(ring.toStar) - glm::normalize(sunPlace - saturnPlace));
  check(miss < 1e-9, std::format("rings: lit from the way to the Sun ({:.1e} out)", miss));
  double const there = lengthOf(ring.offset - (saturnPlace - cameraPlace)) / lengthOf(ring.offset);
  // The frame's turn on all three axes: the ecliptic's tilt leaves the x axis where it is.
  universe::Pose const inRoot = state.tree().relativePose(state.locals(), state.camera().frame, root);
  double worstTurn = 0.0;
  double most = 0.0;
  for (glm::dvec3 const &axis : {glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(0.0, 1.0, 0.0), glm::dvec3(0.0, 0.0, 1.0)}) {
    glm::dvec3 const turned = universe::rotate(inRoot.orientation, axis);
    worstTurn = std::max(worstTurn, lengthOf(ring.frameToRoot * axis - turned));
    most = std::max(most, lengthOf(turned - axis));
  }
  check(there < 1e-9 && worstTurn < 1e-9 && most > 0.3, std::format("rings: at their place in the root's axes ({:.1e} out), as the camera's frame is turned", there));
  stars::BodyGeometry const geometry = stars::bodyGeometry(sunPlace - saturnPlace, cameraPlace - saturnPlace, body.pole);
  double const surge = stars::ringSurge(body, geometry);
  double const away = lengthOf(sunPlace - saturnPlace) / universe::astronomicalUnit;
  glm::dvec3 const expected = glm::dvec3(sun) * bodyPointColour(body) * (surge / (away * away) / atCamera);
  double const off = lengthOf(glm::dvec3(ring.light) - expected) / lengthOf(expected);
  check(surge == 1.0 && off < 1e-5, std::format("rings: lit by the sun before the air, Saturn's sunlight over the camera's, in its hue ({:.1e} out; {:.1f} degrees from full, past the surge)", off,
                                                geometry.phaseAngle / degrees));
  // From four radii out on the line to the Sun, where the formula's opposition surge is at its height.
  scene::Camera opposite = state.camera();
  opposite.frame = *world.frames.find(body.orbitFrame);
  glm::dvec3 const toSunThere = state.tree().transform(state.locals(), sunPlace, root, opposite.frame);
  opposite.position = glm::normalize(toSunThere) * (4.0 * body.radius);
  std::vector<BodyView> const front = viewBodies(world, state.tree(), state.locals(), opposite, height);
  SkyPlace const frontPlace = makeSkyPlace(world.planet, state.tree(), state.locals(), opposite, state.sunDirection());
  std::vector<rings::RingFrame> const surged = bodyRings(built, front, atCamera, sun, frontPlace.frameToRoot, opposite, 16.0f / 9.0f, extent);
  bool const one = surged.size() == 1;
  double const raised = one ? surged.front().light.g / (sun.g * bodyPointColour(body).g / (away * away) / atCamera) : 0.0;
  check(one && raised > 1.15 && raised < 1.33, std::format("rings: and from the line to the Sun their light is raised by the surge ({:.3f})", raised));
  rings::RingConstants const constants = rings::makeRingConstants(ring);
  double const radii = std::sqrt(static_cast<double>(glm::dot(glm::vec3(constants.camera), glm::vec3(constants.camera))));
  check(constants.light.w == 4.0f && radii > 3.9 && radii < 4.3, std::format("rings: the camera is {:.2f} of Saturn's radii from its centre", radii));

  // Many ringed bodies: the farthest first, and of more than the pass takes the nearest.
  universe::BuiltSystem many = built;
  std::vector<BodyView> all = views;
  std::vector<std::size_t> const ringed{indexOf("mercury"), indexOf("venus"), indexOf("mars"), indexOf("jupiter"), indexOf("saturn"), indexOf("uranus")};
  for (std::size_t const index : ringed) {
    many.bodies[index].rings = body.rings;
    all[index].point = false;
  }
  std::vector<double> distances;
  for (std::size_t const index : ringed) {
    distances.push_back(all[index].distance);
  }
  std::ranges::sort(distances);
  std::vector<rings::RingFrame> const four = ringsOf(many, all, atCamera);
  bool ordered = four.size() == rings::maxSystems;
  for (std::size_t i = 0; ordered && i < four.size(); ++i) {
    ordered = std::abs(lengthOf(four[i].offset) / distances[rings::maxSystems - 1 - i] - 1.0) < 1e-12;
  }
  check(ordered, std::format("rings: of {} ringed bodies the {} nearest are drawn, the farthest of them first", ringed.size(), four.size()));
  for (std::size_t const index : ringed) {
    all[index].point = true;
  }
  check(ringsOf(many, all, atCamera).empty(), "rings: a body drawn as a point has none drawn");
  universe::BuiltSystem unturned = built;
  unturned.bodies[indexOf("saturn")].pole.reset();
  universe::BuiltSystem shorter = built;
  shorter.bodies.resize(indexOf("saturn"));
  check(ringsOf(unturned, views, atCamera).empty() && ringsOf(built, std::span<BodyView const>(views).first(indexOf("saturn")), atCamera).empty() && ringsOf(built, {}, atCamera).empty() &&
            ringsOf(shorter, views, atCamera).empty(),
        "rings: none for a body with no pole, for views that stop short of it, for a system that does, or for none");
}

/** The bit of `body`'s sphere in the masks of `shadows`; 0 when it has no place. */
std::uint32_t bitOf(SceneShadows const &shadows, std::size_t body) {
  auto const found = std::ranges::find(shadows.slots, body);
  return found == shadows.slots.end() ? 0u : 1u << static_cast<std::uint32_t>(found - shadows.slots.begin());
}

/**
 * Who is given which sphere (ADR 028), in a made system whose bodies stand in two lines from the star at the clock's zero: along one, bodies 2, 3 and 4 at 10, 15 and 30 million km; along the
 * other, a quarter turn on, body 1 at 20 million km, with body 5 between it and the star and body 6 beyond it. The camera and a box are just behind body 1.
 */
void checkShadowOrder(Checker &check) {
  universe::BodyEntry star;
  star.name = "star";
  star.kind = universe::BodyKind::Star;
  star.radius = 7.0e8;
  star.gm = 1.3e20;
  star.bondAlbedo = 0.0;
  star.luminosity = 3.8e26;
  auto const planetAt = [](char const *name, double distance, double anomaly, double radius) {
    universe::BodyEntry body;
    body.name = name;
    body.parent = "star";
    body.radius = radius;
    body.gm = 1.0e14;
    universe::BodyOrbit orbit;
    orbit.semiMajorAxis = distance;
    orbit.meanAnomalyAtEpoch = anomaly;
    body.orbit = orbit;
    return body;
  };
  universe::SystemFile made;
  made.plane = {0.0, 90.0};
  made.bodies = {star,
                 planetAt("lone", 2.0e10, 90.0, 5.0e8),
                 planetAt("near", 1.0e10, 0.0, 5.0e8),
                 planetAt("mid", 1.5e10, 0.0, 5.0e8),
                 planetAt("outer", 3.0e10, 0.0, 2.0e8),
                 planetAt("inner", 1.0e10, 90.0, 3.0e8),
                 planetAt("beyond", 3.0e10, 90.0, 1.0e8)};
  SceneFile file;
  file.system = "systems/made.system.json";
  std::expected<World, std::string> const bare = buildWorld(file, &made);
  if (!bare) {
    check(false, "eclipse: the made system's scene builds: " + bare.error());
    return;
  }
  universe::FrameId const root = *bare->frames.find(bare->system->bodies.front().orbitFrame);
  std::vector<universe::Pose> locals(bare->frames.tree.size());
  bare->frames.tree.evaluateLocal(universe::Time{}, locals);
  glm::dvec3 const lone = bare->frames.tree.transform(locals, glm::dvec3(0.0), *bare->frames.find(bare->system->bodies[1].orbitFrame), root);
  glm::dvec3 const behind = lone + lone / lengthOf(lone) * 1.0e9;

  SceneObject box;
  box.name = "box";
  box.frame = bare->system->bodies.front().orbitFrame;
  box.position = behind;
  box.scale = 10.0;
  file.objects.push_back(box);
  std::expected<World, std::string> const built = buildWorld(file, &made);
  if (!built) {
    check(false, "eclipse: the made system's scene builds with a box: " + built.error());
    return;
  }
  World const &world = *built;
  universe::FrameTree const &tree = world.frames.tree;
  scene::Camera camera;
  camera.frame = root;
  camera.position = behind;
  std::vector<BodyView> const views = viewBodies(world, tree, locals, camera, 1440);
  SceneShadows const shadows = sceneShadows(world, tree, locals, camera, views, std::nullopt);
  auto const maskOfBody = [&](std::size_t body) {
    auto const proxy = std::ranges::find_if(world.objects, [body](ResolvedObject const &object) { return object.body == body; });
    return shadows.maskOf(static_cast<std::size_t>(proxy - world.objects.begin()));
  };
  auto const bits = [&](std::initializer_list<std::size_t> bodies) {
    std::uint32_t mask = 0;
    for (std::size_t body : bodies) {
      std::uint32_t const bit = bitOf(shadows, body);
      if (bit == 0u) {
        return 0xffffffffu;
      }
      mask |= bit;
    }
    return mask;
  };
  check(views.size() == 7 && std::ranges::none_of(views, [](BodyView const &view) { return view.point; }), "eclipse: in the made system every body is wide enough to be a sphere");
  check(maskOfBody(1) == bits({5}) && maskOfBody(3) == bits({2}) && maskOfBody(4) == bits({2, 3}) && maskOfBody(6) == bits({1, 5}),
        std::format("eclipse: each proxy is given the spheres between it and the star and no other: {}, {}, {} and {}", maskOfBody(1), maskOfBody(3), maskOfBody(4), maskOfBody(6)));
  check(maskOfBody(0) == 0u && maskOfBody(2) == 0u && maskOfBody(5) == 0u, "eclipse: and the star and the two nearest it are given none");
  std::size_t const placed = static_cast<std::size_t>(std::ranges::find(world.objects, "box", &ResolvedObject::name) - world.objects.begin());
  check(placed < world.objects.size() && shadows.maskOf(placed) == bits({1, 5}), "eclipse: a box behind the first body is given it and the one between");
  check(shadows.atCamera == 0.0 && shadows.cameraFactor == 0.0 && shadows.ground == 0u && shadows.air == 0u, "eclipse: and the camera there has no star: the first body covers all of it");

  std::vector<universe::BodyInfo> const &bodies = world.system->bodies;
  auto const ball = [&](std::size_t body) { return stars::Ball{tree.transform(locals, glm::dvec3(0.0), *world.frames.find(bodies[body].orbitFrame), root), bodies[body].radius}; };
  auto const formula = [&](std::size_t body) {
    glm::dvec3 const here = ball(body).centre;
    return stars::bodyIrradianceRatio(bodies[body], bodies.front().luminosity, stars::bodyGeometry(ball(0).centre - here, behind - here, bodies[body].pole));
  };
  auto const keptOf = [&](std::size_t body) { return views[body].ratio / formula(body); };
  check(std::abs(keptOf(2) - 1.0) < 1e-12 && std::abs(keptOf(5) - 1.0) < 1e-12, std::format("eclipse: a body with nothing between it and the star has its formula's light, itself not counted ({}, {})", keptOf(2), keptOf(5)));
  stars::Ball const small[] = {ball(5)};
  double const ofLone = stars::litDiskVisible(ball(1), behind, ball(0), small, 40000);
  check(ofLone > 0.1 && ofLone < 0.95 && std::abs(keptOf(1) - ofLone) < 0.02, std::format("eclipse: the first body keeps what the one between leaves it ({:.4f}, {:.4f})", keptOf(1), ofLone));
  check(views[6].ratio == 0.0 && views[4].ratio == 0.0, "eclipse: and those behind a wider one have none");
}

/**
 * The shadows of the bodies (ADR 028): the total eclipse of the Sun at the colony in the scene made for it, two eclipses of the Moon that the engine's own model has, and who is given which
 * sphere, from the ground, from the air, from the Moon's shadow and from far behind the Earth.
 */
void checkEclipses(Checker &check, SceneFile const &file, universe::SystemFile const &system, SceneFile const &sol) {
  SceneState state;
  if (std::expected<void, std::string> const applied = applyWith(state, file, system); !applied) {
    check(false, "eclipse: the scene applies: " + applied.error());
    return;
  }
  checkScene(check, file, system, state, "eclipse");
  World const &world = state.world();
  if (!world.system || !world.planet || !world.planet->atmosphere) {
    check(false, "eclipse: the scene has a system, a planet and its air");
    return;
  }
  universe::BuiltSystem const &built = *world.system;
  auto const indexOf = [&](std::string_view name) { return static_cast<std::size_t>(built.find(name) - built.bodies.data()); };
  std::size_t const moon = indexOf("moon");
  std::size_t const earth = indexOf("earth");
  std::optional<atmosphere::AtmosphereDesc> const air = world.planet->atmosphere;
  constexpr std::uint32_t height = 1440;
  auto const viewsOf = [](SceneState const &at, std::uint32_t high) { return viewBodies(at.world(), at.tree(), at.locals(), at.camera(), high); };
  auto const shadowsOf = [&](SceneState const &at, std::optional<atmosphere::AtmosphereDesc> const &with, std::uint32_t high = height) {
    return sceneShadows(at.world(), at.tree(), at.locals(), at.camera(), viewsOf(at, high), with);
  };
  auto const proxyOf = [](World const &of, std::size_t body) {
    return static_cast<std::size_t>(std::ranges::find_if(of.objects, [body](ResolvedObject const &object) { return object.body == body; }) - of.objects.begin());
  };

  // The start: a minute before totality, the camera at the colony looking at what is left of the Sun.
  SceneShadows const before = shadowsOf(state, air);
  check(before.atCamera > 0.0 && before.atCamera < 0.1, std::format("eclipse: at the start {:.2f}% of the Sun is to be seen from the colony", 100.0 * before.atCamera));
  glm::dvec3 const forward = universe::rotate(state.camera().orientation, glm::dvec3(0.0, 0.0, -1.0));
  double const aim = std::acos(std::clamp(glm::dot(forward, glm::dvec3(glm::normalize(state.sunDirection()))), -1.0, 1.0)) / degrees;
  double const up = sunElevation(state);
  check(aim < 0.5 && up > 24.0 && up < 27.0, std::format("eclipse: the first place looks at it ({:.2f} degrees off), {:.1f} degrees over the horizon", aim, up));

  universe::Time const started = state.clock();
  state.step(Controls{}, 92.0);
  check(std::abs(universe::toSeconds(state.clock()) - universe::toSeconds(started) - 92.0) < 1e-3, "eclipse: 92 s later");
  SceneShadows const total = shadowsOf(state, air);
  check(total.atCamera == 0.0, "eclipse: the Moon covers the whole of the Sun at the colony");
  check(total.slots == std::vector<std::size_t>{moon} && total.ground == 1u && total.air == 1u, "eclipse: the Moon's sphere is the one given, to the ground and to the air, and the Earth's to neither");
  check(total.objects.size() == world.objects.size() && std::ranges::all_of(total.objects, [](std::uint32_t mask) { return mask == 0u; }),
        "eclipse: and to no proxy: not the Moon's own, and nothing else is near a line to the Sun");
  glm::dvec3 const toStar(total.spheres.star);
  check(lengthOf(toStar / lengthOf(toStar) - glm::dvec3(glm::normalize(state.sunDirection()))) < 1e-4 && total.spheres.star.w == static_cast<float>(built.bodies.front().radius),
        "eclipse: the star's sphere is toward the light, from the camera in its frame's axes, with the Sun's radius");
  double const away = lengthOf(glm::dvec3(total.spheres.occluders[0]));
  check(total.spheres.occluders[0].w == static_cast<float>(built.bodies[moon].radius) && away > 3.6e8 && away < 3.8e8, std::format("eclipse: and the Moon's is {:.0f} km away, with its radius", away / 1000.0));
  check(total.cameraFactor > 0.001 && total.cameraFactor < 0.15, std::format("eclipse: the camera's light is held up by its surroundings: {:.2f}% of the day's", 100.0 * total.cameraFactor));
  SceneShadows const airless = shadowsOf(state, std::nullopt);
  check(airless.air == 0u && airless.ground == 1u && airless.cameraFactor == 0.0 && airless.atCamera == 0.0, "eclipse: with no air the camera has its own share alone, none, and there is no air to give a sphere");

  float const aspect = 16.0f / 9.0f;
  std::optional<atmosphere::AtmosphereFrame> frame = makeAtmosphereFrame(*world.planet, state.tree(), state.locals(), state.camera(), state.sunDirection(), glm::vec3(1.0f), aspect);
  check(frame.has_value() && frame->sunDisk && frame->occluders == 0u, "eclipse: an air's frame has a disk of its own and no sphere until it is given them");
  if (frame) {
    shadowAir(*frame, world, total);
    check(!frame->sunDisk && frame->occluders == total.air && frame->eclipse.star == total.spheres.star && frame->eclipse.occluders[0] == total.spheres.occluders[0],
          "eclipse: in a world with a system it takes the shadows' spheres and mask and gives up the disk");
    atmosphere::AtmosphereFrame plain = *frame;
    plain.sunDisk = true;
    plain.occluders = 0u;
    shadowAir(plain, World{}, total);
    check(plain.sunDisk && plain.occluders == 0u, "eclipse: and in a world with none it is left as it was");
  }
  SceneShadows const nothing = sceneShadows(World{}, state.tree(), state.locals(), state.camera(), {}, air);
  check(nothing.objects.empty() && nothing.slots.empty() && nothing.ground == 0u && nothing.air == 0u && nothing.atCamera == 1.0 && nothing.cameraFactor == 1.0 && nothing.maskOf(0) == 0u,
        "eclipse: a world with no system has no shadows");

  // The Moon's penumbra reaches the planet's air before its highest ground, and that before the sea: the three moments found from the places alone.
  auto const localsAt = [&](double seconds) {
    std::vector<universe::Pose> locals(state.tree().size());
    universe::Time time;
    time.ticks = universe::durationFromSeconds(seconds).ticks;
    state.tree().evaluateLocal(time, locals);
    return locals;
  };
  auto const reaches = [&](double seconds, double radius) {
    std::vector<universe::Pose> const locals = localsAt(seconds);
    auto const ball = [&](std::size_t body) {
      return stars::Ball{state.tree().transform(locals, glm::dvec3(0.0), *world.frames.find(built.bodies[body].orbitFrame), world.planet->frame), built.bodies[body].radius};
    };
    return stars::mayEclipse(stars::Ball{glm::dvec3(0.0), radius}, ball(0), ball(moon));
  };
  double const clearly = file.startSeconds - 6.0 * 3600.0;
  auto const firstAt = [&](double radius) {
    double outside = clearly;
    double inside = file.startSeconds + 92.0;
    for (int i = 0; i < 60; ++i) {
      double const middle = 0.5 * (outside + inside);
      (reaches(middle, radius) ? inside : outside) = middle;
    }
    return inside;
  };
  double const radius = world.planet->shape.radius;
  double const atAir = firstAt(radius + air->height);
  double const atGround = firstAt(radius + world.planet->shape.highestHeight);
  double const atSea = firstAt(radius);
  check(!reaches(clearly, radius + air->height) && atGround - atAir > 5.0 && atSea - atGround > 0.5,
        std::format("eclipse: the penumbra comes to the air {:.1f} s before the highest ground, and to that {:.1f} s before the sea", atGround - atAir, atSea - atGround));
  auto const givenAt = [&](double seconds) {
    std::vector<universe::Pose> const locals = localsAt(seconds);
    std::vector<BodyView> const views = viewBodies(world, state.tree(), locals, state.camera(), height);
    return sceneShadows(world, state.tree(), locals, state.camera(), views, air);
  };
  SceneShadows const inAir = givenAt(0.5 * (atAir + atGround));
  SceneShadows const onHeights = givenAt(0.5 * (atGround + atSea));
  check(inAir.ground == 0u && inAir.air != 0u && inAir.air == bitOf(inAir, moon), "eclipse: between the two the air is given the Moon and the ground nothing");
  check(onHeights.ground != 0u && onHeights.ground == bitOf(onHeights, moon) && onHeights.air == onHeights.ground, "eclipse: and from the highest ground on, both");

  // Above the air the camera has its own share; from far out the Earth is a point, which gets no mask, and its light is less what the Moon covers of it.
  state.goTo(placeIndex(world, "300 km up"));
  SceneShadows const above = shadowsOf(state, air);
  check(above.cameraFactor == above.atCamera && above.ground == bitOf(above, moon) && above.ground != 0u, std::format("eclipse: 300 km up the camera is over the air and has what it sees ({:.1f}%)", 100.0 * above.atCamera));
  state.goTo(placeIndex(world, "1 AU out"));
  std::vector<BodyView> const far = viewsOf(state, height);
  SceneShadows const distant = shadowsOf(state, air);
  universe::FrameId const root = *world.frames.find(built.bodies.front().orbitFrame);
  auto const rootPlace = [&](std::string_view name) { return state.tree().transform(state.locals(), glm::dvec3(0.0), *world.frames.find(name), root); };
  glm::dvec3 const eye = state.tree().transform(state.locals(), state.camera().position, state.camera().frame, root);
  auto const formula = [&](std::size_t body) {
    glm::dvec3 const here = rootPlace(built.bodies[body].orbitFrame);
    return stars::bodyIrradianceRatio(built.bodies[body], built.bodies.front().luminosity,
                                      stars::bodyGeometry(rootPlace(built.bodies.front().orbitFrame) - here, eye - here, built.bodies[body].pole));
  };
  double const earthKept = far[earth].ratio / formula(earth);
  // What is visible of the Sun over the disk seen lit, from the places by way of the root and with many more samples than a view takes.
  auto const ballOf = [&](std::size_t body) { return stars::Ball{rootPlace(built.bodies[body].orbitFrame), built.bodies[body].radius}; };
  stars::Ball const moonOnly[] = {ballOf(moon)};
  double const seenOfEarth = stars::litDiskVisible(ballOf(earth), eye, ballOf(0), moonOnly, 40000);
  check(far[earth].point && distant.ground == 0u && distant.air == 0u, "eclipse: from 1 AU the Earth is a point, and its ground and air are given nothing");
  check(earthKept > 0.8 && earthKept < 0.95 && std::abs(earthKept - seenOfEarth) < 0.003,
        std::format("eclipse: and the point is {:.4f} of its formula's, what the Moon's shadow leaves of the Sun on it ({:.4f})", earthKept, seenOfEarth));
  check(std::abs(far[earth].magnitude - stars::magnitudeOfRatio(far[earth].ratio)) < 1e-12, "eclipse: with the magnitude of what is left");

  // An object that is no body: shadowed by the Moon and not by the planet it stands on.
  SceneFile rigged = file;
  SceneObject box;
  box.name = "box";
  box.frame = "earth.body";
  box.position = {-1818507.7, 2979865.2, 5331447.1};
  box.scale = 10.0;
  rigged.objects.push_back(box);
  SceneState with;
  if (std::expected<void, std::string> const applied = applyWith(with, rigged, system); !applied) {
    check(false, "eclipse: a scene with a box applies: " + applied.error());
    return;
  }
  with.step(Controls{}, 92.0);
  std::size_t const placed = static_cast<std::size_t>(std::ranges::find(with.world().objects, "box", &ResolvedObject::name) - with.world().objects.begin());
  SceneShadows const boxed = shadowsOf(with, air);
  check(placed < boxed.objects.size() && boxed.maskOf(placed) == bitOf(boxed, moon) && boxed.maskOf(placed) != 0u && boxed.maskOf(boxed.objects.size()) == 0u,
        "eclipse: a box at the colony is given the Moon's sphere and not the Earth's, and a place past the objects none");

  // Eclipses of the Moon that the model has: one with the whole Moon deep in the umbra (2007 August 28) and one with an edge of it out (2008 August 16).
  auto const solAt = [&](SceneState &at, double seconds) {
    SceneFile moved = sol;
    moved.startSeconds = seconds;
    std::expected<void, std::string> const applied = applyWith(at, moved, system);
    if (applied) {
      at.goTo(placeIndex(at.world(), "On the ground"));
    }
    return applied.has_value();
  };
  SceneState dark;
  SceneState dim;
  if (!solAt(dark, 241578940.0) || !solAt(dim, 272202400.0)) {
    check(false, "eclipse: the solar system's scene applies at other times");
    return;
  }
  std::vector<BodyView> const gone = viewsOf(dark, height);
  SceneShadows const inShadow = shadowsOf(dark, air);
  check(gone[moon].ratio == 0.0 && std::isinf(gone[moon].magnitude), "eclipse: in the middle of the Earth's shadow the Moon gives no light");
  check(inShadow.maskOf(proxyOf(dark.world(), moon)) == bitOf(inShadow, earth) && bitOf(inShadow, earth) != 0u && inShadow.ground == 0u && inShadow.atCamera == 1.0,
        "eclipse: its proxy is given the Earth's sphere; the ground, under a Moon that is behind it, nothing");
  std::vector<BodyView> const small = viewsOf(dark, 100);
  SceneShadows const unseen = shadowsOf(dark, air, 100);
  check(small[moon].point && unseen.maskOf(proxyOf(dark.world(), moon)) == 0u, "eclipse: on a view 100 pixels high the Moon is a point and its proxy is given nothing");
  std::vector<stars::GpuStar> const points = bodyPoints(*dark.world().system, small);
  std::size_t lit = 0;
  for (BodyView const &view : small) {
    lit += view.point && !view.hidden && view.ratio > 0.0 ? 1 : 0;
  }
  check(points.size() == lit, "eclipse: and a point with no light is not drawn");
  std::vector<BodyView> const partly = viewsOf(dim, height);
  auto const dimPlace = [&](std::string_view name) { return dim.tree().transform(dim.locals(), glm::dvec3(0.0), *dim.world().frames.find(name), root); };
  glm::dvec3 const dimEye = dim.tree().transform(dim.locals(), dim.camera().position, dim.camera().frame, root);
  stars::Ball const sunBall{dimPlace(built.bodies.front().orbitFrame), built.bodies.front().radius};
  stars::Ball const moonBall{dimPlace(built.bodies[moon].orbitFrame), built.bodies[moon].radius};
  stars::Ball const earthBall[] = {{dimPlace(built.bodies[earth].orbitFrame), built.bodies[earth].radius}};
  double const left = stars::litDiskVisible(moonBall, dimEye, sunBall, earthBall, 40000);
  double const unshadowed = stars::bodyIrradianceRatio(built.bodies[moon], built.bodies.front().luminosity,
                                                       stars::bodyGeometry(sunBall.centre - moonBall.centre, dimEye - moonBall.centre, built.bodies[moon].pole));
  double const kept = partly[moon].ratio / unshadowed;
  check(left > 0.001 && left < 0.1 && std::abs(kept / left - 1.0) < 0.06,
        std::format("eclipse: with an edge out of it the Moon's light is {:.4f} of its formula's, what is visible of the Sun over its lit disk ({:.4f})", kept, left));

  // The camera's own light: the planet counts only past the reach of the light's model, and any other body always.
  SceneState noon;
  if (!solAt(noon, sol.startSeconds)) {
    check(false, "eclipse: the solar system's scene applies at its start");
    return;
  }
  SceneShadows const clear = shadowsOf(noon, air);
  check(clear.atCamera == 1.0 && clear.cameraFactor == 1.0 && clear.ground == 0u && clear.air == 0u && clear.slots.empty(), "eclipse: at the solar system's start nothing is shadowed");
  noon.goTo(placeIndex(noon.world(), "Night, 30 km up"));
  check(shadowsOf(noon, air).atCamera == 1.0, "eclipse: on the night side the planet under the camera is not counted: its night is the light's model's");
  auto const behind = [&](std::string_view body, double distance, double radiiOfAir) {
    World const &of = noon.world();
    scene::Camera camera = noon.camera();
    camera.frame = *of.frames.find(body);
    glm::dvec3 const sunThere = noon.tree().transform(noon.locals(), glm::dvec3(0.0), *of.frames.find(built.bodies.front().orbitFrame), camera.frame);
    camera.position = sunThere * (-distance / lengthOf(sunThere));
    std::vector<BodyView> const views = viewBodies(of, noon.tree(), noon.locals(), camera, height);
    return sceneShadows(of, noon.tree(), noon.locals(), camera, views, radiiOfAir > 0.0 ? air : std::nullopt);
  };
  SceneShadows const near = behind("earth", 0.9e9, 1.0);
  SceneShadows const beyond = behind("earth", 1.2e9, 1.0);
  check(near.atCamera == 1.0 && beyond.atCamera == 0.0 && beyond.cameraFactor == 0.0, "eclipse: 900,000 km behind the Earth it is not counted, 1,200,000 km behind it is, and covers the Sun");
  SceneShadows const underMoon = behind("moon", 3.0e6, 1.0);
  check(underMoon.atCamera == 0.0 && underMoon.cameraFactor == 0.0, "eclipse: behind the Moon, out of the air, the camera has no Sun");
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
  if (world.system) {
    // No body of Aurelia has a photometry: each is as bright as its Lambert sphere, and lit.
    std::vector<BodyView> const views = viewBodies(world, state.tree(), state.locals(), state.camera(), 1440);
    bool lit = views.size() == 3 && std::ranges::none_of(world.system->bodies, [](universe::BodyInfo const &body) { return body.photometry.has_value(); });
    for (BodyView const &view : views) {
      lit = lit && view.ratio > 0.0;
    }
    check(lit, "aurelia: no body has a photometry and each gives its Lambert sphere's light");
  }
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

int runSystemCheck(app::Application &application, std::string const &solScene, std::string const &aureliaScene, std::string const &eclipseScene) {
  Checker check;
  logging::info(channel, "---- the system scenes {}, {} and {} ----", solScene, aureliaScene, eclipseScene);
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
    checkBodyPoints(check, *sol, *solSystem);
    checkBodyLight(check, *sol, *solSystem);
    checkBodyRings(check, *sol, *solSystem);
    resources::Ref<SceneFile> const eclipse = scenes.acquire(eclipseScene);
    check(eclipse.isReady() && eclipse->system == sol->system, std::format("the scene {} reads and is of the same system{}", eclipseScene, eclipse.isReady() ? "" : ": " + eclipse.error()));
    if (eclipse.isReady()) {
      checkEclipses(check, *eclipse, *solSystem, *sol);
    }
  }
  checkShadowOrder(check);
  checkPointArithmetic(check);
  logging::info(channel, "{}", check.problems == 0 ? "all system checks passed" : std::format("{} system checks failed", check.problems));
  return check.problems == 0 ? 0 : 1;
}

} // namespace game
