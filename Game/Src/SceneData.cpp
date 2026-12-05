#include "SceneData.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <span>
#include <string_view>

#include "SceneBodies.hpp"
#include "Stars/BodyLight.hpp"
#include "Universe/Clock.hpp"
#include "Universe/Pose.hpp"

namespace game {

namespace {

constexpr double degrees = 3.14159265358979323846 / 180.0;

bool finite(glm::dvec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(glm::vec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

std::string where(char const *array, std::size_t index, std::string const &name) { return std::format("$.{}[{}] (\"{}\")", array, index, name); }

/**
 * `buildFrames` names an entry by its place in the list it was given, and the scene's own frames come after the system's: an error about entry `n` is about the scene's frame `n - offset`
 * (or, for an entry of the system's own, said so, which only a clash of names could cause, and that is reported on the later entry, the scene's).
 */
std::string rebasedFramePath(std::string message, std::size_t offset) {
  constexpr std::string_view prefix = "$.frames[";
  if (offset == 0 || !message.starts_with(prefix)) {
    return message;
  }
  std::size_t end = prefix.size();
  std::size_t index = 0;
  while (end < message.size() && message[end] >= '0' && message[end] <= '9' && index < (std::size_t{1} << 40)) {
    index = index * 10 + static_cast<std::size_t>(message[end] - '0');
    ++end;
  }
  if (end == prefix.size() || end >= message.size() || message[end] != ']') {
    return message;
  }
  if (index < offset) {
    return std::format("the system's frame {}: {}", index, message);
  }
  return std::format("{}{}{}", prefix, index - offset, message.substr(end));
}

/** The camera's place for looking at a body: four radii out on the star's side and 40 degrees round from it (a gibbous phase), a little above the plane, looking at the centre. */
ResolvedPlace placeForBody(universe::FrameTree const &tree, std::span<universe::Pose const> locals, universe::FrameId root, universe::FrameId frame, universe::BodyInfo const &body) {
  glm::dvec3 toStar = tree.transform(locals, glm::dvec3(0.0), root, frame);
  double const length = std::sqrt(toStar.x * toStar.x + toStar.y * toStar.y + toStar.z * toStar.z);
  toStar = length > 0.0 ? toStar / length : glm::dvec3(0.0, -1.0, 0.0);
  glm::dvec3 const planeNormal{0.0, 0.0, 1.0};
  glm::dvec3 side = glm::dvec3(planeNormal.y * toStar.z - planeNormal.z * toStar.y, planeNormal.z * toStar.x - planeNormal.x * toStar.z, planeNormal.x * toStar.y - planeNormal.y * toStar.x);
  double const sideLength = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
  side = sideLength > 1e-9 ? side / sideLength : glm::dvec3(1.0, 0.0, 0.0);
  constexpr double turn = 40.0 * degrees;
  glm::dvec3 const view = toStar * std::cos(turn) + side * std::sin(turn);
  ResolvedPlace place;
  place.name = body.name;
  place.frame = frame;
  place.position = (view * 4.0 + planeNormal * 0.8) * body.radius;
  place.lookAt = glm::dvec3(0.0);
  return place;
}

} // namespace

std::expected<World, std::string> buildWorld(SceneFile const &file, universe::SystemFile const *systemFile) {
  World world;
  if (!file.system.empty()) {
    if (systemFile == nullptr) {
      return std::unexpected(std::format("$.system is \"{}\", a document that is not available", file.system));
    }
    std::expected<universe::BuiltSystem, std::string> built = universe::buildSystem(*systemFile);
    if (!built) {
      return std::unexpected(std::format("the system {}: {}", file.system, built.error()));
    }
    world.system = std::move(*built);
  }
  // The system's frames come first, so that a frame of the scene may have one for its parent.
  std::vector<universe::FrameEntry> entries;
  std::size_t const systemFrames = world.system ? world.system->frames.size() : 0;
  if (world.system) {
    entries = world.system->frames;
  }
  entries.insert(entries.end(), file.frames.begin(), file.frames.end());
  std::expected<universe::BuiltFrames, std::string> frames = universe::buildFrames(entries);
  if (!frames) {
    return std::unexpected(rebasedFramePath(std::move(frames.error()), systemFrames));
  }
  world.frames = std::move(*frames);

  if (!file.sun.empty()) {
    world.sun = world.frames.find(file.sun);
    if (!world.sun) {
      return std::unexpected(std::format("$.sun is \"{}\", which is not the name of a frame", file.sun));
    }
  } else if (world.system) {
    // No sun named: the system's star is the light.
    world.sun = world.frames.find(world.system->bodies.front().orbitFrame);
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

  world.fileObjects = world.objects.size();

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
  world.filePlaces = world.places.size();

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

  if (file.planet) {
    ScenePlanet const &planet = *file.planet;
    auto const fail = [&](std::string_view field, std::string const &what) { return std::unexpected(std::format("$.planet.{} {}", field, what)); };
    if (planet.graph.empty()) {
      return fail("graph", "is empty: a planet needs a generator document");
    }
    if (planet.output.empty()) {
      return fail("output", "is empty: name the output of the document that is the height");
    }
    // With a body (ADR 022) the frame, the radius and the air are the body's, and the entry's own are not read.
    std::string frameName = planet.frame;
    double radius = planet.radius;
    std::optional<atmosphere::AtmosphereDesc> air = planet.atmosphere;
    std::optional<std::size_t> drawnBody;
    if (!planet.body.empty()) {
      if (!world.system) {
        return fail("body", std::format("is \"{}\", but the scene has no `system` to take a body from", planet.body));
      }
      universe::BodyInfo const *const body = world.system->find(planet.body);
      if (body == nullptr) {
        return fail("body", std::format("is \"{}\", which is not a body of the system {}", planet.body, file.system));
      }
      if (body->kind == universe::BodyKind::Star) {
        return fail("body", std::format("is \"{}\", a star: it has no ground to draw tiles of", planet.body));
      }
      if (body->bodyFrame.empty()) {
        return fail("body", std::format("is \"{}\", which has no `rotation` and so no body frame for the tiles to turn with", planet.body));
      }
      drawnBody = static_cast<std::size_t>(body - world.system->bodies.data());
      frameName = body->bodyFrame;
      radius = body->radius;
      air = body->atmosphere;
    }
    std::optional<universe::FrameId> const frame = world.frames.find(frameName);
    if (!frame) {
      return fail("frame", std::format("is \"{}\", which is not the name of a frame{}", frameName, frameName.empty() ? ": name the frame the planet turns with" : ""));
    }
    if (!finite(planet.tint)) {
      return fail("tint", "has a number that is not finite");
    }
    if (!std::isfinite(planet.pixelsPerCell) || planet.pixelsPerCell < 1.0 || planet.pixelsPerCell > 64.0) {
      return fail("pixelsPerCell", std::format("is {}, not from 1 to 64", planet.pixelsPerCell));
    }
    if (planet.tileMemoryMb < 16 || planet.tileMemoryMb > 16384) {
      return fail("tileMemoryMb", std::format("is {}, not from 16 to 16384", planet.tileMemoryMb));
    }
    ResolvedPlanet resolved;
    resolved.graph = planet.graph;
    resolved.output = planet.output;
    resolved.ramp = planet.ramp;
    resolved.frame = *frame;
    resolved.shape.radius = radius;
    resolved.shape.seaLevel = planet.seaLevel;
    resolved.shape.hasSea = planet.hasSea;
    resolved.shape.lowestHeight = planet.lowestHeight;
    resolved.shape.highestHeight = planet.highestHeight;
    resolved.shape.steepestSlope = planet.steepestSlope;
    resolved.shape.seed = planet.seed;
    resolved.shape.cells = planet.cells;
    resolved.shape.finestLevel = planet.finestLevel;
    resolved.pixelsPerCell = planet.pixelsPerCell;
    resolved.tileBudgetBytes = std::uint64_t{planet.tileMemoryMb} << 20;
    resolved.tint = glm::vec4(planet.tint, 1.0f);
    resolved.body = drawnBody;
    if (std::optional<std::string> const problem = planet::checkShape(resolved.shape)) {
      return fail("radius", std::format("and the numbers beside it are not a planet: {}", *problem));
    }
    if (planet.voxels) {
      SceneVoxels const &voxels = *planet.voxels;
      auto const failVoxels = [&](std::string_view field, std::string const &what) { return std::unexpected(std::format("$.planet.voxels.{} {}", field, what)); };
      if (!finite(voxels.home) || glm::dot(voxels.home, voxels.home) == 0.0 || !std::isfinite(glm::dot(voxels.home, voxels.home))) {
        return failVoxels("home", "is not a direction: it needs three finite numbers that are not all zero (a position on the planet will do)");
      }
      if (!std::isfinite(voxels.loadRadius) || voxels.loadRadius < planet::chunkDiagonal || voxels.loadRadius > 1024.0) {
        return failVoxels("loadRadius", std::format("is {}, not from {} to 1024 m", voxels.loadRadius, planet::chunkDiagonal));
      }
      if (voxels.memoryMb < 16 || voxels.memoryMb > 16384) {
        return failVoxels("memoryMb", std::format("is {}, not from 16 to 16384", voxels.memoryMb));
      }
      ResolvedVoxels chunks;
      chunks.home = voxels.home;
      chunks.world.shape = resolved.shape;
      chunks.world.lattice = planet::makeLattice(resolved.shape.radius, planet::turnHomeToFaceCentre(voxels.home));
      chunks.field.loadRadius = voxels.loadRadius;
      chunks.field.budgetBytes = std::uint64_t{voxels.memoryMb} << 20;
      chunks.handOver = planet::handOverForLoadRadius(voxels.loadRadius, voxels.handOverDrop);
      if (std::optional<std::string> const problem = planet::checkHandOver(chunks.handOver)) {
        return failVoxels("handOverDrop", std::format("is {}: {}", voxels.handOverDrop, *problem));
      }
      if (std::optional<std::string> const problem = planet::checkFieldOptions(chunks.field)) {
        return failVoxels("loadRadius", std::format("and the options beside it are refused: {}", *problem));
      }
      if (std::optional<std::string> const problem = planet::checkVoxelWorld(chunks.world)) {
        return failVoxels("home", std::format("and the planet make no lattice of voxels: {}", *problem));
      }
      resolved.voxels = std::move(chunks);
    }
    if (air) {
      if (std::optional<std::string> const problem = atmosphere::checkAtmosphere(*air, resolved.shape.radius)) {
        return fail(planet.body.empty() ? "atmosphere" : "body", std::format("{}is not usable: {}", planet.body.empty() ? "" : "has an air that ", *problem));
      }
      resolved.atmosphere = *air;
    }
    world.planet = std::move(resolved);
  }

  if (file.stars) {
    SceneStars const &sky = *file.stars;
    auto const fail = [&](std::string_view field, std::string const &what) { return std::unexpected(std::format("$.stars.{} {}", field, what)); };
    if (!sky.catalogue.empty() && !sky.catalogue.ends_with(".stars.csv")) {
      return fail("catalogue", std::format("is \"{}\", which is not a .stars.csv file (leave it empty for the made sky)", sky.catalogue));
    }
    if (!std::isfinite(sky.limitingMagnitude) || sky.limitingMagnitude < stars::minMagnitude || sky.limitingMagnitude > stars::maxMagnitude) {
      return fail("limitingMagnitude", std::format("is {}, not from {} to {}", sky.limitingMagnitude, stars::minMagnitude, stars::maxMagnitude));
    }
    if (!std::isfinite(sky.psfSigma) || sky.psfSigma < 0.3f || sky.psfSigma > 3.0f) {
      return fail("psfSigma", std::format("is {}, not from 0.3 to 3 pixels", sky.psfSigma));
    }
    if (!std::isfinite(sky.maxExposure) || sky.maxExposure < 1.0f || sky.maxExposure > 1.0e6f) {
      return fail("maxExposure", std::format("is {}, not from 1 to 1000000", sky.maxExposure));
    }
    if (sky.catalogue.empty()) {
      if (std::optional<std::string> const problem = stars::checkProceduralSky(sky.procedural)) {
        return fail("procedural", std::format("is not a sky: {}", *problem));
      }
    }
    world.stars = ResolvedStars{sky.catalogue, sky.procedural, sky.limitingMagnitude, sky.psfSigma, static_cast<double>(sky.maxExposure)};
  }

  if (world.system) {
    // A proxy sphere for every body but the one whose tiles are drawn, in its orbit frame (which does not turn: a sphere shows no turn), and a place for every body.
    std::string const &drawn = file.planet ? file.planet->body : std::string();
    universe::FrameTree const &tree = world.frames.tree;
    std::vector<universe::Pose> locals(tree.size());
    tree.evaluateLocal(universe::Time{universe::durationFromSeconds(file.startSeconds).ticks}, locals);
    universe::FrameId const root = *world.frames.find(world.system->bodies.front().orbitFrame);
    constexpr char const *sphere = "models/sphere.gltf";
    for (std::size_t index = 0; index < world.system->bodies.size(); ++index) {
      universe::BodyInfo const &body = world.system->bodies[index];
      universe::FrameId const frame = *world.frames.find(body.orbitFrame);
      if (body.name != drawn) {
        ResolvedObject proxy;
        proxy.name = body.name;
        proxy.frame = frame;
        proxy.model = sphere;
        proxy.placement = scene::Placement{frame, glm::dvec3(0.0), glm::dquat{1.0, 0.0, 0.0, 0.0}, 2.0 * body.radius};
        // A planet's or a moon's proxy reflects what its photometry says at full phase, in the hue of its colour (ADR 025); a star's gives off its own light and reflects nothing.
        proxy.tint = body.kind == universe::BodyKind::Star ? glm::vec4(body.colour, 1.0f) : glm::vec4(glm::vec3(bodyPointColour(body) * stars::lambertReflectance(body)), 1.0f);
        proxy.round = true;
        proxy.body = index;
        world.objects.push_back(std::move(proxy));
      }
      world.places.push_back(placeForBody(tree, locals, root, frame, body));
    }
    if (std::ranges::find(world.models, std::string(sphere)) == world.models.end()) {
      world.models.push_back(sphere);
    }
  }
  return world;
}

} // namespace game
