#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "Assert/Assert.hpp"
#include "Assets/AssetResources.hpp"
#include "Atmosphere/Atmosphere.hpp"
#include "Edit/Document.hpp"
#include "Edit/Walk.hpp"
#include "Exposure/Exposure.hpp"
#include "Gen/Evaluate.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"
#include "Logging/Log.hpp"
#include "Math/Integer.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/ChunkField.hpp"
#include "Planet/EditSummary.hpp"
#include "Planet/EditTools.hpp"
#include "Planet/Edits.hpp"
#include "Planet/HandOver.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Planet.hpp"
#include "Planet/Sampler.hpp"
#include "Planet/Select.hpp"
#include "Planet/Stream.hpp"
#include "Planet/Voxels.hpp"
#include "Profiler/Profiler.hpp"
#include "SceneAtmosphere.hpp"
#include "SceneCheck.hpp"
#include "SceneData.hpp"
#include "SceneState.hpp"
#include "SceneStars.hpp"
#include "Serialization/Access.hpp"
#include "Serialization/Value.hpp"
#include "Stars/Procedural.hpp"
#include "Textures/TextureBinary.hpp"

/**
 * @file
 * `Game --scene-check`, the planet's half (Docs/adr/015-far-terrain-on-a-sphere.md, section G). Nothing here opens a window or touches a GPU: the scene and the generator
 * document go through the importers, the document is held to the numbers the scene entry declares for it, and the camera is taken down from orbit while the selection, the
 * streamer on the job system and the cover do what `PlanetView` makes them do each frame (the GPU is the one part that is left out, and it is `RenderGpuTests`'s).
 */
namespace game {

namespace {

logging::Channel const channel{"scene.check"};

/** Counts the checks that failed and says each one on the log (a tiny helper that `SceneCheck.cpp` has too: two call sites). */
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

bool contains(std::string const &text, std::string_view part) { return text.find(part) != std::string::npos; }

serialization::Path pathOf(std::string_view text) {
  auto parsed = serialization::parsePath(text);
  ENGINE_CHECK(parsed.has_value(), "a path of the check does not parse");
  return std::move(*parsed);
}

double seconds(std::chrono::steady_clock::time_point since) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count(); }

bool sameVoxelsEntry(std::optional<SceneVoxels> const &a, std::optional<SceneVoxels> const &b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a || (a->home == b->home && a->loadRadius == b->loadRadius && a->handOverDrop == b->handOverDrop && a->memoryMb == b->memoryMb);
}

bool sameAirEntry(std::optional<atmosphere::AtmosphereDesc> const &a, std::optional<atmosphere::AtmosphereDesc> const &b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a || (a->height == b->height && a->rayleighScattering == b->rayleighScattering && a->rayleighScaleHeight == b->rayleighScaleHeight &&
                a->mieScattering == b->mieScattering && a->mieAbsorption == b->mieAbsorption && a->mieScaleHeight == b->mieScaleHeight && a->mieAnisotropy == b->mieAnisotropy &&
                a->ozoneAbsorption == b->ozoneAbsorption && a->ozoneCenter == b->ozoneCenter && a->ozoneHalfWidth == b->ozoneHalfWidth && a->groundAlbedo == b->groundAlbedo &&
                a->sunAngularRadius == b->sunAngularRadius);
}

bool samePlanetEntry(ScenePlanet const &a, ScenePlanet const &b) {
  return sameVoxelsEntry(a.voxels, b.voxels) && sameAirEntry(a.atmosphere, b.atmosphere) && a.graph == b.graph && a.output == b.output && a.frame == b.frame && a.radius == b.radius && a.seaLevel == b.seaLevel && a.hasSea == b.hasSea &&
         a.lowestHeight == b.lowestHeight && a.highestHeight == b.highestHeight && a.steepestSlope == b.steepestSlope && a.seed == b.seed && a.cells == b.cells &&
         a.finestLevel == b.finestLevel && a.pixelsPerCell == b.pixelsPerCell && a.tileMemoryMb == b.tileMemoryMb && a.ramp == b.ramp && a.tint == b.tint;
}

/** The generator's height at points of the sphere, evaluated the way `PlanetView::groundHeight` does and the tiles do. */
struct Ground {
  std::shared_ptr<gen::Program const> program;
  std::size_t entry = 0;
  planet::Shape shape;

  /** The graph's output at the point `direction * radius` (the raw field, before it is held to the range and the sea). */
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
  float fieldAt(glm::dvec3 const &direction) const { return field(direction * shape.radius); }
  /** The height as it is drawn (the sea held at its level). */
  double shownAt(glm::dvec3 const &direction) const { return static_cast<double>(planet::shownHeight(shape, fieldAt(direction))); }
};

glm::dvec3 randomDirection(math::Stream &stream) {
  for (;;) {
    glm::dvec3 const v(stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0);
    double const length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (length > 0.1 && length <= 1.0) {
      return v / length;
    }
  }
}

/** A camera at `radius` along `direction` from the centre, looking along `forward`, with an up at right angles to it. */
planet::SelectionCamera cameraAt(glm::dvec3 const &direction, double radius, glm::dvec3 forward, double fov, double aspect, double viewportHeight) {
  planet::SelectionCamera camera;
  camera.position = direction * radius;
  camera.forward = forward / glm::length(forward);
  glm::dvec3 const helper = std::abs(camera.forward.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
  glm::dvec3 const up = glm::cross(glm::cross(camera.forward, helper), camera.forward);
  camera.up = up / glm::length(up);
  camera.verticalFov = fov;
  camera.aspect = aspect;
  camera.viewportHeight = viewportHeight;
  return camera;
}

/** What the scene file's reader says about an entry that is wrong in one field: the sentence must name the field. */
void checkRefusals(Checker &check, SceneFile const &file) {
  auto const refuses = [&](std::string_view field, auto const &change) {
    SceneFile copy = file;
    change(*copy.planet);
    SceneState state;
    std::expected<void, std::string> const applied = state.apply(copy);
    std::string const needle = std::format("$.planet.{}", field);
    check(!applied && contains(applied.error(), needle), std::format("an entry with a wrong {} is refused and the sentence names {}{}", field, needle, applied ? "" : ": " + applied.error()));
  };
  refuses("graph", [](ScenePlanet &p) { p.graph.clear(); });
  refuses("output", [](ScenePlanet &p) { p.output.clear(); });
  refuses("frame", [](ScenePlanet &p) { p.frame = "mars.body"; });
  refuses("frame", [](ScenePlanet &p) { p.frame.clear(); });
  refuses("tint", [](ScenePlanet &p) { p.tint.x = std::numeric_limits<float>::quiet_NaN(); });
  refuses("pixelsPerCell", [](ScenePlanet &p) { p.pixelsPerCell = 0.5; });
  refuses("pixelsPerCell", [](ScenePlanet &p) { p.pixelsPerCell = 65.0; });
  refuses("pixelsPerCell", [](ScenePlanet &p) { p.pixelsPerCell = std::numeric_limits<double>::quiet_NaN(); });
  refuses("tileMemoryMb", [](ScenePlanet &p) { p.tileMemoryMb = 1; });
  refuses("tileMemoryMb", [](ScenePlanet &p) { p.tileMemoryMb = 100000; });
  refuses("radius", [](ScenePlanet &p) { p.radius = -1.0; });
  refuses("radius", [](ScenePlanet &p) { p.cells = 48; });
  refuses("radius", [](ScenePlanet &p) { p.lowestHeight = 9000.0; });
  refuses("radius", [](ScenePlanet &p) { p.steepestSlope = 0.0; });
  refuses("radius", [](ScenePlanet &p) { p.finestLevel = 40; });
  // The voxels' entry: each field named by its whole path, `$.planet.voxels.<field>`.
  auto const refusesVoxels = [&](std::string_view field, auto const &change) {
    SceneFile copy = file;
    change(*copy.planet->voxels);
    SceneState state;
    std::expected<void, std::string> const applied = state.apply(copy);
    std::string const needle = std::format("$.planet.voxels.{}", field);
    check(!applied && contains(applied.error(), needle), std::format("a voxels entry with a wrong {} is refused and the sentence names {}{}", field, needle, applied ? "" : ": " + applied.error()));
  };
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  refusesVoxels("home", [](SceneVoxels &v) { v.home = glm::dvec3(0.0); });
  refusesVoxels("home", [](SceneVoxels &v) { v.home = glm::dvec3(nan, 1.0, 0.0); });
  refusesVoxels("home", [](SceneVoxels &v) { v.home = glm::dvec3(1e200, 1e200, 0.0); });
  refusesVoxels("loadRadius", [](SceneVoxels &v) { v.loadRadius = 40.0; });
  refusesVoxels("loadRadius", [](SceneVoxels &v) { v.loadRadius = 2000.0; });
  refusesVoxels("loadRadius", [](SceneVoxels &v) { v.loadRadius = nan; });
  refusesVoxels("memoryMb", [](SceneVoxels &v) { v.memoryMb = 1; });
  refusesVoxels("memoryMb", [](SceneVoxels &v) { v.memoryMb = 100000; });
  refusesVoxels("handOverDrop", [](SceneVoxels &v) { v.handOverDrop = -1.0; });
  refusesVoxels("handOverDrop", [](SceneVoxels &v) { v.handOverDrop = 65.0; });
  refusesVoxels("handOverDrop", [](SceneVoxels &v) { v.handOverDrop = nan; });
  {
    SceneFile copy = file;
    copy.planet->voxels.reset();
    SceneState state;
    check(state.apply(copy).has_value() && state.world().planet && !state.world().planet->voxels, "a planet with `voxels` null is tiles only, and a scene");
  }
  // The air's entry (ADR 020): the whole entry is named, `$.planet.atmosphere`, with the model's own sentence after it.
  auto const refusesAir = [&](std::string_view what, std::string_view word, auto const &change) {
    SceneFile copy = file;
    change(*copy.planet->atmosphere);
    SceneState state;
    std::expected<void, std::string> const applied = state.apply(copy);
    check(!applied && contains(applied.error(), "$.planet.atmosphere") && contains(applied.error(), word),
          std::format("an atmosphere with {} is refused, the sentence names $.planet.atmosphere and {}{}", what, word, applied ? "" : ": " + applied.error()));
  };
  refusesAir("a height of 0", "height", [](atmosphere::AtmosphereDesc &a) { a.height = 0.0; });
  refusesAir("a height over half the planet", "height", [](atmosphere::AtmosphereDesc &a) { a.height = 4.0e6; });
  refusesAir("a Rayleigh scale height that is not a number", "Rayleigh scale height", [](atmosphere::AtmosphereDesc &a) { a.rayleighScaleHeight = nan; });
  refusesAir("a negative Mie scattering", "Mie scattering", [](atmosphere::AtmosphereDesc &a) { a.mieScattering.y = -1.0; });
  refusesAir("a Mie anisotropy of 1", "Mie anisotropy", [](atmosphere::AtmosphereDesc &a) { a.mieAnisotropy = 1.0; });
  refusesAir("an albedo of 2", "ground albedo", [](atmosphere::AtmosphereDesc &a) { a.groundAlbedo.x = 2.0f; });
  refusesAir("a sun of no size", "sun", [](atmosphere::AtmosphereDesc &a) { a.sunAngularRadius = 0.0; });
  {
    SceneFile copy = file;
    copy.planet->atmosphere.reset();
    SceneState state;
    check(state.apply(copy).has_value() && state.world().planet && !state.world().planet->atmosphere, "a planet with `atmosphere` null has no air, and is a scene");
  }
}

/**
 * What the scene gives the air (ADR 020): the camera's height and the vertical from the frame tree in `double`, none where the camera is past the limit or the planet has no
 * air, the vertical turned into the camera's own axes when the camera is in another frame, and the sun's colour at the ground by the sun's height.
 */
void checkAir(Checker &check, SceneState const &state) {
  World const &world = state.world();
  ResolvedPlanet const &config = *world.planet;
  check(config.atmosphere.has_value() && config.atmosphere->height == 60000.0, "the scene's planet has Earth's air, 60 km deep");
  constexpr glm::vec3 sunColor{3.0f, 2.85f, 2.6f};
  auto const cameraAt = [&](std::string const &place) {
    auto const found = std::ranges::find(world.places, place, &ResolvedPlace::name);
    ENGINE_CHECK(found != world.places.end(), "a place of the planet scene is missing");
    scene::Camera camera;
    camera.frame = found->frame;
    camera.position = found->position;
    return camera;
  };
  glm::vec3 const noon(0.0f, 0.0f, 1.0f);
  for (std::string const &place : {std::string("Orbit"), std::string("300 km up"), std::string("3 km up"), std::string("On the ground"), std::string("Across the edge")}) {
    scene::Camera const camera = cameraAt(place);
    std::optional<atmosphere::AtmosphereFrame> const frame = makeAtmosphereFrame(config, state.tree(), state.locals(), camera, noon, sunColor, 1.5f);
    check(frame.has_value(), std::format("the camera at \"{}\" is given an atmosphere", place));
    if (!frame) {
      continue;
    }
    // The cross-check goes the other way round: the camera in the planet's own frame, through the tree, in `double`.
    glm::dvec3 const inPlanet = state.tree().transform(state.locals(), camera.position, camera.frame, config.frame);
    double const radius = glm::length(inPlanet);
    check(std::abs(frame->cameraHeight - std::max(radius - config.shape.radius, 0.0)) < 1e-6,
          std::format("\"{}\": the height is {:.3f} m over the radius, as the planet frame's own position says", place, frame->cameraHeight));
    check(std::abs(glm::length(frame->up) - 1.0) < 1e-12, std::format("\"{}\": the vertical is a unit vector", place));
    glm::dvec3 const centre = state.tree().transform(state.locals(), glm::dvec3(0.0), config.frame, camera.frame);
    glm::dvec3 const expectedUp = glm::normalize(camera.position - centre);
    check(glm::length(frame->up - expectedUp) < 1e-12, std::format("\"{}\": the vertical points from the planet's centre to the camera in the camera's axes", place));
    check(frame->planetRadius == config.shape.radius && frame->sunDirection == noon && frame->sunColor == sunColor && frame->aspect == 1.5f,
          std::format("\"{}\": the radius, the sun and the aspect are the scene's", place));
  }
  // Past the limit, at the centre and with no air: none.
  check(!makeAtmosphereFrame(config, state.tree(), state.locals(), cameraAt("1 AU out"), noon, sunColor, 1.0f).has_value(), "1 AU out the camera is given no atmosphere (past 1e9 m)");
  check(makeAtmosphereFrame(config, state.tree(), state.locals(), cameraAt("The moon"), noon, sunColor, 1.0f).has_value(), "at the Moon, 3.8e8 m away, it is (the Earth's air is a thin ring there)");
  {
    scene::Camera centre;
    centre.frame = config.frame;
    centre.position = glm::dvec3(0.0);
    check(!makeAtmosphereFrame(config, state.tree(), state.locals(), centre, noon, sunColor, 1.0f).has_value(), "a camera at the planet's centre is given none");
    scene::Camera under = centre;
    under.position = glm::dvec3(0.0, 0.0, config.shape.radius - 5000.0);
    std::optional<atmosphere::AtmosphereFrame> const below = makeAtmosphereFrame(config, state.tree(), state.locals(), under, noon, sunColor, 1.0f);
    check(below && below->cameraHeight == 0.0, "a camera under the sphere is on it: the height is held at 0");
  }
  ResolvedPlanet bare = config;
  bare.atmosphere.reset();
  check(!makeAtmosphereFrame(bare, state.tree(), state.locals(), cameraAt("On the ground"), noon, sunColor, 1.0f).has_value(), "a planet with no atmosphere gives none");

  // The sun's colour at the ground: by the sun's height over the horizon at the camera.
  std::optional<atmosphere::AtmosphereFrame> const sky = makeAtmosphereFrame(config, state.tree(), state.locals(), cameraAt("On the ground"), noon, sunColor, 1.0f);
  check(sky.has_value(), "the camera on the ground has a sky to take the sun's colour from");
  if (sky) {
    auto const colourAt = [&](double elevationDegrees) {
      // A sun `elevationDegrees` over the horizon: the vertical turned toward any direction at right angles to it.
      glm::dvec3 const up = sky->up;
      glm::dvec3 const helper = std::abs(up.y) < 0.9 ? glm::dvec3(0.0, 1.0, 0.0) : glm::dvec3(1.0, 0.0, 0.0);
      glm::dvec3 const side = glm::normalize(glm::cross(up, helper));
      double const e = elevationDegrees * 0.017453292519943295;
      atmosphere::AtmosphereFrame copy = *sky;
      copy.sunDirection = glm::vec3(up * std::sin(e) + side * std::cos(e));
      return groundSunColor(copy);
    };
    glm::vec3 const zenith = colourAt(90.0);
    glm::vec3 const high = colourAt(30.0);
    glm::vec3 const low = colourAt(3.0);
    glm::vec3 const night = colourAt(-10.0);
    check(zenith.x < sunColor.x && zenith.x > 0.8f * sunColor.x && zenith.z < zenith.x && zenith.z > 0.5f * sunColor.z,
          std::format("the sun at the zenith is a little dimmer and a little redder than it is above the air: ({:.3f}, {:.3f}, {:.3f}) of ({}, {}, {})", zenith.x, zenith.y, zenith.z,
                      sunColor.x, sunColor.y, sunColor.z));
    check(high.x < zenith.x && high.z < zenith.z, "at 30 degrees it is dimmer than at the zenith in red and in blue");
    check(low.x < high.x * 0.8f && low.z / low.x < 0.5f * (high.z / high.x),
          std::format("at 3 degrees it is much dimmer and much redder: the blue to red ratio is {:.3f} against {:.3f} at 30", low.z / low.x, high.z / high.x));
    check(night == glm::vec3(0.0f), "with the sun under the horizon the ground gets none of it");
  }
}

/**
 * What the scene gives the stars and the exposure (ADR 021, section E): the entry is the defaults of its type, each field is refused by its whole path (`$.stars.limitingMagnitude`),
 * `null` is a scene with no stars, ticking `stars` in the Inspector gives the scene's own; and at the places the camera's vertical, height, frame turn and the sun's height over its
 * horizon come out of the frame tree in `double`, so that the light the exposure follows is the day's on the colony's ground, a small part of it on the far side of the planet
 * and the reference's (an exposure of 1) with the planet a dot.
 */
void checkStars(Checker &check, SceneFile const &file) {
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  check(file.stars.has_value() && *file.stars == SceneStars{}, "the scene's stars entry is the entry's defaults, field by field");

  auto const refusesStars = [&](std::string_view field, auto const &change) {
    SceneFile copy = file;
    change(*copy.stars);
    SceneState state;
    std::expected<void, std::string> const applied = state.apply(copy);
    std::string const path = std::format("$.stars.{}", field);
    check(!applied && contains(applied.error(), path), std::format("a stars entry with a bad {} is refused and the sentence names {}{}", field, path, applied ? "" : ": " + applied.error()));
  };
  refusesStars("catalogue", [](SceneStars &s) { s.catalogue = "stars/hyg.csv"; });
  refusesStars("limitingMagnitude", [](SceneStars &s) { s.limitingMagnitude = 40.0f; });
  refusesStars("limitingMagnitude", [](SceneStars &s) { s.limitingMagnitude = static_cast<float>(nan); });
  refusesStars("psfSigma", [](SceneStars &s) { s.psfSigma = 0.0f; });
  refusesStars("psfSigma", [](SceneStars &s) { s.psfSigma = 9.0f; });
  refusesStars("maxExposure", [](SceneStars &s) { s.maxExposure = 0.5f; });
  refusesStars("maxExposure", [](SceneStars &s) { s.maxExposure = static_cast<float>(nan); });
  refusesStars("procedural", [](SceneStars &s) { s.procedural.slope = 5.0f; });
  refusesStars("procedural", [](SceneStars &s) { s.procedural.count = 2000000000u; });
  {
    SceneFile copy = file;
    copy.stars->catalogue = "stars/hyg.stars.csv";
    copy.stars->procedural.slope = 5.0f; // not looked at: a catalogue replaces the made sky
    SceneState state;
    check(state.apply(copy).has_value() && state.world().stars && state.world().stars->catalogue == "stars/hyg.stars.csv",
          "a catalogue path ending in .stars.csv is a scene, and the made sky's numbers are not looked at then");
  }
  {
    SceneFile copy = file;
    copy.stars.reset();
    SceneState state;
    check(state.apply(copy).has_value() && !state.world().stars.has_value(), "a scene with `stars` null has no stars");
  }
  {
    std::unique_ptr<edit::Document> document = edit::Document::make<SceneFile>("planet.scene.json", file, "scenes/planet.scene.json", 1);
    edit::SetOutcome const off = document->set(pathOf("$.stars"), serialization::Value(), "stars");
    check(off.applied && !document->get<SceneFile>().stars.has_value(), "unticking stars in the Inspector gives a scene with none");
    edit::SetOutcome const on = document->set(pathOf("$.stars"), edit::defaultValue(serialization::typeOf<SceneStars>()), "stars");
    SceneState with;
    std::expected<void, std::string> const applied = with.apply(document->get<SceneFile>());
    check(on.applied && applied.has_value() && document->get<SceneFile>().stars == file.stars, std::format("and ticking it again gives the scene's own stars{}", applied ? "" : ": " + applied.error()));
  }

  SceneState state;
  if (!state.apply(file).has_value() || !state.world().stars || !state.world().planet) {
    check(false, "the planet scene has stars and a planet to hold the sky against");
    return;
  }
  World const &world = state.world();
  ResolvedPlanet const &config = *world.planet;
  ResolvedStars const &sky = *world.stars;
  check(sky.catalogue.empty() && sky.procedural == stars::ProceduralSky{} && sky.limitingMagnitude == 6.5f && sky.psfSigma == 0.75f && sky.maxExposure == 8000.0,
        "the resolved entry has the made sky and the entry's numbers");
  check(!stars::checkProceduralSky(sky.procedural).has_value(), "and the made sky is one");

  auto const placeAt = [&](std::string const &name) {
    auto const found = std::ranges::find(world.places, name, &ResolvedPlace::name);
    ENGINE_CHECK(found != world.places.end(), "a place of the planet scene is missing");
    state.goTo(static_cast<std::size_t>(found - world.places.begin()));
    return makeSkyPlace(world.planet, state.tree(), state.locals(), state.camera(), state.sunDirection());
  };
  SkyPlace const ground = placeAt("On the ground");
  glm::dvec3 const pole = ground.frameToRoot * glm::dvec3(0.0, 0.0, 1.0);
  double const tilt = 50.0 * 0.017453292519943295;
  check(ground.hasPlanet && ground.inReach && std::abs(glm::length(ground.up) - 1.0) < 1e-12 && std::abs(glm::length(ground.sun) - 1.0) < 1e-12 &&
            std::abs(glm::length(ground.frameToRoot) - 1.0) < 1e-12,
        "on the ground there is a planet in reach, and the vertical, the sun and the frame's turn are unit lengths");
  check(std::abs(pole.x + std::sin(tilt)) < 1e-9 && std::abs(pole.y) < 1e-9 && std::abs(pole.z - std::cos(tilt)) < 1e-9,
        std::format("the body's pole is the root's, tilted 50 degrees: ({:.4f}, {:.4f}, {:.4f})", pole.x, pole.y, pole.z));
  check(ground.height > 500.0 && ground.height < 3000.0 && std::abs(ground.planetRadius - config.shape.radius) < 1e-9,
        std::format("the camera on the ground is {:.1f} m over the sphere (the colony stands 1,665 m up)", ground.height));
  double const dayElevation = glm::dot(ground.sun, ground.up);
  check(dayElevation > 0.7 && dayElevation < 0.9, std::format("the Sun is {:.1f} degrees up at the colony when the clock starts", std::asin(dayElevation) * 57.29577951308232));

  SkyPlace const night = placeAt("Night, 30 km up");
  double const nightElevation = glm::dot(night.sun, night.up);
  check(night.hasPlanet && night.inReach && night.height > 29900.0 && night.height < 30100.0, std::format("the night place is {:.1f} m up", night.height));
  check(nightElevation < -0.7 && nightElevation > -0.9,
        std::format("and the Sun is {:.1f} degrees under its horizon (the colony's, turned over)", std::asin(nightElevation) * 57.29577951308232));
  check(glm::dot(night.up, ground.up) < -0.99, "the night place is on the far side of the planet from the colony");

  SkyPlace const far = placeAt("1 AU out");
  check(far.hasPlanet && !far.inReach, "1 AU out the planet is a dot: no atmosphere, no vertical that means anything");
  SkyPlace const moon = placeAt("The moon");
  check(moon.hasPlanet && moon.inReach && moon.height > 8.0e6 && moon.height < 5.0e8, "at the Moon the planet is in reach, far above it");

  std::optional<atmosphere::AtmosphereDesc> const air = config.atmosphere;
  SkyLight const day = skyLight(ground, air, sky.maxExposure);
  SkyLight const deep = skyLight(night, air, sky.maxExposure);
  SkyLight const dot = skyLight(far, air, sky.maxExposure);
  SkyLight const bare = skyLight(night, std::nullopt, sky.maxExposure);
  logging::info(channel, "light: ground {:.4g} (x{:.4g}), night {:.4g} (x{:.4g}), 1 AU {:.4g} (x{:.4g}), night with no air {:.4g} (x{:.4g})", day.ratio, day.exposure, deep.ratio, deep.exposure,
                dot.ratio, dot.exposure, bare.ratio, bare.exposure);
  check(day.ratio > 0.1 && day.ratio < 2.0 && day.exposure >= 1.0 && day.exposure <= 10.0,
        std::format("the colony's noon has a light of {:.3g} of the reference and an exposure of {:.2f}", day.ratio, day.exposure));
  check(deep.ratio < 1.0e-3 * day.ratio && deep.exposure > 100.0 * day.exposure && deep.exposure <= sky.maxExposure,
        std::format("the far side at night has a light of {:.3g} and an exposure of {:.0f}, over a hundred times the day's and never over the entry's cap", deep.ratio, deep.exposure));
  check(dot.ratio == 1.0 && dot.exposure == 1.0, "1 AU out the light is the reference's and the exposure 1");
  check(bare.exposure == sky.maxExposure, "a night with no air at all is the cap: the exposure goes as high as the entry lets it");
  check(skyLight(SkyPlace{}, air, 100.0).ratio == 1.0 && skyLight(SkyPlace{}, air, 100.0).exposure == 1.0, "a scene with no planet has the reference light and an exposure of 1");
  {
    // What a frame asks is the meter, which measures on a job: on a pool with no workers the measurement is run by the wait, and the answer is `skyLight`'s, to the bit.
    jobs::JobSystem pool(0);
    exposure::LightMeter meter(pool);
    std::optional<exposure::LightQuery> const dayQuery = lightQueryOf(ground, air);
    std::optional<exposure::LightQuery> const nightQuery = lightQueryOf(night, air);
    check(dayQuery.has_value() && nightQuery.has_value() && !lightQueryOf(far, air).has_value() && !lightQueryOf(SkyPlace{}, air).has_value(),
          "the meter is asked at the places on the planet, and nothing where it is out of reach or there is none");
    if (dayQuery && nightQuery) {
      check(dayQuery->steps == lightMeterSteps, std::format("a frame's measurement is {} steps", lightMeterSteps));
      check(meter.update(*dayQuery) == 1.0 && meter.measuring(), "the first frame at the colony answers 1 and has a measurement on its way");
      meter.waitIdle();
      check(meter.ratio() == day.ratio, std::format("the colony's measurement is skyLight's, to the bit ({:.6g})", meter.ratio()));
      check(meter.update(*dayQuery) == day.ratio && !meter.measuring() && meter.stats().started == 1, "asked again from the same place it measures nothing");
      meter.update(*nightQuery);
      meter.waitIdle();
      check(meter.ratio() == deep.ratio && exposure::exposureFor(meter.ratio(), sky.maxExposure) == deep.exposure,
            std::format("the far side's measurement is skyLight's, to the bit ({:.4g}), and its exposure the cap's or under it", meter.ratio()));
      check(meter.stats().started == 2 && meter.stats().references == 1, "two places on one planet are two measurements and one noon");
    }
  }

  // The star pass's frame: the horizon the planet hides the stars under, from the camera's height.
  vk::Extent2D const extent{1280, 720};
  stars::StarFrame const frame = makeStarFrame(night, sky, state.camera(), 16.0f / 9.0f, extent, glm::vec3(3.0f));
  stars::StarConstants const constants = stars::makeStarConstants(frame);
  check(constants.shape.z < -0.08f && constants.shape.z > -0.12f,
        std::format("at 30 km the horizon is {:.4f} from the vertical's cosine (-sqrt(h (2R + h)) / (R + h) = -0.097)", constants.shape.z));
  stars::StarFrame const none = makeStarFrame(SkyPlace{}, sky, state.camera(), 16.0f / 9.0f, extent, glm::vec3(3.0f));
  check(stars::makeStarConstants(none).shape.z == -2.0f, "with no planet nothing is under a horizon");
  check(constants.shape.x == sky.psfSigma, "the entry's width of a star is the shader's sigma");
}

/** Ticking `planet` in the Inspector gives the scene's own planet (the same reason as the terrain's: an entry that is only defaults has to work). */
void checkTicked(Checker &check, SceneFile const &file) {
  SceneState original;
  (void)original.apply(file);
  std::unique_ptr<edit::Document> document = edit::Document::make<SceneFile>("planet.scene.json", file, "scenes/planet.scene.json", 1);
  edit::SetOutcome const off = document->set(pathOf("$.planet"), serialization::Value(), "planet");
  SceneState without;
  check(off.applied && !document->get<SceneFile>().planet.has_value() && without.apply(document->get<SceneFile>()).has_value() && !without.world().planet.has_value(),
        "unticking planet in the Inspector gives a scene with no planet");
  edit::SetOutcome const on = document->set(pathOf("$.planet"), edit::defaultValue(serialization::typeOf<ScenePlanet>()), "planet");
  SceneState with;
  std::expected<void, std::string> const applied = with.apply(document->get<SceneFile>());
  check(on.applied && applied.has_value() && with.world().planet.has_value(), std::format("and ticking it again gives a planet, not a refusal{}", applied ? "" : ": " + applied.error()));
  if (applied && with.world().planet && original.world().planet) {
    ResolvedPlanet const &ticked = *with.world().planet;
    ResolvedPlanet const &scene = *original.world().planet;
    check(ticked.graph == scene.graph && ticked.output == scene.output && ticked.ramp == scene.ramp && ticked.frame == scene.frame && ticked.tint == scene.tint &&
              ticked.pixelsPerCell == scene.pixelsPerCell && ticked.tileBudgetBytes == scene.tileBudgetBytes,
          "the planet that ticking gives has the scene's own generator, frame, ramp, tint, pixel threshold and memory");
    planet::Shape const &a = ticked.shape;
    planet::Shape const &b = scene.shape;
    check(a.radius == b.radius && a.seaLevel == b.seaLevel && a.hasSea == b.hasSea && a.lowestHeight == b.lowestHeight && a.highestHeight == b.highestHeight &&
              a.steepestSlope == b.steepestSlope && a.seed == b.seed && a.cells == b.cells && a.finestLevel == b.finestLevel,
          "and the scene's own shape: radius, sea, range, slope, seed, cells and finest level");
    check(sameAirEntry(ticked.atmosphere, scene.atmosphere) && ticked.atmosphere.has_value(), "and its air: Earth's atmosphere");
    check(ticked.voxels.has_value() && scene.voxels.has_value() && ticked.voxels->home == scene.voxels->home && ticked.voxels->field.loadRadius == scene.voxels->field.loadRadius &&
              ticked.voxels->field.budgetBytes == scene.voxels->field.budgetBytes && ticked.voxels->handOver.drop == scene.voxels->handOver.drop &&
              ticked.voxels->world.lattice.orientation == scene.voxels->world.lattice.orientation,
          "and its voxels: the home direction, the lattice's turn, the load radius, the memory and the hand-over");
  }
}

/** The numbers the entry declares for the document, held against samples of the graph: the range of the heights and the steepest slope. */
void checkDeclared(Checker &check, Ground const &ground) {
  planet::Shape const &shape = ground.shape;
  math::Stream stream(0x504c414e45ull);
  constexpr int samples = 40000;
  float lowest = 1.0e30f;
  float highest = -1.0e30f;
  int underSea = 0;
  for (int n = 0; n < samples; ++n) {
    float const field = ground.fieldAt(randomDirection(stream));
    lowest = std::min(lowest, field);
    highest = std::max(highest, field);
    underSea += static_cast<double>(field) < shape.seaLevel ? 1 : 0;
  }
  double const seaShare = static_cast<double>(underSea) / samples;
  logging::info(channel, "the graph over {} points of the sphere: from {:.1f} to {:.1f} m, {:.1f}% under the sea (declared {:.0f} to {:.0f})", samples, lowest, highest,
                100.0 * seaShare, shape.lowestHeight, shape.highestHeight);
  check(static_cast<double>(lowest) >= shape.lowestHeight && static_cast<double>(highest) <= shape.highestHeight,
        std::format("the heights stay inside the declared range ({:.1f} to {:.1f} of {:.0f} to {:.0f})", lowest, highest, shape.lowestHeight, shape.highestHeight));
  check(seaShare > 0.1 && seaShare < 0.9, std::format("the planet has a sea and land: {:.1f}% of it is under the sea level", 100.0 * seaShare));
  check(static_cast<double>(highest) > 0.5 * shape.highestHeight && static_cast<double>(lowest) < 0.25 * shape.lowestHeight,
        "and uses a good part of the range it declares (the ramp's colours and the first bound of every tile are drawn over it)");

  // The slope, over the spacings from the finest cell to a tile's width and beyond: no pair of points is steeper than the entry says.
  double steepest = 0.0;
  for (double const spacing : {0.5, 2.0, 10.0, 100.0, 1.0e3, 1.0e4, 1.0e5}) {
    double worst = 0.0;
    for (int n = 0; n < 4000; ++n) {
      glm::dvec3 const direction = randomDirection(stream);
      glm::dvec3 const along = randomDirection(stream);
      glm::dvec3 tangent = along - direction * glm::dot(along, direction);
      tangent /= glm::length(tangent);
      glm::dvec3 const here = direction * shape.radius;
      glm::dvec3 const there = here + tangent * spacing;
      double const rise = std::abs(static_cast<double>(ground.field(there)) - static_cast<double>(ground.field(here)));
      worst = std::max(worst, rise / spacing);
    }
    logging::info(channel, "steepest slope over {} m: {:.4f}", spacing, worst);
    steepest = std::max(steepest, worst);
  }
  check(steepest <= shape.steepestSlope, std::format("the steepest slope found, {:.4f}, is within the declared {:.4f} (it widens every tile's relief bound and drops the skirts)", steepest,
                                                    shape.steepestSlope));
  check(steepest > 0.25 * shape.steepestSlope, std::format("and the declaration is not wildly loose (a bound that is {:.1f} times what is found makes tiles wider than they need to be)",
                                                          shape.steepestSlope / std::max(steepest, 1e-9)));
}

/** What one camera position cost to settle: the frames it took, the biggest selection on the way, the slowest one and the tiles made. */
struct Settled {
  planet::Selection selection;
  std::size_t rounds = 0;
  std::size_t made = 0;
  std::size_t peakLeaves = 0;
  double worstSelect = 0.0;
  bool capped = false;
};

/**
 * What `PlanetView::update` does in each frame, with no GPU, until the frames have nothing left to make: select, list what is wanted, ask for it (the streamer takes the first
 * 32, the coarsest and nearest), wait for those and take them, and go round again with their relief. **Each round is one frame**, so the biggest selection on the way and the
 * slowest are what a frame of the real loop would see while the tiles of a new view are made.
 */
Settled settle(planet::TileStreamer &streamer, planet::Shape const &shape, planet::SelectionCamera const &camera, planet::SelectionOptions const &options,
               std::set<planet::TileKey> &built, std::vector<planet::TileKey> &previous) {
  Settled result;
  for (; result.rounds < 600; ++result.rounds) {
    auto const begin = std::chrono::steady_clock::now();
    result.selection = planet::selectTiles(shape, camera, options, [&streamer](planet::TileKey key) { return streamer.relief(key); }, previous);
    result.worstSelect = std::max(result.worstSelect, seconds(begin) * 1000.0);
    result.peakLeaves = std::max(result.peakLeaves, result.selection.leaves.size());
    result.capped = result.capped || result.selection.stats.capped;
    previous = result.selection.leaves;
    std::vector<planet::TileKey> missing;
    for (planet::TileKey const key : planet::wantedTiles(shape, result.selection.leaves, 4, 1, camera.position)) {
      if (!built.contains(key)) {
        missing.push_back(key);
      }
    }
    if (missing.empty()) {
      break;
    }
    streamer.want(missing);
    streamer.waitIdle();
    std::vector<planet::TileBuilt> done;
    streamer.collect(done);
    for (planet::TileBuilt const &tile : done) {
      built.insert(tile.key);
      ++result.made;
    }
    if (done.empty()) {
      break; // nothing came back: do not loop for ever
    }
  }
  return result;
}

void checkDescent(Checker &check, app::Application &application, Ground const &ground, ResolvedPlanet const &config, glm::dvec3 const &direction) {
  planet::Shape const &shape = ground.shape;
  planet::StreamOptions streamOptions;
  planet::TileStreamer streamer(application.jobs(), ground.program, ground.entry, shape, streamOptions);
  planet::SelectionOptions options;
  options.pixelsPerCell = config.pixelsPerCell;
  double const fov = 1.0471976;
  double const aspect = 16.0 / 9.0;
  double const viewport = 1440.0;
  double const groundHeight = ground.shownAt(direction);
  glm::dvec3 const east = glm::normalize(glm::cross(direction, glm::dvec3(0.0, 0.0, 1.0)));

  std::set<planet::TileKey> built;
  std::vector<planet::TileKey> previous;
  struct Row {
    double clearance;
    Settled settled;
  };
  std::vector<Row> rows;
  auto const begin = std::chrono::steady_clock::now();
  std::size_t mostLeaves = 0;
  std::size_t peakLeaves = 0;
  double worstSelect = 0.0;
  bool anyCapped = false;
  bool allCovered = true;
  bool allSettled = true;
  // From orbit to two metres, the altitude halving each step. The camera looks at the planet while all of it is in view and, lower, down a little below the horizon (the most
  // that can be in view, and the worst case for the count).
  for (double clearance = 2.0e7; clearance >= 2.0; clearance *= 0.5) {
    double const radius = shape.radius + groundHeight + clearance;
    double const dip = std::acos(shape.radius / radius);
    double const pitch = std::min(1.5707963, dip + 0.35);
    glm::dvec3 const forward = east * std::cos(pitch) - direction * std::sin(pitch);
    planet::SelectionCamera const camera = cameraAt(direction, radius, forward, fov, aspect, viewport);
    Settled settled = settle(streamer, shape, camera, options, built, previous);
    planet::Cover const cover = planet::coverWithReady(settled.selection.leaves, [&built](planet::TileKey key) { return built.contains(key); });
    mostLeaves = std::max(mostLeaves, settled.selection.leaves.size());
    peakLeaves = std::max(peakLeaves, settled.peakLeaves);
    worstSelect = std::max(worstSelect, settled.worstSelect);
    anyCapped = anyCapped || settled.capped;
    allCovered = allCovered && cover.holes == 0 && cover.standIns == 0 && cover.draw.size() == settled.selection.leaves.size();
    // The selection at the fixed point is the one the tiles were made for: asking again changes nothing.
    std::vector<planet::TileKey> const again =
        planet::selectTiles(shape, camera, options, [&streamer](planet::TileKey key) { return streamer.relief(key); }, settled.selection.leaves).leaves;
    allSettled = allSettled && again == settled.selection.leaves;
    rows.push_back({clearance, std::move(settled)});
  }
  double const total = seconds(begin);
  std::size_t madeInAll = 0;
  for (Row const &row : rows) {
    logging::info(channel, "descent: {:>12.1f} m up: {:>5} leaves, {:>5} tiles made in {:>3} frames, the biggest selection on the way {:>5} leaves, the slowest {:>6.2f} ms", row.clearance,
                  row.settled.selection.leaves.size(), row.settled.made, row.settled.rounds, row.settled.peakLeaves, row.settled.worstSelect);
    madeInAll += row.settled.made;
  }
  planet::StreamStats const stats = streamer.stats();
  logging::info(channel,
                "descent: {} steps, {} tiles made in {:.2f} s (the longest tile {:.2f} ms, {:.2f} ms on average), the slowest selection {:.2f} ms, at most {} leaves at rest and {} on the way",
                rows.size(), madeInAll, total, stats.longestBuildMicroseconds / 1000.0,
                stats.built > 0 ? stats.buildMicroseconds / 1000.0 / static_cast<double>(stats.built) : 0.0, worstSelect, mostLeaves, peakLeaves);
  check(!anyCapped, "no step of the descent reached the selection's cap, on the way or at rest");
  check(mostLeaves <= 3000, std::format("the selection at rest holds at most {} leaves (the ADR estimated about 1,342; the budget is 3,000)", mostLeaves));
  check(peakLeaves <= 6000, std::format("and while the tiles of a new view are made, at most {} (the bound of a tile without samples is its ancestor's, and looser; the budget is 6,000)", peakLeaves));
  check(rows.size() >= 20 && rows.back().settled.selection.leaves.size() >= 100, "the descent went from orbit to 2 m above the ground and had tiles to draw at the end");
  check(allCovered, "with every wanted tile made, each step draws exactly its leaves: no hole and no stand-in");
  check(allSettled, "and a selection made again from the tiles' own relief is the one the tiles were made for");
  // The time is a measurement, which the line above logs (2 to 3 ms on an idle machine), and not a test: twelve copies of this check at once on a 16-thread machine saw 26 to 39 ms, so
  // a bound near the measurement fails when the machine is busy. What is checked is a selection that does not run away: its leaves are bounded above, and so is its time, by a number
  // that a busy machine does not reach.
  check(worstSelect < 500.0, std::format("the slowest selection took {:.2f} ms (under 500 ms, on the way down as well as at rest)", worstSelect));
  check(streamer.stats().inFlight == 0, "no job is left out when the descent is over");

  // A first frame: the base set alone is ready, and the leaves are stood in for by it, with no hole.
  {
    planet::SelectionCamera const camera = cameraAt(direction, shape.radius + groundHeight + 1000.0, east - direction * 0.05, fov, aspect, viewport);
    planet::Selection const selection = planet::selectTiles(shape, camera, options, {}, {});
    std::set<planet::TileKey> baseOnly;
    for (planet::TileKey const key : planet::wantedTiles(shape, {}, 0, 1, camera.position)) {
      baseOnly.insert(key);
    }
    planet::Cover const cover = planet::coverWithReady(selection.leaves, [&baseOnly](planet::TileKey key) { return baseOnly.contains(key); });
    check(cover.holes == 0 && cover.standIns > 0 && cover.draw.size() <= 30, std::format("before any tile is made the base set stands in for the whole view: {} tiles drawn, no hole", cover.draw.size()));
  }
}

/** An edit of the document through the same compile `PlanetView` does: another planet, an undo that brings the first back, and a document that does not compile. */
void checkEdit(Checker &check, assets::AssetResources<gen::GraphFile> &graphs, ResolvedPlanet const &config, Ground const &ground, glm::dvec3 const &direction) {
  resources::Ref<gen::GraphFile> const graph = graphs.acquire(config.graph);
  std::unique_ptr<edit::Document> document = edit::Document::make<gen::GraphFile>("planet.generator.json", *graph, config.graph, graph.version());
  std::vector<std::string> const outputs = {config.output};
  planet::TileKey const key = planet::keyAt(direction, 8);
  auto const tileOf = [&](gen::Program const &program) {
    return planet::sampleTile(program, program.find(config.output), ground.shape, key);
  };
  planet::TileSamples const first = tileOf(*ground.program);
  auto const node = std::ranges::find(document->get<gen::GraphFile>().nodes, "c2500", &gen::Node::name);
  check(node != document->get<gen::GraphFile>().nodes.end(), "the document has the node c2500, the height of the continents");
  if (node == document->get<gen::GraphFile>().nodes.end()) {
    return;
  }
  std::string const path = std::format("$.nodes[{}]", node - document->get<gen::GraphFile>().nodes.begin());
  edit::SetOutcome const lowered = document->set(pathOf(path + ".params[\"value\"]"), serialization::Value::real(500.0), "continents");
  check(lowered.applied && lowered.changed, std::format("an edit of the continents' height is applied{}", lowered.applied ? "" : ": " + lowered.message));
  std::expected<gen::Program, gen::Diagnostics> edited = gen::compile(document->get<gen::GraphFile>(), outputs);
  check(edited.has_value(), "and the edited document compiles");
  if (edited) {
    planet::TileSamples const second = tileOf(*edited);
    check(second.heights != first.heights, "and the tile at the ground point is another one");
  }
  document->undo();
  std::expected<gen::Program, gen::Diagnostics> undone = gen::compile(document->get<gen::GraphFile>(), outputs);
  check(undone.has_value() && tileOf(*undone).heights == first.heights, "an undo brings the first tile back, bit for bit");

  check(document->set(pathOf(path + ".op"), serialization::Value::string("f32.nothing"), "op").applied, "an edit of a node to an operation that does not exist is applied to the copy");
  std::expected<gen::Program, gen::Diagnostics> broken = gen::compile(document->get<gen::GraphFile>(), outputs);
  check(!broken.has_value() && contains(broken.error().text(), "c2500"), std::format("but it does not compile, and the compiler's words name the node: {}", broken ? "" : broken.error().text()));
  std::vector<std::string> const missingOutput = {"nothing"};
  check(!gen::compile(*graph, missingOutput).has_value(), "and an output that the document does not have does not compile either");
}


/** Spin (yielding) until `deadline`: a frame's pace in a check, where `sleep_for` of a few milliseconds is not reliable on every toolchain. */
void paceTo(std::chrono::steady_clock::time_point deadline) {
  while (std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
}

/** What a field at rest around one place holds. */
struct Resting {
  std::size_t resident = 0;
  std::size_t withFaces = 0;
  std::uint64_t bytes = 0;
  double milliseconds = 0.0;
  bool settled = false;
};

/** `PlanetView::updateChunks` without the GPU: one `ChunkField`, moved to `position` a frame at a time on the job system until it has every chunk it wants. */
Resting settleField(planet::ChunkField &field, glm::dvec3 const &position, std::uint64_t &frame) {
  Resting result;
  auto const begin = std::chrono::steady_clock::now();
  while (!field.settled() && seconds(begin) < 120.0) {
    field.update(position, frame++, jobs::Budget::microseconds(500));
    std::this_thread::yield();
  }
  result.milliseconds = seconds(begin) * 1000.0;
  result.settled = field.settled();
  for (planet::ChunkKey const key : field.resident()) {
    std::optional<planet::ChunkInfo> const info = field.info(key);
    ++result.resident;
    if (info && info->faces > 0) {
      ++result.withFaces;
      result.bytes += info->bytes;
    }
  }
  return result;
}

/**
 * The voxels near the camera (ADR 017), at the scene's two places that stand on the ground: the lattice puts the home direction at the middle of a face and the edge place is at a seam; a
 * field settles around each with chunks that have faces and a memory that fits its budget; **the tiles, lowered by the hand-over's drop, lie under every voxel top inside the ring** (the
 * thing the hand-over rests on: no tile pokes through a chunk before the chunk has faded); and a flight over the ground at 60 m/s, paced like frames, never has a wanted chunk within
 * 64 m missing, evicts what it leaves behind and holds its memory.
 */
void checkVoxels(Checker &check, app::Application &application, Ground const &ground, ResolvedPlanet const &config, World const &world) {
  if (!config.voxels) {
    check(false, "the planet scene has voxels");
    return;
  }
  ResolvedVoxels const &voxels = *config.voxels;
  planet::VoxelWorld const &voxelWorld = voxels.world;
  planet::Lattice const &lattice = voxelWorld.lattice;
  double const radius = config.shape.radius;
  logging::info(channel, "voxels: home ({:.4f}, {:.4f}, {:.4f}), lattice of {} cells a side, load radius {} m, hand-over whole to {:.1f} m and gone from {:.1f} m, tiles {} m lower", voxels.home.x,
                voxels.home.y, voxels.home.z, lattice.cells, voxels.field.loadRadius, voxels.handOver.inner, voxels.handOver.outer, voxels.handOver.drop);

  // The lattice: home at the middle of face 0, the cells there cubes.
  glm::dvec3 const home = glm::normalize(voxels.home);
  planet::Cell const middle = planet::cellAt(lattice, home * radius);
  std::int32_t const half = static_cast<std::int32_t>(lattice.cells / 2);
  check(middle.face == 0 && std::abs(middle.i - half) <= 1 && std::abs(middle.j - half) <= 1,
        std::format("the lattice puts the home direction at the middle of face 0 (cell {}, {}, {} of {})", static_cast<int>(middle.face), middle.i, middle.j, lattice.cells));
  planet::HandOver const ring = voxels.handOver;
  check(!planet::checkHandOver(ring).has_value() && ring.outer + planet::chunkDiagonal <= voxels.field.loadRadius + 1e-9 && ring.inner < ring.outer,
        std::format("the ring ({:.1f} to {:.1f} m) ends a chunk's diagonal inside the load radius, so the chunks that fade are loaded", ring.inner, ring.outer));
  check(ring.drop > 0.5 + 0.2, std::format("and the tiles go {} m down, over the half metre between a voxel's top and the surface and a slope's share of it", ring.drop));

  auto const named = [&](std::string_view name) { return std::ranges::find(world.places, name, &ResolvedPlace::name); };
  for (std::string_view const name : {"On the ground", "Across the edge"}) {
    auto const place = named(name);
    check(place != world.places.end() && place->frame == config.frame, std::format("the scene has a place \"{}\" in the planet's frame", name));
    if (place == world.places.end() || place->frame != config.frame) {
      continue;
    }
    glm::dvec3 const position = place->position;
    glm::dvec3 const direction = position / glm::length(position);
    double const above = glm::length(position) - radius - ground.shownAt(direction);
    check(above > 1.0 && above < 10.0, std::format("\"{}\" is {:.2f} m above the ground (1 to 10)", name, above));
    planet::Cell const here = planet::cellAt(lattice, position);
    glm::dvec3 const lookAt = place->lookAt;
    planet::Cell const there = planet::cellAt(lattice, lookAt);
    if (name == "Across the edge") {
      check(here.face == 0 && there.face != 0, std::format("\"{}\" stands on face 0 and looks across the cube's edge onto face {} (it stands on face {})", name, static_cast<int>(there.face), static_cast<int>(here.face)));
    } else {
      check(here.face == 0 && there.face == 0, std::format("\"{}\" is on face 0, where the cells are cubes", name));
    }

    // A field settles around the place.
    planet::ChunkField field(application.jobs(), ground.program, ground.entry, voxelWorld, voxels.field);
    std::uint64_t frame = 1;
    Resting const rest = settleField(field, position, frame);
    planet::FieldStats const stats = field.stats();
    logging::info(channel, "voxels at \"{}\": {} chunks resident ({} with faces, {:.1f} MiB) settled in {:.0f} ms, {} wanted, {} columns made", name, rest.resident, rest.withFaces,
                  static_cast<double>(rest.bytes) / (1024.0 * 1024.0), rest.milliseconds, stats.wanted, field.streamStats().builtColumns);
    check(rest.settled && stats.missing == 0 && stats.columnsInFlight == 0, std::format("a field around \"{}\" settles: every wanted chunk resident and no column out", name));
    check(rest.withFaces >= 20, std::format("and {} of its chunks have faces to draw (the surface band)", rest.withFaces));
    check(rest.bytes < voxels.field.budgetBytes / 2, std::format("and they hold {:.1f} MiB, under half of the {} MiB budget", static_cast<double>(rest.bytes) / (1024.0 * 1024.0), voxels.field.budgetBytes >> 20));
    check(field.contains(planet::chunkOf(here)), "the chunk the camera is in is resident");

    // The hand-over's rest: inside the ring the dropped tile is under every voxel top. A voxel top is the surface layer's upper face, 0.5 m above its layer's middle: radius + floor(h) + 0.5.
    math::Stream stream(0x484f56ull, static_cast<std::uint64_t>(name.size()));
    glm::dvec3 const helper = std::abs(direction.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
    glm::dvec3 const east = glm::normalize(glm::cross(direction, helper));
    glm::dvec3 const north = glm::cross(direction, east);
    double leastMargin = 1.0e30;
    double mostRise = -1.0e30;
    for (int n = 0; n < 6000; ++n) {
      double const reach = std::sqrt(stream.nextDouble()) * ring.inner;
      double const turn = stream.nextDouble() * 6.283185307179586;
      glm::dvec3 const there2 = glm::normalize(direction + (east * std::cos(turn) + north * std::sin(turn)) * (reach / radius));
      double const h = ground.shownAt(there2);
      double const top = static_cast<double>(planet::surfaceLevel(voxelWorld, static_cast<float>(h))) + 0.5;
      leastMargin = std::min(leastMargin, top - (h - ring.drop));
      mostRise = std::max(mostRise, (h - top));
    }
    logging::info(channel, "hand-over at \"{}\": over 6000 points inside {:.1f} m the lowered tile lies at least {:.3f} m under the voxel tops; a voxel top is at most {:.3f} m under the surface", name,
                  ring.inner, leastMargin, mostRise);
    check(leastMargin >= ring.drop - 0.5 - 0.25, std::format("inside the ring the tile, {} m down, is under every voxel top by at least {:.2f} m (a top is within half a metre of the surface, and a slope adds a little)", ring.drop, leastMargin));
    check(mostRise < 0.5 + 0.25, std::format("and no voxel top is more than {:.2f} m under the surface the tile has (the chunks do not sink into it)", mostRise));

    // A flight over the ground at 60 m/s, paced at 60 frames a second for three seconds: the chunks are where the camera goes.
    if (name == "On the ground") {
      glm::dvec3 const forward = glm::normalize(lookAt - position);
      glm::dvec3 const tangent = glm::normalize(forward - direction * glm::dot(forward, direction));
      constexpr double speed = 60.0;
      constexpr double step = 1.0 / 60.0;
      constexpr int frames = 180;
      std::vector<double> times;
      std::size_t worstMissingNear = 0;
      std::uint64_t peakBytes = 0;
      auto next = std::chrono::steady_clock::now();
      for (int n = 0; n < frames; ++n) {
        next += std::chrono::microseconds(16667);
        glm::dvec3 const d = glm::normalize(direction + tangent * (speed * step * n / radius));
        glm::dvec3 const camera = d * (radius + ground.shownAt(d) + above);
        auto const begin = std::chrono::steady_clock::now();
        field.update(camera, frame++, jobs::Budget::microseconds(500));
        times.push_back(seconds(begin) * 1000.0);
        std::size_t missingNear = 0;
        for (planet::ChunkKey const key : field.wanted()) {
          if (!field.contains(key) && glm::length(field.chunkCentre(key) - camera) < 64.0) {
            ++missingNear;
          }
        }
        worstMissingNear = std::max(worstMissingNear, missingNear);
        peakBytes = std::max(peakBytes, field.stats().residentBytes);
        paceTo(next);
      }
      std::ranges::sort(times);
      planet::FieldStats const after = field.stats();
      logging::info(channel, "a flight at {} m/s for {:.0f} s ({:.0f} m): update p50 {:.3f} ms, p99 {:.3f} ms, max {:.3f} ms; most chunks missing within 64 m: {}; evicted {} by distance, {} by budget; peak {:.1f} MiB",
                    speed, frames * step, speed * step * frames, times[times.size() / 2], times[times.size() * 99 / 100], times.back(), worstMissingNear, after.evictedByDistance,
                    after.evictedByBudget, static_cast<double>(peakBytes) / (1024.0 * 1024.0));
      check(worstMissingNear == 0, std::format("in a flight at {} m/s no chunk within 64 m of the camera is ever missing ({} at worst)", speed, worstMissingNear));
      check(after.evictedByDistance > 0, std::format("the chunks that were left behind are let go ({} by distance)", after.evictedByDistance));
      check(peakBytes < voxels.field.budgetBytes, std::format("and the memory stays under the budget (peak {:.1f} MiB)", static_cast<double>(peakBytes) / (1024.0 * 1024.0)));
      check(times.back() < 500.0, std::format("and no frame's update took half a second ({:.2f} ms at most: a measurement on a quiet machine, a bound that a busy one does not reach)", times.back()));
    }
  }
}


/**
 * The voxels' level of a column under the edits: the highest solid layer, scanned down from above the highest an edit could have built (the base's rule for a cell no edit holds, the edit's block
 * for one that has it). A voxel's top is half a metre above that layer's middle.
 */
std::int32_t voxelLevel(planet::VoxelWorld const &world, planet::EditSnapshot const &snapshot, std::int32_t surface, std::uint8_t face, std::int32_t i, std::int32_t j) {
  auto const solid = [](planet::Block block) { return block != planet::blocks::air && block != planet::blocks::water; };
  for (std::int32_t k = surface + planet::maxTowerHeight; k >= surface - 2 * planet::maxToolRadius; --k) {
    std::optional<planet::Block> const edited = snapshot.at(planet::Cell{face, i, j, k});
    planet::Block const block = edited ? *edited : planet::blockAt(world, surface, k);
    if (solid(block)) {
      return k;
    }
  }
  return surface - 2 * planet::maxToolRadius;
}

/**
 * Edits (Docs/adr/018-edits-overlay-and-far-summary.md), at the place that stands on the ground, as `PlanetView::editsChanged` does them without the GPU: a crater and a tower are made by the console's
 * tools and put in the overlay; **a field that was told about them settles on exactly the chunks (kinds, faces, bytes) that a field made after them has**, with more faces than before; the far summary has
 * what the tools dug and built (the crater's columns, the tower's nine); tiles made with it carry the revision and a sink that is at least the deepest dig, and a tile no block reaches is the tile of
 * before; and **the hand-over's rest still holds with the edits: inside the ring the tile lowered by the drop and its sink lies under every voxel top of the edited ground**, which fails without the sink
 * (the control).
 */
void checkEdits(Checker &check, app::Application &application, Ground const &ground, ResolvedPlanet const &config, World const &world) {
  if (!config.voxels) {
    check(false, "the planet scene has voxels, so it can be edited");
    return;
  }
  ResolvedVoxels const &voxels = *config.voxels;
  planet::VoxelWorld const &voxelWorld = voxels.world;
  planet::Lattice const &lattice = voxelWorld.lattice;
  auto const place = std::ranges::find(world.places, "On the ground", &ResolvedPlace::name);
  if (place == world.places.end()) {
    check(false, "the scene has a place \"On the ground\"");
    return;
  }
  glm::dvec3 const position = place->position;
  planet::Cell const here = planet::cellAt(lattice, position);
  planet::HandOver const ring = voxels.handOver;
  constexpr std::int32_t craterRadius = 8;
  constexpr std::int32_t towerHalf = 1;
  constexpr std::int32_t towerHeight = 9;
  planet::Cell const craterAt{here.face, here.i + 18, here.j + 4, 0};
  planet::Cell const towerAt{here.face, here.i - 14, here.j - 6, 0};

  std::expected<std::vector<planet::CellEdit>, std::string> const crater = planet::craterEdits(*ground.program, ground.entry, voxelWorld, craterAt, craterRadius);
  std::expected<std::vector<planet::CellEdit>, std::string> const tower = planet::towerEdits(*ground.program, ground.entry, voxelWorld, towerAt, towerHalf, towerHeight);
  check(crater.has_value() && tower.has_value(),
        std::format("the console's tools make a crater of radius {} and a tower {} high at the home colony{}{}", craterRadius, towerHeight, crater ? "" : ": " + crater.error(), tower ? "" : ": " + tower.error()));
  if (!crater || !tower) {
    return;
  }
  planet::EditOverlay overlay(lattice);
  std::expected<planet::EditChange, std::string> const first = overlay.setMany(*crater);
  std::expected<planet::EditChange, std::string> const second = overlay.setMany(*tower);
  check(first.has_value() && second.has_value() && first->cells == crater->size() && second->cells == tower->size() && overlay.revision() == 2,
        std::format("the overlay takes both in two revisions: {} cells dug and {} built", crater->size(), tower->size()));
  if (!first || !second) {
    return;
  }
  std::shared_ptr<planet::EditSnapshot const> const snapshot = overlay.snapshot();
  std::vector<planet::ChunkKey> changedChunks = first->chunks;
  changedChunks.insert(changedChunks.end(), second->chunks.begin(), second->chunks.end());
  std::vector<planet::ColumnKey> changedColumns = first->columns;
  changedColumns.insert(changedColumns.end(), second->columns.begin(), second->columns.end());

  // The field: settled before, told, settled after; against a field made after the edits.
  planet::ChunkField field(application.jobs(), ground.program, ground.entry, voxelWorld, voxels.field);
  std::uint64_t frame = 1;
  Resting const before = settleField(field, position, frame);
  std::uint64_t facesBefore = 0;
  for (planet::ChunkKey const key : field.resident()) {
    facesBefore += field.info(key)->faces;
  }
  auto const told = std::chrono::steady_clock::now();
  field.edited(snapshot, changedChunks);
  Resting const after = settleField(field, position, frame);
  double const resettleMs = seconds(told) * 1000.0;
  std::uint64_t facesAfter = 0;
  std::size_t staleLeft = 0;
  for (planet::ChunkKey const key : field.resident()) {
    std::optional<planet::ChunkInfo> const info = field.info(key);
    facesAfter += info->faces;
    staleLeft += info->stale ? 1 : 0;
  }
  planet::ChunkField fresh(application.jobs(), ground.program, ground.entry, voxelWorld, voxels.field);
  fresh.edited(snapshot, {});
  Resting const made = settleField(fresh, position, frame);
  bool same = field.resident() == fresh.resident();
  std::size_t differing = 0;
  for (planet::ChunkKey const key : field.resident()) {
    std::optional<planet::ChunkInfo> const a = field.info(key);
    std::optional<planet::ChunkInfo> const b = fresh.info(key);
    if (!b || a->kind != b->kind || a->faces != b->faces || a->bytes != b->bytes) {
      ++differing;
      same = false;
    }
  }
  logging::info(channel, "edits: the field settled before in {:.0f} ms ({} chunks, {} faces), told of {} chunks it settled again in {:.0f} ms ({} faces), one made after the edits in {:.0f} ms; {} differ",
                before.milliseconds, before.resident, facesBefore, changedChunks.size(), resettleMs, facesAfter, made.milliseconds, differing);
  check(before.settled && after.settled && made.settled, "a field settles before the edits, after being told of them, and when made after them");
  check(same && differing == 0, "the field that was told of the edits has exactly the chunks (kinds, faces and bytes) of the one made after them");
  check(staleLeft == 0 && field.stats().stale == 0, "and no chunk is still marked stale once it has settled");
  check(facesAfter > facesBefore, std::format("the crater and the tower add faces to draw ({} to {})", facesBefore, facesAfter));

  // The far summary: what the tools dug and built.
  jobs::JobSystem &jobs = application.jobs();
  planet::EditSummaryTable table(ground.program, ground.entry, voxelWorld);
  auto const summaryBegin = std::chrono::steady_clock::now();
  std::shared_ptr<planet::EditSummary const> const summary = table.update(jobs, *snapshot, changedColumns);
  double const summaryMs = seconds(summaryBegin) * 1000.0;
  double dug = 0.0;
  double built = 0.0;
  float deepest = 0.0f;
  for (planet::EditSummary::Entry const &entry : summary->entries()) {
    dug += static_cast<double>(entry.summary.dug) * 64.0;
    built += static_cast<double>(entry.summary.built) * 64.0;
    deepest = std::max(deepest, entry.summary.deepest);
  }
  std::size_t discColumns = 0;
  for (std::int32_t dj = -craterRadius; dj <= craterRadius; ++dj) {
    for (std::int32_t di = -craterRadius; di <= craterRadius; ++di) {
      discColumns += (di * di + dj * dj <= craterRadius * craterRadius) ? 1 : 0;
    }
  }
  logging::info(channel, "edits: the far summary has {} blocks ({} columns changed, made in {:.2f} ms): {:.0f} columns dug (the disc has {}), {:.0f} built, deepest dig {} m", summary->size(),
                changedColumns.size(), summaryMs, dug, discColumns, built, deepest);
  check(summary->revision() == snapshot->revision() && !summary->empty(), "the far summary is of the overlay's revision and is not empty");
  check(std::abs(dug - static_cast<double>(discColumns)) < 1.0e-3 && std::abs(built - 9.0) < 1.0e-3 && deepest == static_cast<float>(craterRadius + 1),
        std::format("it holds the {} columns the crater dug, the tower's 9 and the deepest dig ({} m)", discColumns, craterRadius + 1));

  // The tiles of the crater at every level the scene draws, made with the summary on the jobs.
  planet::TileStreamer streamer(jobs, ground.program, ground.entry, config.shape);
  streamer.setSummary(summary, {});
  glm::dvec3 const craterDirection = glm::normalize(planet::cellCentre(lattice, planet::Cell{craterAt.face, craterAt.i, craterAt.j, 0}));
  std::vector<planet::TileKey> keys;
  for (unsigned level = 12; level <= config.shape.finestLevel; level += 2) {
    keys.push_back(planet::keyAt(craterDirection, level));
  }
  planet::TileKey const farKey = planet::keyAt(glm::normalize(glm::dvec3(0.3, -0.8, 0.5)), config.shape.finestLevel);
  keys.push_back(farKey);
  streamer.want(keys);
  std::vector<planet::TileBuilt> tiles;
  auto const tilesBegin = std::chrono::steady_clock::now();
  while (tiles.size() < keys.size() && seconds(tilesBegin) < 60.0) {
    streamer.collect(tiles);
    std::this_thread::yield();
  }
  check(tiles.size() == keys.size(), std::format("the streamer makes the {} tiles of the crater at every second level and a far one with the summary", keys.size()));
  float leastSink = 1.0e30f;
  for (planet::TileBuilt const &tile : tiles) {
    check(tile.editRevision == summary->revision(), std::format("tile {} was made with the summary of revision {}", planet::describe(tile.key), tile.editRevision));
    if (tile.key == farKey) {
      check(tile.sink == 0.0f, "the far tile that no block reaches sinks nothing");
    } else {
      leastSink = std::min(leastSink, tile.sink);
    }
  }
  check(leastSink >= static_cast<float>(craterRadius + 1) - 1.0e-4f, std::format("every tile over the crater sinks at least the deepest dig, {} m (the least is {:.3f} m)", craterRadius + 1, leastSink));

  // From far out (ADR 019): the crater and the tower are a mark that survives distance. The smooth kernel alone makes a mark that falls away with the tile's coarseness (a mean); the marker holds it.
  {
    planet::SplatOptions const noMarker{false};
    for (unsigned const level : {4u, 8u, 12u}) {
      planet::TileKey const key = planet::keyAt(craterDirection, level);
      std::optional<planet::TileEdits> const with = planet::splatSummary(config.shape, key, *summary);
      std::optional<planet::TileEdits> const without = planet::splatSummary(config.shape, key, *summary, noMarker);
      float peakWith = 0.0f;
      float peakWithout = 0.0f;
      for (float const mark : with ? std::span<float const>(with->mark) : std::span<float const>()) {
        peakWith = std::max(peakWith, std::abs(mark));
      }
      for (float const mark : without ? std::span<float const>(without->mark) : std::span<float const>()) {
        peakWithout = std::max(peakWithout, std::abs(mark));
      }
      check(with.has_value() && peakWith >= 0.9f, std::format("the crater is a mark of {:.2f} on the level-{} tile over it", peakWith, level));
      check(peakWithout < 0.5f, std::format("without the marker it would be {:.4f} there: a mean has fallen away", peakWithout));
    }
  }

  // The hand-over's rest with the edits: the finest tile, lowered by the drop and its sink, is under every voxel top of the edited ground within the ring.
  planet::TileKey const finest = planet::keyAt(craterDirection, config.shape.finestLevel);
  memory::Arena arena;
  planet::TileSamples samples = planet::sampleTile(*ground.program, ground.entry, config.shape, finest, arena);
  std::optional<planet::TileEdits> const edits = planet::splatSummary(config.shape, finest, *summary);
  check(edits.has_value(), "the summary reaches the finest tile over the crater");
  if (!edits) {
    return;
  }
  planet::applyTileEdits(samples, *edits);
  std::map<planet::ColumnKey, std::vector<float>> surfaces;
  auto const surfaceOf = [&](std::uint8_t face, std::int32_t i, std::int32_t j) {
    planet::ColumnKey const column{face, math::floorDiv<std::int32_t>(i, 32), math::floorDiv<std::int32_t>(j, 32)};
    auto at = surfaces.find(column);
    if (at == surfaces.end()) {
      std::vector<float> heights(planet::surfaceCount);
      planet::sampleSurface(*ground.program, ground.entry, voxelWorld, planet::ChunkKey{column.face, column.ci, column.cj, 0}, heights);
      at = surfaces.emplace(column, std::move(heights)).first;
    }
    auto const pi = static_cast<std::size_t>(math::floorMod<std::int32_t>(i, 32) + 1);
    auto const pj = static_cast<std::size_t>(math::floorMod<std::int32_t>(j, 32) + 1);
    return planet::surfaceLevel(voxelWorld, at->second[pj * planet::paddedCells + pi]);
  };
  // The place is over the ground, not on the reference sphere: distances inside the ring are taken between the directions' points on the reference sphere.
  glm::dvec3 const placeOnSphere = glm::normalize(position) * config.shape.radius;
  std::size_t looked = 0;
  std::size_t withSinkOver = 0;
  std::size_t withoutSinkOver = 0;
  double worstWithSink = -1.0e30;
  for (std::int32_t b = 0; b <= static_cast<std::int32_t>(config.shape.cells); ++b) {
    for (std::int32_t a = 0; a <= static_cast<std::int32_t>(config.shape.cells); ++a) {
      glm::dvec3 const d = planet::sampleDirection(finest, a, b, config.shape.cells);
      if (glm::length(d * config.shape.radius - placeOnSphere) > ring.inner) {
        continue;
      }
      planet::Cell const cell = planet::cellAt(lattice, d * config.shape.radius);
      if (cell.face != here.face) {
        continue;
      }
      std::int32_t const level = voxelLevel(voxelWorld, *snapshot, surfaceOf(cell.face, cell.i, cell.j), cell.face, cell.i, cell.j);
      double const top = static_cast<double>(level) + 0.5;
      double const shown = static_cast<double>(planet::shownHeight(config.shape, samples.at(a, b)));
      ++looked;
      double const lowered = shown - ring.drop - static_cast<double>(edits->sink);
      worstWithSink = std::max(worstWithSink, lowered - top);
      withSinkOver += lowered > top + 0.25 ? 1 : 0;
      withoutSinkOver += (shown - ring.drop) > top + 0.25 ? 1 : 0;
    }
  }
  logging::info(channel, "edits: hand-over over the edited ground: {} samples of the finest tile inside the ring, the tile lowered by {} m and its sink {:.2f} m is over a voxel top at {} (worst {:+.3f} m); without the sink at {}",
                looked, ring.drop, edits->sink, withSinkOver, worstWithSink, withoutSinkOver);
  check(looked >= 100, std::format("{} samples of the finest tile are inside the ring and on the face", looked));
  check(withSinkOver == 0, std::format("inside the ring the tile, lowered by the drop and its sink, is under every voxel top of the edited ground ({} samples over, worst {:+.3f} m)", withSinkOver, worstWithSink));
  check(withoutSinkOver > 0, std::format("and without the sink it would not be ({} samples over): the check can fail", withoutSinkOver));
}

/** The camera's speed follows the distance to the ground, and a flight from 1 AU out to the ground gets there, through the frames, slowing by itself. */
void checkFlight(Checker &check, SceneFile const &file, Ground const &ground, glm::dvec3 const &direction) {
  SceneState state;
  state.setHeightProbe([&ground](glm::dvec3 const &d) { return ground.shownAt(d); });
  if (std::expected<void, std::string> const applied = state.apply(file); !applied) {
    check(false, "the scene applies with a probe: " + applied.error());
    return;
  }
  World const &world = state.world();
  auto const place = std::ranges::find(world.places, "1 AU out", &ResolvedPlace::name);
  check(place != world.places.end(), "the planet scene has a place \"1 AU out\" to fly from");
  if (place == world.places.end() || !world.planet) {
    return;
  }

  // At every place: above the ground, with a speed that is the law's.
  for (std::size_t i = 0; i < world.places.size(); ++i) {
    state.goTo(i);
    double const clearance = state.distanceToPlanet();
    logging::info(channel, "place {} \"{}\": frame {}, {:.6g} m above the ground, speed {:.6g} m/s, {}", i + 1, world.places[i].name, state.frameName(), clearance, state.speed(),
                  state.nearestIsPlanet() ? "the ground is nearest" : "an object is nearest");
    check(std::isfinite(state.speed()) && state.speed() >= SceneState::minSpeed, std::format("place {} has a finite speed", i + 1));
    if (world.places[i].frame == world.planet->frame) {
      bool const onTheGround = world.places[i].name == "On the ground" || world.places[i].name == "Across the edge";
      check(clearance >= (onTheGround ? 1.0 : 20.0), std::format("place {} (\"{}\") is above the ground: {:.1f} m", i + 1, world.places[i].name, clearance));
      check(state.nearestIsPlanet() || i == 0, std::format("and the ground is what its speed follows{}", state.nearestIsPlanet() ? "" : " (not so)"));
      if (state.nearestIsPlanet()) {
        check(std::abs(state.nearestDistance() - clearance) < 1e-6, "with the distance to it");
      }
    }
  }
  auto const named = [&](std::string_view name) { return std::ranges::find(world.places, name, &ResolvedPlace::name); };
  if (auto const ground3 = named("3 km up"); ground3 != world.places.end()) {
    state.goTo(static_cast<std::size_t>(ground3 - world.places.begin()));
    double const clearance = state.distanceToPlanet();
    check(clearance > 1000.0 && clearance < 6000.0, std::format("\"3 km up\" is {:.0f} m above the ground", clearance));
  }
  if (auto const low = named("Above the ground"); low != world.places.end()) {
    state.goTo(static_cast<std::size_t>(low - world.places.begin()));
    double const clearance = state.distanceToPlanet();
    check(clearance >= 20.0 && clearance <= 300.0, std::format("\"Above the ground\" is {:.0f} m above it (20 to 300)", clearance));
    check(state.speed() < 400.0, std::format("and the camera there moves at {:.1f} m/s, not at the pace of orbit", state.speed()));
  }

  // The flight: from 1 AU, always toward the ground point, forward at the law's speed.
  state.goTo(static_cast<std::size_t>(place - world.places.begin()));
  glm::dvec3 const target = direction * (ground.shape.radius + ground.shownAt(direction));
  std::vector<std::string> frames{state.frameName()};
  double fastest = 0.0;
  bool arrived = false;
  std::size_t steps = 0;
  constexpr std::size_t limit = 60'000;
  constexpr double dt = 1.0 / 60.0;
  for (; steps < limit; ++steps) {
    state.lookAt(state.tree().transform(state.locals(), target, world.planet->frame, state.camera().frame));
    Controls controls;
    controls.move.z = 1.0;
    state.step(controls, dt);
    fastest = std::max(fastest, state.speed());
    if (frames.back() != state.frameName()) {
      frames.push_back(state.frameName());
    }
    if (state.distanceToPlanet() < 30.0) {
      arrived = true;
      break;
    }
  }
  std::string path;
  for (std::string const &name : frames) {
    path += (path.empty() ? "" : " -> ") + name;
  }
  logging::info(channel, "the flight: {} in {} steps ({:.1f} s), fastest {:.4g} m/s, {} handovers, through {}, {:.1f} m above the ground at the end, speed {:.3f} m/s",
                arrived ? "arrived" : "did not arrive", steps, static_cast<double>(steps) * dt, fastest, state.handovers(), path, state.distanceToPlanet(), state.speed());
  check(arrived, std::format("a flight from 1 AU out gets within 30 m of the ground in under {} s", static_cast<int>(limit * dt)));
  check(frames.front() == "sol" && frames.back() == "earth.body" && state.handovers() <= 4,
        "it is handed from the star to the planet (and, if the moon is near its line, past the moon and back), ending in the planet's frame");
  check(fastest > 1.0e8, "it was fast far out");
  check(state.speed() < 100.0 && state.nearestIsPlanet(), "and slow near the ground, which is what its speed followed");
}

} // namespace

int runPlanetCheck(app::Application &application, std::string const &scenePath) {
  Checker check;
  logging::info(channel, "---- the planet scene {} ----", scenePath);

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
  if (!world.planet || !file->planet) {
    logging::error(channel, "FAILED: the scene {} has no planet entry", scenePath);
    return 1;
  }
  ResolvedPlanet const &config = *world.planet;
  logging::info(channel, "{}: {} frames, {} objects, {} places; planet {} ({}) in frame {}, radius {} m, {} cells, level {}, {} px a cell", scenePath, state.tree().size(),
                world.objects.size(), world.places.size(), config.graph, config.output, world.frames.names[config.frame], config.shape.radius, config.shape.cells,
                config.shape.finestLevel, config.pixelsPerCell);
  check(world.frames.names[config.frame] == "earth.body", "the planet is in the body frame that turns with it");
  check(std::ranges::none_of(world.objects, [](ResolvedObject const &object) { return object.name == "planet"; }), "the scene has no cube for the planet: the far terrain is the planet");

  // The entry's defaults are the file's, so that ticking the box in the Inspector gives a planet that works.
  check(samePlanetEntry(*file->planet, ScenePlanet{}), "the scene's planet entry is the entry's defaults, field by field");
  checkTicked(check, *file);
  checkRefusals(check, *file);
  checkAir(check, state);
  checkStars(check, *file);

  // The generator document and the picture of the colours go through the importers.
  assets::AssetResources<gen::GraphFile> graphs(application.assets(), application.bus(), assets::typedJsonDecoder<gen::GraphFile>());
  resources::Ref<gen::GraphFile> const graph = graphs.acquire(config.graph);
  check(graph.isReady(), std::format("the generator {} imports{}", config.graph, graph.isReady() ? "" : ": " + graph.error()));
  assets::AssetResources<textures::TextureBinary> pictures(application.assets(), application.bus(), textures::textureDecoder());
  resources::Ref<textures::TextureBinary> const ramp = pictures.acquire(config.ramp);
  check(ramp.isReady() && ramp->width == 256 && ramp->height == 3 && ramp->mips == 1,
        std::format("the ramp {} imports as a picture of 256 x 3 with no mips (the rows are the colours as made, dug and built: a mip would blend them){}", config.ramp, ramp.isReady() ? "" : ": " + ramp.error()));
  if (!graph.isReady()) {
    return 1;
  }
  std::vector<std::string> const outputs = {config.output};
  std::expected<gen::Program, gen::Diagnostics> compiled = gen::compile(*graph, outputs);
  check(compiled.has_value(), std::format("the generator compiles for the output {}{}", config.output, compiled ? "" : ": " + compiled.error().text()));
  if (!compiled) {
    return 1;
  }
  Ground ground;
  ground.program = std::make_shared<gen::Program const>(std::move(*compiled));
  ground.entry = ground.program->find(config.output);
  ground.shape = config.shape;
  check(ground.entry < ground.program->entries.size(), "and the output is one of the program's entries");

  checkDeclared(check, ground);

  // The point the camera comes down on: the "Above the ground" place's.
  glm::dvec3 direction{0.0, 0.0, 1.0};
  if (auto const low = std::ranges::find(world.places, "Above the ground", &ResolvedPlace::name); low != world.places.end()) {
    direction = low->position / glm::length(low->position);
  }
  logging::info(channel, "the point of the descent: ({:.4f}, {:.4f}, {:.4f}), ground {:.1f} m above the radius", direction.x, direction.y, direction.z, ground.shownAt(direction));

  checkDescent(check, application, ground, config, direction);
  checkEdit(check, graphs, config, ground, direction);
  checkFlight(check, *file, ground, direction);
  checkVoxels(check, application, ground, config, world);
  checkEdits(check, application, ground, config, world);

  logging::info(channel, "{}", check.problems == 0 ? "all planet checks passed" : std::format("{} planet checks failed", check.problems));
  return check.problems == 0 ? 0 : 1;
}

} // namespace game
