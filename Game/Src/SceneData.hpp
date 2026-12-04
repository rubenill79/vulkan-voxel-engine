#pragma once

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Atmosphere/Atmosphere.hpp"
#include "Gen/Tile.hpp"
#include "Planet/ChunkField.hpp"
#include "Planet/HandOver.hpp"
#include "Planet/Planet.hpp"
#include "Planet/Voxels.hpp"
#include "Scene/SceneTypes.hpp"
#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Stars/Procedural.hpp"
#include "Universe/Bodies.hpp"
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

/** @brief The most samples along a side of the tile the scene shows: 512 x 512 is 262,144 vertices, about 11 MiB with its indices, inside one frame's upload budget. */
inline constexpr std::uint32_t maxTerrainSamples = 512;

/**
 * @brief A tile of a generator document drawn in the scene (Docs/adr/014-generation-graph.md, section E): the generator's own samples on a square grid, as a mesh
 * placed in a frame like an object. The document is an asset that the editor shows in a window of its own; an edit regenerates the tile.
 */
struct SceneTerrain {
  /**
   * **The defaults are the demo scene's own tile** (`scenes/demo.scene.json`), because ticking `terrain` in the Inspector makes the optional from the struct's
   * defaults: an entry that was only a default `graph` was refused for its frame, and one with no defaults at all for its graph, and the owner's first run
   * of `--scene` met both. A check holds this to the demo's file, field by field, so the two cannot drift apart.
   * The virtual path of the generator document.
   */
  std::string graph = "generators/terrain.generator.json";
  /** The frame the tile sits in, and where in it the tile's first sample is (the corner with the smallest x and y; z is where height 0 would be). */
  std::string frame = "earth.surface";
  glm::dvec3 position{-764.0, 2100.0, -36.0};
  /** Where in the generator's plane the first sample is, in blocks. */
  glm::dvec2 origin{0.0};
  /** The distance between two samples, in blocks (metres), and how many there are along each side: 2 to `maxTerrainSamples`. */
  double spacing = 8.0;
  std::uint32_t samples = 192;
  /** The world's seed. */
  std::uint32_t seed = 1337;
  /** A picture whose x is the height, from the lowest surface the rules allow to the highest; empty is one flat colour. */
  std::string ramp = "textures/height-ramp.png";
  /** Multiplied into the ramp's colour. */
  glm::vec3 tint{1.0f};
};
ENGINE_TYPE(SceneTerrain, "game.SceneTerrain", 1, ENGINE_FIELD(graph), ENGINE_FIELD(frame), ENGINE_FIELD(position).unit("m"), ENGINE_FIELD(origin).unit("m"),
            ENGINE_FIELD(spacing).unit("m"), ENGINE_FIELD(samples), ENGINE_FIELD(seed), ENGINE_FIELD(ramp), ENGINE_FIELD(tint).color())

/**
 * @brief The far terrain of a planet drawn in the scene (Docs/adr/015-far-terrain-on-a-sphere.md, section G): tiles of the generator document `graph` at the points of a
 * sphere, chosen by the camera, from orbit to the ground. The document is an asset that the editor shows in a window of its own; an edit makes the tiles again.
 * **The defaults are the planet scene's own entry** (`scenes/planet.scene.json`), for the reason `SceneTerrain`'s are the demo's: ticking `planet` in the Inspector makes
 * the optional from the struct's defaults, and an entry that is only defaults has to be one that works.
 */
struct SceneVoxels {
  /** A direction from the planet's centre, in its frame (any length: a position will do), that is put at the centre of a face of the voxels' lattice: the home colony, where the cells are cubes. */
  glm::dvec3 home{-0.285360507, 0.467600896, 0.836611489};
  /** Chunks that hold a block within this many metres of the camera are loaded, from the chunk's diagonal (56 m) to 1,024 m. */
  double loadRadius = 192.0;
  /** How far under the terrain the far tiles go inside the hand-over's ring, in metres (from 0 to 64): more than the voxels' tops lie above the tiles. */
  double handOverDrop = 2.0;
  /** The memory the chunks on the GPU may hold before the least recently used go, in MiB. */
  std::uint32_t memoryMb = 512;
};
ENGINE_TYPE(SceneVoxels, "game.SceneVoxels", 1, ENGINE_FIELD(home).unit("m"), ENGINE_FIELD(loadRadius).unit("m"), ENGINE_FIELD(handOverDrop).unit("m"), ENGINE_FIELD(memoryMb))

struct ScenePlanet {
  /** The virtual path of the generator document and the name of its output that is the height (metres above `radius`). */
  std::string graph = "generators/planet.generator.json";
  std::string output = "height";
  /** The frame the planet is in: its body, turning with it. */
  std::string frame = "earth.body";
  /** The reference radius (the sea level, when there is a sea), and the sea's height above it. */
  double radius = 6371000.0;
  double seaLevel = 0.0;
  bool hasSea = true;
  /** The range the graph's heights are held to: it colours the surface and bounds every tile before its samples are known. */
  double lowestHeight = -3000.0;
  double highestHeight = 7500.0;
  /** The steepest slope the graph has (metres of height for a metre along the ground): a proposal that `--scene-check` measures the document against. */
  double steepestSlope = 0.15;
  std::uint32_t seed = 1337;
  /** Cells along a tile's side (a power of two) and the deepest level of the quadtree. */
  std::uint32_t cells = 64;
  std::uint32_t finestLevel = 18;
  /** A tile is split while its cells are wider than this on the screen. */
  double pixelsPerCell = 4.0;
  /** The memory the tiles on the GPU may hold before the least recently used go, in MiB. */
  std::uint32_t tileMemoryMb = 512;
  /**
   * A picture whose x is the height, from `lowestHeight` to `highestHeight`; empty is one flat colour. Three rows tall (ADR 018): the middle row is the colours of the ground as it was made, the
   * first the same ground where edits have dug it and the last where they have built on it, and a tile's `v` goes between them by how much the far summary says was dug or built there.
   */
  std::string ramp = "textures/height-ramp-marked.png";
  glm::vec3 tint{1.0f};
  /**
   * The voxels near the camera (ADR 017), drawn over the tiles when the camera is near the ground; `null`, the planet is tiles only. **Present by default**, like the rest of this struct's
   * defaults (the planet scene's own entry), so a file written before this field has them too and ticking `planet` in the Inspector gives a planet with its voxels.
   */
  std::optional<SceneVoxels> voxels = SceneVoxels{};
  /**
   * The air over the planet (ADR 020): the sky seen from the ground and from orbit and the air in front of a surface, drawn after the scene and before the tone map. **Present by default**
   * (Earth's), like `voxels`, so a file written before this field has it and ticking `planet` in the Inspector gives a planet with its air; `null` is no atmosphere. A field that is not
   * usable is refused by the entry as a whole (`$.planet.atmosphere`), with the model's own sentence.
   */
  std::optional<atmosphere::AtmosphereDesc> atmosphere = atmosphere::earthAtmosphere();
  /**
   * A body of the scene's system (ADR 022; empty is none, as before): **with it the planet's frame is the body's own (`<body>.body`), its radius the body's and its air the body's, and the
   * entry's `frame`, `radius` and `atmosphere` are not read** (a transitional state that a later record ends: ADR 015's own wording was "until bodies are data"). The body is drawn by these
   * tiles and so has no proxy sphere.
   */
  std::string body;
};
ENGINE_TYPE(ScenePlanet, "game.ScenePlanet", 1, ENGINE_FIELD(graph), ENGINE_FIELD(output), ENGINE_FIELD(frame), ENGINE_FIELD(radius).unit("m"),
            ENGINE_FIELD(seaLevel).unit("m"), ENGINE_FIELD(hasSea), ENGINE_FIELD(lowestHeight).unit("m"), ENGINE_FIELD(highestHeight).unit("m"),
            ENGINE_FIELD(steepestSlope), ENGINE_FIELD(seed), ENGINE_FIELD(cells), ENGINE_FIELD(finestLevel), ENGINE_FIELD(pixelsPerCell), ENGINE_FIELD(tileMemoryMb),
            ENGINE_FIELD(ramp), ENGINE_FIELD(tint).color(), ENGINE_FIELD(voxels), ENGINE_FIELD(atmosphere), ENGINE_FIELD(body))

/**
 * @brief The stars of the scene (Docs/adr/021-stars-and-the-night-sky.md, section E): a catalogue asset or a made sky, drawn into the scene's image before the atmosphere, and the exposure
 * that follows the light of the scene so that they come out at night. **The defaults are the planet scene's own entry**, as `ScenePlanet`'s are: ticking `stars` in the Inspector makes the
 * optional from them. A scene file with no `stars` entry has no stars and an exposure of 1, as before.
 */
struct SceneStars {
  /** The virtual path of a catalogue (a `.stars.csv`); empty makes the sky from `procedural`. */
  std::string catalogue;
  /** The numbers of the made sky, used when there is no catalogue. */
  stars::ProceduralSky procedural;
  /** Stars fainter than this are not drawn (the catalogue's prefix): 6.5 is what the naked eye sees under a dark sky. */
  float limitingMagnitude = 6.5f;
  /** The width of a star's point-spread function in pixels, as a standard deviation. */
  float psfSigma = 0.75f;
  /** The most the exposure that follows the light of the scene may go up to: with it a star of magnitude 6.5 is about 3 levels above black in an 8-bit picture. */
  float maxExposure = 8000.0f;

  bool operator==(SceneStars const &) const = default;
};
ENGINE_TYPE(SceneStars, "game.SceneStars", 1, ENGINE_FIELD(catalogue), ENGINE_FIELD(procedural), ENGINE_FIELD(limitingMagnitude).unit("mag"), ENGINE_FIELD(psfSigma).range(0.3, 3.0).unit("px"),
            ENGINE_FIELD(maxExposure).range(1.0, 1000000.0))

struct SceneFile {
  std::vector<universe::FrameEntry> frames;
  /** The frame whose origin the light comes from; empty is no sun (only the ambient light). */
  std::string sun;
  std::vector<SceneObject> objects;
  std::vector<ScenePlace> places;
  /** The tile of a generator, if the scene has one (a file written before this field has none). */
  std::optional<SceneTerrain> terrain;
  /** The far terrain of a planet, if the scene has one (a file written before this field has none). */
  std::optional<ScenePlanet> planet;
  /** The stars and the exposure that follows the light, if the scene has them (a file written before this field has none). */
  std::optional<SceneStars> stars;
  /**
   * The virtual path of a system document (`systems/sol.system.json`, ADR 022; empty is none, as in a file written before this field). A scene with a system has the system's frames first
   * (the scene's own `frames` may name them as parents), **a proxy sphere for every body** (but the one the planet entry names, which its tiles draw) and **a place for every body**
   * after the file's own, and its `sun` is the system's star when the file names none.
   */
  std::string system;
  /** The clock's value at the start, in seconds from the system's epoch (J2000 for Sol): negative is before it. It is read when the scene is first built, not when it is edited. */
  double startSeconds = 0.0;
};
ENGINE_TYPE(SceneFile, "game.Scene", 1, ENGINE_FIELD(frames), ENGINE_FIELD(sun), ENGINE_FIELD(objects), ENGINE_FIELD(places), ENGINE_FIELD(terrain), ENGINE_FIELD(planet),
            ENGINE_FIELD(stars), ENGINE_FIELD(system), ENGINE_FIELD(startSeconds).unit("s"))

struct ResolvedObject {
  std::string name;
  universe::FrameId frame = universe::noFrame;
  std::string model;
  scene::Placement placement;
  glm::vec4 tint{1.0f};
  /** The model is a sphere of diameter `scale` and not a box: a body's proxy (ADR 022). The distance to it is the sphere's. */
  bool round = false;
  /** The body of the system the object is the proxy of: a body too small for it is drawn as a point of light instead (ADR 024). */
  std::optional<std::size_t> body;
};

struct ResolvedPlace {
  std::string name;
  universe::FrameId frame = universe::noFrame;
  glm::dvec3 position{0.0};
  glm::dvec3 lookAt{0.0};
};

/** @brief The terrain entry with its frame resolved and its tile checked: what the preview is asked for, and where the mesh is drawn. */
struct ResolvedTerrain {
  std::string graph;
  std::string ramp;
  universe::FrameId frame = universe::noFrame;
  /** The tile's first sample, in `frame`, with no turn and a scale of 1. */
  scene::Placement placement;
  gen::TileRequest tile;
  glm::vec4 tint{1.0f};
};

/** @brief The voxels' entry resolved: the world the chunks are made from (the lattice turned to `home`, the planet's shape and the rules), the field's options and the hand-over's ring. */
struct ResolvedVoxels {
  planet::VoxelWorld world;
  planet::FieldOptions field;
  planet::HandOver handOver;
  /** The entry as it was written, to tell a scene that changed it from one that did not. */
  glm::dvec3 home{0.0};
};

/** @brief The planet entry with its frame resolved and its shape checked: what the tiles are made from, and the frame the camera is taken into to choose them. */
struct ResolvedPlanet {
  /** The body of the system whose tiles these are, when the entry names one. */
  std::optional<std::size_t> body;
  std::string graph;
  std::string output;
  std::string ramp;
  universe::FrameId frame = universe::noFrame;
  planet::Shape shape;
  double pixelsPerCell = 4.0;
  std::uint64_t tileBudgetBytes = std::uint64_t{512} << 20;
  glm::vec4 tint{1.0f};
  std::optional<ResolvedVoxels> voxels;
  /** The air, checked against the radius: `null` in the entry is none. */
  std::optional<atmosphere::AtmosphereDesc> atmosphere;
};

/** @brief The stars' entry, checked: the numbers the sky and the exposure are made from. */
struct ResolvedStars {
  std::string catalogue;
  stars::ProceduralSky procedural;
  float limitingMagnitude = 6.5f;
  float psfSigma = 0.75f;
  double maxExposure = 8000.0;
};

/** @brief A scene file with its names resolved to frame ids and its numbers checked. */
struct World {
  universe::BuiltFrames frames;
  /** The frame the light comes from, if the file names one. */
  std::optional<universe::FrameId> sun;
  std::vector<ResolvedObject> objects;
  std::vector<ResolvedPlace> places;
  std::optional<ResolvedTerrain> terrain;
  std::optional<ResolvedPlanet> planet;
  std::optional<ResolvedStars> stars;
  /** The system's bodies (ADR 022), when the scene names one: what the Scene window and the `system` command list. */
  std::optional<universe::BuiltSystem> system;
  /** How many of `places` are the file's own (the keys 1 to 0 are theirs) and how many of `objects` (the rest are the bodies' proxies). */
  std::size_t filePlaces = 0;
  std::size_t fileObjects = 0;
  /** The distinct model paths of the objects, in the order they first appear: what the scene has to hold. */
  std::vector<std::string> models;
};

/**
 * @brief Check a file and make a world of it. Nothing is built on an error; the message is the first problem, with the path of the entry. `system` is the document the file's `system`
 * names, read by the caller (a file with a `system` and no document is refused, and a document with no `system` is not looked at).
 */
std::expected<World, std::string> buildWorld(SceneFile const &file, universe::SystemFile const *system = nullptr);

} // namespace game
