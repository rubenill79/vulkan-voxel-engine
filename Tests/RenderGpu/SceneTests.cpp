// The scene pass and the present pass on a real GPU (Docs/adr/010-drawing-a-scene.md, sections E and F): models from cooked files, drawn
// with pulled vertices and bindless textures into an HDR image, tone-mapped into an offscreen target and read back. Frozen poses and
// computed colours, with a tolerance of two levels (the first image regression of the plan's testing section), and the same object at
// 1 m, 1 km, 1,000 km and 1 AU, which must give one picture: the render half of spike S1 in miniature. No window.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <functional>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include <glm/gtc/quaternion.hpp>

#include "Assert/Assert.hpp"
#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Assets/Importers.hpp"
#include "Atmosphere/AtmospherePass.hpp"
#include "BindlessRig.hpp"
#include "Graph/Execute.hpp"
#include "Gen/Generator.hpp"
#include "Gen/Tile.hpp"
#include "Gen/TileMesh.hpp"
#include "Logging/Log.hpp"
#include "Models/GltfImporter.hpp"
#include "Models/GpuModels.hpp"
#include "Jobs/JobSystem.hpp"
#include "Planet/Bounds.hpp"
#include "Planet/EditSummary.hpp"
#include "Planet/HandOver.hpp"
#include "Planet/ChunkMesh.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Mesh.hpp"
#include "Planet/Planet.hpp"
#include "Planet/Sampler.hpp"
#include "Planet/Select.hpp"
#include "Planet/Voxels.hpp"
#include "RHI/MeshPool.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Upload.hpp"
#include "Rings/RingPass.hpp"
#include "Scene/ScenePass.hpp"
#include "Stars/BodyLight.hpp"
#include "Stars/Eclipse.hpp"
#include "Stars/Photometry.hpp"
#include "Stars/Rings.hpp"
#include "Stars/StarPass.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/GltfBuilders.hpp"
#include "Support/GenFixtures.hpp"
#include "Support/ImageBuilders.hpp"
#include "Support/PlanetFixtures.hpp"
#include "Support/RingReference.hpp"
#include "Textures/TextureImporter.hpp"
#include "Universe/Frames.hpp"

using namespace rhi;
using namespace models;
using namespace scene;
using namespace shaders;
using gpurig::at;
using gpurig::near;
using gpurig::Pixel;

namespace {

constexpr std::uint32_t side = 32;
constexpr double halfPi = 1.5707963267948966;

std::string readText(std::filesystem::path const &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/** What the present pass makes of a linear value: exposure, Reinhard, sRGB encoding, a byte. */
std::uint8_t shown(double linear, double exposure = 1.0) {
  double const hdr = linear * exposure;
  double const mapped = hdr / (1.0 + hdr);
  double const encoded = mapped <= 0.0031308 ? 12.92 * mapped : 1.055 * std::pow(mapped, 1.0 / 2.4) - 0.055;
  return static_cast<std::uint8_t>(std::lround(encoded * 255.0));
}

Pixel shownColor(double r, double g, double b) { return {shown(r), shown(g), shown(b), 255}; }

/** A handler for the test that expects a failed check: it counts it and lets the code go on to its guard. */
int failedSceneChecks = 0;
void countSceneFailure(assertion::Failure const &) { ++failedSceneChecks; }

/** How a quad's file differs from the plain one. */
struct QuadStyle {
  /** The texture coordinates run from 0 to this. */
  float uvMax = 1.0f;
  /** glTF's wrap mode of the sampler: 33071 clamps, 10497 repeats. */
  int wrap = 33071;
  /** The primitive names no material at all. */
  bool noMaterial = false;
  /** The mesh is on a node under another that moves everything by half a metre along x. */
  bool nested = false;
  /** The triangles wind the other way round: seen from +z the quad is showing its back. */
  bool reversed = false;
};

/** A quad of side 2 centred on the origin facing +z: its picture's top is at +y. */
support::BinBuffer quadBin(float uvMax = 1.0f, bool reversed = false) {
  support::BinBuffer bin;
  bin.floats({-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0});
  bin.floats({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});
  bin.floats({0, uvMax, uvMax, uvMax, uvMax, 0, 0, 0});
  if (reversed) {
    bin.u16s({0, 2, 1, 0, 3, 2});
  } else {
    bin.u16s({0, 1, 2, 0, 2, 3});
  }
  return bin;
}

/** The picture of the textured quad: red, green on the top row; blue, white below. */
std::vector<std::uint8_t> fourColorPng() {
  std::vector<std::uint8_t> const pixels{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
  return support::png(2, 2, pixels);
}

std::vector<std::uint8_t> flatPng(std::uint8_t red, std::uint8_t green, std::uint8_t blue) {
  std::vector<std::uint8_t> pixels(2 * 2 * 4);
  for (std::size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = red;
    pixels[i + 1] = green;
    pixels[i + 2] = blue;
    pixels[i + 3] = 255;
  }
  return support::png(2, 2, pixels);
}

struct SceneWorld {
  SceneWorld() {
    setup.files.set("shaders/scene.slang", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/scene.slang"));
    setup.files.set("shaders/atmosphere.slang", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/atmosphere.slang"));
    setup.files.set("shaders/stars.slang", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/stars.slang"));
    setup.files.set("shaders/rings.slang", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/rings.slang"));
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<SlangImporter>()));
    REQUIRE(database->addImporter(std::make_unique<assets::JsonImporter>()));
    REQUIRE(database->addImporter(std::make_unique<textures::TextureImporter>()));
    REQUIRE(database->addImporter(std::make_unique<GltfImporter>()));
  }

  void put(std::string const &path, std::vector<std::uint8_t> const &bytes) {
    setup.files.source->set(path, std::as_bytes(std::span(bytes.data(), bytes.size())));
  }

  void putText(std::string const &path, std::string const &text) { setup.files.set(path, text); }

  /** `models/<stem>.gltf` with a quad, a material (JSON text) and, if `png` is not empty, its picture as the base colour. */
  void putQuad(std::string const &stem, std::string const &factor, std::vector<std::uint8_t> const &png = {}, QuadStyle const &style = {}) {
    support::GltfParts parts;
    parts.meshes = style.noMaterial ? R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}])"
                                    : R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}])";
    if (style.nested) {
      parts.nodes = R"([{"translation":[0.5,0,0],"children":[1]},{"mesh":0}])";
    }
    parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":48,"target":34962},{"buffer":0,"byteOffset":48,"byteLength":48,"target":34962},)"
                        R"({"buffer":0,"byteOffset":96,"byteLength":32,"target":34962},{"buffer":0,"byteOffset":128,"byteLength":12,"target":34963}])";
    parts.accessors = R"([{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},)"
                      R"({"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":4,"type":"VEC2"},)"
                      R"({"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}])";
    if (style.noMaterial) {
      // no material: nothing else to write
    } else if (png.empty()) {
      parts.materials = std::format(R"([{{"pbrMetallicRoughness":{{"baseColorFactor":{}}}}}])", factor);
    } else {
      parts.materials = std::format(R"([{{"pbrMetallicRoughness":{{"baseColorFactor":{},"baseColorTexture":{{"index":0}}}}}}])", factor);
      parts.textures = R"([{"source":0,"sampler":0}])";
      parts.images = std::format(R"([{{"uri":"{}.png"}}])", stem);
      parts.samplers = std::format(R"([{{"magFilter":9728,"minFilter":9728,"wrapS":{0},"wrapT":{0}}}])", style.wrap);
      put("models/" + stem + ".png", png);
    }
    parts.bufferLength = 140;
    parts.bufferUri = stem + ".bin";
    std::string const json = support::gltfJson(parts);
    put("models/" + stem + ".gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
    support::BinBuffer const bin = quadBin(style.uvMax, style.reversed);
    put("models/" + stem + ".bin", bin.bytes);
  }

  void start() {
    setup.files.files.rescan();
    database->scan();
    shaderResources = std::make_unique<assets::AssetResources<ShaderBinary>>(*database, setup.bus, shaderDecoder());
    meshes = std::make_unique<assets::AssetResources<ModelBinary>>(*database, setup.bus, modelDecoder());
  }

  /** An edit of the files, seen by the database and delivered to the resources. */
  void edit() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
    database->update();
    setup.bus.dispatch();
  }

  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<ShaderBinary>> shaderResources;
  std::unique_ptr<assets::AssetResources<ModelBinary>> meshes;
};

/** True, with a message, when this machine has no Slang compiler: the test then says `skipped` and returns. */
bool noCompiler(SceneWorld &assets) {
  auto const shader = assets.shaderResources->acquire("shaders/scene.slang");
  if (!shader.isReady() && shader.error().contains("Slang library was not found")) {
    MESSAGE("skipped: no Slang compiler here: ", shader.error());
    return true;
  }
  return false;
}

/** One object of a shot. */
struct Item {
  std::string path;
  Placement placement;
  glm::vec4 tint{1.0f};
  /** The draws' own light (ADR 025); the default is the frame's. */
  scene::DrawLight light{};
};

struct Shot {
  std::vector<std::uint8_t> pixels;
  SceneStats stats;
  bool presented = false;
  std::uint32_t found = 0;
};

struct StageOptions {
  std::uint32_t width = side;
  std::uint32_t height = side;
  std::uint32_t maxDraws = 16384;
  /** The executor's frame slots. The scene pass always has two buffers: more slots let a test run a frame on one the pass has no buffer for. */
  std::uint32_t executorSlots = 2;
  std::array<float, 4> clear{0.0f, 0.0f, 0.0f, 1.0f};
};

/** The whole path from files to pixels, over a frame loop, with the offscreen target the picture is read from. */
struct SceneStage {
  SceneStage(gpu::World &world, SceneWorld &assets, StageOptions const &options = {}) : assets(assets), pixelWidth(options.width) {
    auto bindless = BindlessSet::create(*world.device, {.maxTextures = 4096, .anisotropy = 1.0f});
    REQUIRE_MESSAGE(bindless.has_value(), bindless.error());
    set = std::move(*bindless);
    loop = std::make_unique<FrameLoop>(*world.device, 2);
    auto up = Uploader::create(*world.device, {.stagingBytes = 8 << 20, .budgetBytes = 8 << 20});
    REQUIRE_MESSAGE(up.has_value(), up.error());
    uploader = std::move(*up);
    pool = std::make_unique<MeshPool>(*world.device, MeshPoolOptions{.vertexBytesPerPage = 1 << 20, .indexBytesPerPage = 1 << 18});
    gpuModels = std::make_unique<GpuModels>(*world.device, *set, *uploader, *pool, *assets.meshes);
    auto library = PipelineLibrary::create(*world.device, set->pipelineLayout(), assets.setup.jobs, *assets.shaderResources, {});
    REQUIRE_MESSAGE(library.has_value(), library.error());
    pipelines = std::move(*library);
    makeTargets(world, options.width, options.height);
    auto made = ScenePass::create(*world.device, *set, *pipelines, 2, {.maxDraws = options.maxDraws, .clearColor = options.clear});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    pass = std::move(*made);
    executor = std::make_unique<graph::Executor>(*world.device, set.get(), graph::ExecutorOptions{.framesInFlight = options.executorSlots, .keepFrames = 3});

    universe::FrameDesc root;
    rootFrame = tree.add(root);
    universe::FrameDesc distant;
    distant.parent = rootFrame;
    distant.fixed.position = bodyPosition;
    bodyFrame = tree.add(distant);
    locals.resize(tree.size());
    tree.evaluateLocal(universe::Time{}, locals);
  }

  /** The picture's size changes with the target: the graph makes the HDR and depth images for whatever size the frame asks for. */
  void makeTargets(gpu::World &world, std::uint32_t width, std::uint32_t height) {
    auto out = OffscreenTarget::create(*world.device, {width, height});
    REQUIRE_MESSAGE(out.has_value(), out.error());
    target.emplace(std::move(*out));
    pixelWidth = width;
    pixelHeight = height;
  }

  /**
   * One frame, made by the render graph: collect, update, then an upload pass (only when something is queued: the graph cannot know that
   * the uploader has nothing to copy, and a barrier for an empty pass is a cost), the scene pass and the present pass into the offscreen
   * target, and the read-back.
   */
  Shot shoot(Camera const &camera, std::vector<Item> const &items, Sun const &sun, float exposure = 1.0f, bool encodeSrgb = true) {
    Frame frame = loop->begin();
    uploader->collect(loop->completed());
    gpuModels->update(1 << 20);
    pipelines->update();

    Shot shot;
    list.clear();
    for (Item const &item : items) {
      if (held.insert(item.path).second) {
        gpuModels->acquire(item.path);
      }
      if (std::shared_ptr<GpuModel const> const model = gpuModels->find(item.path)) {
        ++shot.found;
        list.add(tree, locals, camera, item.placement, *model, item.tint, item.light);
      }
    }
    if (extraDraws) {
      extraDraws(list, camera);
    }
    FrameConstants const constants = makeFrameConstants(camera, static_cast<float>(pixelWidth) / static_cast<float>(pixelHeight), sun);

    bool const uploads = uploader->stats().queued > 0;
    frameGraph.clear();
    // The mesh pool is read by every draw and written by the uploads: it idles in the state the scene reads it in.
    graph::MemoryId const meshes = frameGraph.importMemory(
        "mesh pool", graph::MemoryImport{.bytes = 0, .startsIn = graph::Usage::GeometryRead, .endsIn = graph::Usage::GeometryRead});
    if (uploads) {
      frameGraph.addPass("upload", graph::PassKind::Transfer, [&](graph::PassBuilder &builder) {
        builder.writeMemory(meshes, graph::Usage::TransferDst);
        builder.keep();
        return graph::RecordFunction([this](graph::PassContext &context) { uploader->record(context.frame()); });
      });
    }
    graph::ImageId depth;
    graph::ImageId const hdr = pass->addScene(frameGraph, meshes, {pixelWidth, pixelHeight}, constants, list, &shot.stats, &depth);
    // The stars (ADR 021), when a test asks for them, are added into the scene's image before the atmosphere reads it.
    if (starPass && starFrame) {
      starFrame->aspect = static_cast<float>(pixelWidth) / static_cast<float>(pixelHeight);
      starFrame->extent = {pixelWidth, pixelHeight};
      starConstants = stars::makeStarConstants(*starFrame);
      starPass->addStars(frameGraph, hdr, depth, starConstants, starPass->countBrighterThan(starLimit), &starStats);
    }
    // Points given for this frame (ADR 024), added after the stars. The pass copies what it is given, so what is given here is overwritten before the frame is recorded.
    if (starPass && pointFrame) {
      pointFrame->aspect = static_cast<float>(pixelWidth) / static_cast<float>(pixelHeight);
      pointFrame->extent = {pixelWidth, pixelHeight};
      stars::StarConstants constantsGiven = stars::makeStarConstants(*pointFrame);
      std::vector<stars::GpuStar> given = points;
      for (int i = 0; i < pointCalls; ++i) {
        starPass->addPoints(frameGraph, hdr, depth, constantsGiven, given, &pointStats);
      }
      constantsGiven = {};
      std::fill(given.begin(), given.end(), stars::GpuStar{});
    }
    graph::ImageId toPresent = hdr;
    // Rings (ADR 027), when a test asks for them, after the stars and before the air. The pass copies what it is given.
    if (ringPass) {
      std::vector<rings::RingConstants> systems;
      for (rings::RingFrame system : ringFrames) {
        system.aspect = static_cast<float>(pixelWidth) / static_cast<float>(pixelHeight);
        system.extent = {pixelWidth, pixelHeight};
        systems.push_back(rings::makeRingConstants(system));
      }
      toPresent = ringPass->addRings(frameGraph, toPresent, depth, {pixelWidth, pixelHeight}, systems, &ringStats);
      std::fill(systems.begin(), systems.end(), rings::RingConstants{});
    }
    // The atmosphere (ADR 020), when a test asks for it, sits between the scene and the present pass: the present pass reads what the composite wrote.
    if (atmospherePass && atmosphereFrame) {
      atmosphereFrame->aspect = static_cast<float>(pixelWidth) / static_cast<float>(pixelHeight);
      atmosphereConstants = atmosphere::makeAtmosphereConstants(*atmosphereFrame);
      toPresent = atmospherePass->addAtmosphere(frameGraph, toPresent, depth, {pixelWidth, pixelHeight}, atmosphereConstants, &atmosphereStats);
    }
    graph::ImageImport import;
    import.desc = graph::ImageDesc{target->format(), target->extent()};
    import.image = target->color().handle();
    import.view = target->color().view();
    import.startsIn = std::nullopt;
    import.endsIn = graph::Usage::TransferSrc;
    import.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
    graph::ImageId const back = frameGraph.importImage("target", import);
    // The target is cleared to magenta: a pixel the present pass did not write is easy to see.
    pass->addPresent(frameGraph, toPresent, back, target->format(),
                     PresentOptions{.exposure = exposure, .encodeSrgb = encodeSrgb, .clear = presentClear}, &shot.presented);
    Frame run = frame;
    if (runSlot) {
      run.slot = *runSlot;
    }
    lastRun = executor->run(frameGraph, run);
    if (uploads) {
      lastUploadRun = lastRun;
      lastUploadPlan = frameGraph.plan();
    }
    target->recordCopyOut(*frame.commands);
    loop->submit(frame);
    loop->waitIdle();
    uploader->collect(loop->completed());
    std::span<std::uint8_t const> const pixels = target->pixels();
    shot.pixels.assign(pixels.begin(), pixels.end());
    return shot;
  }

  /** `count` frames of the same picture, for the pool to let go of what a change of size left in it. */
  void flush(Camera const &camera, std::vector<Item> const &items, Sun const &sun, int count = 8) {
    for (int i = 0; i < count; ++i) {
      shoot(camera, items, sun);
    }
  }

  /** Frames until every item is found, the pipelines are built and the picture was made, or `limit` of them. */
  Shot settle(Camera const &camera, std::vector<Item> const &items, Sun const &sun, float exposure = 1.0f, bool encodeSrgb = true, int limit = 80) {
    Shot shot;
    for (int i = 0; i < limit; ++i) {
      shot = shoot(camera, items, sun, exposure, encodeSrgb);
      bool const airReady = !atmospherePass || !atmosphereFrame || atmosphereStats.pipelinesReady;
      bool const starsReady = (!starPass || !starFrame || starStats.pipelineReady) && (!starPass || !pointFrame || pointStats.pipelineReady);
      bool const ringsReady = !ringPass || ringStats.pipelineReady;
      if (shot.found == items.size() && shot.stats.pipelineReady && shot.presented && airReady && starsReady && ringsReady) {
        break;
      }
      pipelines->waitIdle();
    }
    return shot;
  }

  Pixel pixel(Shot const &shot, std::uint32_t x, std::uint32_t y) const { return at(shot.pixels, pixelWidth, x, y); }

  /** The atmosphere's passes for the frames that follow (ADR 020); `atmosphereFrame` says what the sky is made of, and a frame with none is drawn without them. */
  void useAtmosphere(gpu::World &world) {
    auto made = atmosphere::AtmospherePass::create(*world.device, *set, *pipelines, 2, {});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    atmospherePass = std::move(*made);
  }

  /** The ring pass for the frames that follow (ADR 027); `ringFrames` says what rings there are, the farthest first. */
  void useRings(gpu::World &world) {
    auto made = rings::RingPass::create(*world.device, *set, *pipelines, 2, {});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    ringPass = std::move(*made);
  }

  /** The star pass for the frames that follow (ADR 021); `starFrame` says where the camera is and what the sun's light is, and a frame with none is drawn without the stars. */
  void useStars(gpu::World &world) {
    auto made = stars::StarPass::create(*world.device, *set, *pipelines, 2, {});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    starPass = std::move(*made);
  }

  SceneWorld &assets;
  std::uint32_t pixelWidth;
  std::uint32_t pixelHeight = 0;
  std::unique_ptr<BindlessSet> set;
  std::unique_ptr<FrameLoop> loop;
  std::unique_ptr<Uploader> uploader;
  std::unique_ptr<MeshPool> pool;
  std::unique_ptr<GpuModels> gpuModels;
  std::unique_ptr<PipelineLibrary> pipelines;
  std::optional<OffscreenTarget> target;
  std::unique_ptr<ScenePass> pass;
  std::unique_ptr<atmosphere::AtmospherePass> atmospherePass;
  std::optional<atmosphere::AtmosphereFrame> atmosphereFrame;
  std::unique_ptr<rings::RingPass> ringPass;
  std::vector<rings::RingFrame> ringFrames;
  rings::RingStats ringStats;
  std::unique_ptr<stars::StarPass> starPass;
  std::optional<stars::StarFrame> starFrame;
  stars::StarConstants starConstants{};
  stars::StarStats starStats;
  /** The points of the frames that follow (ADR 024), drawn with `pointFrame` after the stars; a frame with no `pointFrame` has none. */
  std::vector<stars::GpuStar> points;
  std::optional<stars::StarFrame> pointFrame;
  stars::StarStats pointStats;
  /** How many times a frame asks for the points (twice is a mistake that a check catches). */
  int pointCalls = 1;
  /** The faintest magnitude drawn: the pass takes the catalogue's prefix this allows. */
  float starLimit = 30.0f;
  atmosphere::AtmosphereConstants atmosphereConstants{};
  atmosphere::AtmosphereStats atmosphereStats;
  std::unique_ptr<graph::Executor> executor;
  graph::Graph frameGraph;
  graph::ExecuteStats lastRun;
  graph::ExecuteStats lastUploadRun;
  /** The plan of the last frame that had an upload (what the executor recorded, as data). */
  graph::Plan lastUploadPlan;
  /** When set, the frame is run on this slot of the executor instead of the frame loop's own. */
  std::optional<std::uint32_t> runSlot;
  /** What the present pass clears the target to: magenta, so that a pixel it did not write is easy to see. */
  std::array<float, 4> presentClear{1.0f, 0.0f, 1.0f, 1.0f};
  SceneList list;
  /** Draws a test adds to the frame's list itself, after the items' (a mesh that is not a model). */
  std::function<void(SceneList &, Camera const &)> extraDraws;
  universe::FrameTree tree;
  std::vector<universe::Pose> locals;
  std::set<std::string> held;
  universe::FrameId rootFrame = 0;
  universe::FrameId bodyFrame = 0;
  glm::dvec3 const bodyPosition{1.5e11, -2.0e11, 3.0e11};
};

/** A camera at (0, 0, 2) looking down -z with a 90 degree field: a quad of side 2 at the origin covers the middle half of the picture. */
Camera frontCamera(universe::FrameId frame = 0) {
  Camera camera;
  camera.frame = frame;
  camera.position = {0.0, 0.0, 2.0};
  camera.verticalFov = glm::radians(90.0f);
  camera.nearPlane = 0.1f;
  return camera;
}

Sun straightOn() {
  Sun sun;
  sun.direction = {0.0f, 0.0f, 1.0f};
  sun.color = {1.0f, 1.0f, 1.0f};
  sun.ambient = {0.0f, 0.0f, 0.0f};
  return sun;
}

} // namespace

TEST_CASE("a_textured_quad_facing_the_camera_shows_its_picture_in_four_quadrants_with_the_background_around_it") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Shot const shot = stage.settle(frontCamera(), {{"models/quad.gltf", {}, glm::vec4(1.0f)}}, straightOn());
  REQUIRE(shot.found == 1);
  REQUIRE(shot.stats.pipelineReady);
  REQUIRE(shot.presented);
  CHECK(shot.stats.drawn == 1);
  CHECK(shot.stats.overflow == 0);

  // The quad covers pixels 8 to 24 on each side; the picture's four colours are one to a quadrant, the red one at the top left.
  CHECK(near(stage.pixel(shot, 12, 12), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(shot, 20, 12), shownColor(0, 1, 0), 2));
  CHECK(near(stage.pixel(shot, 12, 20), shownColor(0, 0, 1), 2));
  CHECK(near(stage.pixel(shot, 20, 20), shownColor(1, 1, 1), 2));
  // A tint multiplies the picture: the white texel takes it whole, the others keep what the tint lets through.
  Shot const tinted = stage.settle(frontCamera(), {{"models/quad.gltf", {}, glm::vec4(1.0f, 0.5f, 0.25f, 1.0f)}}, straightOn());
  CHECK(near(stage.pixel(tinted, 20, 20), shownColor(1, 0.5, 0.25), 2));
  CHECK(near(stage.pixel(tinted, 12, 12), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(tinted, 20, 12), shownColor(0, 0.5, 0), 2));
  CHECK(near(stage.pixel(tinted, 12, 20), shownColor(0, 0, 0.25), 2));
  // Outside it the HDR image holds the clear colour, black.
  CHECK(near(stage.pixel(shot, 2, 2), Pixel{0, 0, 0, 255}, 2));
  CHECK(near(stage.pixel(shot, 29, 29), Pixel{0, 0, 0, 255}, 2));
  CHECK(near(stage.pixel(shot, 29, 2), Pixel{0, 0, 0, 255}, 2));
  // Every pixel was written by the present pass: none is the magenta the target was cleared to.
  for (std::uint32_t y = 0; y < side; ++y) {
    for (std::uint32_t x = 0; x < side; ++x) {
      CHECK_FALSE(near(stage.pixel(shot, x, y), Pixel{255, 0, 255, 255}, 2));
    }
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_quad_is_shaded_by_the_angle_to_the_sun_and_the_ambient_light_and_tinted_by_the_draw") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("grey", "[0.5,0.5,0.5,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/grey.gltf", {}, glm::vec4(1.0f)}};

  // Sixty degrees from the normal: a diffuse term of one half, over an ambient tenth.
  Sun sun;
  sun.direction = {0.8660254f, 0.0f, 0.5f};
  sun.color = {1.0f, 1.0f, 1.0f};
  sun.ambient = {0.1f, 0.1f, 0.1f};
  Shot shot = stage.settle(frontCamera(), items, sun);
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.3, 0.3, 0.3), 2));

  // Behind the quad: no diffuse light, only the ambient.
  sun.direction = {0.0f, 0.0f, -1.0f};
  shot = stage.settle(frontCamera(), items, sun);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.05, 0.05, 0.05), 2));

  // A coloured sun and a tint: the channels multiply.
  sun.direction = {0.0f, 0.0f, 1.0f};
  sun.color = {2.0f, 1.0f, 0.0f};
  sun.ambient = {0.0f, 0.0f, 0.0f};
  std::vector<Item> const tinted{{"models/grey.gltf", {}, glm::vec4(1.0f, 0.5f, 1.0f, 1.0f)}};
  shot = stage.settle(frontCamera(), tinted, sun);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.5 * 2.0, 0.25 * 1.0, 0.0), 2));

  // The exposure scales what the tone curve is given.
  sun = straightOn();
  shot = stage.settle(frontCamera(), items, sun, 4.0f);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{shown(0.5, 4.0), shown(0.5, 4.0), shown(0.5, 4.0), 255}, 2));

  // A quad turned 60 degrees about y has its normal turned too: the light on it is the cosine of the angle between normal and sun.
  Item turned{"models/grey.gltf", {}, glm::vec4(1.0f)};
  turned.placement.orientation = universe::axisAngle({0.0, 1.0, 0.0}, halfPi * 2.0 / 3.0);
  shot = stage.settle(frontCamera(), {turned}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.25, 0.25, 0.25), 2));
  // And a scaled one is lit the same: the normal is brought back to length one.
  turned.placement.scale = 0.5;
  shot = stage.settle(frontCamera(), {turned}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.25, 0.25, 0.25), 2));

  // A very dark surface is on the straight part of the curve that encodes the colour.
  std::vector<Item> const dark{{"models/grey.gltf", {}, glm::vec4(0.006f, 0.006f, 0.006f, 1.0f)}};
  shot = stage.settle(frontCamera(), dark, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.003, 0.003, 0.003), 1));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_draws_own_light_its_direction_its_share_its_own_sun_and_what_it_gives_off_are_what_it_shows") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("grey", "[0.5,0.5,0.5,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Sun sun = straightOn();
  sun.ambient = {0.1f, 0.1f, 0.1f};
  auto const shownWith = [&](scene::DrawLight const &light, glm::vec4 const &tint = glm::vec4(1.0f)) {
    Shot const shot = stage.settle(frontCamera(), {{"models/grey.gltf", {}, tint, light}}, sun);
    REQUIRE(shot.stats.drawn == 1);
    return stage.pixel(shot, 16, 16);
  };
  // Nothing said: the frame's sun straight on and the ambient tenth.
  CHECK(near(shownWith({}), shownColor(0.55, 0.55, 0.55), 2));
  // Its own direction, sixty degrees from the normal: half the sun; and one behind it, the ambient alone, whatever the frame's sun says.
  scene::DrawLight own;
  own.toStar = {0.8660254f, 0.0f, 0.5f};
  CHECK(near(shownWith(own), shownColor(0.3, 0.3, 0.3), 2));
  own.toStar = {0.0f, 0.0f, -1.0f};
  CHECK(near(shownWith(own), shownColor(0.05, 0.05, 0.05), 2));
  // Its share of the light scales the sun and the ambient alike.
  scene::DrawLight share;
  share.scale = 0.5f;
  CHECK(near(shownWith(share), shownColor(0.275, 0.275, 0.275), 2));
  // Its own sun colour instead of the frame's; the ambient stays the frame's, and the share scales both.
  scene::DrawLight coloured;
  coloured.sunColor = glm::vec3(2.0f, 1.0f, 0.0f);
  CHECK(near(shownWith(coloured), shownColor(1.05, 0.55, 0.05), 2));
  coloured.scale = 0.25f;
  CHECK(near(shownWith(coloured), shownColor(0.2625, 0.1375, 0.0125), 2));
  // A sun of its own that is nothing is not the frame's.
  scene::DrawLight unlit;
  unlit.sunColor = glm::vec3(0.0f);
  CHECK(near(shownWith(unlit), shownColor(0.05, 0.05, 0.05), 2));
  // What it gives off is added, and neither the tint nor the sun touches it.
  scene::DrawLight source;
  source.scale = 0.0f;
  source.emission = {0.2f, 0.4f, 0.1f};
  CHECK(near(shownWith(source, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)), shownColor(0.2, 0.4, 0.1), 2));
  source.scale = 1.0f;
  CHECK(near(shownWith(source), shownColor(0.75, 0.95, 0.65), 2));
  // Its own factor on the frame's ambient (ADR 026): with none the sun is all there is and the side away from it is black; the factor multiplies the ambient tenth and not the sun, and the
  // share scales what it leaves.
  scene::DrawLight bare;
  bare.ambient = 0.0f;
  CHECK(near(shownWith(bare), shownColor(0.5, 0.5, 0.5), 2));
  bare.toStar = {0.0f, 0.0f, -1.0f};
  CHECK(near(shownWith(bare), shownColor(0.0, 0.0, 0.0), 2));
  bare.ambient = 3.0f;
  CHECK(near(shownWith(bare), shownColor(0.15, 0.15, 0.15), 2));
  bare.scale = 0.5f;
  CHECK(near(shownWith(bare), shownColor(0.075, 0.075, 0.075), 2));
  bare = {};
  bare.ambient = 3.0f;
  CHECK(near(shownWith(bare), shownColor(0.65, 0.65, 0.65), 2));

  // Each draw has its own: two quads of the model and a mesh drawn by itself, in one frame.
  Item left{"models/grey.gltf", {}, glm::vec4(1.0f), share};
  left.placement.scale = 0.4;
  left.placement.position = {-0.6, 0.0, 0.0};
  Item right = left;
  right.placement.position = {0.6, 0.0, 0.0};
  right.light = coloured;
  stage.extraDraws = [&](SceneList &list, Camera const &camera) {
    if (std::shared_ptr<GpuModel const> const model = stage.gpuModels->find("models/grey.gltf")) {
      Placement above;
      above.scale = 0.4;
      above.position = {0.0, 0.6, 0.0};
      scene::DrawLight lifted = own;
      lifted.ambient = 2.0f;
      list.addMesh(stage.tree, stage.locals, camera, above, model->primitives[0].mesh, glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), models::noTexture, 0, {}, lifted);
    }
  };
  Shot const three = stage.settle(frontCamera(), {left, right}, sun);
  REQUIRE(three.stats.drawn == 3);
  CHECK(near(stage.pixel(three, 11, 16), shownColor(0.275, 0.275, 0.275), 2));
  CHECK(near(stage.pixel(three, 21, 16), shownColor(0.2625, 0.1375, 0.0125), 2));
  CHECK(near(stage.pixel(three, 16, 11), shownColor(0.1, 0.1, 0.1), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_scene_pass_writes_no_more_than_the_half_float_holds_however_bright_a_draw_is") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  // What a source gives off past the limit is the limit, and 60000 at an exposure of 1e-5 is 0.6 through the curve.
  scene::DrawLight source;
  source.scale = 0.0f;
  source.emission = glm::vec3(1.0e9f);
  Shot shot = stage.settle(frontCamera(), {{"models/white.gltf", {}, glm::vec4(1.0f), source}}, straightOn(), 1.0e-5f);
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.6, 0.6, 0.6), 2));
  // The same for a lit surface under a sun that bright, and under the limit nothing is held back.
  Sun glare = straightOn();
  glare.color = glm::vec3(1.0e9f);
  shot = stage.settle(frontCamera(), {{"models/white.gltf", {}, glm::vec4(1.0f)}}, glare, 1.0e-5f);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.6, 0.6, 0.6), 2));
  source.emission = glm::vec3(30000.0f);
  shot = stage.settle(frontCamera(), {{"models/white.gltf", {}, glm::vec4(1.0f), source}}, straightOn(), 1.0e-5f);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.3, 0.3, 0.3), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_quad_turned_away_from_the_camera_is_culled_and_turned_back_it_is_drawn") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("grey", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Item item{"models/grey.gltf", {}, glm::vec4(1.0f)};
  item.placement.orientation = universe::axisAngle({0.0, 1.0, 0.0}, 2.0 * halfPi);
  Shot shot = stage.settle(frontCamera(), {item}, straightOn());
  REQUIRE(shot.stats.pipelineReady);
  CHECK(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 2));

  item.placement.orientation = glm::dquat(1.0, 0.0, 0.0, 0.0);
  shot = stage.settle(frontCamera(), {item}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 2));
  // The camera behind the quad, looking the other way: the same face is seen from its back, and is culled; turn the quad and it shows.
  Camera behind = frontCamera();
  behind.position = {0.0, 0.0, -2.0};
  behind.orientation = universe::axisAngle({0.0, 1.0, 0.0}, 2.0 * halfPi);
  shot = stage.settle(behind, {item}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 2));
  // Turned to face it, the quad shows. The sun is on the other side, so only the ambient light reaches it.
  item.placement.orientation = universe::axisAngle({0.0, 1.0, 0.0}, 2.0 * halfPi);
  Sun ambientOnly = straightOn();
  ambientOnly.color = {0.0f, 0.0f, 0.0f};
  ambientOnly.ambient = {1.0f, 1.0f, 1.0f};
  shot = stage.settle(behind, {item}, ambientOnly);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_nearer_of_two_quads_wins_whatever_order_they_are_drawn_in") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Item nearer{"models/white.gltf", {}, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)};
  Item farther{"models/white.gltf", {}, glm::vec4(0.0f, 1.0f, 0.0f, 1.0f)};
  farther.placement.position = {0.0, 0.0, -1.0};
  // Seen from z = 2 the farther quad is the same size from further away: it is smaller on the screen and wholly behind the nearer one.
  Shot shot = stage.settle(frontCamera(), {nearer, farther}, straightOn());
  REQUIRE(shot.stats.drawn == 2);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 0, 0), 2));
  shot = stage.settle(frontCamera(), {farther, nearer}, straightOn());
  REQUIRE(shot.stats.drawn == 2);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 0, 0), 2));

  // Bring the far one to the front: now it wins from either order.
  nearer.placement.position = {0.0, 0.0, -2.0};
  shot = stage.settle(frontCamera(), {nearer, farther}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0, 1, 0), 2));
  shot = stage.settle(frontCamera(), {farther, nearer}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0, 1, 0), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_same_object_at_one_meter_one_kilometer_one_thousand_kilometers_and_one_au_gives_one_picture") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("four", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);

  // The camera is in a frame that is 3.6e11 m from the root; the object is named in the root, a hundred billion metres from the camera's
  // own frame, and it is scaled with its distance so that it keeps its apparent size.
  Camera camera;
  camera.frame = stage.bodyFrame;
  camera.position = {0.0, 0.0, 0.0};
  camera.verticalFov = glm::radians(90.0f);
  camera.nearPlane = 0.1f;
  glm::dvec3 const body = stage.bodyPosition;

  std::vector<std::vector<std::uint8_t>> pictures;
  for (double const distance : {1.0, 1.0e3, 1.0e6, 1.496e11}) {
    for (glm::dvec2 const aside : {glm::dvec2(0.0, 0.0), glm::dvec2(0.25, 0.125)}) {
      Item item;
      item.path = "models/four.gltf";
      item.placement.frame = stage.rootFrame;
      item.placement.position = body + glm::dvec3(aside.x * distance, aside.y * distance, -distance);
      item.placement.scale = distance / 2.0;
      Shot const shot = stage.settle(camera, {item}, straightOn());
      REQUIRE(shot.stats.drawn == 1);
      pictures.push_back(shot.pixels);
    }
  }
  // Pictures 0, 2, 4, 6 are the object straight ahead and 1, 3, 5, 7 are off to one side: within each kind the four distances agree.
  for (std::size_t kind = 0; kind < 2; ++kind) {
    for (std::size_t i = 1; i < 4; ++i) {
      std::vector<std::uint8_t> const &first = pictures[kind];
      std::vector<std::uint8_t> const &other = pictures[kind + 2 * i];
      int worst = 0;
      for (std::size_t byte = 0; byte < first.size(); ++byte) {
        worst = std::max(worst, std::abs(int{first[byte]} - int{other[byte]}));
      }
      CHECK_MESSAGE(worst <= 1, "kind " << kind << ", distance " << i << ": the largest difference of a channel is " << worst);
    }
  }
  // And they are pictures of the object: the straight-ahead one has its four colours in the middle.
  std::vector<std::uint8_t> const &ahead = pictures[6];
  CHECK(near(at(ahead, side, 12, 12), shownColor(1, 0, 0), 2));
  CHECK(near(at(ahead, side, 20, 20), shownColor(1, 1, 1), 2));
  CHECK(near(at(ahead, side, 2, 2), Pixel{0, 0, 0, 255}, 2));
  // The off-centre one is not the centred one.
  CHECK(pictures[7] != pictures[6]);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pipeline_that_is_not_built_yet_draws_nothing_and_the_first_frames_say_so") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Item const item{"models/white.gltf", {}, glm::vec4(1.0f)};
  // No workers wait for the build here: the very first frame finds neither the model nor a pipeline.
  Shot const first = stage.shoot(frontCamera(), {item}, straightOn());
  CHECK_FALSE(first.stats.pipelineReady);
  CHECK_FALSE(first.presented);
  CHECK(first.stats.drawn == 0);
  CHECK(near(stage.pixel(first, 16, 16), Pixel{255, 0, 255, 255}, 2));
  Shot const later = stage.settle(frontCamera(), {item}, straightOn());
  CHECK(later.stats.pipelineReady);
  CHECK(later.presented);
  CHECK(later.stats.drawn == 1);
  CHECK(stage.pipelines->stats().built == 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_destination_keeps_the_present_passs_clear_colour_in_every_channel_when_the_pipeline_is_not_ready") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  // Four different channels, so that a clear that reads one from another's place is seen (the magenta of the other tests has blue equal to alpha).
  stage.presentClear = {0.2f, 0.4f, 0.6f, 0.8f};
  Item const item{"models/white.gltf", {}, glm::vec4(1.0f)};
  Shot const first = stage.shoot(frontCamera(), {item}, straightOn());
  REQUIRE_FALSE(first.presented); // nothing is built yet: what the destination holds is the clear
  CHECK(near(stage.pixel(first, 16, 16), Pixel{51, 102, 153, 204}, 1));
  CHECK(near(stage.pixel(first, 0, 0), Pixel{51, 102, 153, 204}, 1));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_scene_whose_shader_never_compiles_finds_its_model_and_draws_nothing_and_binds_no_pipeline") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.putText("shaders/scene.slang", "this is not a shader {");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Item const item{"models/white.gltf", {}, glm::vec4(1.0f)};
  // The model loads and is found, so there is a draw to make; the pipeline never comes, so the pass must not bind one (a frame with draws and no pipeline).
  Shot shot;
  for (int i = 0; i < 30; ++i) {
    shot = stage.shoot(frontCamera(), {item}, straightOn());
    stage.pipelines->waitIdle();
  }
  CHECK(shot.found == 1);
  CHECK_FALSE(shot.stats.pipelineReady);
  CHECK_FALSE(shot.presented);
  CHECK(shot.stats.drawn == 0);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{255, 0, 255, 255}, 2));
  CHECK(stage.pipelines->stats().built == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edited_picture_changes_the_scene_and_a_broken_one_keeps_the_last_good_picture") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", flatPng(255, 0, 0));
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/quad.gltf", {}, glm::vec4(1.0f)}};
  Shot shot = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 0, 0), 2));

  assets.put("models/quad.png", flatPng(0, 0, 255));
  assets.edit();
  for (int i = 0; i < 40; ++i) {
    shot = stage.shoot(frontCamera(), items, straightOn());
    if (near(stage.pixel(shot, 16, 16), shownColor(0, 0, 1), 2)) {
      break;
    }
    // Until the new model is whole the old picture stays: never a half-loaded one (the missing checker or the loading grey).
    CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 0, 0), 2));
  }
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0, 0, 1), 2));

  // A picture that is not a picture: the import fails, and the last good one is still what is drawn.
  assets.put("models/quad.png", std::vector<std::uint8_t>(37, 0x5A));
  assets.edit();
  for (int i = 0; i < 6; ++i) {
    shot = stage.shoot(frontCamera(), items, straightOn());
    CHECK(near(stage.pixel(shot, 16, 16), shownColor(0, 0, 1), 2));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edited_shader_rebuilds_both_pipelines_and_a_broken_one_keeps_the_last_good_picture") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/white.gltf", {}, glm::vec4(1.0f)}};
  Shot shot = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 2));
  CHECK(stage.pipelines->stats().built == 2);

  // The scene's fragment shader keeps only the green: a new version of the one module that both pipelines come from.
  std::string source = readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/scene.slang");
  std::string const from = "return float4(min(color.rgb * light + draw.emission.rgb, maxSceneRadiance), color.a);";
  REQUIRE(source.find(from) != std::string::npos);
  source.replace(source.find(from), from.size(), "return float4(min(color.rgb * light + draw.emission.rgb, maxSceneRadiance) * float3(0.0, 1.0, 0.0), color.a);");
  assets.putText("shaders/scene.slang", source);
  assets.edit();
  for (int i = 0; i < 40 && stage.pipelines->stats().built < 4; ++i) {
    shot = stage.shoot(frontCamera(), items, straightOn());
    stage.pipelines->waitIdle();
  }
  shot = stage.shoot(frontCamera(), items, straightOn());
  CHECK(stage.pipelines->stats().built == 4);
  CHECK(stage.pipelines->stats().swapped == 2);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0, 1, 0), 2));

  // A shader that does not compile: the module stays the last good one, nothing is rebuilt, and the picture is the same.
  assets.putText("shaders/scene.slang", "this is not a shader {");
  assets.edit();
  for (int i = 0; i < 6; ++i) {
    shot = stage.shoot(frontCamera(), items, straightOn());
    stage.pipelines->waitIdle();
  }
  CHECK(stage.pipelines->stats().built == 4);
  CHECK(stage.pipelines->stats().failed == 0);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0, 1, 0), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("draws_past_the_frames_buffer_are_left_out_and_counted") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets, {.maxDraws = 2});
  std::vector<Item> items;
  for (int i = 0; i < 3; ++i) {
    Item item{"models/white.gltf", {}, glm::vec4(1.0f)};
    item.placement.position = {0.0, 0.0, -static_cast<double>(i)};
    items.push_back(item);
  }
  Shot const shot = stage.settle(frontCamera(), items, straightOn());
  CHECK(shot.stats.drawn == 2);
  CHECK(shot.stats.overflow == 1);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_frame_slot_past_the_scene_passs_buffers_draws_nothing_and_is_a_failed_check_and_the_last_slot_it_has_still_draws") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  // The executor has three slots and the scene pass two buffers: a frame run on the third is one the pass cannot draw.
  SceneStage stage(world, assets, {.executorSlots = 3});
  std::vector<Item> const items{Item{"models/white.gltf", {}, glm::vec4(1.0f)}};
  Shot const settled = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(settled.stats.drawn == 1);
  CHECK(near(stage.pixel(settled, 16, 16), shownColor(1, 1, 1), 2));

  failedSceneChecks = 0;
  Shot past;
  {
    assertion::ScopedHandler const handler(&countSceneFailure);
    stage.runSlot = 2;
    past = stage.shoot(frontCamera(), items, straightOn());
    stage.runSlot.reset();
  }
  CHECK(failedSceneChecks == 1);
  CHECK(past.stats.drawn == 0);
  CHECK(past.presented);
  CHECK(near(stage.pixel(past, 16, 16), shownColor(0, 0, 0), 2)); // the scene's clear colour: nothing was drawn over it

  // The last slot the pass has still draws, and says nothing.
  stage.runSlot = 1;
  Shot const last = stage.shoot(frontCamera(), items, straightOn());
  stage.runSlot.reset();
  CHECK(failedSceneChecks == 1);
  CHECK(last.stats.drawn == 1);
  CHECK(near(stage.pixel(last, 16, 16), shownColor(1, 1, 1), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_scene_pass_warns_with_the_number_of_draws_that_did_not_fit_and_says_nothing_when_they_all_fit") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  auto const sceneWarnings = [](logging::MemorySink &sink) {
    std::vector<std::string> messages;
    for (logging::MemorySink::Entry const &entry : sink.entries()) {
      if (entry.channel == "render.scene" && entry.level >= logging::Level::Warning) {
        messages.push_back(entry.message);
      }
    }
    return messages;
  };
  auto const item = [](double z) {
    Item made{"models/white.gltf", {}, glm::vec4(1.0f)};
    made.placement.position = {0.0, 0.0, z};
    return made;
  };

  {
    // Three draws for a buffer of two: each frame that has them all says that one was left out, and the frames before the model is found, with nothing to draw, say nothing.
    auto const sink = std::make_shared<logging::MemorySink>();
    logging::ScopedSink const scoped(sink);
    SceneStage stage(world, assets, {.maxDraws = 2});
    Shot const shot = stage.settle(frontCamera(), {item(0.0), item(-1.0), item(-2.0)}, straightOn());
    REQUIRE(shot.stats.overflow == 1);
    std::vector<std::string> const warnings = sceneWarnings(*sink);
    REQUIRE_FALSE(warnings.empty());
    for (std::string const &message : warnings) {
      CHECK(message == "1 draws do not fit the frame's buffer of 2: they are left out");
    }
  }
  {
    // One draw for a buffer of two: nothing is left out, so nothing is said, frame after frame.
    auto const sink = std::make_shared<logging::MemorySink>();
    logging::ScopedSink const scoped(sink);
    SceneStage stage(world, assets, {.maxDraws = 2});
    Shot const shot = stage.settle(frontCamera(), {item(0.0)}, straightOn());
    REQUIRE(shot.stats.drawn == 1);
    CHECK(shot.stats.overflow == 0);
    CHECK(sceneWarnings(*sink).empty());
    stage.flush(frontCamera(), {item(0.0)}, straightOn(), 3);
    CHECK(sceneWarnings(*sink).empty());
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_scene_can_be_drawn_at_another_size_and_the_pool_gives_the_old_images_slot_back") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/white.gltf", {}, glm::vec4(1.0f)}};
  Shot shot = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  stage.flush(frontCamera(), items, straightOn());
  std::uint32_t const liveWith = stage.set->counts().live;

  for (std::uint32_t const pixels : {16u, 48u, 32u}) {
    stage.makeTargets(world, pixels, pixels);
    shot = stage.settle(frontCamera(), items, straightOn());
    CHECK(shot.stats.drawn == 1);
    CHECK(shot.pixels.size() == std::size_t{pixels} * pixels * 4);
    CHECK(near(stage.pixel(shot, pixels / 2, pixels / 2), shownColor(1, 1, 1), 2));
  }
  // The pool keeps an image a few rounds of its slot and then lets it go, with its bindless slot: after enough frames at the last size
  // the live count is what it was with the first one (an HDR image in the set for each frame slot).
  stage.flush(frontCamera(), items, straightOn());
  CHECK(stage.set->counts().live == liveWith);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_node_above_the_mesh_moves_it_and_a_primitive_with_no_material_is_white") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("nested", "[0.25,0.25,0.25,1]", {}, {.noMaterial = true, .nested = true});
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Shot const shot = stage.settle(frontCamera(), {{"models/nested.gltf", {}, glm::vec4(1.0f)}}, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  // Half a metre along x at two metres from a 90 degree camera is a quarter of the half-width: 4 pixels of 32. The quad covers 12 to 28.
  CHECK(near(stage.pixel(shot, 14, 16), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 26, 16), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 10, 16), Pixel{0, 0, 0, 255}, 2));
  CHECK(near(stage.pixel(shot, 30, 16), Pixel{0, 0, 0, 255}, 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_sampler_that_repeats_tiles_the_picture_where_one_that_clamps_stretches_its_edge") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("tiles", "[1,1,1,1]", fourColorPng(), {.uvMax = 2.0f, .wrap = 10497});
  assets.putQuad("edge", "[1,1,1,1]", fourColorPng(), {.uvMax = 2.0f, .wrap = 33071});
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  // The quad covers 8 to 24; the picture, repeated, has two texels of 4 pixels in each of its two repeats along each side.
  Shot shot = stage.settle(frontCamera(), {{"models/tiles.gltf", {}, glm::vec4(1.0f)}}, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 10, 10), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(shot, 14, 10), shownColor(0, 1, 0), 2));
  CHECK(near(stage.pixel(shot, 10, 14), shownColor(0, 0, 1), 2));
  CHECK(near(stage.pixel(shot, 14, 14), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 18, 10), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(shot, 22, 10), shownColor(0, 1, 0), 2));
  CHECK(near(stage.pixel(shot, 18, 18), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(shot, 22, 22), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 22, 14), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 18, 22), shownColor(0, 0, 1), 2));
  // Clamped, the same coordinates past 1 give the last texel: the picture once, then its right and bottom edge stretched.
  shot = stage.settle(frontCamera(), {{"models/edge.gltf", {}, glm::vec4(1.0f)}}, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 10, 10), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(shot, 14, 10), shownColor(0, 1, 0), 2));
  CHECK(near(stage.pixel(shot, 18, 10), shownColor(0, 1, 0), 2));
  CHECK(near(stage.pixel(shot, 18, 18), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 10, 22), shownColor(0, 0, 1), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_wide_target_keeps_its_proportions_and_the_clear_colour_is_the_background") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets, {.width = 64, .height = 32, .clear = {0.25f, 0.5f, 0.75f, 1.0f}});
  Shot const shot = stage.settle(frontCamera(), {{"models/white.gltf", {}, glm::vec4(1.0f)}}, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  REQUIRE(shot.pixels.size() == 64 * 32 * 4);
  // The field of view is the vertical one: the quad, 2 metres at 2 metres, is half the height and a square, 16 pixels, in the middle.
  Pixel const background = shownColor(0.25, 0.5, 0.75);
  CHECK(near(stage.pixel(shot, 32, 16), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 25, 9), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 38, 22), shownColor(1, 1, 1), 2));
  CHECK(near(stage.pixel(shot, 22, 16), background, 2));
  CHECK(near(stage.pixel(shot, 42, 16), background, 2));
  CHECK(near(stage.pixel(shot, 32, 6), background, 2));
  CHECK(near(stage.pixel(shot, 32, 26), background, 2));
  CHECK(near(stage.pixel(shot, 2, 2), background, 2));
  CHECK(near(stage.pixel(shot, 61, 29), background, 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_exposure_scales_what_the_tone_curve_is_given_and_the_encoding_flag_leaves_the_curve_unencoded") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/white.gltf", {}, glm::vec4(1.0f)}};
  // A value of 1 through Reinhard is a half; not encoded, that is a byte of 128 (127.5), encoded 188.
  Shot shot = stage.settle(frontCamera(), items, straightOn(), 1.0f, false);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{128, 128, 128, 255}, 1));
  shot = stage.settle(frontCamera(), items, straightOn(), 3.0f, false);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{191, 191, 191, 255}, 1));
  shot = stage.settle(frontCamera(), items, straightOn(), 0.0f, true);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 1));
  shot = stage.settle(frontCamera(), items, straightOn(), 1.0f, true);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 1));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_scene_pass_refuses_no_frame_in_flight_and_no_draw") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  CHECK_FALSE(ScenePass::create(*world.device, *stage.set, *stage.pipelines, 0, {}).has_value());
  CHECK_FALSE(ScenePass::create(*world.device, *stage.set, *stage.pipelines, 2, {.maxDraws = 0}).has_value());
  CHECK(ScenePass::create(*world.device, *stage.set, *stage.pipelines, 1, {.maxDraws = 1}).has_value());
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("two_models_in_one_pool_are_drawn_from_their_own_ranges_of_indices") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("plain", "[1,1,1,1]");
  assets.putQuad("flipped", "[1,1,1,1]", {}, {.reversed = true});
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Sun ambientOnly = straightOn();
  ambientOnly.color = {0.0f, 0.0f, 0.0f};
  ambientOnly.ambient = {1.0f, 1.0f, 1.0f};
  Shot shot = stage.settle(frontCamera(), {{"models/plain.gltf", {}, glm::vec4(1.0f)}}, ambientOnly);
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 2));

  // The second model winds its triangles the other way round: from the front it shows its back and is culled, from behind it shows.
  Item flipped{"models/flipped.gltf", {}, glm::vec4(1.0f)};
  shot = stage.settle(frontCamera(), {flipped}, ambientOnly);
  REQUIRE(shot.stats.drawn == 1);
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 2));
  flipped.placement.orientation = universe::axisAngle({0.0, 1.0, 0.0}, 2.0 * halfPi);
  shot = stage.settle(frontCamera(), {flipped}, ambientOnly);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1, 1, 1), 2));
  // In one frame each keeps its own: the plain one shows, the flipped one stays culled beside it.
  Item plain{"models/plain.gltf", {}, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)};
  plain.placement.position = {-1.0, 0.0, 0.0};
  flipped.placement.orientation = glm::dquat(1.0, 0.0, 0.0, 0.0);
  flipped.placement.position = {1.0, 0.0, 0.0};
  shot = stage.settle(frontCamera(), {plain, flipped}, ambientOnly);
  REQUIRE(shot.stats.drawn == 2);
  CHECK(near(stage.pixel(shot, 10, 16), shownColor(1, 0, 0), 2));
  CHECK(near(stage.pixel(shot, 22, 16), Pixel{0, 0, 0, 255}, 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_model_that_is_not_ready_adds_no_draws") {
  GPU_WORLD(world);
  auto set = BindlessSet::create(*world.device, {});
  REQUIRE_MESSAGE(set.has_value(), set.error());
  // One primitive whose mesh was never filled, on a node that draws it.
  GpuModel model(**set);
  model.primitives.emplace_back();
  model.meshRanges.push_back({0, 1});
  ModelNode drawn;
  drawn.mesh = 0;
  model.nodes.push_back(drawn);
  REQUIRE_FALSE(model.ready());

  universe::FrameTree tree;
  universe::FrameId const root = tree.add(universe::FrameDesc{});
  std::vector<universe::Pose> locals(tree.size());
  tree.evaluateLocal(universe::Time{}, locals);
  Camera camera;
  camera.frame = root;
  Placement placement;
  placement.frame = root;
  SceneList list;
  CHECK(list.add(tree, locals, camera, placement, model) == 0);
  CHECK(list.data().empty());
  CHECK(list.calls().empty());
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("on_a_frame_with_an_upload_the_mesh_pool_is_made_ready_for_the_draws_before_the_scene_pass_and_not_left_to_the_end_of_the_frame") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/quad.gltf", {}, glm::vec4(1.0f)}};
  Shot const shot = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  REQUIRE(stage.lastUploadRun.recorded);
  graph::Plan const &plan = stage.lastUploadPlan;
  REQUIRE(plan.ok());

  // The scene pass declares that it reads the mesh pool, so the graph puts the barrier from the copy to the vertex pulling in front of it. Take
  // the declaration away and the same number of barriers is still made, but the pool's second one is left to the end of the frame, after the
  // draws that needed it (the vertices are read by address, which the validation layer cannot follow: only the plan shows it).
  auto memoryBarriersBefore = [&](std::string const &name) {
    std::vector<graph::PlannedBarrier> found;
    for (graph::PlannedPass const &planned : plan.passes) {
      if (planned.name == name) {
        for (graph::PlannedBarrier const &barrier : planned.barriers) {
          if (barrier.kind == graph::ResourceKind::Memory) {
            found.push_back(barrier);
          }
        }
      }
    }
    return found;
  };
  std::vector<graph::PlannedBarrier> const beforeUpload = memoryBarriersBefore("upload");
  std::vector<graph::PlannedBarrier> const beforeScene = memoryBarriersBefore("scene");
  REQUIRE(beforeUpload.size() == 1);
  REQUIRE(beforeScene.size() == 1);
  CHECK(plan.resources[beforeUpload[0].resource].name == "mesh pool");
  CHECK(beforeUpload[0].from.value_or(graph::Usage::ColorWrite) == graph::Usage::GeometryRead);
  CHECK(beforeUpload[0].to == graph::Usage::TransferDst);
  CHECK(plan.resources[beforeScene[0].resource].name == "mesh pool");
  CHECK(beforeScene[0].from.value_or(graph::Usage::ColorWrite) == graph::Usage::TransferDst);
  CHECK(beforeScene[0].to == graph::Usage::GeometryRead);
  CHECK(memoryBarriersBefore("present").empty());
  for (graph::PlannedBarrier const &barrier : plan.finalBarriers) {
    CHECK(barrier.kind != graph::ResourceKind::Memory);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_scene_frame_through_the_graph_has_the_hand_written_frames_barriers_in_fewer_calls") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/quad.gltf", {}, glm::vec4(1.0f)}};
  Shot const shot = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(shot.stats.drawn == 1);
  stage.shoot(frontCamera(), items, straightOn());

  // The hand-written frame of ADR 010 had five image transitions, each its own call: the HDR image to the attachment layout, the depth
  // image to its layout, the HDR image to the shader-read layout, the target to the attachment layout and the target to the copy source
  // (and, on a frame with an upload, the uploader's one memory barrier for the buffers: a sixth).
  constexpr std::uint32_t handWrittenBarriers = 5;
  constexpr std::uint32_t handWrittenCalls = 5;
  graph::ExecuteStats const &steady = stage.lastRun;
  REQUIRE(steady.recorded);
  CHECK(steady.passes == 2);
  CHECK(steady.transients == 2);
  CHECK(steady.barriers <= handWrittenBarriers);
  CHECK(steady.barrierCalls <= handWrittenCalls);
  MESSAGE("steady frame: ", steady.barriers, " barriers in ", steady.barrierCalls, " calls (hand-written: ", handWrittenBarriers, " in ", handWrittenCalls, ")");
  CHECK(steady.barriers == 5);
  CHECK(steady.barrierCalls == 3);

  // A frame with an upload has the pool's two more: out of the state it is read in for the copy and back for the draws. That is one
  // entry more than the hand-written frame (6) in two calls fewer, and the uploader's own barrier, which stays because the textures it
  // uploads are outside the graph, comes on top of both: ADR 011 says so in its Result.
  graph::ExecuteStats const &upload = stage.lastUploadRun;
  REQUIRE(upload.recorded);
  CHECK(upload.passes == 3);
  CHECK(upload.barrierCalls < handWrittenCalls + 1);
  MESSAGE("upload frame: ", upload.barriers, " barriers in ", upload.barrierCalls, " calls (hand-written: ", handWrittenBarriers + 1, " in ", handWrittenCalls + 1, ")");
  CHECK(upload.barriers == steady.barriers + 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

// --- A tile of the generation graph (Docs/adr/014-generation-graph.md, section E): the mesh that `gen::buildTileMesh` makes, drawn through the same scene pass ---

namespace {

/** The ramp: four texels, red, green, blue and white, each a quarter of the way along. */
std::vector<std::uint8_t> rampPng() {
  std::vector<std::uint8_t> const pixels{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
  return support::png(4, 1, pixels);
}

gen::Generator s3Generator() {
  auto compiled = gen::compileGenerator(gen_test::s3Document(), gen_test::palette());
  REQUIRE_MESSAGE(compiled.has_value(), (compiled.has_value() ? std::string() : compiled.error().text()));
  return std::move(*compiled);
}

/** The mesh of a tile of `side` x `side` samples, 4 apart, whose heights are `height(column, row)`, over the rules of spike S3 (a surface from 2 to 124). */
template <class F> gen::TileMeshData tileMeshOf(std::uint32_t count, F const &height) {
  gen::TileSamples samples;
  samples.request.count = count;
  samples.request.spacing = 4.0;
  samples.heights.resize(static_cast<std::size_t>(count) * count);
  for (std::uint32_t row = 0; row < count; ++row) {
    for (std::uint32_t column = 0; column < count; ++column) {
      samples.heights[static_cast<std::size_t>(row) * count + column] = height(column, row);
    }
  }
  return gen::buildTileMesh(s3Generator(), samples);
}

/** The pool's mesh of a tile, its copies queued on the stage's uploader. */
Mesh uploadTile(SceneStage &stage, gen::TileMeshData const &data) {
  auto made = stage.pool->create(
      *stage.uploader, std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(data.vertices.data()), data.vertices.size() * sizeof(gen::TileVertex)),
      static_cast<std::uint32_t>(data.vertices.size()), static_cast<std::uint32_t>(sizeof(gen::TileVertex)), std::span<std::uint32_t const>(data.indices));
  REQUIRE(made.has_value());
  return std::move(*made);
}

/** The same triangles wound the other way: seen from above this tile shows its back. */
gen::TileMeshData reversed(gen::TileMeshData data) {
  for (std::size_t i = 0; i + 2 < data.indices.size(); i += 3) {
    std::swap(data.indices[i + 1], data.indices[i + 2]);
  }
  return data;
}

/** A camera over the middle of a 32 m square at the origin's plane, seeing it and a little more, looking down (or, turned about x, up). */
Camera overTile(double z, bool lookingUp = false) {
  Camera camera;
  camera.frame = 0;
  camera.position = {16.0, 16.0, z};
  camera.verticalFov = static_cast<float>(2.0 * std::atan(17.0 / std::abs(z - 78.0)));
  camera.nearPlane = 1.0f;
  if (lookingUp) {
    camera.orientation = universe::axisAngle({1.0, 0.0, 0.0}, 2.0 * halfPi);
  }
  return camera;
}

/** Shoots until the tile and the ramp's model have both arrived (two draws), at most 40 frames. */
Shot shootTile(SceneStage &stage, Camera const &camera, std::vector<Item> const &items, Sun const &sun, std::uint32_t draws = 2) {
  Shot shot = stage.settle(camera, items, sun);
  for (int i = 0; i < 40 && shot.stats.drawn < draws; ++i) {
    shot = stage.shoot(camera, items, sun);
  }
  return shot;
}

} // namespace

TEST_CASE("a_tile_mesh_is_drawn_from_above_with_its_heights_in_the_ramp_the_right_way_round_and_is_culled_from_below") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  // Nine by nine samples, 32 m across: three plateaus each way, three samples wide (two cells and the slope between), at heights that put the ramp's texel 1, 2 or 3 under
  // them, (the height - 2) / 122 being 0.375, 0.625 and 0.875, and the plateau of block (bx, by) is of the colour (bx + by) mod 3.
  float const heights[3] = {47.75f, 78.25f, 108.75f};
  gen::TileMeshData const data = tileMeshOf(9, [&](std::uint32_t column, std::uint32_t row) { return heights[(column / 3 + row / 3) % 3]; });
  Mesh tile = uploadTile(stage, data);
  Mesh backwards = uploadTile(stage, reversed(data));
  bool useBackwards = false;
  // The ramp's model is only borrowed for its slot and its sampler: it is placed far outside the view.
  Item ramp{"models/ramp.gltf", {}, glm::vec4(1.0f)};
  ramp.placement.position = {5000.0, 5000.0, 0.0};
  stage.extraDraws = [&](SceneList &list, Camera const &camera) {
    std::shared_ptr<GpuModel const> const model = stage.gpuModels->find("models/ramp.gltf");
    if (!model) {
      return;
    }
    GpuMaterial const &material = model->materials.at(0);
    list.addMesh(stage.tree, stage.locals, camera, Placement{}, useBackwards ? backwards : tile, glm::vec4(1.0f), material.baseColorTexture, material.baseColorSampler);
  };

  // From above: each plateau is its colour, with +x to the right and +y up the picture (the image's row 0 is the top).
  Shot shot = shootTile(stage, overTile(1000.0), {ramp}, straightOn());
  REQUIRE(shot.stats.drawn == 2);
  Pixel const colors[3] = {shownColor(0, 1, 0), shownColor(0, 0, 1), shownColor(1, 1, 1)};
  std::uint32_t const columnsOf[3] = {4, 16, 28};
  std::uint32_t const rowsOf[3] = {28, 16, 4}; // block row 0 is the bottom of the picture
  for (std::uint32_t by = 0; by < 3; ++by) {
    for (std::uint32_t bx = 0; bx < 3; ++bx) {
      CAPTURE(bx);
      CAPTURE(by);
      CHECK(near(stage.pixel(shot, columnsOf[bx], rowsOf[by]), colors[(bx + by) % 3], 2));
    }
  }

  // From below the tile is seen from behind: culled, the background shows. A mesh wound the other way is the one that shows from below, and is culled from above.
  shot = shootTile(stage, overTile(-1000.0, true), {ramp}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 0));
  CHECK(near(stage.pixel(shot, 4, 4), Pixel{0, 0, 0, 255}, 0));
  useBackwards = true;
  shot = shootTile(stage, overTile(-1000.0, true), {ramp}, straightOn());
  CHECK(!near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 0));
  shot = shootTile(stage, overTile(1000.0), {ramp}, straightOn());
  CHECK(near(stage.pixel(shot, 16, 16), Pixel{0, 0, 0, 255}, 0));
  CHECK(near(stage.pixel(shot, 4, 4), Pixel{0, 0, 0, 255}, 0));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_tile_mesh_is_lit_by_the_slope_of_its_field_the_normal_the_mesh_carries_against_the_sun") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  // Rising 2 each column and 3 each row, 4 apart: the slope is 0.5 and 0.75 and the normal is (-0.5, -0.75, 1) over its length, the square root of 1.8125, everywhere, the border included.
  gen::TileMeshData const data = tileMeshOf(9, [](std::uint32_t column, std::uint32_t row) { return 40.0f + 2.0f * static_cast<float>(column) + 3.0f * static_cast<float>(row); });
  Mesh tile = uploadTile(stage, data);
  Item ramp{"models/ramp.gltf", {}, glm::vec4(1.0f)};
  ramp.placement.position = {5000.0, 5000.0, 0.0};
  stage.extraDraws = [&](SceneList &list, Camera const &camera) {
    // No texture: the colour is the draw's own, white.
    if (stage.gpuModels->find("models/ramp.gltf")) {
      list.addMesh(stage.tree, stage.locals, camera, Placement{}, tile, glm::vec4(1.0f));
    }
  };
  double const length = std::sqrt(0.5 * 0.5 + 0.75 * 0.75 + 1.0);
  Sun sun = straightOn();
  Camera const camera = overTile(1000.0);
  // The sun straight above: the cosine of the angle between the normal and +z is 1 over the length.
  Shot shot = shootTile(stage, camera, {ramp}, sun);
  REQUIRE(shot.stats.drawn == 2);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1.0 / length, 1.0 / length, 1.0 / length), 2));
  CHECK(near(stage.pixel(shot, 3, 29), shownColor(1.0 / length, 1.0 / length, 1.0 / length), 2)); // near a corner of the border: the same plane
  // The sun along the normal: the whole of it.
  sun.direction = {static_cast<float>(-0.5 / length), static_cast<float>(-0.75 / length), static_cast<float>(1.0 / length)};
  shot = shootTile(stage, camera, {ramp}, sun);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1.0, 1.0, 1.0), 2));
  // The sun tilted: (0.6, 0, 0.8) against (-0.5, -0.75, 1) is (-0.3 + 0.8) over the length.
  sun.direction = {0.6f, 0.0f, 0.8f};
  shot = shootTile(stage, camera, {ramp}, sun);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(0.5 / length, 0.5 / length, 0.5 / length), 2));
  // And tilted the other way: (-0.6, 0, 0.8) is (0.3 + 0.8) over the length.
  sun.direction = {-0.6f, 0.0f, 0.8f};
  shot = shootTile(stage, camera, {ramp}, sun);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1.1 / length, 1.1 / length, 1.1 / length), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_tile_that_is_not_ready_adds_no_draw_and_a_replaced_tile_retires_the_old_mesh_without_a_validation_message") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets);
  Item ramp{"models/ramp.gltf", {}, glm::vec4(1.0f)};
  ramp.placement.position = {5000.0, 5000.0, 0.0};
  gen::TileMeshData const flat = tileMeshOf(9, [](std::uint32_t, std::uint32_t) { return 80.0f; });
  std::optional<Mesh> tile = uploadTile(stage, flat);
  CHECK_FALSE(tile->ready()); // the copies are queued, not done
  SceneList scratch;
  CHECK(scratch.addMesh(stage.tree, stage.locals, overTile(1000.0), Placement{}, *tile, glm::vec4(1.0f)) == 0);
  // A scene with no tile draws none (the view of the scene lets go of its mesh when the terrain goes), so the hook asks.
  stage.extraDraws = [&](SceneList &list, Camera const &camera) {
    if (tile) {
      list.addMesh(stage.tree, stage.locals, camera, Placement{}, *tile, glm::vec4(1.0f));
    }
  };
  Shot shot = shootTile(stage, overTile(1000.0), {ramp}, straightOn());
  REQUIRE(shot.stats.drawn == 2);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1.0, 1.0, 1.0), 2));
  // The next edit's tile: a new mesh is put where the old one was drawn, and the old one is let go of (the retirer frees it after the frames that may read it).
  gen::TileMeshData const lower = tileMeshOf(9, [](std::uint32_t, std::uint32_t) { return 50.0f; });
  tile = uploadTile(stage, lower);
  for (int i = 0; i < 12; ++i) {
    shot = stage.shoot(overTile(1000.0), {ramp}, straightOn());
  }
  CHECK(shot.stats.drawn == 2);
  CHECK(near(stage.pixel(shot, 16, 16), shownColor(1.0, 1.0, 1.0), 2));
  tile.reset();
  for (int i = 0; i < 6; ++i) {
    shot = stage.shoot(overTile(1000.0), {ramp}, straightOn());
  }
  CHECK(shot.stats.drawn == 1); // only the ramp's quad is left
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

// --- The far terrain of a planet (Docs/adr/015-far-terrain-on-a-sphere.md, item 5 of the tests): the tiles of a sphere drawn camera-relative through the same scene pass ---

namespace {

/** The picture's side: big enough for a disc of 38 pixels and for a seam a few pixels wide, small enough that a frame is quick. */
constexpr std::uint32_t planetPicture = 96;

planet::TileKey keyOf(unsigned face, unsigned level, std::uint32_t i, std::uint32_t j) {
  planet::TileKey key;
  key.face = static_cast<std::uint8_t>(face);
  key.level = static_cast<std::uint8_t>(level);
  key.i = i;
  key.j = j;
  return key;
}

/** Every tile of one level of the six faces: the sphere once over. */
std::vector<planet::TileKey> tilesOfLevel(unsigned level) {
  std::vector<planet::TileKey> keys;
  std::uint32_t const across = std::uint32_t{1} << level;
  for (unsigned face = 0; face < 6; ++face) {
    for (std::uint32_t j = 0; j < across; ++j) {
      for (std::uint32_t i = 0; i < across; ++i) {
        keys.push_back(keyOf(face, level, i, j));
      }
    }
  }
  return keys;
}

/** The sphere in tiles of level 1 with each of `split` replaced by its four children: T-junctions where a finer tile meets a coarser one. */
std::vector<planet::TileKey> splitTiles(std::vector<planet::TileKey> const &split) {
  std::vector<planet::TileKey> keys;
  for (planet::TileKey const key : tilesOfLevel(1)) {
    if (std::ranges::find(split, key) == split.end()) {
      keys.push_back(key);
      continue;
    }
    for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
      keys.push_back(planet::childOf(key, quadrant));
    }
  }
  return keys;
}

/** The meshes of the tiles, made as the streamer makes them: the samples of the planet's graph, then `buildTileMesh`. */
std::vector<planet::TileMeshData> meshesOf(planet_test::TestPlanet const &world, std::vector<planet::TileKey> const &keys) {
  std::vector<planet::TileMeshData> meshes;
  meshes.reserve(keys.size());
  for (planet::TileKey const key : keys) {
    meshes.push_back(planet::buildTileMesh(world.shape, planet::sampleTile(world.program, world.height, world.shape, key)));
  }
  return meshes;
}

/** One tile of the planet in the pool, and the point of the body frame it is placed at. */
struct PlanetTile {
  Mesh mesh;
  glm::dvec3 centre{0.0};
};

/**
 * The meshes in the stage's pool. The staging ring is 8 MiB, so after about 3 MiB of copies `flush` is called (a frame that records them and waits); `skirts` false keeps only the
 * grid's indices, the control of the seams' test.
 */
std::vector<PlanetTile> uploadPlanet(SceneStage &stage, std::vector<planet::TileMeshData> const &meshes, bool skirts, std::function<void()> const &flush) {
  std::vector<PlanetTile> tiles;
  tiles.reserve(meshes.size());
  std::size_t queued = 0;
  for (planet::TileMeshData const &data : meshes) {
    std::span<std::uint32_t const> indices(data.indices);
    if (!skirts) {
      indices = indices.first(data.gridIndexCount);
    }
    std::size_t const bytes = data.vertices.size() * sizeof(gen::TileVertex) + indices.size() * sizeof(std::uint32_t);
    if (queued + bytes > (std::size_t{3} << 20)) {
      flush();
      queued = 0;
    }
    auto made = stage.pool->create(
        *stage.uploader, std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(data.vertices.data()), data.vertices.size() * sizeof(gen::TileVertex)),
        static_cast<std::uint32_t>(data.vertices.size()), static_cast<std::uint32_t>(sizeof(gen::TileVertex)), indices);
    REQUIRE(made.has_value());
    tiles.push_back(PlanetTile{std::move(*made), data.centre});
    queued += bytes;
  }
  flush();
  return tiles;
}

/** Which tiles the frame draws, and in which frame they are placed. */
struct PlanetDraw {
  std::vector<PlanetTile> const *tiles = nullptr;
  universe::FrameId frame = 0;
};

/** The hook that adds each tile to the frame's list, with the ramp model's texture and sampler (the model itself is placed behind the camera, where nothing shows it). */
void installPlanet(SceneStage &stage, PlanetDraw const &what) {
  stage.extraDraws = [&stage, &what](SceneList &list, Camera const &camera) {
    std::shared_ptr<GpuModel const> const model = stage.gpuModels->find("models/ramp.gltf");
    if (!model || what.tiles == nullptr) {
      return;
    }
    GpuMaterial const &material = model->materials.at(0);
    for (PlanetTile const &tile : *what.tiles) {
      Placement placement;
      placement.frame = what.frame;
      placement.position = tile.centre;
      list.addMesh(stage.tree, stage.locals, camera, placement, tile.mesh, glm::vec4(1.0f), material.baseColorTexture, material.baseColorSampler);
    }
  };
}

/** A camera at `position` looking at `target`, with `up` above it, in `frame`. */
Camera lookingAt(universe::FrameId frame, glm::dvec3 const &position, glm::dvec3 const &target, glm::dvec3 const &up, float fov, float nearPlane) {
  Camera camera;
  camera.frame = frame;
  camera.position = position;
  glm::dvec3 const forward = glm::normalize(target - position);
  glm::dvec3 const right = glm::normalize(glm::cross(forward, up));
  glm::dvec3 const above = glm::cross(right, forward);
  camera.orientation = glm::quat_cast(glm::dmat3(right, above, -forward));
  camera.verticalFov = fov;
  camera.nearPlane = nearPlane;
  return camera;
}

/** The ramp's model, 500 m behind the camera: the stage loads it for its texture, and the near plane clips it. */
Item rampBehind(Camera const &camera) {
  Item ramp{"models/ramp.gltf", {}, glm::vec4(1.0f)};
  ramp.placement.frame = camera.frame;
  ramp.placement.position = camera.position + camera.orientation * glm::dvec3(0.0, 0.0, 500.0);
  return ramp;
}

/** A frame where `tiles` meshes and the ramp's quad were all drawn (at most 60 frames for the copies and the pipeline). */
Shot shootPlanet(SceneStage &stage, Camera const &camera, Sun const &sun, std::size_t tiles) {
  std::vector<Item> const items{rampBehind(camera)};
  Shot shot = stage.settle(camera, items, sun);
  for (int i = 0; i < 60 && shot.stats.drawn < tiles + 1; ++i) {
    shot = stage.shoot(camera, items, sun);
  }
  return shot;
}

/** Light that leaves no lit pixel black: a quarter of it is ambient, so a ramp colour (never black) shows in every pixel a tile covers. */
Sun planetSun(glm::dvec3 const &towards) {
  Sun sun;
  sun.direction = glm::vec3(glm::normalize(towards));
  sun.color = glm::vec3(0.8f);
  sun.ambient = glm::vec3(0.2f);
  return sun;
}

bool isBackground(Pixel pixel) { return near(pixel, Pixel{0, 0, 0, 255}, 0); }

std::uint32_t backgroundPixels(SceneStage const &stage, Shot const &shot) {
  std::uint32_t count = 0;
  for (std::uint32_t y = 0; y < planetPicture; ++y) {
    for (std::uint32_t x = 0; x < planetPicture; ++x) {
      count += isBackground(stage.pixel(shot, x, y)) ? 1u : 0u;
    }
  }
  return count;
}

glm::dvec3 upHintFor(glm::dvec3 const &direction) { return std::abs(direction.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0); }

} // namespace

TEST_CASE("a_planet_from_orbit_is_a_disc_of_the_size_the_camera_gives_it_with_no_hole_and_the_ramp_colour_where_the_camera_looks") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  planet_test::TestPlanet const planetWorld = planet_test::makeTestPlanet(16);
  planet::Shape const &shape = planetWorld.shape;
  std::vector<planet::TileKey> const keys = tilesOfLevel(1);
  std::vector<planet::TileMeshData> const meshes = meshesOf(planetWorld, keys);

  // The tile to look at: one whose middle vertex has a ramp texel that its four neighbours share and that is not at the edge of the texel, so that the colour of the centre pixel
  // does not depend on the half pixel of where its ray falls. A texel other than the sea's is preferred (the sea is one flat colour), and any will do if there is none.
  std::uint32_t const gridSide = shape.cells + 1;
  std::uint32_t const middle = (shape.cells / 2) * gridSide + shape.cells / 2;
  std::size_t chosen = meshes.size();
  int texel = -1;
  for (int pass = 0; pass < 2 && chosen == meshes.size(); ++pass) {
    for (std::size_t n = 0; n < meshes.size() && chosen == meshes.size(); ++n) {
      auto const place = [&](std::uint32_t index) { return meshes[n].vertices[index].texcoord[0] * 4.0f; };
      auto const texelOf = [&](std::uint32_t index) { return std::min(3, static_cast<int>(std::floor(place(index)))); };
      float const fraction = place(middle) - std::floor(place(middle));
      bool agrees = fraction > 0.15f && fraction < 0.85f;
      for (std::uint32_t const neighbour : {middle - 1, middle + 1, middle - gridSide, middle + gridSide}) {
        agrees = agrees && texelOf(neighbour) == texelOf(middle);
      }
      if (agrees && (pass == 1 || texelOf(middle) != 1)) {
        chosen = n;
        texel = texelOf(middle);
      }
    }
  }
  REQUIRE_MESSAGE(chosen < meshes.size(), "no tile of the sphere has a uniform ramp texel under its middle vertex");
  INFO("looking at ", planet::describe(keys[chosen]), ", ramp texel ", texel);

  // The camera is three radii out on the line through that tile's middle, looking at the centre; its field makes the disc 0.8 of the picture's half height: a sphere of radius R seen
  // from D has the angular radius asin(R / D), and a pinhole puts its limb at tan(that) / tan(fov / 2) of the half height.
  glm::dvec3 const toward = planet::tileCentreDirection(keys[chosen], shape.cells);
  double const distance = 3.0 * shape.radius;
  double const limb = std::tan(std::asin(shape.radius / distance));
  float const fov = static_cast<float>(2.0 * std::atan(limb / 0.8));
  Camera const camera = lookingAt(0, toward * distance, glm::dvec3(0.0), upHintFor(toward), fov, 1000.0f);
  double const half = planetPicture / 2.0;
  double const discRadius = 0.8 * half;

  std::vector<PlanetTile> tiles;
  PlanetDraw what;
  installPlanet(stage, what);
  Sun const sun = planetSun(toward);
  tiles = uploadPlanet(stage, meshes, true, [&] { stage.shoot(camera, {rampBehind(camera)}, sun); });
  what.tiles = &tiles;
  Shot const shot = shootPlanet(stage, camera, sun, tiles.size());
  REQUIRE(shot.stats.drawn == tiles.size() + 1);

  // Every pixel well inside the disc is a tile and every one well outside it is the background: the sphere is closed (no seam, no face edge, no corner shows a hole) and the
  // tangent mapping's tiles make a sphere of the right size. The two pixels of margin are the limb's chords (a cell of 300 km sags 1.8 km) and the pixel's own size.
  std::uint32_t holes = 0;
  std::uint32_t strays = 0;
  std::uint32_t covered = 0;
  for (std::uint32_t y = 0; y < planetPicture; ++y) {
    for (std::uint32_t x = 0; x < planetPicture; ++x) {
      double const distanceFromMiddle = std::hypot(x + 0.5 - half, y + 0.5 - half);
      bool const isCovered = !isBackground(stage.pixel(shot, x, y));
      covered += isCovered ? 1u : 0u;
      holes += (distanceFromMiddle < discRadius - 2.0 && !isCovered) ? 1u : 0u;
      strays += (distanceFromMiddle > discRadius + 2.0 && isCovered) ? 1u : 0u;
    }
  }
  CHECK(holes == 0);
  CHECK(strays == 0);
  double const area = 3.141592653589793 * discRadius * discRadius;
  CHECK_MESSAGE(std::abs(static_cast<double>(covered) - area) < 0.04 * area, "covered ", covered, " pixels, a disc of ", discRadius, " pixels is ", area);

  // Where the camera looks, the surface faces it: its colour is the ramp's texel (red, green, blue, white) under the full light of the sun and the ambient.
  Pixel const colors[4] = {shownColor(1, 0, 0), shownColor(0, 1, 0), shownColor(0, 0, 1), shownColor(1, 1, 1)};
  CHECK(near(stage.pixel(shot, planetPicture / 2, planetPicture / 2), colors[texel], 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

// --- The marks of edits in the height ramp (Docs/adr/018-edits-overlay-and-far-summary.md, section E): the ramp's picture has three rows and a tile's `v` picks one ---

namespace {

/**
 * The marked ramp in miniature: four columns and three rows. The top row is the dug-out colour (magenta), the middle one the old ramp (red, green, blue, white) and the bottom one the built-up
 * colour (cyan); the two outer rows are one colour across, so that the height's place on the ramp cannot change what they show.
 */
std::vector<std::uint8_t> markedRampPng() {
  std::vector<std::uint8_t> pixels;
  for (int column = 0; column < 4; ++column) {
    pixels.insert(pixels.end(), {255, 0, 255, 255});
  }
  pixels.insert(pixels.end(), {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255});
  for (int column = 0; column < 4; ++column) {
    pixels.insert(pixels.end(), {0, 255, 255, 255});
  }
  return support::png(4, 3, pixels);
}

} // namespace

TEST_CASE("a_tile_whose_samples_carry_marks_shows_the_dug_row_for_a_dug_mark_the_built_row_for_a_built_one_and_the_old_ramp_between_and_with_no_edits") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", markedRampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  planet_test::TestPlanet const planetWorld = planet_test::makeTestPlanet(16);
  planet::Shape const &shape = planetWorld.shape;
  std::vector<planet::TileKey> const keys = tilesOfLevel(1);
  std::vector<planet::TileMeshData> const unmarked = meshesOf(planetWorld, keys);

  // The tile to look at: the same choice as the planet-from-orbit test makes, a tile whose middle vertex has a texel of the old ramp that its four neighbours share and that is not at
  // the texel's edge, so that the colour of the old ramp under the centre pixel is certain.
  std::uint32_t const gridSide = shape.cells + 1;
  std::uint32_t const middle = (shape.cells / 2) * gridSide + shape.cells / 2;
  std::size_t chosen = unmarked.size();
  int texel = -1;
  for (std::size_t n = 0; n < unmarked.size() && chosen == unmarked.size(); ++n) {
    auto const place = [&](std::uint32_t index) { return unmarked[n].vertices[index].texcoord[0] * 4.0f; };
    auto const texelOf = [&](std::uint32_t index) { return std::min(3, static_cast<int>(std::floor(place(index)))); };
    float const fraction = place(middle) - std::floor(place(middle));
    bool agrees = fraction > 0.15f && fraction < 0.85f;
    for (std::uint32_t const neighbour : {middle - 1, middle + 1, middle - gridSide, middle + gridSide}) {
      agrees = agrees && texelOf(neighbour) == texelOf(middle);
    }
    if (agrees) {
      chosen = n;
      texel = texelOf(middle);
    }
  }
  REQUIRE_MESSAGE(chosen < unmarked.size(), "no tile of the sphere has a uniform ramp texel under its middle vertex");
  INFO("looking at ", planet::describe(keys[chosen]), ", ramp texel ", texel);

  // That tile alone, made once for each mark: every sample of it (the apron too) carries the same mark and no change of height.
  planet::TileSamples const samples = planet::sampleTile(planetWorld.program, planetWorld.height, shape, keys[chosen]);
  struct Case {
    float mark;
    char const *name;
    Pixel expected;
  };
  Pixel const dug = shownColor(1, 0, 1);
  Pixel const built = shownColor(0, 1, 1);
  Pixel const old = std::array<Pixel, 4>{shownColor(1, 0, 0), shownColor(0, 1, 0), shownColor(0, 0, 1), shownColor(1, 1, 1)}[static_cast<std::size_t>(texel)];
  // `v` is 0.5 + mark / 3 and the sampler takes the nearest texel of three rows, so the rows change at a third and two thirds: at marks of -0.5 and 0.5.
  std::vector<Case> const cases = {
      {0.0f, "no mark", old},     {1.0f, "built", built}, {-1.0f, "dug", dug},        {0.4f, "built a little: still the old ramp", old},
      {-0.4f, "dug a little: still the old ramp", old}, {0.6f, "built enough", built}, {-0.6f, "dug enough", dug},
  };
  std::vector<PlanetTile> tiles;
  PlanetDraw what;
  installPlanet(stage, what);
  glm::dvec3 const toward = planet::tileCentreDirection(keys[chosen], shape.cells);
  double const distance = 3.0 * shape.radius;
  double const limb = std::tan(std::asin(shape.radius / distance));
  float const fov = static_cast<float>(2.0 * std::atan(limb / 0.8));
  Camera const camera = lookingAt(0, toward * distance, glm::dvec3(0.0), upHintFor(toward), fov, 1000.0f);
  Sun const sun = planetSun(toward);
  for (Case const &c : cases) {
    CAPTURE(c.name);
    planet::TileEdits edits;
    edits.delta.assign(samples.heights.size(), 0.0f);
    edits.mark.assign(samples.heights.size(), c.mark);
    // A mark of exactly 0 is the tile with no edit at all, as the streamer makes it.
    std::vector<planet::TileMeshData> const meshes = {c.mark == 0.0f ? unmarked[chosen] : planet::buildTileMesh(shape, samples, &edits)};
    tiles = uploadPlanet(stage, meshes, true, [&] { stage.shoot(camera, {rampBehind(camera)}, sun); });
    what.tiles = &tiles;
    Shot const shot = shootPlanet(stage, camera, sun, tiles.size());
    REQUIRE(shot.stats.drawn == tiles.size() + 1);
    CHECK(near(stage.pixel(shot, planetPicture / 2, planetPicture / 2), c.expected, 2));
    if (std::abs(c.mark) > 0.5f) {
      // The dug and built rows are one colour across: a pixel off the middle shows it too (the old ramp changes along the tile).
      CHECK(near(stage.pixel(shot, planetPicture / 2 + 6, planetPicture / 2 - 6), c.expected, 2));
    }
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_colony_is_a_mark_on_the_tile_over_it_from_every_distance_a_tile_of_that_level_is_drawn_at_and_without_the_marker_it_is_nothing_from_the_coarse_levels") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", markedRampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  planet_test::TestPlanet const planetWorld = planet_test::makeTestPlanet(16);
  planet::Shape const &shape = planetWorld.shape;

  // The colony of the far summary's tests (a pit of 10 x 10 x 5 and a tower of 3 x 3 x 9) in the middle of a face, and the summary the far field is told.
  planet::VoxelWorld const voxels = planet_test::voxelWorldOf(planetWorld);
  planet::EditOverlay overlay(voxels.lattice);
  // Over a face, at places that are no multiple of anything: not on a tile's edge at any level (half the mark would fall on the tile beside it, which is not drawn) and not at a cube's corner.
  auto const across = static_cast<std::uint64_t>(voxels.lattice.cells);
  auto const colonyI = static_cast<std::int32_t>(across * 618 / 1000) + 12345;
  auto const colonyJ = static_cast<std::int32_t>(across * 382 / 1000) + 777;
  auto change = overlay.setMany(planet_test::colonyEdits(planetWorld, voxels, 0, colonyI, colonyJ));
  REQUIRE(change.has_value());
  std::shared_ptr<planet::EditSnapshot const> const snapshot = overlay.snapshot();
  jobs::JobSystem pool(0);
  planet::EditSummaryTable table(std::make_shared<gen::Program const>(planetWorld.program), planetWorld.height, voxels);
  std::shared_ptr<planet::EditSummary const> const summary = table.update(pool, *snapshot, change->columns);
  glm::dvec3 const toward = planet::cellCentreDirection(voxels.lattice, planet::Cell{0, colonyI + 4, colonyJ + 4, 0});

  Pixel const dug = shownColor(1, 0, 1);
  Pixel const built = shownColor(0, 1, 1);
  auto const marked = [&](SceneStage const &s, Shot const &shot) {
    std::uint32_t count = 0;
    for (std::uint32_t y = 0; y < planetPicture; ++y) {
      for (std::uint32_t x = 0; x < planetPicture; ++x) {
        Pixel const pixel = s.pixel(shot, x, y);
        count += (near(pixel, dug, 40) || near(pixel, built, 40)) ? 1u : 0u;
      }
    }
    return count;
  };

  // The colony's tile alone at each level, with a camera over the ground where a sample is six pixels from the next: the selection never lets a cell be wider than four, so this is a mark
  // seen at the size it has at its smallest. The ground's height comes from the tile's own samples (a camera a fixed height over the reference sphere would be anywhere over a ground that
  // lies thousands of metres up or down). Only the colony's tile is drawn, so the colony is placed off every edge of it (above).
  std::vector<PlanetTile> tiles;
  PlanetDraw what;
  installPlanet(stage, what);
  Sun const sun = planetSun(toward);
  float const fov = 0.5235988f; // 30 degrees
  for (unsigned const level : {1u, 3u, 5u, 8u, 12u, 14u}) {
    CAPTURE(level);
    planet::TileKey const key = planet::keyAt(toward, level);
    planet::TileSamples samples = planet::sampleTile(planetWorld.program, planetWorld.height, shape, key);
    double const spacing = planet::cellSize(shape, key);
    double const ground = std::max(0.5 * (static_cast<double>(samples.lowest) + static_cast<double>(samples.highest)), shape.seaLevel);
    double const height = spacing * static_cast<double>(planetPicture) / (12.0 * std::tan(0.5 * static_cast<double>(fov)));
    Camera const camera = lookingAt(0, toward * (shape.radius + ground + height), toward * (shape.radius + ground), upHintFor(toward), fov, static_cast<float>(height / 100.0));
    planet::SplatOptions const noMarker{false};
    std::optional<planet::TileEdits> const withEdits = planet::splatSummary(shape, key, *summary);
    std::optional<planet::TileEdits> const smoothEdits = planet::splatSummary(shape, key, *summary, noMarker);
    REQUIRE(withEdits.has_value());
    REQUIRE(smoothEdits.has_value());
    planet::TileSamples smoothSamples = samples;
    planet::applyTileEdits(samples, *withEdits);
    planet::applyTileEdits(smoothSamples, *smoothEdits);
    std::uint32_t counts[2] = {};
    for (int withMarker = 1; withMarker >= 0; --withMarker) {
      std::vector<planet::TileMeshData> const meshes = {withMarker != 0 ? planet::buildTileMesh(shape, samples, &*withEdits) : planet::buildTileMesh(shape, smoothSamples, &*smoothEdits)};
      tiles = uploadPlanet(stage, meshes, true, [&] { stage.shoot(camera, {rampBehind(camera)}, sun); });
      what.tiles = &tiles;
      Shot const shot = shootPlanet(stage, camera, sun, tiles.size());
      REQUIRE(shot.stats.drawn == tiles.size() + 1);
      counts[withMarker] = marked(stage, shot);
    }
    MESSAGE("level ", level, ": a sample is ", spacing, " m, the camera ", height, " m over the ground: ", counts[1], " pixels of the colony's mark with the marker, ", counts[0], " without it");
    CHECK(counts[1] >= 8);
    CHECK(counts[0] == 0);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("tiles_of_two_levels_and_the_edges_of_the_cube_show_no_background_through_a_seam_and_without_skirts_they_do") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  planet_test::TestPlanet const planetWorld = planet_test::makeTestPlanet(16);
  planet::Shape const &shape = planetWorld.shape;
  // Two tiles of the first level are drawn as their four children: one in the middle of a face (all four borders meet coarser tiles of the same face) and one in the corner of a
  // face (two borders are the cube's edges, where the neighbour is on another face, and two meet tiles of the same face).
  planet::TileKey const middleOfAFace = keyOf(0, 1, 1, 1);
  planet::TileKey const cornerOfAFace = keyOf(0, 1, 0, 0);
  std::vector<planet::TileKey> const keys = splitTiles({middleOfAFace, cornerOfAFace});
  REQUIRE(keys.size() == 24 - 2 + 8);
  std::vector<planet::TileMeshData> const meshes = meshesOf(planetWorld, keys);

  PlanetDraw what;
  installPlanet(stage, what);
  Camera const first = lookingAt(0, {0.0, 0.0, 2.0 * shape.radius}, {0.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, 0.5f, 1000.0f);
  Sun const lit = planetSun({0.3, 0.5, 0.8});
  auto const flush = [&] { stage.shoot(first, {rampBehind(first)}, lit); };
  std::vector<PlanetTile> const withSkirts = uploadPlanet(stage, meshes, true, flush);
  std::vector<PlanetTile> const withoutSkirts = uploadPlanet(stage, meshes, false, flush);

  // A camera 30 km above the sea and 60 km out from the middle of one border of one of those tiles, on the coarser side, looking at the border: the depression is 27 degrees and the
  // field 30, so the picture is all ground, from 12 to 42 degrees below the horizontal (the horizon is 5.5 below), and a crack in the border shows as the background behind it.
  struct Pose {
    planet::TileKey tile;
    std::int32_t a;
    std::int32_t b;
  };
  std::int32_t const cells = static_cast<std::int32_t>(shape.cells);
  std::vector<Pose> poses;
  for (planet::TileKey const tile : {middleOfAFace, cornerOfAFace}) {
    poses.push_back({tile, 0, cells / 2});
    poses.push_back({tile, cells, cells / 2});
    poses.push_back({tile, cells / 2, 0});
    poses.push_back({tile, cells / 2, cells});
  }
  double const altitude = 30000.0;
  std::uint32_t totalWith = 0;
  std::uint32_t totalWithout = 0;
  for (Pose const &pose : poses) {
    glm::dvec3 const border = planet::sampleDirection(pose.tile, pose.a, pose.b, shape.cells);
    glm::dvec3 const centre = planet::tileCentreDirection(pose.tile, shape.cells);
    glm::dvec3 outward = border - centre;
    outward = glm::normalize(outward - border * glm::dot(outward, border));
    glm::dvec3 const above = glm::normalize(border * shape.radius + outward * (2.0 * altitude));
    Camera const camera = lookingAt(0, above * (shape.radius + altitude), border * (shape.radius + 1000.0), border, 0.5236f, 100.0f);
    INFO("border of ", planet::describe(pose.tile), " at sample (", pose.a, ", ", pose.b, ")");
    what.tiles = &withSkirts;
    Shot shot = shootPlanet(stage, camera, lit, withSkirts.size());
    REQUIRE(shot.stats.drawn == withSkirts.size() + 1);
    std::uint32_t const holes = backgroundPixels(stage, shot);
    CHECK(holes == 0);
    totalWith += holes;
    what.tiles = &withoutSkirts;
    shot = shootPlanet(stage, camera, lit, withoutSkirts.size());
    REQUIRE(shot.stats.drawn == withoutSkirts.size() + 1);
    totalWithout += backgroundPixels(stage, shot);
  }
  // The control: the same tiles with the grid alone have cracks that these poses see, so a pass above means the skirts closed them.
  CHECK_MESSAGE(totalWith == 0, "background pixels with the skirts: ", totalWith);
  CHECK_MESSAGE(totalWithout > 0, "background pixels without the skirts: ", totalWithout, " (the control found no crack, so the poses prove nothing)");
  MESSAGE("seams: ", totalWith, " background pixels with the skirts, ", totalWithout, " without, over ", poses.size(), " poses");
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_planet_seen_from_one_hundred_meters_is_ground_below_and_background_above_the_horizon_and_the_same_picture_far_from_the_origin") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  planet_test::TestPlanet const planetWorld = planet_test::makeTestPlanet(16);
  planet::Shape const &shape = planetWorld.shape;

  // A point on the ground: the middle sample of a tile of level 12 is a vertex of every finer tile too (the lattices nest), so the surface is exactly there, at its shown height.
  planet::TileKey const under = planet::keyAt(glm::normalize(glm::dvec3(0.3, -0.5, 0.8)), 12);
  planet::TileSamples const underSamples = planet::sampleTile(planetWorld.program, planetWorld.height, shape, under);
  glm::dvec3 const down = planet::tileCentreDirection(under, shape.cells);
  double const ground = planet::shownHeight(shape, underSamples.at(static_cast<std::int32_t>(shape.cells / 2), static_cast<std::int32_t>(shape.cells / 2)));
  glm::dvec3 const position = down * (shape.radius + ground + 100.0);
  glm::dvec3 const east = glm::normalize(glm::cross(upHintFor(down), down));
  double const pitch = 0.35; // 20 degrees below the horizontal, with a field of 60: from 10 above the horizon's line to 50 below it
  glm::dvec3 const forward = east * std::cos(pitch) - down * std::sin(pitch);
  float const fov = 1.0471976f;

  // The tiles the selection asks for from here, each with the range of its own samples (so that the bounds are tight, as the streamer's are once its tiles are made).
  planet::SelectionCamera selectionCamera;
  selectionCamera.position = position;
  selectionCamera.forward = forward;
  selectionCamera.up = down;
  selectionCamera.verticalFov = fov;
  selectionCamera.aspect = 1.0;
  selectionCamera.viewportHeight = planetPicture;
  planet::SelectionOptions selectionOptions;
  selectionOptions.pixelsPerCell = 8.0;
  planet::Selection const selection = planet::selectTiles(
      shape, selectionCamera, selectionOptions, [&](planet::TileKey key) -> std::optional<planet::Relief> {
        planet::TileSamples const samples = planet::sampleTile(planetWorld.program, planetWorld.height, shape, key);
        return planet::Relief{samples.lowest, samples.highest};
      });
  MESSAGE("selection: ", selection.leaves.size(), " leaves");
  REQUIRE(selection.leaves.size() >= 8);
  REQUIRE(selection.leaves.size() <= 600);
  REQUIRE_FALSE(selection.stats.capped);
  std::vector<planet::TileMeshData> const meshes = meshesOf(planetWorld, selection.leaves);

  Camera const camera = lookingAt(0, position, position + forward * 1000.0, down, fov, 0.1f);
  Sun const sun = planetSun(down + east);
  PlanetDraw what;
  installPlanet(stage, what);
  std::vector<PlanetTile> const tiles = uploadPlanet(stage, meshes, true, [&] { stage.shoot(camera, {rampBehind(camera)}, sun); });
  what.tiles = &tiles;
  what.frame = 0;
  Shot const here = shootPlanet(stage, camera, sun, tiles.size());
  REQUIRE(here.stats.drawn == tiles.size() + 1);

  // Above the horizon (the top rows are 10 degrees above it, and the terrain is nowhere that steep) there is the background, and well below it (from row 30: 11 degrees below the
  // horizon, 0.5 km ahead on the ground) every pixel is a tile.
  std::uint32_t skyHoles = 0;
  std::uint32_t groundHoles = 0;
  for (std::uint32_t x = 0; x < planetPicture; ++x) {
    for (std::uint32_t y = 0; y < 8; ++y) {
      skyHoles += isBackground(stage.pixel(here, x, y)) ? 0u : 1u;
    }
    for (std::uint32_t y = 30; y < planetPicture; ++y) {
      groundHoles += isBackground(stage.pixel(here, x, y)) ? 1u : 0u;
    }
  }
  CHECK_MESSAGE(skyHoles == 0, skyHoles, " pixels of the top rows are not the background");
  CHECK_MESSAGE(groundHoles == 0, groundHoles, " pixels below the horizon are the background");

  // The same planet and the same pose with the planet in a frame 3.9e11 m from the origin and the camera at the same place relative to it: the same picture, pixel for pixel
  // (camera-relative: the offsets are made in `double`, whatever the numbers of the frames).
  what.frame = stage.bodyFrame;
  Camera distant = camera;
  distant.position = camera.position + stage.bodyPosition;
  Shot const farAway = shootPlanet(stage, distant, sun, tiles.size());
  REQUIRE(farAway.stats.drawn == tiles.size() + 1);
  std::uint32_t differing = 0;
  for (std::uint32_t y = 0; y < planetPicture; ++y) {
    for (std::uint32_t x = 0; x < planetPicture; ++x) {
      differing += near(stage.pixel(here, x, y), stage.pixel(farAway, x, y), 2) ? 0u : 1u;
    }
  }
  CHECK_MESSAGE(differing == 0, differing, " pixels differ between the planet at the origin and the planet 3.9e11 m away");
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

// --- The voxel chunks of a planet (Docs/adr/016-voxels-on-a-sphere.md, item 7 of "What the coding has to show"): the culled meshes of the chunks around a camera, drawn through the scene pass ---

namespace {

/** A chunk's mesh in the tile's struct, which is what `uploadPlanet` takes: the origin is where the object is placed, and a chunk has no skirt, so every index is the grid's. */
planet::TileMeshData asTileMesh(planet::ChunkMeshData const &chunk) {
  planet::TileMeshData data;
  data.vertices = chunk.vertices;
  data.indices = chunk.indices;
  data.centre = chunk.origin;
  data.boundsMin = chunk.boundsMin;
  data.boundsMax = chunk.boundsMax;
  data.gridIndexCount = static_cast<std::uint32_t>(chunk.indices.size());
  return data;
}

struct ChunkMesh {
  planet::ChunkKey key;
  planet::TileMeshData data;
};

/** The chunks within `radius` of `position` that have a face to draw, generated and meshed as the streamer will. */
std::vector<ChunkMesh> chunkMeshesAround(planet_test::TestPlanet const &testPlanet, planet::VoxelWorld const &world, glm::dvec3 const &position, double radius) {
  std::vector<ChunkMesh> meshes;
  for (planet::ChunkKey const key : planet::chunksAround(world.lattice, position, radius)) {
    planet::ChunkBlocks const blocks = planet::generateChunk(testPlanet.program, testPlanet.height, world, key);
    planet::ChunkMeshData const mesh = planet::buildChunkMesh(world, blocks);
    if (mesh.faces > 0) {
      meshes.push_back(ChunkMesh{key, asTileMesh(mesh)});
    }
  }
  return meshes;
}

/** The tiles of `level` under a disc of `radius` metres around a point of the body, for the picture to compare with. */
std::vector<planet::TileKey> tilesAround(glm::dvec3 const &direction, double radius, unsigned level, double planetRadius) {
  glm::dvec3 const helper = upHintFor(direction);
  glm::dvec3 const e1 = glm::normalize(glm::cross(helper, direction));
  glm::dvec3 const e2 = glm::cross(direction, e1);
  std::set<std::uint64_t> seen;
  std::vector<planet::TileKey> keys;
  for (int b = -4; b <= 4; ++b) {
    for (int a = -4; a <= 4; ++a) {
      glm::dvec3 const point = direction * planetRadius + (e1 * static_cast<double>(a) + e2 * static_cast<double>(b)) * (radius / 4.0);
      planet::TileKey const key = planet::keyAt(glm::normalize(point), level);
      if (seen.insert(planet::pack(key)).second) {
        keys.push_back(key);
      }
    }
  }
  return keys;
}

/** The quaternion that turns the unit vector `from` to the unit vector `to` (neither opposite). */
glm::dquat turnBetween(glm::dvec3 const &from, glm::dvec3 const &to) {
  glm::dvec3 const axis = glm::cross(from, to);
  return glm::normalize(glm::dquat(1.0 + glm::dot(from, to), axis.x, axis.y, axis.z));
}

} // namespace

TEST_CASE("voxel_chunks_cover_the_ground_inside_a_face_and_across_a_cubes_edge_with_no_hole_and_look_like_the_far_tile_there") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet(64);
  planet::Shape const &shape = testPlanet.shape;
  constexpr unsigned tileLevel = 17; // 64 cells of 1.19 m

  // A point on the ground: the middle sample of a tile of level 17, at its shown height.
  planet::TileKey const under = planet::keyAt(glm::normalize(glm::dvec3(0.3, -0.5, 0.8)), tileLevel);
  planet::TileSamples const underSamples = planet::sampleTile(testPlanet.program, testPlanet.height, shape, under);
  glm::dvec3 const down = planet::tileCentreDirection(under, shape.cells);
  double const ground = planet::shownHeight(shape, underSamples.at(static_cast<std::int32_t>(shape.cells / 2), static_cast<std::int32_t>(shape.cells / 2)));
  REQUIRE(ground > 20.0); // dry land, so that no water is in the picture
  double const height = 12.0;
  double const pitch = 0.8; // 46 degrees below the horizontal, with a field of 50: the rays meet the ground from 4 to 31 m ahead
  float const fov = 0.8727f;
  Sun const sun = planetSun(down * 2.0 + glm::dvec3(0.3, 0.2, 0.1));
  Camera const sunCamera = lookingAt(0, down * (shape.radius + ground + height), down * (shape.radius + ground), upHintFor(down), fov, 0.1f);

  // A picture of the tiles of the same place, for the comparison: the lattice does not enter into it.
  std::vector<planet::TileMeshData> const tileData = meshesOf(testPlanet, tilesAround(down, 60.0, tileLevel, shape.radius));
  auto const flush = [&] { stage.shoot(sunCamera, {rampBehind(sunCamera)}, sun); };
  std::vector<PlanetTile> const tiles = uploadPlanet(stage, tileData, true, flush);

  struct Case {
    char const *name;
    glm::dvec3 where;  // in the cube's own frame: where the ground lands on the unturned cube
    glm::dvec3 across; // in the cube's own frame: the way across the cell columns that the camera looks
  };
  Case const cases[] = {
      {"a face's middle", glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(0.0, 1.0, 0.0)},
      {"a face's edge", glm::normalize(glm::dvec3(1.0, 1.0, 0.0)), glm::normalize(glm::dvec3(1.0, -1.0, 0.0))},
  };
  std::vector<PlanetTile> const *drawn = nullptr;
  std::size_t skipped = std::numeric_limits<std::size_t>::max();
  stage.extraDraws = [&](SceneList &list, Camera const &camera) {
    std::shared_ptr<GpuModel const> const model = stage.gpuModels->find("models/ramp.gltf");
    if (!model || drawn == nullptr) {
      return;
    }
    GpuMaterial const &material = model->materials.at(0);
    for (std::size_t n = 0; n < drawn->size(); ++n) {
      if (n == skipped) {
        continue;
      }
      Placement placement;
      placement.frame = 0;
      placement.position = (*drawn)[n].centre;
      list.addMesh(stage.tree, stage.locals, camera, placement, (*drawn)[n].mesh, glm::vec4(1.0f), material.baseColorTexture, material.baseColorSampler);
    }
  };

  for (Case const &place : cases) {
    INFO(place.name);
    planet::VoxelWorld voxelWorld;
    voxelWorld.shape = shape;
    glm::dquat const turn = turnBetween(place.where, down);
    voxelWorld.lattice = planet::makeLattice(shape.radius, turn);
    REQUIRE(!planet::checkVoxelWorld(voxelWorld).has_value());
    // The camera stands 15 m back from `down` along the way it looks, so that where the cube's edge is (the case that has one) it lies 15 m ahead, across the picture.
    glm::dvec3 const forwardOnGround = turn * place.across;
    REQUIRE(std::abs(glm::dot(forwardOnGround, down)) < 1e-9);
    glm::dvec3 const foot = glm::normalize(down * shape.radius - forwardOnGround * 15.0);
    glm::dvec3 const position = foot * (shape.radius + ground + height);
    glm::dvec3 const forward = forwardOnGround * std::cos(pitch) - foot * std::sin(pitch);
    Camera const camera = lookingAt(0, position, position + forward * 100.0, foot, fov, 0.1f);

    std::vector<ChunkMesh> const chunks = chunkMeshesAround(testPlanet, voxelWorld, position, 40.0);
    REQUIRE(chunks.size() >= 4);
    std::set<std::uint8_t> faces;
    for (ChunkMesh const &chunk : chunks) {
      faces.insert(chunk.key.face);
    }
    if (place.across.y < 0.0) {
      CHECK(faces.size() >= 2); // the edge case's chunks are on two faces of the cube
    } else {
      CHECK(faces.size() == 1);
    }
    std::vector<planet::TileMeshData> chunkData;
    for (ChunkMesh const &chunk : chunks) {
      chunkData.push_back(chunk.data);
    }
    std::vector<PlanetTile> const voxels = uploadPlanet(stage, chunkData, true, flush);

    // The tiles' picture.
    drawn = &tiles;
    skipped = std::numeric_limits<std::size_t>::max();
    Shot const tileShot = shootPlanet(stage, camera, sun, 1);
    REQUIRE(tileShot.stats.drawn >= 2);
    CHECK(backgroundPixels(stage, tileShot) == 0);

    // The chunks' picture: no pixel is the background.
    drawn = &voxels;
    Shot const voxelShot = shootPlanet(stage, camera, sun, 1);
    REQUIRE(voxelShot.stats.drawn >= 2);
    std::uint32_t const holes = backgroundPixels(stage, voxelShot);
    CHECK_MESSAGE(holes == 0, holes, " background pixels between the chunks");

    // The control: the chunk that holds the middle of the picture left out shows the background there.
    glm::dvec3 const aimed = position + forward * (height / std::sin(pitch));
    planet::ChunkKey const middle = planet::chunkOf(planet::cellAt(voxelWorld.lattice, aimed));
    std::size_t at = voxels.size();
    for (std::size_t n = 0; n < chunks.size(); ++n) {
      if (chunks[n].key.face == middle.face && chunks[n].key.ci == middle.ci && chunks[n].key.cj == middle.cj) {
        at = n; // a chunk of the middle's column: the ground's layer has the faces, so the first one found is the one
        break;
      }
    }
    REQUIRE(at < voxels.size());
    skipped = at;
    Shot const withoutOne = shootPlanet(stage, camera, sun, 1);
    std::uint32_t const missing = backgroundPixels(stage, withoutOne);
    CHECK_MESSAGE(missing > 0, "the control: a chunk left out shows no background, so the picture proves nothing");
    skipped = std::numeric_limits<std::size_t>::max();

    // The chunks against the tiles: the same colours where both have the ground (the voxel's top is within half a metre of the tile's surface; its side faces are a few pixels).
    std::uint32_t differing = 0;
    int largest = 0;
    for (std::uint32_t y = 0; y < planetPicture; ++y) {
      for (std::uint32_t x = 0; x < planetPicture; ++x) {
        Pixel const a = stage.pixel(voxelShot, x, y);
        Pixel const b = stage.pixel(tileShot, x, y);
        largest = std::max({largest, std::abs(int(a.r) - int(b.r)), std::abs(int(a.g) - int(b.g)), std::abs(int(a.b) - int(b.b))});
        differing += near(a, b, 3) ? 0u : 1u;
      }
    }
    MESSAGE(std::string(place.name), ": ", chunks.size(), " chunks on ", faces.size(), " face(s), ", holes, " holes, ", missing, " background pixels with one chunk left out, ", differing, " of ",
            planetPicture * planetPicture, " pixels differ from the tile's picture by more than 3 levels (the largest difference is ", largest, ")");
    CHECK_MESSAGE(differing < planetPicture * planetPicture / 50, differing, " pixels differ from the tile's picture");
  }
  stage.extraDraws = nullptr;
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

// ---- The hand-over between voxel chunks and the far tiles (Docs/adr/017-streaming-chunks-and-the-hand-over.md, section D) ----

namespace {

/** A planet whose graph is a plane, `base` metres above the sea everywhere or, with a slope, rising along the body's x axis: the ground that the pictures below are made of. */
planet_test::TestPlanet planeWorld(double base, double slope, double steepest) {
  using gen_test::node;
  gen::GraphFile graph;
  graph.nodes = {
      node("x", "position.x"),
      node("run", "f64.scale", {{"in", "x"}}, {{"by", slope}}),
      node("rise", "f64.to_f32", {{"in", "run"}}),
      node("base", "f32.const", {}, {{"value", base}}),
      node("height", "f32.add", {{"a", "base"}, {"b", "rise"}}),
  };
  auto compiled = gen::compile(graph, std::vector<std::string>{"height"});
  REQUIRE_MESSAGE(compiled.has_value(), compiled.error().text());
  planet_test::TestPlanet result;
  result.program = std::move(*compiled);
  result.height = result.program.find("height");
  result.shape.radius = 6371000.0;
  result.shape.seaLevel = 0.0;
  result.shape.hasSea = true;
  result.shape.lowestHeight = -3000.0;
  result.shape.highestHeight = 4000.0;
  result.shape.steepestSlope = steepest;
  result.shape.seed = 12345;
  result.shape.cells = 64;
  result.shape.finestLevel = 18;
  return result;
}

enum class Paint { Chunk, Tile, Neither };

/** The chunks are drawn green and the tiles red, flat, lit by a sun and an ambient term that leave neither at 0: a pixel is one, the other or the background. */
Paint paintOf(Pixel pixel) {
  if (pixel.g > pixel.r + 16 && pixel.g > pixel.b + 16) {
    return Paint::Chunk;
  }
  if (pixel.r > pixel.g + 16 && pixel.r > pixel.b + 16) {
    return Paint::Tile;
  }
  return Paint::Neither;
}

struct PaintCounts {
  std::uint32_t chunk = 0;
  std::uint32_t tile = 0;
  std::uint32_t neither = 0;
};

PaintCounts countPaint(SceneStage const &stage, Shot const &shot) {
  PaintCounts counts;
  for (std::uint32_t y = 0; y < planetPicture; ++y) {
    for (std::uint32_t x = 0; x < planetPicture; ++x) {
      switch (paintOf(stage.pixel(shot, x, y))) {
      case Paint::Chunk:
        ++counts.chunk;
        break;
      case Paint::Tile:
        ++counts.tile;
        break;
      case Paint::Neither:
        ++counts.neither;
        break;
      }
    }
  }
  return counts;
}

/** Tiles and voxel chunks of one place of a plane planet, in the stage's pool, drawn in two flat colours under a hand-over: the pictures of ADR 017's section D. */
struct HandOverScene {
  HandOverScene(SceneStage &stage, planet_test::TestPlanet world, glm::dvec3 const &downward, universe::FrameId frameOfBody, double loadRadius) : stage(stage), testPlanet(std::move(world)), frame(frameOfBody) {
    planet::Shape const &shape = testPlanet.shape;
    constexpr unsigned tileLevel = 17;
    planet::TileKey const under = planet::keyAt(glm::normalize(downward), tileLevel);
    planet::TileSamples const underSamples = planet::sampleTile(testPlanet.program, testPlanet.height, shape, under);
    down = planet::tileCentreDirection(under, shape.cells);
    ground = planet::shownHeight(shape, underSamples.at(static_cast<std::int32_t>(shape.cells / 2), static_cast<std::int32_t>(shape.cells / 2)));
    REQUIRE(ground > 5.0);
    voxelWorld.shape = shape;
    voxelWorld.lattice = planet::makeLattice(shape.radius, turnBetween(glm::dvec3(1.0, 0.0, 0.0), down));
    REQUIRE(!planet::checkVoxelWorld(voxelWorld).has_value());
    // The camera stands 15 m back from the point and 12 m over the ground, looking forward and 46 degrees down with a field of 50: the rays meet the ground 13 to 34 m away.
    glm::dvec3 const e1 = glm::normalize(glm::cross(upHintFor(down), down));
    glm::dvec3 const foot = glm::normalize(down * shape.radius - e1 * 15.0);
    position = foot * (shape.radius + ground + height);
    glm::dvec3 const forward = e1 * std::cos(pitch) - foot * std::sin(pitch);
    camera = lookingAt(frame, position, position + forward * 100.0, foot, fov, 0.1f);
    sun = planetSun(down * 2.0 + glm::dvec3(0.3, 0.2, 0.1));
    flatUp = foot;
    forwardDirection = forward;

    auto const flush = [&] { stage.shoot(camera, {rampBehind(camera)}, sun); };
    std::vector<planet::TileMeshData> const tileData = meshesOf(testPlanet, tilesAround(down, 60.0, tileLevel, shape.radius));
    tiles = uploadPlanet(stage, tileData, true, flush);
    std::vector<ChunkMesh> const chunkData = chunkMeshesAround(testPlanet, voxelWorld, position, loadRadius);
    REQUIRE(chunkData.size() >= 4);
    std::vector<planet::TileMeshData> meshes;
    for (ChunkMesh const &chunk : chunkData) {
      keys.push_back(chunk.key);
      meshes.push_back(chunk.data);
    }
    chunks = uploadPlanet(stage, meshes, true, flush);
    ring = planet::HandOver{16.0, 28.0, 2.0};
    stage.extraDraws = [this](SceneList &list, Camera const &seen) { addDraws(list, seen); };
  }

  ~HandOverScene() { stage.extraDraws = nullptr; }

  void addDraws(SceneList &list, Camera const &seen) {
    for (PlanetTile const &tile : tiles) {
      Placement placement;
      placement.frame = frame;
      placement.position = tile.centre;
      HandOverDraw draw;
      if (tilesHandOver) {
        draw.mode = HandOverMode::Tile;
        draw.inner = static_cast<float>(ring.inner);
        draw.outer = static_cast<float>(ring.outer);
        draw.drop = static_cast<float>(ring.drop);
        draw.down = directionInCameraFrame(stage.tree, stage.locals, seen, frame, -glm::normalize(tile.centre));
      }
      list.addMesh(stage.tree, stage.locals, seen, placement, tile.mesh, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), models::noTexture, 0, draw);
    }
    for (std::size_t n = 0; n < chunks.size(); ++n) {
      if (n == skipped) {
        continue;
      }
      Placement placement;
      placement.frame = frame;
      placement.position = chunks[n].centre;
      HandOverDraw draw;
      if (chunksHandOver) {
        draw.mode = HandOverMode::Chunk;
        draw.inner = static_cast<float>(ring.inner);
        draw.outer = static_cast<float>(ring.outer);
        draw.drop = static_cast<float>(ring.drop);
        // A chunk is never moved: its `down` is set all the same, as a caller that fills every field would, and the picture must not depend on it.
        draw.down = directionInCameraFrame(stage.tree, stage.locals, seen, frame, -glm::normalize(chunks[n].centre));
      }
      list.addMesh(stage.tree, stage.locals, seen, placement, chunks[n].mesh, glm::vec4(0.0f, 1.0f, 0.0f, 1.0f), models::noTexture, 0, draw);
    }
  }

  Shot shoot() {
    std::size_t const draws = tiles.size() + chunks.size() - (skipped < chunks.size() ? 1 : 0);
    return shootPlanet(stage, camera, sun, draws);
  }

  /** How far from the camera the ray of pixel `(x, y)` meets the plane that is `heightAbovePlane` metres under the camera and level with the ground. */
  double distanceOfPixel(std::uint32_t x, std::uint32_t y, double heightAbovePlane) const {
    double const halfTan = std::tan(static_cast<double>(fov) * 0.5);
    double const u = ((x + 0.5) / planetPicture * 2.0 - 1.0) * halfTan;
    double const v = (1.0 - (y + 0.5) / planetPicture * 2.0) * halfTan;
    glm::dvec3 const right = glm::normalize(glm::cross(forwardDirection, flatUp));
    glm::dvec3 const above = glm::cross(right, forwardDirection);
    glm::dvec3 const ray = glm::normalize(right * u + above * v + forwardDirection);
    return heightAbovePlane / -glm::dot(ray, flatUp);
  }

  /** The height of the camera over the top faces of the voxels of a flat ground: the surface's level, and the face half a cell above its centre. */
  double heightOverVoxelTops() const {
    float const field = static_cast<float>(ground);
    return ground + height - (static_cast<double>(planet::surfaceLevel(voxelWorld, field)) + 0.5);
  }

  SceneStage &stage;
  planet_test::TestPlanet testPlanet;
  universe::FrameId frame;
  planet::VoxelWorld voxelWorld;
  glm::dvec3 down{0.0};
  glm::dvec3 position{0.0};
  glm::dvec3 flatUp{0.0};
  glm::dvec3 forwardDirection{0.0};
  double ground = 0.0;
  double const height = 12.0;
  double const pitch = 0.8;
  float const fov = 0.8727f;
  Camera camera;
  Sun sun;
  std::vector<planet::ChunkKey> keys;
  std::vector<PlanetTile> tiles;
  std::vector<PlanetTile> chunks;
  planet::HandOver ring;
  bool tilesHandOver = true;
  bool chunksHandOver = true;
  std::size_t skipped = std::numeric_limits<std::size_t>::max();
};

} // namespace

TEST_CASE("the_hand_over_puts_the_chunks_whole_inside_the_ring_the_tile_alone_beyond_it_and_a_mixture_between") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  HandOverScene scene(stage, planeWorld(20.7, 0.0, 0.05), glm::dvec3(0.3, -0.5, 0.8), 0, 40.0);
  double const overTops = scene.heightOverVoxelTops();
  REQUIRE(overTops > 11.0);
  REQUIRE(overTops < 13.0);

  // The ring everywhere: chunks and tiles both there, the tile `drop` below, so no pixel is the tile and none is the background.
  scene.ring = planet::HandOver{1.0e6, 2.0e6, 2.0};
  Shot const whole = scene.shoot();
  PaintCounts const insideAll = countPaint(stage, whole);
  CHECK_MESSAGE(insideAll.tile == 0, insideAll.tile, " pixels of the tile inside the ring, where the chunks are");
  CHECK(insideAll.neither == 0);
  CHECK(insideAll.chunk == planetPicture * planetPicture);

  // The ring nowhere: no chunk pixel, the tile at its own height (no drop) over the whole picture.
  scene.ring = planet::HandOver{0.5, 1.0, 2.0};
  Shot const away = scene.shoot();
  PaintCounts const outsideAll = countPaint(stage, away);
  CHECK(outsideAll.chunk == 0);
  CHECK(outsideAll.neither == 0);
  CHECK(outsideAll.tile == planetPicture * planetPicture);

  // The ring from 16 to 28 m: a pixel's distance is known (the ground is a plane), and the share of the chunks' pixels at that distance is what the functions say, from 1 to 0.
  scene.ring = planet::HandOver{16.0, 28.0, 2.0};
  Shot const ringShot = scene.shoot();
  PaintCounts const inRing = countPaint(stage, ringShot);
  CHECK(inRing.neither == 0); // no background through the ring
  CHECK(inRing.chunk > 0);
  CHECK(inRing.tile > 0);
  struct Bin {
    std::uint32_t pixels = 0;
    std::uint32_t chunk = 0;
    std::uint32_t tile = 0;
    double expected = 0.0;
  };
  constexpr int binCount = 12;
  Bin bins[binCount];
  for (std::uint32_t y = 0; y < planetPicture; ++y) {
    for (std::uint32_t x = 0; x < planetPicture; ++x) {
      double const d = scene.distanceOfPixel(x, y, overTops);
      int const b = static_cast<int>((d - 12.0) / 2.0);
      if (b < 0 || b >= binCount) {
        continue;
      }
      Paint const paint = paintOf(stage.pixel(ringShot, x, y));
      ++bins[b].pixels;
      bins[b].chunk += paint == Paint::Chunk ? 1 : 0;
      bins[b].tile += paint == Paint::Tile ? 1 : 0;
      bins[b].expected += planet::chunkKeep(scene.ring, d);
    }
  }
  int checkedBins = 0;
  for (int b = 0; b < binCount; ++b) {
    if (bins[b].pixels < 100) {
      continue;
    }
    ++checkedBins;
    double const share = static_cast<double>(bins[b].chunk) / bins[b].pixels;
    double const expected = bins[b].expected / bins[b].pixels;
    INFO("the distances from ", 12 + 2 * b, " to ", 14 + 2 * b, " m: ", bins[b].pixels, " pixels, ", share, " chunk against ", expected, " expected");
    CHECK(std::abs(share - expected) < 0.06);
    CHECK(bins[b].chunk + bins[b].tile == bins[b].pixels);
    if (14 + 2 * b <= 16) {
      CHECK(bins[b].tile == 0); // inside the ring: no tile pixel
    }
    if (12 + 2 * b >= 28) {
      CHECK(bins[b].chunk == 0); // beyond it: the tile alone
    }
  }
  CHECK(checkedBins >= 8);

  // The control: the tile with no drop, on ground where the voxels' tops are 0.2 m under it, shows through the chunks inside the ring.
  scene.ring = planet::HandOver{1.0e6, 2.0e6, 0.0};
  Shot const noDrop = scene.shoot();
  PaintCounts const control = countPaint(stage, noDrop);
  CHECK_MESSAGE(control.tile > 100, "the control: with no drop the tile shows through the chunks (", control.tile, " pixels), so the picture without the control proves nothing");

  // The tile alone, its height: the chunks are drawn whole (no hand-over of their own) and the tile is the one under the ring. Beyond the ring the tile is at its own height, 0.2 m over
  // the voxels' tops, so it hides every chunk; inside the ring it is 2 m under them, so every chunk shows. A drop that did not fade, or a distance taken from the wrong place, would show here
  // and in no picture where the chunks are discarded, because a plane lowered by 2 m looks like the plane.
  scene.chunksHandOver = false;
  scene.ring = planet::HandOver{0.5, 1.0, 2.0};
  PaintCounts const tileHides = countPaint(stage, scene.shoot());
  CHECK_MESSAGE(tileHides.tile == planetPicture * planetPicture, "beyond the ring the tile is at its own height and hides the chunks: ", tileHides.chunk, " chunk pixels show");
  CHECK(tileHides.neither == 0);
  scene.ring = planet::HandOver{1.0e6, 2.0e6, 2.0};
  PaintCounts const chunksShow = countPaint(stage, scene.shoot());
  CHECK_MESSAGE(chunksShow.chunk == planetPicture * planetPicture, "inside the ring the tile is 2 m down and the chunks show: ", chunksShow.tile, " tile pixels show");
  CHECK(chunksShow.neither == 0);
  scene.chunksHandOver = true;
}

TEST_CASE("a_chunk_that_is_missing_shows_the_tile_lowered_and_never_the_background_and_the_ground_has_no_hole_over_a_steep_slope_either") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  // Flat ground first: the chunk that holds the middle of the picture is left out.
  {
    HandOverScene scene(stage, planeWorld(20.7, 0.0, 0.05), glm::dvec3(0.3, -0.5, 0.8), 0, 40.0);
    scene.ring = planet::HandOver{1.0e6, 2.0e6, 2.0};
    glm::dvec3 const aimed = scene.position + scene.forwardDirection * (scene.height / std::sin(scene.pitch));
    planet::ChunkKey const middle = planet::chunkOf(planet::cellAt(scene.voxelWorld.lattice, aimed));
    std::size_t at = scene.chunks.size();
    for (std::size_t n = 0; n < scene.keys.size(); ++n) {
      if (scene.keys[n].face == middle.face && scene.keys[n].ci == middle.ci && scene.keys[n].cj == middle.cj) {
        at = n;
        break;
      }
    }
    REQUIRE(at < scene.chunks.size());
    PaintCounts const complete = countPaint(stage, scene.shoot());
    CHECK(complete.tile == 0);
    scene.skipped = at;
    PaintCounts const missing = countPaint(stage, scene.shoot());
    CHECK_MESSAGE(missing.tile > 0, "a missing chunk shows the tile, lowered");
    CHECK(missing.neither == 0); // never the background: the tile is there under the hole
    CHECK(missing.chunk > 0);
    CHECK(missing.chunk + missing.tile == planetPicture * planetPicture);
  }
  // A steep ground, rising 0.15 m in each metre along the body's x axis, with the shape's slope to match: the voxels' tops are within the drop of the tile's surface here as well.
  {
    HandOverScene scene(stage, planeWorld(20.7, 0.15, 0.15), glm::dvec3(0.0, -0.6, 0.8), 0, 40.0);
    scene.ring = planet::HandOver{1.0e6, 2.0e6, 2.0};
    PaintCounts const inside = countPaint(stage, scene.shoot());
    CHECK_MESSAGE(inside.tile == 0, inside.tile, " pixels of the tile inside the ring over a slope of 0.15");
    CHECK(inside.neither == 0);
    scene.ring = planet::HandOver{1.0e6, 2.0e6, 0.0};
    PaintCounts const noDrop = countPaint(stage, scene.shoot());
    CHECK_MESSAGE(noDrop.tile > 50, "the control: with no drop the tile crosses the voxel tops on the slope (", noDrop.tile, " pixels)");
    scene.ring = planet::HandOver{16.0, 28.0, 2.0};
    PaintCounts const ringed = countPaint(stage, scene.shoot());
    CHECK(ringed.neither == 0);
    CHECK(ringed.chunk > 0);
    CHECK(ringed.tile > 0);
  }
}

TEST_CASE("the_hand_over_gives_the_same_picture_far_from_the_origin_and_a_draw_with_no_mode_is_drawn_as_it_is") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("ramp", "[1,1,1,1]", rampPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  StageOptions options;
  options.width = planetPicture;
  options.height = planetPicture;
  SceneStage stage(world, assets, options);
  Shot nearOrigin;
  Shot farAway;
  Shot untouched;
  {
    HandOverScene scene(stage, planeWorld(20.7, 0.0, 0.05), glm::dvec3(0.3, -0.5, 0.8), 0, 40.0);
    nearOrigin = scene.shoot();
    // Neither has a hand-over: the draws are drawn as they are, so the tile (0.2 m over the voxels' tops here) hides the chunks entirely, with no drop and no noise.
    scene.tilesHandOver = false;
    scene.chunksHandOver = false;
    untouched = scene.shoot();
  }
  {
    // The same place in a frame 3.9e11 m from the root.
    HandOverScene scene(stage, planeWorld(20.7, 0.0, 0.05), glm::dvec3(0.3, -0.5, 0.8), stage.bodyFrame, 40.0);
    farAway = scene.shoot();
  }
  std::uint32_t differing = 0;
  for (std::uint32_t y = 0; y < planetPicture; ++y) {
    for (std::uint32_t x = 0; x < planetPicture; ++x) {
      differing += near(stage.pixel(nearOrigin, x, y), stage.pixel(farAway, x, y), 2) ? 0u : 1u;
    }
  }
  CHECK_MESSAGE(differing == 0, differing, " pixels differ between the picture at the origin and the one 3.9e11 m away");
  // A draw with mode None is what the scene drew before this change: nothing dropped and nothing discarded.
  PaintCounts const plain = countPaint(stage, untouched);
  CHECK(plain.neither == 0);
  CHECK(plain.chunk == 0);
  CHECK(plain.tile == planetPicture * planetPicture);
  PaintCounts const handedOver = countPaint(stage, nearOrigin);
  CHECK(handedOver.neither == 0);
}

// ---- The atmosphere (Docs/adr/020-the-atmosphere.md) ----
//
// The sky and the air in front of a surface, drawn by the three full-screen passes and read back, held to `atmosphere::skyReference`: the same light by direct integration with no table
// (96 steps, Psi evaluated at each of them). The picture is tone-mapped by the present pass, so the comparison decodes the byte back to a linear value (the exposure is chosen so that the
// brightest expected channel lands at a half, where a byte is worth about 2% of a value) and measures each channel's error against the expected value plus 2% of the brightest. Measured when
// this was written: the worst error is 1.6% by day, 1.3% at sunset, 1.4% at the limb and 2.6% for the quad in the air, and the bounds are 4% and 5%. (The day sky was 6.4% off before the
// multiple-scattering table's lowest row was moved a metre above the surface: from the surface itself every ray down has length 0 and the ground's bounce is skipped.)

namespace {

constexpr double airPlanetRadius = 6371000.0;
constexpr std::uint32_t airSide = 64;

/** The inverse of `shown`: a byte of the sRGB-encoded, Reinhard-mapped picture back to the linear value that made it. */
double decodeShown(std::uint8_t byte, double exposure) {
  double const encoded = static_cast<double>(byte) / 255.0;
  double const mapped = std::min(encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4), 0.9995);
  return mapped / (1.0 - mapped) / exposure;
}

double largestOf(glm::dvec3 const &value) { return std::max({value.x, value.y, value.z}); }

/** The view ray of a pixel's centre in the axes of the camera's frame: what the composite shader makes from the constants, made here from the camera's own numbers. */
glm::dvec3 viewOf(Camera const &camera, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height) {
  double const tanHalf = std::tan(static_cast<double>(camera.verticalFov) * 0.5);
  double const aspect = static_cast<double>(width) / static_cast<double>(height);
  double const ndcX = (static_cast<double>(x) + 0.5) / static_cast<double>(width) * 2.0 - 1.0;
  double const ndcY = (static_cast<double>(y) + 0.5) / static_cast<double>(height) * 2.0 - 1.0;
  return glm::normalize(glm::mat3_cast(camera.orientation) * glm::dvec3(ndcX * tanHalf * aspect, -ndcY * tanHalf, -1.0));
}

/** A camera that looks along `yaw` (about +Y, 0 looks along -Z, +90 degrees along -X) and `pitch` up. +Y is the planet's vertical in these tests. */
Camera lookingAt(double yawDegrees, double pitchDegrees, float verticalFovDegrees) {
  Camera camera;
  camera.verticalFov = glm::radians(verticalFovDegrees);
  camera.nearPlane = 0.1f;
  camera.orientation = glm::angleAxis(glm::radians(yawDegrees), glm::dvec3(0, 1, 0)) * glm::angleAxis(glm::radians(pitchDegrees), glm::dvec3(1, 0, 0));
  return camera;
}

Sun sunAt(double azimuthDegrees, double elevationDegrees, glm::vec3 color) {
  double const az = glm::radians(azimuthDegrees);
  double const el = glm::radians(elevationDegrees);
  Sun sun;
  // Azimuth 0 is toward -Z, 90 toward -X, like the camera's yaw.
  sun.direction = glm::vec3(static_cast<float>(-std::sin(az) * std::cos(el)), static_cast<float>(std::sin(el)), static_cast<float>(-std::cos(az) * std::cos(el)));
  sun.color = color;
  sun.ambient = glm::vec3(0.0f);
  return sun;
}

struct AirView {
  atmosphere::AtmosphereDesc desc;
  double height = 2.0;
  Camera camera;
  Sun sun;
  bool multipleScattering = true;
};

atmosphere::AtmosphereFrame frameOf(AirView const &view) {
  atmosphere::AtmosphereFrame frame;
  frame.desc = view.desc;
  frame.planetRadius = airPlanetRadius;
  frame.cameraHeight = view.height;
  frame.camera = view.camera;
  frame.sunDirection = view.sun.direction;
  frame.sunColor = view.sun.color;
  frame.up = glm::dvec3(0.0, 1.0, 0.0);
  frame.multipleScattering = view.multipleScattering;
  return frame;
}

/** What the picture should hold at a pixel, linear: `scene * transmittance + illuminance * in-scattered`, from the reference. `distance` is how far the surface is (none: the sky). */
glm::dvec3 expectedAt(AirView const &view, glm::dvec3 const &direction, std::optional<double> distance, glm::dvec3 const &scene) {
  atmosphere::Shell const shell = atmosphere::shellOf(view.desc, airPlanetRadius);
  atmosphere::SkyQuery query;
  query.height = view.height;
  query.view = direction;
  query.sun = glm::normalize(glm::dvec3(view.sun.direction));
  query.distance = distance;
  query.steps = 96;
  query.multipleScattering = view.multipleScattering;
  atmosphere::Sky const sky = atmosphere::skyReference(view.desc, shell, query);
  glm::dvec3 const illuminance = glm::dvec3(view.sun.color) * std::numbers::pi;
  return scene * sky.transmittance + illuminance * sky.inScattered;
}

struct SkyPixel {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  /** The surface's distance and colour, or none for the sky. */
  std::optional<double> distance;
  glm::dvec3 scene{0.0};
};

struct SkyResult {
  /** The worst error over the pixels and channels, measured against the expected value plus 2% of the brightest expected channel of the picture. */
  double worst = 0.0;
  double peak = 0.0;
  /** The exposure the picture was tone-mapped with: the brightest expected channel at a half. */
  double exposure = 1.0;
  std::vector<glm::dvec3> expected;
  std::vector<glm::dvec3> actual;
  Shot shot;
};

/** Draw the sky of `view` and compare the pixels in `pixels` with the reference. The scene's items are drawn as well. */
SkyResult compareSky(SceneStage &stage, AirView const &view, std::vector<SkyPixel> const &pixels, std::vector<Item> const &items = {}) {
  SkyResult result;
  stage.atmosphereFrame = frameOf(view);
  for (SkyPixel const &pixel : pixels) {
    glm::dvec3 const direction = viewOf(view.camera, pixel.x, pixel.y, stage.pixelWidth, stage.pixelHeight);
    result.expected.push_back(expectedAt(view, direction, pixel.distance, pixel.scene));
    result.peak = std::max(result.peak, largestOf(result.expected.back()));
  }
  double const exposure = 0.5 / std::max(result.peak, 1e-6);
  result.exposure = exposure;
  result.shot = stage.settle(view.camera, items, view.sun, static_cast<float>(exposure));
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    Pixel const shown = stage.pixel(result.shot, pixels[i].x, pixels[i].y);
    glm::dvec3 const actual(decodeShown(shown.r, exposure), decodeShown(shown.g, exposure), decodeShown(shown.b, exposure));
    result.actual.push_back(actual);
    for (int c = 0; c < 3; ++c) {
      double const error = std::abs(actual[c] - result.expected[i][c]) / (result.expected[i][c] + 0.02 * result.peak);
      result.worst = std::max(result.worst, error);
    }
  }
  return result;
}

std::vector<SkyPixel> columnOfSky(std::uint32_t firstRow, std::uint32_t lastRow, std::uint32_t step, std::uint32_t x = airSide / 2) {
  std::vector<SkyPixel> pixels;
  for (std::uint32_t y = firstRow; y <= lastRow; y += step) {
    pixels.push_back({x, y, std::nullopt, glm::dvec3(0.0)});
  }
  return pixels;
}

bool airShaderOk(SceneWorld &assets) {
  auto const shader = assets.shaderResources->acquire("shaders/atmosphere.slang");
  if (!shader.isReady()) {
    FAIL_CHECK("the atmosphere shader did not compile: " << shader.error());
    return false;
  }
  return true;
}

} // namespace

TEST_CASE("the_sky_seen_from_the_ground_matches_the_reference_by_day_looking_away_from_the_sun_and_toward_a_low_sun") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = airSide, .height = airSide});
  stage.useAtmosphere(world);

  // By day, the sun 40 degrees up toward -X; the camera looks the other way, 20 degrees up, with a field of 100 degrees: from 30 degrees below the horizon to 70 above it.
  AirView day;
  day.camera = lookingAt(-90.0, 20.0, 100.0f);
  day.sun = sunAt(90.0, 40.0, glm::vec3(1.0f));
  SkyResult const away = compareSky(stage, day, columnOfSky(4, 60, 4));
  REQUIRE(away.shot.presented);
  REQUIRE(stage.atmosphereStats.pipelinesReady);
  MESSAGE("day, away from the sun: worst error ", away.worst, ", peak ", away.peak);
  CHECK(away.worst < 0.04);
  // The sky is bluer overhead than at the horizon: the reference's own ordering is what the picture must show (not only a number within a tolerance).
  // Row 4 looks 68 degrees up, row 40 about 2 degrees up.
  CHECK(away.actual[0].z / away.actual[0].x > away.actual[9].z / away.actual[9].x);

  // The same sky toward the sun, 20 degrees below it: Mie's forward lobe is in the picture.
  AirView toward = day;
  toward.camera = lookingAt(90.0, 20.0, 100.0f);
  SkyResult const into = compareSky(stage, toward, columnOfSky(8, 60, 4));
  MESSAGE("day, toward the sun: worst error ", into.worst, ", peak ", into.peak);
  CHECK(into.worst < 0.04);

  // A low sun, 1.5 degrees up, with a wide disk (3 degrees across a pixel of 0.6) so that it is in the picture: the sky next to it is red and orange.
  AirView sunset;
  sunset.desc.sunAngularRadius = 0.05;
  sunset.camera = lookingAt(90.0, 8.0, 40.0f);
  sunset.sun = sunAt(90.0, 1.5, glm::vec3(1.0f));
  SkyResult const low = compareSky(stage, sunset, columnOfSky(2, 28, 4, 20));
  MESSAGE("sunset: worst error ", low.worst, ", peak ", low.peak);
  CHECK(low.worst < 0.04);
  // The disk itself: the pixel the sun is in is far brighter than the sky beside it, and white (the reference's number is over what a byte holds).
  glm::dvec3 const sunView = glm::normalize(glm::dvec3(sunset.sun.direction));
  std::uint32_t diskX = 0;
  std::uint32_t diskY = 0;
  double best = -2.0;
  for (std::uint32_t y = 0; y < airSide; ++y) {
    for (std::uint32_t x = 0; x < airSide; ++x) {
      double const alignment = glm::dot(viewOf(sunset.camera, x, y, airSide, airSide), sunView);
      if (alignment > best) {
        best = alignment;
        diskX = x;
        diskY = y;
      }
    }
  }
  REQUIRE(best > std::cos(sunset.desc.sunAngularRadius));
  Pixel const disk = stage.pixel(low.shot, diskX, diskY);
  Pixel const far = stage.pixel(low.shot, diskX > 32 ? 4 : 60, diskY);
  CHECK(disk.r >= 250);
  CHECK(disk.g >= 235);
  CHECK(static_cast<int>(disk.g) > static_cast<int>(far.g) + 30);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_limb_of_a_planet_seen_from_orbit_matches_the_reference_the_air_above_it_and_the_planet_below_it") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = airSide, .height = airSide});
  stage.useAtmosphere(world);

  // 400 km up, looking 20 degrees under the horizontal with a field of 40 degrees: the limb of the planet is 19.8 degrees under it, in the middle of the picture. Above it is the air
  // seen edge on, black space over it; below it the planet's own surface, where no scene is drawn and the ray ends at the sphere. The day side, the sun 30 degrees up behind the camera.
  AirView orbit;
  orbit.height = 400000.0;
  orbit.camera = lookingAt(0.0, -20.0, 40.0f);
  orbit.sun = sunAt(180.0, 30.0, glm::vec3(1.0f));
  SkyResult const limb = compareSky(stage, orbit, columnOfSky(2, 62, 4));
  REQUIRE(stage.atmosphereStats.pipelinesReady);
  MESSAGE("limb: worst error ", limb.worst, ", peak ", limb.peak);
  CHECK(limb.worst < 0.04);
  // Space is black high in the picture; the air is a bright band that the limb ends.
  CHECK(limb.expected.front().x < 0.001 * limb.peak);
  CHECK(limb.actual.front().x < 0.03 * limb.peak);
  double brightest = 0.0;
  for (glm::dvec3 const &value : limb.actual) {
    brightest = std::max(brightest, largestOf(value));
  }
  CHECK(brightest > 0.3 * limb.peak);

  // Far enough that no ray of the picture meets the atmosphere (a camera 2,000 km up looking away from the planet): the scene's own picture, black.
  AirView away;
  away.height = 2000000.0;
  away.camera = lookingAt(0.0, 70.0, 40.0f);
  away.sun = sunAt(180.0, 30.0, glm::vec3(1.0f));
  SkyResult const space = compareSky(stage, away, columnOfSky(4, 60, 8));
  CHECK(space.peak == 0.0);
  for (glm::dvec3 const &value : space.actual) {
    CHECK(value.x < 0.002);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_surface_in_the_air_is_dimmed_and_whitened_by_its_distance_and_the_sky_around_it_matches_the_reference") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("grey", "[0.5,0.5,0.5,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = airSide, .height = airSide});
  stage.useAtmosphere(world);

  // A grey quad of 8 km across, 20 km ahead of a camera on the ground, facing it; the sun is 30 degrees up behind the camera, so the quad's own light is 0.5 times the sun's colour times
  // cos(30) (the scene shader's), and what reaches the eye is that through 20 km of air plus the air's light.
  AirView view;
  view.camera = lookingAt(0.0, 0.0, 90.0f);
  view.sun = sunAt(180.0, 30.0, glm::vec3(1.0f));
  Placement placement;
  placement.position = {0.0, 0.0, -20000.0};
  placement.scale = 4000.0;
  std::vector<Item> const items{{"models/grey.gltf", placement, glm::vec4(1.0f)}};
  double const lit = 0.5 * std::cos(glm::radians(30.0));
  std::vector<SkyPixel> pixels;
  for (std::uint32_t y : {28u, 32u, 36u}) {
    for (std::uint32_t x : {28u, 32u, 36u}) {
      double const distance = 20000.0 / -viewOf(view.camera, x, y, airSide, airSide).z;
      pixels.push_back({x, y, distance, glm::dvec3(lit)});
    }
  }
  // And the sky above the quad's top edge and either side of it.
  for (SkyPixel const &sky : columnOfSky(4, 16, 6)) {
    pixels.push_back(sky);
  }
  pixels.push_back({6, 32, std::nullopt, glm::dvec3(0.0)});
  pixels.push_back({58, 32, std::nullopt, glm::dvec3(0.0)});
  SkyResult const result = compareSky(stage, view, pixels, items);
  REQUIRE(result.shot.found == 1);
  REQUIRE(stage.atmosphereStats.pipelinesReady);
  MESSAGE("a quad 20 km away: worst error ", result.worst, ", peak ", result.peak);
  CHECK(result.worst < 0.05);
  glm::dvec3 const middle = result.actual[4];
  MESSAGE("the quad lit with ", lit, " is seen as ", middle.x, " ", middle.y, " ", middle.z, " (expected ", result.expected[4].x, " ", result.expected[4].y, " ", result.expected[4].z, ")");
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_atmosphere_with_no_air_changes_nothing_and_a_frame_without_the_passes_is_the_scene_alone") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets);
  std::vector<Item> const items{{"models/quad.gltf", {}, glm::vec4(1.0f)}};
  Shot const plain = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(plain.presented);

  // The passes are added and the air is empty (every coefficient zero): the composite's output is the scene, to the byte.
  stage.useAtmosphere(world);
  AirView vacuum;
  vacuum.desc.rayleighScattering = glm::dvec3(0.0);
  vacuum.desc.mieScattering = glm::dvec3(0.0);
  vacuum.desc.mieAbsorption = glm::dvec3(0.0);
  vacuum.desc.ozoneAbsorption = glm::dvec3(0.0);
  vacuum.camera = frontCamera();
  vacuum.sun = straightOn();
  stage.atmosphereFrame = frameOf(vacuum);
  Shot const empty = stage.settle(frontCamera(), items, straightOn());
  REQUIRE(stage.atmosphereStats.pipelinesReady);
  REQUIRE(empty.presented);
  int different = 0;
  for (std::uint32_t y = 0; y < side; ++y) {
    for (std::uint32_t x = 0; x < side; ++x) {
      if (!near(stage.pixel(empty, x, y), stage.pixel(plain, x, y), 1)) {
        ++different;
      }
    }
  }
  CHECK(different == 0);

  // With the air back, the same scene is not the same picture (the background is the sky now), so the passes did something.
  AirView earth;
  earth.camera = frontCamera();
  earth.sun = straightOn();
  stage.atmosphereFrame = frameOf(earth);
  Shot const withAir = stage.settle(frontCamera(), items, straightOn());
  int changed = 0;
  for (std::uint32_t y = 0; y < side; ++y) {
    for (std::uint32_t x = 0; x < side; ++x) {
      if (!near(stage.pixel(withAir, x, y), stage.pixel(plain, x, y), 1)) {
        ++changed;
      }
    }
  }
  CHECK(changed > 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_air_of_a_planet_seen_from_the_moons_distance_still_matches_the_reference_in_float") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = airSide, .height = airSide});
  stage.useAtmosphere(world);

  // 3.74e8 m over the surface, 3.8e8 from the centre (the Moon's distance), looking straight at the planet with a field of 4 degrees: the disk is 0.96 degrees in radius, 15 pixels, and the
  // air is 0.9% of that, a seventh of a pixel. What is held is that the shader, made in float, gives what the reference gives in double for the rays through the disk: the ray's closest
  // approach is made from the camera's distance of 3.8e8, where a float's spacing is 32 metres.
  AirView moon;
  moon.height = 3.74e8;
  moon.camera = lookingAt(0.0, -90.0, 4.0f);
  moon.sun = sunAt(0.0, 90.0, glm::vec3(1.0f));
  // The sun is over the camera's side of the planet and a little off the vertical, so that the disk is lit across (a full disk, no terminator).
  moon.sun.direction = glm::normalize(glm::vec3(0.35f, 0.9f, 0.1f));
  std::vector<SkyPixel> pixels = columnOfSky(14, 50, 2);
  for (std::uint32_t x : {20u, 44u}) {
    pixels.push_back({x, 32, std::nullopt, glm::dvec3(0.0)});
  }
  SkyResult const result = compareSky(stage, moon, pixels);
  REQUIRE(stage.atmosphereStats.pipelinesReady);
  MESSAGE("the planet from 3.8e8 m: worst error ", result.worst, ", peak ", result.peak);
  CHECK(result.worst < 0.03);

  // And at the limit the scene gives the air, 1e9 m from the centre (a float's spacing there is 64 m), with a field of 1.6 degrees: the disk is 0.37 degrees in radius, 14 pixels.
  AirView limit = moon;
  limit.height = 1.0e9 - airPlanetRadius;
  limit.camera = lookingAt(0.0, -90.0, 1.6f);
  SkyResult const far = compareSky(stage, limit, columnOfSky(14, 50, 2));
  MESSAGE("the planet from 1e9 m: worst error ", far.worst, ", peak ", far.peak);
  // Every row but the one next to the limb is within 2%; that row is 6.7% off. A tangent ray's brightness changes by a factor of e for each scale height (8 km) of its lowest point, so the
  // few hundred metres that a float direction cannot place at a billion metres (6e-8 of it is 60 m, a few operations deep) are the 6.7%, and are a thousandth of a pixel of shift.
  CHECK(far.worst < 0.08);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_atmospheres_tables_are_made_once_and_again_only_when_the_description_changes") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = airSide, .height = airSide});
  stage.useAtmosphere(world);

  AirView day;
  day.camera = lookingAt(-90.0, 20.0, 100.0f);
  day.sun = sunAt(90.0, 40.0, glm::vec3(1.0f));
  SkyResult const first = compareSky(stage, day, columnOfSky(4, 60, 8));
  REQUIRE(stage.atmosphereStats.pipelinesReady);
  CHECK(first.worst < 0.04);
  CHECK(stage.atmosphereStats.tablesMade == 1);

  // The camera, its height, the sun and the sun's size move: the tables are what they were, and the frame has no pass that writes them.
  AirView moved = day;
  moved.camera = lookingAt(30.0, 5.0, 80.0f);
  moved.height = 1500.0;
  moved.sun = sunAt(200.0, 12.0, glm::vec3(2.0f, 1.8f, 1.5f));
  moved.desc.sunAngularRadius = 0.01;
  SkyResult const cached = compareSky(stage, moved, columnOfSky(4, 60, 8));
  CHECK(stage.atmosphereStats.tablesMade == 1);
  CHECK(!stage.atmosphereStats.tablesInFrame);
  CHECK(cached.worst < 0.04);

  // The same view with tables made in its own first frame, in another stage: the picture of the kept tables is that picture, byte for byte.
  {
    SceneStage fresh(world, assets, StageOptions{.width = airSide, .height = airSide});
    fresh.useAtmosphere(world);
    fresh.atmosphereFrame = frameOf(moved);
    Shot const again = fresh.settle(moved.camera, {}, moved.sun, static_cast<float>(cached.exposure));
    CHECK(fresh.atmosphereStats.tablesMade == 1);
    CHECK(again.pixels == cached.shot.pixels);
  }

  // The air's numbers change: the tables are made again, in the frame that needs them, and the picture is the new air's, held to the reference.
  std::uint32_t const liveSlots = stage.set->counts().live;
  AirView redder = moved;
  redder.desc.rayleighScattering = glm::dvec3(30.0, 13.558, 5.802);
  SkyResult const changed = compareSky(stage, redder, columnOfSky(4, 60, 8));
  CHECK(stage.atmosphereStats.tablesMade == 2);
  CHECK(changed.worst < 0.04);
  Shot const after = stage.shoot(redder.camera, {}, redder.sun, static_cast<float>(changed.exposure));
  CHECK(!stage.atmosphereStats.tablesInFrame);
  CHECK(stage.atmosphereStats.tablesMade == 2);
  CHECK(after.pixels == changed.shot.pixels);
  // The old tables' two slots went back (a leak would be two more for each change of the air).
  CHECK(stage.set->counts().live == liveSlots);

  // The multiple scattering and the camera's height are not the tables' (the first is a switch the composite reads, the second the axis they are looked up by).
  AirView plain = redder;
  plain.multipleScattering = false;
  plain.height = 9000.0;
  (void)compareSky(stage, plain, columnOfSky(4, 60, 8));
  CHECK(stage.atmosphereStats.tablesMade == 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_atmosphere_shaders_numbers_are_the_models") {
  // The shader cannot include a header of Core: the numbers the reference and the shader must share are written twice, and this holds the two to each other (a step count that
  // drifts in one is a sky that the reference no longer describes).
  std::string const source = readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/atmosphere.slang");
  REQUIRE(!source.empty());
  auto const constantOf = [&](std::string const &name) {
    std::string const key = " " + name + " = ";
    std::size_t const at = source.find(key);
    REQUIRE_MESSAGE(at != std::string::npos, "the shader has no constant named " << name);
    CHECK_MESSAGE(source.find(key, at + 1) == std::string::npos, name << " is defined twice");
    return std::stod(source.substr(at + key.size()));
  };
  CHECK(constantOf("transmittanceWidth") == atmosphere::transmittanceWidth);
  CHECK(constantOf("transmittanceHeight") == atmosphere::transmittanceHeight);
  CHECK(constantOf("multiScatterSize") == atmosphere::multiScatterSize);
  CHECK(constantOf("transmittanceSteps") == atmosphere::transmittanceSteps);
  CHECK(constantOf("multiScatterDirections") == atmosphere::multiScatterDirections);
  CHECK(constantOf("multiScatterSteps") == atmosphere::multiScatterSteps);
  CHECK(constantOf("minSkySteps") == atmosphere::minSkySteps);
  CHECK(constantOf("maxSkySteps") == atmosphere::maxSkySteps);
  CHECK(constantOf("metresPerSkyStep") == atmosphere::metresPerSkyStep);
  CHECK(constantOf("goldenAngle") == doctest::Approx(2.399963229728653).epsilon(1e-15));
}

// ---- Stars (ADR 021) ----
//
// The star pass adds a Gaussian for each star to the scene's HDR image, where the depth is still the cleared 0, and the atmosphere composite then attenuates what it reads. The pictures
// are read back through the present pass's Reinhard curve and sRGB encoding, so a test decodes each pixel to the radiance that made it (`decodeShown`) and **sums the radiances
// in a window times the pixel's solid angle: that is the star's illuminance** whatever the star's place in its pixel, which is what the shader's normalisation promises.

namespace {

constexpr std::uint32_t starSide = 48;
constexpr double starPsf = 0.75;
constexpr int starWindow = 4;

bool starsShaderOk(SceneWorld &assets) {
  auto const shader = assets.shaderResources->acquire("shaders/stars.slang");
  if (!shader.isReady()) {
    FAIL_CHECK("the stars shader did not compile: " << shader.error());
    return false;
  }
  return true;
}

/** The direction, in the root's axes (the camera's frame is the root and is not turned), of the point of the picture `ndc`: what the shader inverts. */
glm::vec3 starDirection(Camera const &camera, double aspect, double ndcX, double ndcY) {
  double const tanHalf = std::tan(static_cast<double>(camera.verticalFov) * 0.5);
  return glm::vec3(glm::normalize(glm::mat3_cast(camera.orientation) * glm::dvec3(ndcX * tanHalf * aspect, -ndcY * tanHalf, -1.0)));
}

/** Where a direction falls in a picture, in pixels with the first pixel's centre at (0.5, 0.5): the inverse of `starDirection`. */
glm::dvec2 pixelOfDirection(Camera const &camera, double aspect, glm::dvec3 const &direction, std::uint32_t width, std::uint32_t height) {
  double const tanHalf = std::tan(static_cast<double>(camera.verticalFov) * 0.5);
  glm::dvec3 const local = glm::conjugate(camera.orientation) * direction;
  double const depth = -local.z;
  double const ndcX = local.x / (depth * tanHalf * aspect);
  double const ndcY = -local.y / (depth * tanHalf);
  return {(ndcX + 1.0) * 0.5 * static_cast<double>(width), (ndcY + 1.0) * 0.5 * static_cast<double>(height)};
}

struct StarSpec {
  /** Where in the picture, in pixels. */
  glm::dvec2 pixel{0.0};
  float magnitude = 0.0f;
  float colourIndex = 0.65f;
};

struct StarMeasure {
  /** The sum of the decoded radiances in the window times a pixel's solid angle. */
  glm::dvec3 flux{0.0};
  /** The radiance-weighted centre of the window, in pixels; (-1, -1) when the window is black. */
  glm::dvec2 centroid{-1.0};
  /** The largest green radiance of any pixel of the window: with the star at a pixel's centre, the Gaussian's peak. */
  double peak = 0.0;
};

struct StarRun {
  std::vector<StarMeasure> measures;
  Shot shot;
};

double gaussianPeak() { return 1.0 / (2.0 * std::numbers::pi * starPsf * starPsf); }

/** The star's illuminance as the pass makes it: the colour times the star's fraction of the sun's light times the sun's light (pi times white of `sunScale`). */
glm::dvec3 starIlluminance(StarSpec const &spec, double sunScale) {
  return glm::dvec3(stars::colourOfIndex(spec.colourIndex)) * stars::irradianceRatio(static_cast<double>(spec.magnitude)) * std::numbers::pi * sunScale;
}

/** The sun's scale that makes the brightest channel of a star's peak pixel a radiance of 1. */
double sunScaleFor(StarSpec const &spec, double omega) {
  glm::dvec3 const colour = glm::dvec3(stars::colourOfIndex(spec.colourIndex));
  double const brightest = std::max({colour.x, colour.y, colour.z});
  return omega / (std::numbers::pi * stars::irradianceRatio(static_cast<double>(spec.magnitude)) * brightest * gaussianPeak());
}

/** The exposure that puts a peak radiance at half of what the picture can show. */
double exposureForPeak(double peakRadiance) { return 1.0 / std::max(peakRadiance, 1e-12); }

/** What the picture holds in a window around each of `specs`: the light that came there, its centre and its largest pixel. */
std::vector<StarMeasure> measureWindows(SceneStage &stage, Shot const &shot, double verticalFov, std::vector<StarSpec> const &specs, double exposure) {
  std::vector<StarMeasure> measures;
  double const omega = stars::pixelSolidAngle(verticalFov, stage.pixelHeight);
  int const width = static_cast<int>(stage.pixelWidth);
  int const height = static_cast<int>(stage.pixelHeight);
  for (StarSpec const &spec : specs) {
    StarMeasure measure;
    double weight = 0.0;
    glm::dvec2 sum(0.0);
    int const cx = static_cast<int>(std::floor(spec.pixel.x));
    int const cy = static_cast<int>(std::floor(spec.pixel.y));
    for (int dy = -starWindow; dy <= starWindow; ++dy) {
      for (int dx = -starWindow; dx <= starWindow; ++dx) {
        int const x = cx + dx;
        int const y = cy + dy;
        if (x < 0 || y < 0 || x >= width || y >= height) {
          continue;
        }
        Pixel const shown = stage.pixel(shot, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        glm::dvec3 const radiance(decodeShown(shown.r, exposure), decodeShown(shown.g, exposure), decodeShown(shown.b, exposure));
        measure.flux += radiance * omega;
        measure.peak = std::max(measure.peak, radiance.y);
        double const light = radiance.x + radiance.y + radiance.z;
        weight += light;
        sum += glm::dvec2(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5) * light;
      }
    }
    if (weight > 0.0) {
      measure.centroid = sum / weight;
    }
    measures.push_back(measure);
  }
  return measures;
}

/**
 * Draw `specs` as stars with the frame the caller made (the camera, the planet, the sun's colour) and measure what the picture holds in a window around each. The stars are what the
 * stage's catalogue holds afterwards, in the catalogue's order, which is not the specs'.
 */
StarRun drawStars(SceneStage &stage, stars::StarFrame frame, std::vector<StarSpec> const &specs, double exposure, std::vector<Item> const &items = {}) {
  double const aspect = static_cast<double>(stage.pixelWidth) / static_cast<double>(stage.pixelHeight);
  stars::Catalogue catalogue;
  for (StarSpec const &spec : specs) {
    stars::Star star;
    glm::dvec2 const ndc = glm::dvec2(spec.pixel.x / static_cast<double>(stage.pixelWidth), spec.pixel.y / static_cast<double>(stage.pixelHeight)) * 2.0 - 1.0;
    star.direction = starDirection(frame.camera, aspect, ndc.x, ndc.y);
    star.magnitude = spec.magnitude;
    star.colourIndex = spec.colourIndex;
    catalogue.stars.push_back(star);
  }
  stars::sortCatalogue(catalogue);
  REQUIRE(stage.starPass->setCatalogue(catalogue));
  stage.starFrame = frame;
  StarRun run;
  run.shot = stage.settle(frame.camera, items, straightOn(), static_cast<float>(exposure));
  REQUIRE(run.shot.presented);
  run.measures = measureWindows(stage, run.shot, static_cast<double>(frame.camera.verticalFov), specs, exposure);
  return run;
}

stars::StarFrame starFrameOf(Camera const &camera, double sunScale) {
  stars::StarFrame frame;
  frame.camera = camera;
  frame.sunColor = glm::vec3(static_cast<float>(sunScale));
  frame.psfSigma = static_cast<float>(starPsf);
  return frame;
}

double relative(double actual, double expected) { return std::abs(actual - expected) / std::max(std::abs(expected), 1e-30); }

} // namespace

TEST_CASE("the_stars_shader_builds_into_an_additive_pipeline_and_draws_the_prefix_the_limit_allows_or_no_pass_at_all") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);

  stars::Catalogue catalogue;
  for (float magnitude : {-1.0f, 0.5f, 2.0f, 4.0f, 7.0f}) {
    stars::Star star;
    star.direction = glm::vec3(0.0f, 0.0f, -1.0f);
    star.magnitude = magnitude;
    catalogue.stars.push_back(star);
  }
  stars::sortCatalogue(catalogue);
  REQUIRE(stage.starPass->setCatalogue(catalogue));
  CHECK(stage.starPass->starCount() == 5);
  CHECK(stage.starPass->countBrighterThan(3.0f) == 3);
  CHECK(stage.starPass->countBrighterThan(2.0f) == 3);
  CHECK(stage.starPass->countBrighterThan(-5.0f) == 0);
  CHECK(stage.starPass->countBrighterThan(30.0f) == 5);

  stage.starFrame = starFrameOf(lookingAt(0.0, 0.0, 60.0f), 1.0);
  auto const drawsStars = [&] {
    for (graph::PlannedPass const &planned : stage.frameGraph.plan().passes) {
      if (planned.name == "stars.draw") {
        return true;
      }
    }
    return false;
  };
  stage.starLimit = 3.0f;
  Shot shot = stage.settle(lookingAt(0.0, 0.0, 60.0f), {}, straightOn());
  REQUIRE(shot.presented);
  CHECK(stage.starStats.pipelineReady);
  CHECK(stage.starStats.drawn == 3);
  CHECK(stage.starStats.catalogues == 1);
  CHECK(drawsStars());
  // The pipeline is the additive one: blending is part of what the pass asked the library for.
  CHECK(stage.starPass->pipelineDesc().additive);
  CHECK_FALSE(stage.starPass->pipelineDesc().alphaBlend);
  CHECK_FALSE(stage.starPass->pipelineDesc().depthWrite);

  stage.starLimit = 30.0f;
  shot = stage.shoot(lookingAt(0.0, 0.0, 60.0f), {}, straightOn());
  CHECK(stage.starStats.drawn == 5);

  // No star as bright as the limit: nothing is drawn and the graph has no pass for them.
  stage.starLimit = -5.0f;
  shot = stage.shoot(lookingAt(0.0, 0.0, 60.0f), {}, straightOn());
  CHECK(stage.starStats.drawn == 0);
  CHECK_FALSE(drawsStars());

  // An empty catalogue draws no star either.
  REQUIRE(stage.starPass->setCatalogue(stars::Catalogue{}));
  stage.starLimit = 30.0f;
  shot = stage.shoot(lookingAt(0.0, 0.0, 60.0f), {}, straightOn());
  CHECK(stage.starPass->starCount() == 0);
  CHECK(stage.starStats.drawn == 0);
  CHECK_FALSE(drawsStars());
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_star_adds_its_illuminance_as_a_gaussian_whatever_its_place_in_the_pixel_and_the_picture_holds_it_where_it_is") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);

  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);
  // Magnitude 0 of a colour index of 0.65: white, the sun's own colour. Five places: a pixel's centre, a vertical edge, a corner, and two that are neither.
  std::vector<StarSpec> specs;
  for (glm::dvec2 const place : {glm::dvec2(10.5, 10.5), glm::dvec2(24.0, 10.5), glm::dvec2(36.0, 11.0), glm::dvec2(12.9, 30.2), glm::dvec2(30.35, 34.7)}) {
    specs.push_back({place, 0.0f, 0.65f});
  }
  double const scale = sunScaleFor(specs[0], omega);
  double const peak = std::max({starIlluminance(specs[0], scale).x, starIlluminance(specs[0], scale).y, starIlluminance(specs[0], scale).z}) * gaussianPeak() / omega;
  StarRun const run = drawStars(stage, starFrameOf(camera, scale), specs, exposureForPeak(peak));
  REQUIRE(stage.starStats.drawn == 5);

  for (std::size_t i = 0; i < specs.size(); ++i) {
    glm::dvec3 const expected = starIlluminance(specs[i], scale);
    StarMeasure const &measured = run.measures[i];
    MESSAGE("star ", i, " at (", specs[i].pixel.x, ", ", specs[i].pixel.y, "): flux ", measured.flux.x / expected.x, " ", measured.flux.y / expected.y, " ", measured.flux.z / expected.z,
            " of the expected, centroid (", measured.centroid.x, ", ", measured.centroid.y, ")");
    for (int c = 0; c < 3; ++c) {
      CHECK(relative(measured.flux[c], expected[c]) < 0.04);
    }
    // The picture is where the star is: a few hundredths of a pixel.
    CHECK(std::abs(measured.centroid.x - specs[i].pixel.x) < 0.08);
    CHECK(std::abs(measured.centroid.y - specs[i].pixel.y) < 0.08);
  }
  // The same total from the five places, to a few percent: the sum of a Gaussian's samples does not depend on where the samples fall.
  for (std::size_t i = 1; i < specs.size(); ++i) {
    CHECK(relative(run.measures[i].flux.y, run.measures[0].flux.y) < 0.04);
  }
  // The total does not tell the Gaussian's width (a wider one with its own normalisation adds up to the same): the pixel the first star is at the centre of is the peak, 1 / (2 pi sigma^2) of the flux a steradian.
  CHECK(relative(run.measures[0].peak, starIlluminance(specs[0], scale).y * gaussianPeak() / omega) < 0.05);
  // Far from every star the picture is black.
  Pixel const away = stage.pixel(run.shot, 40, 3);
  CHECK(near(away, Pixel{0, 0, 0, 255}, 1));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("stars_five_magnitudes_apart_are_a_hundred_times_apart_in_light_and_a_colour_index_is_the_colour_of_the_light") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);

  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);

  // Magnitudes 0, 2.5 and 5 in one picture: a tenth and a hundredth of the first's light, with the exposure of the first.
  std::vector<StarSpec> const levels{{{10.5, 24.5}, 0.0f, 0.65f}, {{24.5, 24.5}, 2.5f, 0.65f}, {{38.5, 24.5}, 5.0f, 0.65f}};
  double const scale = sunScaleFor(levels[0], omega);
  double const peak = starIlluminance(levels[0], scale).y * gaussianPeak() / omega;
  StarRun const magnitudes = drawStars(stage, starFrameOf(camera, scale), levels, exposureForPeak(peak));
  double const first = magnitudes.measures[0].flux.y;
  MESSAGE("flux of the second over the first ", magnitudes.measures[1].flux.y / first, " (0.1), of the third ", magnitudes.measures[2].flux.y / first, " (0.01)");
  CHECK(relative(magnitudes.measures[1].flux.y / first, 0.1) < 0.06);
  CHECK(relative(magnitudes.measures[2].flux.y / first, 0.01) < 0.12);
  for (std::size_t i = 0; i < levels.size(); ++i) {
    CHECK(relative(magnitudes.measures[i].flux.y, starIlluminance(levels[i], scale).y) < (i == 2 ? 0.12 : 0.05));
  }

  // A blue star, a white one and a red one of one magnitude: the light of each channel is what the colour index gives, and blue and red lean the way they should.
  std::vector<StarSpec> const colours{{{10.5, 24.5}, 0.0f, -0.3f}, {{24.5, 24.5}, 0.0f, 0.65f}, {{38.5, 24.5}, 0.0f, 1.8f}};
  StarRun const tinted = drawStars(stage, starFrameOf(camera, scale), colours, exposureForPeak(peak));
  for (std::size_t i = 0; i < colours.size(); ++i) {
    glm::dvec3 const expected = starIlluminance(colours[i], scale);
    for (int c = 0; c < 3; ++c) {
      CHECK(relative(tinted.measures[i].flux[c], expected[c]) < 0.06);
    }
  }
  CHECK(tinted.measures[0].flux.z > tinted.measures[0].flux.x);
  CHECK(tinted.measures[2].flux.x > tinted.measures[2].flux.z);
  // The three have the same luminance, since the colour has luminance 1 whatever it is.
  auto luminanceOf = [](glm::dvec3 const &flux) { return 0.2126 * flux.x + 0.7152 * flux.y + 0.0722 * flux.z; };
  CHECK(relative(luminanceOf(tinted.measures[0].flux), luminanceOf(tinted.measures[1].flux)) < 0.06);
  CHECK(relative(luminanceOf(tinted.measures[2].flux), luminanceOf(tinted.measures[1].flux)) < 0.06);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_surface_in_front_of_a_star_hides_it_by_the_depth_test_and_the_star_beside_it_is_there") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets);
  stage.useStars(world);
  std::vector<Item> const items{{"models/quad.gltf", {}, glm::vec4(1.0f)}};

  // The quad covers pixels 8 to 24 of 32 (frontCamera, 90 degrees). One star is behind its middle, another is outside it at the right.
  Camera const camera = frontCamera();
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), side);
  std::vector<StarSpec> const specs{{{16.0, 16.0}, 0.0f, 0.65f}, {{28.8, 16.0}, 0.0f, 0.65f}};
  double const scale = sunScaleFor(specs[0], omega);
  StarRun const with = drawStars(stage, starFrameOf(camera, scale), specs, 1.0, items);
  REQUIRE(stage.starStats.drawn == 2);
  // The same picture with no star drawn.
  stage.starLimit = -50.0f;
  Shot const without = stage.settle(camera, items, straightOn(), 1.0f);
  REQUIRE(without.presented);
  REQUIRE(stage.starStats.drawn == 0);
  auto largestChange = [&](std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1) {
    int largest = 0;
    for (std::uint32_t y = y0; y <= y1; ++y) {
      for (std::uint32_t x = x0; x <= x1; ++x) {
        Pixel const a = stage.pixel(with.shot, x, y);
        Pixel const b = stage.pixel(without, x, y);
        largest = std::max({largest, std::abs(int(a.r) - int(b.r)), std::abs(int(a.g) - int(b.g)), std::abs(int(a.b) - int(b.b))});
      }
    }
    return largest;
  };
  // Behind the quad nothing changed, to the byte; beside it the star is far brighter than the background.
  CHECK(largestChange(9, 9, 22, 22) == 0);
  CHECK(largestChange(26, 12, 31, 20) > 60);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("in_a_wide_picture_each_star_is_where_it_is_and_a_star_behind_the_camera_is_never_drawn") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  // Twice as wide as high: the horizontal scale is the vertical one over the aspect, and a shader that mixed them up would put every star but the ones on the middle column in the wrong place.
  std::uint32_t const width = 2 * starSide;
  SceneStage stage(world, assets, StageOptions{.width = width, .height = starSide});
  stage.useStars(world);
  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);
  std::vector<StarSpec> const specs{{{20.5, 10.5}, 0.0f, 0.65f}, {{75.5, 36.5}, 0.0f, 0.65f}, {{48.0, 24.0}, 0.0f, 0.65f}};
  double const scale = sunScaleFor(specs[0], omega);
  double const peak = std::max({starIlluminance(specs[0], scale).x, starIlluminance(specs[0], scale).y, starIlluminance(specs[0], scale).z}) * gaussianPeak() / omega;
  StarRun const run = drawStars(stage, starFrameOf(camera, scale), specs, exposureForPeak(peak));
  REQUIRE(stage.starStats.drawn == 3);
  for (std::size_t i = 0; i < specs.size(); ++i) {
    CHECK(relative(run.measures[i].flux.y, starIlluminance(specs[i], scale).y) < 0.04);
    CHECK(std::abs(run.measures[i].centroid.x - specs[i].pixel.x) < 0.08);
    CHECK(std::abs(run.measures[i].centroid.y - specs[i].pixel.y) < 0.08);
  }

  // Stars behind the camera: one exactly behind it (every product with the screen's axes is zero, so a division by the depth alone would put it at the middle of the picture), one a little off and one far off.
  // One star in front goes with them, so that a black picture cannot be a pass that draws nothing.
  stars::Catalogue catalogue;
  auto const add = [&](glm::vec3 const &direction, float magnitude) {
    stars::Star star;
    star.direction = glm::normalize(direction);
    star.magnitude = magnitude;
    star.colourIndex = 0.65f;
    catalogue.stars.push_back(star);
  };
  add(glm::vec3(0.0f, 0.0f, 1.0f), -1.0f);
  add(glm::vec3(0.02f, 0.01f, 1.0f), -1.0f);
  add(glm::vec3(-0.3f, 0.2f, 0.9f), -1.0f);
  glm::dvec2 const frontPixel(30.5, 24.5);
  add(starDirection(camera, 2.0, frontPixel.x / width * 2.0 - 1.0, frontPixel.y / starSide * 2.0 - 1.0), 0.0f);
  stars::sortCatalogue(catalogue);
  REQUIRE(stage.starPass->setCatalogue(catalogue));
  stage.starFrame = starFrameOf(camera, scale);
  Shot const shot = stage.settle(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  REQUIRE(shot.presented);
  CHECK(stage.starStats.drawn == 4);
  int lit = 0;
  int litAway = 0;
  for (std::uint32_t y = 0; y < starSide; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      if (near(stage.pixel(shot, x, y), Pixel{0, 0, 0, 255}, 1)) {
        continue;
      }
      ++lit;
      if (std::abs(static_cast<double>(x) + 0.5 - frontPixel.x) > starWindow || std::abs(static_cast<double>(y) + 0.5 - frontPixel.y) > starWindow) {
        ++litAway;
      }
    }
  }
  CHECK(lit > 0);
  CHECK(litAway == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_planet_under_the_camera_hides_the_stars_below_its_horizon_and_with_no_planet_they_are_all_there") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);

  // The camera looks at the horizon (+Y is up) with a field of 60 degrees: a star 20 degrees above it and one 20 degrees below it are both in the picture.
  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);
  auto const place = [&](double elevationDegrees) {
    double const e = glm::radians(elevationDegrees);
    return pixelOfDirection(camera, 1.0, glm::dvec3(0.0, std::sin(e), -std::cos(e)), starSide, starSide);
  };
  std::vector<StarSpec> const specs{{place(20.0), 0.0f, 0.65f}, {place(-20.0), 0.0f, 0.65f}};
  double const scale = sunScaleFor(specs[0], omega);
  double const peak = starIlluminance(specs[0], scale).y * gaussianPeak() / omega;

  stars::StarFrame ground = starFrameOf(camera, scale);
  ground.planetRadius = 6371000.0;
  ground.cameraHeight = 2.0;
  ground.up = glm::dvec3(0.0, 1.0, 0.0);
  StarRun const hidden = drawStars(stage, ground, specs, exposureForPeak(peak));
  glm::dvec3 const expected = starIlluminance(specs[0], scale);
  CHECK(relative(hidden.measures[0].flux.y, expected.y) < 0.04);
  CHECK(hidden.measures[1].flux == glm::dvec3(0.0));
  CHECK(hidden.measures[1].centroid == glm::dvec2(-1.0));

  // The same stars with no planet: both are there, with the same light.
  StarRun const open = drawStars(stage, starFrameOf(camera, scale), specs, exposureForPeak(peak));
  CHECK(relative(open.measures[0].flux.y, expected.y) < 0.04);
  CHECK(relative(open.measures[1].flux.y, expected.y) < 0.04);

  // From 400 km up the horizon is 20 degrees below the horizontal: the star 20 degrees under the horizontal is above it now... and one 40 degrees under is not.
  std::vector<StarSpec> const orbit{{place(-10.0), 0.0f, 0.65f}, {place(-28.0), 0.0f, 0.65f}};
  stars::StarFrame high = starFrameOf(camera, scale);
  high.planetRadius = 6371000.0;
  high.cameraHeight = 400000.0;
  high.up = glm::dvec3(0.0, 1.0, 0.0);
  // The horizon is acos(R / (R + h)) = 20.4 degrees below the horizontal.
  StarRun const above = drawStars(stage, high, orbit, exposureForPeak(peak));
  CHECK(relative(above.measures[0].flux.y, expected.y) < 0.04);
  CHECK(above.measures[1].flux == glm::dvec3(0.0));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("through_the_atmosphere_a_star_has_the_light_of_the_reference_times_the_air_between_and_a_low_one_is_redder") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);
  stage.useAtmosphere(world);

  struct Row {
    double elevation;
    glm::dvec3 transmittance;
    glm::dvec3 flux;
  };
  std::vector<Row> rows;
  for (double const elevation : {85.0, 20.0, 5.0}) {
    // Night: the sun 40 degrees below the horizon, so that no air is lit (the shadow of the planet reaches past the atmosphere's top) and the picture holds the star alone.
    AirView view;
    view.height = 2.0;
    view.camera = lookingAt(0.0, elevation, 40.0f);
    view.sun = sunAt(0.0, -40.0, glm::vec3(1.0f));
    stage.atmosphereFrame = frameOf(view);

    double const omega = stars::pixelSolidAngle(static_cast<double>(view.camera.verticalFov), starSide);
    StarSpec const spec{{24.0, 24.0}, 0.0f, 0.65f};
    double const scale = sunScaleFor(spec, omega);
    atmosphere::Shell const shell = atmosphere::shellOf(view.desc, airPlanetRadius);
    atmosphere::SkyQuery query;
    query.height = view.height;
    query.view = glm::normalize(glm::dvec3(starDirection(view.camera, 1.0, 0.0, 0.0)));
    query.sun = glm::normalize(glm::dvec3(view.sun.direction));
    query.steps = 96;
    query.multipleScattering = false;
    glm::dvec3 const transmittance = atmosphere::skyReference(view.desc, shell, query).transmittance;
    glm::dvec3 const expected = starIlluminance(spec, scale) * transmittance;
    double const peak = std::max({expected.x, expected.y, expected.z}) * gaussianPeak() / omega;

    stars::StarFrame frame = starFrameOf(view.camera, scale);
    frame.planetRadius = airPlanetRadius;
    frame.cameraHeight = view.height;
    frame.up = glm::dvec3(0.0, 1.0, 0.0);
    StarRun const run = drawStars(stage, frame, {spec}, exposureForPeak(peak));
    REQUIRE(stage.atmosphereStats.pipelinesReady);
    glm::dvec3 const flux = run.measures[0].flux;
    MESSAGE("elevation ", elevation, ": transmittance ", transmittance.x, " ", transmittance.y, " ", transmittance.z, ", flux over the expected ", flux.x / expected.x, " ", flux.y / expected.y,
            " ", flux.z / expected.z);
    for (int c = 0; c < 3; ++c) {
      CHECK(relative(flux[c], expected[c]) < 0.08);
    }
    // The sky around it is black: nothing is lit, so the air adds no light of its own.
    CHECK(near(stage.pixel(run.shot, 4, 4), Pixel{0, 0, 0, 255}, 1));
    rows.push_back({elevation, transmittance, flux});
  }
  // The lower the star, the more air in the way: less light, and blue goes first.
  CHECK(rows[0].flux.y > rows[1].flux.y);
  CHECK(rows[1].flux.y > rows[2].flux.y);
  CHECK(rows[2].flux.x / rows[2].flux.z > rows[0].flux.x / rows[0].flux.z);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_stars_shader_reads_the_structure_the_c_plus_plus_side_writes_in_the_same_order") {
  std::string const source = readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/stars.slang");
  REQUIRE(!source.empty());
  // The members of StarConstants, in the order of the C++ structure (whose offsets the constants' tests pin).
  std::size_t const start = source.find("struct StarConstants {");
  REQUIRE(start != std::string::npos);
  std::size_t const end = source.find("};", start);
  REQUIRE(end != std::string::npos);
  std::string const body = source.substr(start, end - start);
  std::size_t at = 0;
  for (std::string const member : {"viewX", "viewY", "viewZ", "light", "shape", "up", "pixel"}) {
    std::size_t const found = body.find("float4 " + member + ";", at);
    REQUIRE_MESSAGE(found != std::string::npos, "the shader's StarConstants lacks `" << member << "` after the one before it");
    at = found;
  }
  // The star as the shader reads it is 32 bytes: a direction and a light, both float4.
  std::size_t const star = source.find("struct Star {");
  REQUIRE(star != std::string::npos);
  std::string const starBody = source.substr(star, source.find("};", star) - star);
  CHECK(starBody.find("float4 direction;") < starBody.find("float4 light;"));
  CHECK(starBody.find("float4 light;") != std::string::npos);
  // The push constants are the two addresses the pass pushes.
  CHECK(source.find("uint64_t constants;") < source.find("uint64_t stars;"));
  // The most a fragment adds is the number the header says.
  CHECK(source.find("static const float maxStarRadiance = 60000.0;") != std::string::npos);
  CHECK(stars::maxStarRadiance == 60000.0f);
}

// ---- Points given for a frame (ADR 024) ----
//
// The bodies too small for a sphere are drawn by `addPoints`, with the stars' own shader: a list for each frame, copied when the pass is added, into a buffer of the frame's slot.

namespace {

/** A point as the pass is given it: the direction of a place of the picture, a magnitude and the light of it (white of the sun's own colour). */
stars::GpuStar pointAt(SceneStage const &stage, Camera const &camera, StarSpec const &spec) {
  double const aspect = static_cast<double>(stage.pixelWidth) / static_cast<double>(stage.pixelHeight);
  glm::dvec2 const ndc = glm::dvec2(spec.pixel.x / static_cast<double>(stage.pixelWidth), spec.pixel.y / static_cast<double>(stage.pixelHeight)) * 2.0 - 1.0;
  stars::GpuStar point;
  point.direction = glm::vec4(starDirection(camera, aspect, ndc.x, ndc.y), spec.magnitude);
  point.light = glm::vec4(glm::vec3(glm::dvec3(stars::colourOfIndex(spec.colourIndex)) * stars::irradianceRatio(static_cast<double>(spec.magnitude))), 0.0f);
  return point;
}

bool hasPass(SceneStage const &stage, std::string_view name) {
  for (graph::PlannedPass const &planned : stage.frameGraph.plan().passes) {
    if (planned.name == name) {
      return true;
    }
  }
  return false;
}

int failedPointChecks = 0;
void countPointFailure(assertion::Failure const &) { ++failedPointChecks; }

} // namespace

TEST_CASE("points_given_for_a_frame_are_drawn_as_stars_are_move_with_each_frame_and_nothing_of_the_callers_is_kept") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);
  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);

  std::vector<StarSpec> const specs{{{10.5, 10.5}, 0.0f, 0.65f}, {{30.35, 34.7}, 1.0f, 1.4f}, {{36.0, 11.0}, 2.5f, -0.2f}};
  double const scale = sunScaleFor(specs[0], omega);
  double const peak = std::max({starIlluminance(specs[0], scale).x, starIlluminance(specs[0], scale).y, starIlluminance(specs[0], scale).z}) * gaussianPeak() / omega;
  for (StarSpec const &spec : specs) {
    stage.points.push_back(pointAt(stage, camera, spec));
  }
  stage.pointFrame = starFrameOf(camera, scale);
  Shot const shot = stage.settle(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  REQUIRE(shot.presented);
  CHECK(stage.pointStats.pipelineReady);
  CHECK(stage.pointStats.drawn == 3);
  CHECK(hasPass(stage, "stars.points"));
  CHECK_FALSE(hasPass(stage, "stars.draw"));
  std::vector<StarMeasure> const measured = measureWindows(stage, shot, static_cast<double>(camera.verticalFov), specs, exposureForPeak(peak));
  for (std::size_t i = 0; i < specs.size(); ++i) {
    glm::dvec3 const expected = starIlluminance(specs[i], scale);
    for (int c = 0; c < 3; ++c) {
      CHECK(relative(measured[i].flux[c], expected[c]) < 0.08);
    }
    CHECK(std::abs(measured[i].centroid.x - specs[i].pixel.x) < 0.1);
    CHECK(std::abs(measured[i].centroid.y - specs[i].pixel.y) < 0.1);
  }

  // One point at a new place each frame, over both slots twice: each picture has it where this frame put it and nowhere the frames before did.
  std::vector<StarSpec> const path{{{12.5, 12.5}, 0.0f, 0.65f}, {{36.5, 12.5}, 0.0f, 0.65f}, {{12.5, 36.5}, 0.0f, 0.65f}, {{36.5, 36.5}, 0.0f, 0.65f}, {{24.5, 24.5}, 0.0f, 0.65f}};
  for (std::size_t frame = 0; frame < path.size(); ++frame) {
    stage.points = {pointAt(stage, camera, path[frame])};
    Shot const moved = stage.shoot(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
    std::vector<StarMeasure> const at = measureWindows(stage, moved, static_cast<double>(camera.verticalFov), path, exposureForPeak(peak));
    for (std::size_t other = 0; other < path.size(); ++other) {
      if (other == frame) {
        CHECK(relative(at[other].flux.y, starIlluminance(path[other], scale).y) < 0.05);
      } else {
        CHECK(at[other].flux == glm::dvec3(0.0));
      }
    }
  }

  // No points: no pass.
  stage.points.clear();
  Shot const none = stage.shoot(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  CHECK(none.presented);
  CHECK(stage.pointStats.pipelineReady);
  CHECK(stage.pointStats.drawn == 0);
  CHECK_FALSE(hasPass(stage, "stars.points"));

  // A star of the catalogue and a point at one place add up, each pass with its own constants.
  stars::Catalogue catalogue;
  stars::Star star;
  star.direction = glm::vec3(pointAt(stage, camera, specs[0]).direction);
  star.magnitude = 0.0f;
  star.colourIndex = 0.65f;
  catalogue.stars.push_back(star);
  REQUIRE(stage.starPass->setCatalogue(catalogue));
  stage.starFrame = starFrameOf(camera, scale);
  stage.points = {pointAt(stage, camera, specs[0])};
  Shot const both = stage.settle(camera, {}, straightOn(), static_cast<float>(exposureForPeak(2.0 * peak)));
  CHECK(hasPass(stage, "stars.draw"));
  CHECK(hasPass(stage, "stars.points"));
  std::vector<StarMeasure> const twice = measureWindows(stage, both, static_cast<double>(camera.verticalFov), {specs[0]}, exposureForPeak(2.0 * peak));
  CHECK(relative(twice[0].flux.y, 2.0 * starIlluminance(specs[0], scale).y) < 0.05);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_surface_in_front_of_a_point_hides_it_by_the_depth_test_and_the_point_beside_it_is_there") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("quad", "[1,1,1,1]", fourColorPng());
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets);
  stage.useStars(world);
  std::vector<Item> const items{{"models/quad.gltf", {}, glm::vec4(1.0f)}};
  Camera const camera = frontCamera();
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), side);
  std::vector<StarSpec> const specs{{{16.0, 16.0}, 0.0f, 0.65f}, {{28.8, 16.0}, 0.0f, 0.65f}};
  double const scale = sunScaleFor(specs[0], omega);
  stage.pointFrame = starFrameOf(camera, scale);
  stage.points = {pointAt(stage, camera, specs[0]), pointAt(stage, camera, specs[1])};
  Shot const with = stage.settle(camera, items, straightOn(), 1.0f);
  REQUIRE(with.presented);
  REQUIRE(stage.pointStats.drawn == 2);
  stage.points.clear();
  Shot const without = stage.settle(camera, items, straightOn(), 1.0f);
  REQUIRE(without.presented);
  auto largestChange = [&](std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1) {
    int largest = 0;
    for (std::uint32_t y = y0; y <= y1; ++y) {
      for (std::uint32_t x = x0; x <= x1; ++x) {
        Pixel const a = stage.pixel(with, x, y);
        Pixel const b = stage.pixel(without, x, y);
        largest = std::max({largest, std::abs(int(a.r) - int(b.r)), std::abs(int(a.g) - int(b.g)), std::abs(int(a.b) - int(b.b))});
      }
    }
    return largest;
  };
  CHECK(largestChange(9, 9, 22, 22) == 0);
  CHECK(largestChange(26, 12, 31, 20) > 60);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_point_brighter_than_a_half_float_holds_adds_the_most_the_shader_lets_through_and_nothing_overflows") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);
  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);
  // A peak of 300,000: 4.6 times what a half float holds, as the Sun seen as a point from a few astronomical units is.
  double const wanted = 3.0e5;
  StarSpec const spec{{24.5, 24.5}, 0.0f, 0.65f};
  stars::GpuStar point = pointAt(stage, camera, spec);
  point.light = glm::vec4(glm::vec3(static_cast<float>(wanted * omega / (std::numbers::pi * gaussianPeak()))), 0.0f);
  stage.points = {point};
  stage.pointFrame = starFrameOf(camera, 1.0);
  double const exposure = 1.0 / static_cast<double>(stars::maxStarRadiance);
  Shot const shot = stage.settle(camera, {}, straightOn(), static_cast<float>(exposure));
  REQUIRE(shot.presented);
  auto const radianceAt = [&](std::uint32_t x, std::uint32_t y) { return decodeShown(stage.pixel(shot, x, y).g, exposure); };
  // The middle and the pixel beside it are over the most (300,000 and 123,000) and come out as it; two pixels away the Gaussian is under it and as it is.
  CHECK(relative(radianceAt(24, 24), stars::maxStarRadiance) < 0.03);
  CHECK(relative(radianceAt(25, 24), stars::maxStarRadiance) < 0.03);
  double const twoAway = wanted * std::exp(-4.0 / (2.0 * starPsf * starPsf));
  CHECK(relative(radianceAt(26, 24), twoAway) < 0.05);
  CHECK(near(stage.pixel(shot, 4, 4), Pixel{0, 0, 0, 255}, 1));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("points_past_the_most_a_frame_draws_are_left_out_and_said_once_and_a_second_list_in_a_frame_is_refused") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = starSide, .height = starSide});
  stage.useStars(world);
  Camera const camera = lookingAt(0.0, 0.0, 60.0f);
  double const omega = stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), starSide);
  StarSpec const last{{12.5, 24.5}, 0.0f, 0.65f};
  StarSpec const past{{36.5, 24.5}, 0.0f, 0.65f};
  double const scale = sunScaleFor(last, omega);
  double const peak = starIlluminance(last, scale).y * gaussianPeak() / omega;
  // All the points but the last give no light: the one at the most is drawn and the one after it is not.
  stars::GpuStar dark = pointAt(stage, camera, last);
  dark.light = glm::vec4(0.0f);
  stage.points.assign(stars::maxPoints - 1, dark);
  stage.points.push_back(pointAt(stage, camera, last));
  stage.pointFrame = starFrameOf(camera, scale);
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto const said = [&] {
    int count = 0;
    for (logging::MemorySink::Entry const &entry : sink->entries()) {
      count += entry.message.find("points were asked for") != std::string::npos ? 1 : 0;
    }
    return count;
  };
  // Exactly the most is drawn whole and nothing is said.
  Shot const full = stage.settle(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  REQUIRE(full.presented);
  CHECK(stage.pointStats.drawn == stars::maxPoints);
  CHECK(said() == 0);
  // One more is left out, and that is said once however many frames ask.
  stage.points.push_back(pointAt(stage, camera, past));
  Shot const shot = stage.shoot(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  REQUIRE(shot.presented);
  CHECK(stage.pointStats.drawn == stars::maxPoints);
  std::vector<StarMeasure> const measured = measureWindows(stage, shot, static_cast<double>(camera.verticalFov), {last, past}, exposureForPeak(peak));
  CHECK(relative(measured[0].flux.y, starIlluminance(last, scale).y) < 0.05);
  CHECK(measured[1].flux == glm::dvec3(0.0));
  stage.shoot(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  CHECK(said() == 1);

  // A second list in one frame is refused by a check, and the picture holds the first list's light once.
  stage.points = {pointAt(stage, camera, last)};
  stage.pointCalls = 2;
  assertion::ScopedHandler const handler(&countPointFailure);
  failedPointChecks = 0;
  Shot const twice = stage.shoot(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  CHECK(failedPointChecks == 1);
  std::vector<StarMeasure> const once = measureWindows(stage, twice, static_cast<double>(camera.verticalFov), {last}, exposureForPeak(peak));
  CHECK(relative(once[0].flux.y, starIlluminance(last, scale).y) < 0.05);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_sphere_lit_from_behind_the_camera_gives_the_light_of_a_lambert_sphere_which_is_the_light_of_its_point") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putText("models/sphere.gltf", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "../../Game/Resources/models/sphere.gltf"));
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(starsShaderOk(assets));
  constexpr std::uint32_t across = 128;
  SceneStage stage(world, assets, StageOptions{.width = across, .height = across});
  stage.useStars(world);
  // The game's own sphere, of radius 0.5, 100 away: 73 pixels across a view of one degree, at full phase (the sun behind the camera).
  double const radius = 0.5;
  double const distance = 100.0;
  double const rho = 0.8;
  Camera camera;
  camera.position = {0.0, 0.0, distance};
  camera.verticalFov = glm::radians(1.0f);
  camera.nearPlane = 1.0f;
  Shot const shot = stage.settle(camera, {{"models/sphere.gltf", {}, glm::vec4(0.8f, 0.8f, 0.8f, 1.0f)}}, straightOn());
  REQUIRE(shot.stats.drawn >= 1);
  // The light of the picture: each pixel's radiance, the curve undone, over the solid angle of the pixel where it is.
  double const half = std::tan(static_cast<double>(camera.verticalFov) / 2.0);
  auto const fluxOf = [&](Shot const &picture, double exposure) {
    double flux = 0.0;
    for (std::uint32_t y = 0; y < across; ++y) {
      for (std::uint32_t x = 0; x < across; ++x) {
        double const tx = ((x + 0.5) / across * 2.0 - 1.0) * half;
        double const ty = ((y + 0.5) / across * 2.0 - 1.0) * half;
        double const solid = (2.0 * half / across) * (2.0 * half / across) / std::pow(1.0 + tx * tx + ty * ty, 1.5);
        flux += decodeShown(stage.pixel(picture, x, y).g, exposure) * solid;
      }
    }
    return flux;
  };
  double const sphere = fluxOf(shot, 1.0);
  // A Lambert sphere at full phase under a sun of radiance 1: pi (2/3) rho (R / d)^2.
  double const ratio = (2.0 / 3.0) * rho * (radius / distance) * (radius / distance);
  CHECK_MESSAGE(relative(sphere, std::numbers::pi * ratio) < 0.02, "the sphere gives " << sphere / (std::numbers::pi * ratio) << " of a Lambert sphere");
  // And a point of that ratio, drawn as the bodies' points are, gives the same light.
  stars::GpuStar point;
  point.direction = glm::vec4(0.0f, 0.0f, -1.0f, 0.0f);
  point.light = glm::vec4(glm::vec3(static_cast<float>(ratio)), 0.0f);
  stage.points = {point};
  stage.pointFrame = starFrameOf(camera, 1.0);
  double const peak = std::numbers::pi * ratio * gaussianPeak() / stars::pixelSolidAngle(static_cast<double>(camera.verticalFov), across);
  Shot const dot = stage.settle(camera, {}, straightOn(), static_cast<float>(exposureForPeak(peak)));
  double const dotted = fluxOf(dot, exposureForPeak(peak));
  CHECK_MESSAGE(relative(dotted, sphere) < 0.05, "the point gives " << dotted / sphere << " of the sphere");
  MESSAGE("the sphere gives ", sphere / (std::numbers::pi * ratio), " of a Lambert sphere, and the point ", dotted / sphere, " of the sphere");
  // Lit from the side, by a sun of its own two and a half times as bright and with the frame's ambient off (ADR 026: what a body's proxy is given, its phase factor in its sun): the light
  // is that factor times a Lambert sphere's phase at the angle, of what it gave when full. The frame's ambient is on, so a draw that took it would be far over.
  Sun filled = straightOn();
  filled.ambient = {0.3f, 0.3f, 0.3f};
  stage.points.clear();
  for (double const away : {60.0, 90.0, 135.0}) {
    double const phase = away * std::numbers::pi / 180.0;
    scene::DrawLight sideways;
    sideways.toStar = glm::vec3(static_cast<float>(std::sin(phase)), 0.0f, static_cast<float>(std::cos(phase)));
    sideways.sunColor = glm::vec3(2.5f);
    sideways.ambient = 0.0f;
    Shot const lit = stage.settle(camera, {{"models/sphere.gltf", {}, glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), sideways}}, filled);
    double const got = fluxOf(lit, 1.0) / (sphere * 2.5 * stars::lambertPhase(phase));
    MESSAGE("at ", away, " degrees the sphere gives ", got, " of a Lambert sphere's phase");
    CAPTURE(away);
    CHECK(std::abs(got - 1.0) < 0.04);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

// ---- Rings (ADR 027) ----
//
// The ring pass draws a body's rings over the scene's picture. The reference is `support::ringedBrightness`, a ringed globe worked out ray by ray on the CPU, and, where there are surfaces
// that are not the globe (quads), the same arithmetic written out in the test.

namespace {

constexpr std::uint32_t ringSide = 160;
constexpr double degreesOf = std::numbers::pi / 180.0;

bool ringsShaderOk(SceneWorld &assets) {
  auto const shader = assets.shaderResources->acquire("shaders/rings.slang");
  if (!shader.isReady()) {
    FAIL_CHECK("the rings shader did not compile: " << shader.error());
    return false;
  }
  return true;
}

/** Saturn's bands (`sol.system.json`'s, from NASA's sheet) in the globe's radius, for a globe of radius 1. */
std::vector<universe::RingBand> saturnBands() {
  constexpr double radius = 58232.0;
  return {{74658.0 / radius, 91975.0 / radius, 0.2, 0.21}, {91975.0 / radius, 117507.0 / radius, 1.45, 0.5}, {117507.0 / radius, 122340.0 / radius, 0.05, 0.3}, {122340.0 / radius, 136780.0 / radius, 0.7, 0.5}};
}

/** A camera `distance` from the origin along `toward`, looking at it with +z up, that sees `halfExtent` either side of it. */
Camera orbitCamera(glm::dvec3 const &toward, double distance, double halfExtent) {
  glm::dvec3 const forward = -glm::normalize(toward);
  glm::dvec3 const right = glm::normalize(glm::cross(forward, glm::dvec3(0.0, 0.0, 1.0)));
  Camera camera;
  camera.position = -forward * distance;
  camera.orientation = glm::quat_cast(glm::dmat3(right, glm::cross(right, forward), -forward));
  camera.verticalFov = static_cast<float>(2.0 * std::atan(halfExtent / distance));
  camera.nearPlane = 1.0f;
  return camera;
}

/** The ray of a place in a square picture, in the camera's frame's axes. */
glm::dvec3 rayOf(Camera const &camera, double pixelX, double pixelY, std::uint32_t across) {
  double const tanHalf = std::tan(static_cast<double>(camera.verticalFov) * 0.5);
  double const ndcX = pixelX / across * 2.0 - 1.0;
  double const ndcY = pixelY / across * 2.0 - 1.0;
  return glm::normalize(camera.orientation * glm::dvec3(ndcX * tanHalf, -ndcY * tanHalf, -1.0));
}

struct RingReferencePicture {
  /** The radiance of each pixel, the mean of `samples` x `samples` rays, and how far apart the brightest and the darkest of them are. */
  std::vector<double> value;
  std::vector<double> spread;
};

RingReferencePicture referenceOfRings(support::RingedGlobe scene, Camera const &camera, double sun, std::uint32_t across, int samples) {
  RingReferencePicture picture;
  for (std::uint32_t y = 0; y < across; ++y) {
    for (std::uint32_t x = 0; x < across; ++x) {
      double sum = 0.0;
      double lowest = 1e30;
      double highest = 0.0;
      for (int j = 0; j < samples; ++j) {
        for (int i = 0; i < samples; ++i) {
          scene.viewer = -rayOf(camera, x + (i + 0.5) / samples, y + (j + 0.5) / samples, across);
          double const value = sun * support::ringedBrightness(scene, camera.position);
          sum += value;
          lowest = std::min(lowest, value);
          highest = std::max(highest, value);
        }
      }
      picture.value.push_back(sum / (samples * samples));
      picture.spread.push_back(highest - lowest);
    }
  }
  return picture;
}

std::vector<double> greensOf(SceneStage const &stage, Shot const &shot, double exposure) {
  std::vector<double> values;
  for (std::uint32_t y = 0; y < stage.pixelHeight; ++y) {
    for (std::uint32_t x = 0; x < stage.pixelWidth; ++x) {
      values.push_back(decodeShown(stage.pixel(shot, x, y).g, exposure));
    }
  }
  return values;
}

/** A dark sky: the frame's sun and ambient light nothing, so that only a draw's own light, or the rings', shows. */
Sun unlit(float ambient = 0.0f) {
  Sun sun;
  sun.direction = {0.0f, 0.0f, 1.0f};
  sun.color = glm::vec3(0.0f);
  sun.ambient = glm::vec3(ambient);
  return sun;
}

rings::RingFrame ringsAt(Camera const &camera, glm::dvec3 const &centre, double radius, glm::dvec3 const &pole, glm::dvec3 const &toStar, float light, std::vector<universe::RingBand> const &bands) {
  rings::RingFrame frame;
  frame.camera = camera;
  frame.offset = centre - camera.position;
  frame.radius = radius;
  frame.pole = pole;
  frame.toStar = toStar;
  frame.light = glm::vec3(light);
  frame.bands = bands;
  return frame;
}

} // namespace

TEST_CASE("a_ringed_globe_is_what_the_reference_makes_ray_by_ray_on_both_faces_of_the_rings_with_both_shadows") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putText("models/sphere.gltf", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "../../Game/Resources/models/sphere.gltf"));
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = ringSide, .height = ringSide});
  stage.useRings(world);
  std::vector<universe::RingBand> const bands = saturnBands();
  glm::dvec3 const pole = glm::normalize(glm::dvec3(0.25, -0.15, 0.95));
  glm::dvec3 const first = glm::normalize(glm::cross(glm::dvec3(0.0, 1.0, 0.0), pole));
  glm::dvec3 const second = glm::cross(pole, first);
  auto const toward = [&](double elevation, double around) {
    return std::cos(elevation * degreesOf) * (std::cos(around * degreesOf) * first + std::sin(around * degreesOf) * second) + std::sin(elevation * degreesOf) * pole;
  };
  constexpr double sunRadiance = 1.5;
  constexpr double globe = 0.5;
  struct View {
    char const *what;
    double viewUp;
    double sunUp;
    double sunAround;
    /** The camera's frame turned in the root's axes, in which the rings are given. */
    bool turned;
    /** The globe's radius: everything is this much larger, and the picture the same. */
    double size;
  };
  for (View const &view : {View{"the lit face", 25.0, 20.0, 40.0, false, 1.0}, View{"the unlit face", 20.0, -25.0, 30.0, false, 1.0}, View{"a low sun and long shadows", 35.0, 8.0, 75.0, false, 1.0},
                           View{"from under the plane", -30.0, -18.0, -50.0, false, 1.0}, View{"in a frame turned in the root", 25.0, 20.0, 40.0, true, 1.0},
                           View{"a globe seven and a half times the size", 35.0, 8.0, 75.0, false, 7.5}}) {
    CAPTURE(std::string(view.what));
    Camera const camera = orbitCamera(toward(view.viewUp, 0.0), 60.0, 2.6);
    glm::dvec3 const sun = toward(view.sunUp, view.sunAround);
    glm::dquat const frameToRoot = view.turned ? glm::angleAxis(1.1, glm::normalize(glm::dvec3(0.2, 0.9, 0.4))) : glm::dquat(1.0, 0.0, 0.0, 0.0);
    Camera drawnBy = camera;
    drawnBy.position *= view.size;
    std::vector<universe::RingBand> sized = bands;
    for (universe::RingBand &band : sized) {
      band.inner *= view.size;
      band.outer *= view.size;
    }
    rings::RingFrame system = ringsAt(drawnBy, glm::dvec3(0.0), view.size, frameToRoot * pole, frameToRoot * sun, static_cast<float>(sunRadiance), sized);
    system.frameToRoot = frameToRoot;
    system.offset = frameToRoot * system.offset;
    stage.ringFrames = {system};
    scene::DrawLight own;
    own.toStar = glm::vec3(sun);
    own.sunColor = glm::vec3(static_cast<float>(sunRadiance));
    own.ambient = 0.0f;
    Shot const shot = stage.settle(drawnBy, {{"models/sphere.gltf", Placement{0, glm::dvec3(0.0), glm::dquat(1.0, 0.0, 0.0, 0.0), 2.0 * view.size}, glm::vec4(glm::vec3(static_cast<float>(globe)), 1.0f), own}},
                                   unlit());
    REQUIRE(stage.ringStats.drawn == 1);
    std::vector<double> const got = greensOf(stage, shot, 1.0);

    support::RingedGlobe scene;
    scene.bands = bands;
    scene.pole = pole;
    scene.sun = sun;
    scene.globeReflectance = globe;
    RingReferencePicture const expected = referenceOfRings(scene, camera, sunRadiance, ringSide, 4);
    scene.shadows = false;
    RingReferencePicture const shadowless = referenceOfRings(scene, camera, sunRadiance, ringSide, 4);
    double gotSum = 0.0;
    double expectedSum = 0.0;
    int flat = 0;
    int off = 0;
    int shadowed = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
      gotSum += got[i];
      expectedSum += expected.value[i];
      if (expected.spread[i] > 0.04) {
        continue;
      }
      ++flat;
      double const tolerance = 0.015 + 0.02 * expected.value[i];
      off += std::abs(got[i] - expected.value[i]) > tolerance ? 1 : 0;
      shadowed += shadowless.spread[i] <= 0.04 && std::abs(shadowless.value[i] - expected.value[i]) > 3.0 * tolerance ? 1 : 0;
    }
    MESSAGE(std::string(view.what), ": light ", gotSum / expectedSum, " of the reference's, ", off, " of ", flat, " even pixels off, ", shadowed, " even pixels that a shadow decides");
    CHECK(std::abs(gotSum / expectedSum - 1.0) < 0.015);
    CHECK(flat > 20000);
    CHECK(off * 200 < flat);
    // The view has shadows in it that the picture would miss by far more than the tolerance.
    CHECK(shadowed > 150);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_ring_narrower_than_a_pixel_keeps_its_light_and_leaves_no_pixel_it_crosses_dark_and_rings_seen_edge_on_keep_theirs") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putText("models/sphere.gltf", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "../../Game/Resources/models/sphere.gltf"));
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = ringSide, .height = ringSide});
  stage.useRings(world);
  // A ring a third of a pixel wide, seen from high over its plane (no globe drawn: the picture is the ring alone).
  std::vector<universe::RingBand> const narrow = {{1.8, 1.81, 3.0, 1.0}};
  glm::dvec3 const pole(0.0, 0.0, 1.0);
  glm::dvec3 const high = glm::normalize(glm::dvec3(0.2, 0.1, 1.0));
  Camera const camera = orbitCamera(high, 60.0, 2.5);
  stage.ringFrames = {ringsAt(camera, glm::dvec3(0.0), 1.0, pole, high, 3.0f, narrow)};
  Shot const shot = stage.settle(camera, {}, unlit(), 4.0f);
  std::vector<double> const got = greensOf(stage, shot, 4.0);
  support::RingedGlobe scene;
  scene.bands = narrow;
  scene.pole = pole;
  scene.sun = high;
  RingReferencePicture const expected = referenceOfRings(scene, camera, 3.0, ringSide, 12);
  double gotSum = 0.0;
  double expectedSum = 0.0;
  double peak = 0.0;
  for (double const value : expected.value) {
    peak = std::max(peak, value);
  }
  int crossed = 0;
  int dark = 0;
  for (std::size_t i = 0; i < got.size(); ++i) {
    gotSum += got[i];
    expectedSum += expected.value[i];
    if (expected.value[i] > 0.5 * peak) {
      ++crossed;
      dark += got[i] < 0.25 * expected.value[i] ? 1 : 0;
    }
  }
  MESSAGE("a narrow ring: light ", gotSum / expectedSum, " of the reference's, ", dark, " of the ", crossed, " pixels it mostly crosses dark");
  CHECK(std::abs(gotSum / expectedSum - 1.0) < 0.04);
  CHECK(crossed > 100);
  CHECK(dark == 0);
  // Saturn's rings three degrees from edge on: bands far thinner on the screen than a pixel. The globe is drawn black, to hide the far side of the rings as the reference's does.
  std::vector<universe::RingBand> const bands = saturnBands();
  glm::dvec3 const low = glm::normalize(glm::dvec3(1.0, 0.0, std::tan(3.0 * degreesOf)));
  glm::dvec3 const sun = glm::normalize(glm::dvec3(0.6, 0.5, 0.4));
  Camera const grazing = orbitCamera(low, 60.0, 2.6);
  stage.ringFrames = {ringsAt(grazing, glm::dvec3(0.0), 1.0, pole, sun, 3.0f, bands)};
  Shot const edge = stage.settle(grazing, {{"models/sphere.gltf", Placement{0, glm::dvec3(0.0), glm::dquat(1.0, 0.0, 0.0, 0.0), 2.0}, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)}}, unlit(), 2.0f);
  std::vector<double> const edgeGot = greensOf(stage, edge, 2.0);
  scene.bands = bands;
  scene.sun = sun;
  RingReferencePicture const edgeExpected = referenceOfRings(scene, grazing, 3.0, ringSide, 12);
  double edgeSum = 0.0;
  double edgeReference = 0.0;
  for (std::size_t i = 0; i < edgeGot.size(); ++i) {
    edgeSum += edgeGot[i];
    edgeReference += edgeExpected.value[i];
  }
  MESSAGE("rings near edge on: light ", edgeSum / edgeReference, " of the reference's");
  CHECK(std::abs(edgeSum / edgeReference - 1.0) < 0.04);
  // A narrow ring five degrees from edge on, whose front and back are far thinner on the screen than a pixel: each pixel is near the reference's, not only their sum. Once with the camera level
  // and once rolled, so that the plane slants across each of the picture's two directions.
  std::vector<universe::RingBand> const thread = {{1.8, 1.9, 3.0, 1.0}};
  glm::dvec3 const flat = glm::normalize(glm::dvec3(1.0, 0.0, std::tan(5.0 * degreesOf)));
  scene.bands = thread;
  for (double const roll : {0.0, 60.0}) {
    CAPTURE(roll);
    Camera aslant = orbitCamera(flat, 60.0, 2.5);
    aslant.orientation = glm::angleAxis(roll * degreesOf, flat) * aslant.orientation;
    stage.ringFrames = {ringsAt(aslant, glm::dvec3(0.0), 1.0, pole, sun, 3.0f, thread)};
    Shot const threaded = stage.settle(aslant, {{"models/sphere.gltf", Placement{0, glm::dvec3(0.0), glm::dquat(1.0, 0.0, 0.0, 0.0), 2.0}, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)}}, unlit(), 2.0f);
    std::vector<double> const threadGot = greensOf(stage, threaded, 2.0);
    RingReferencePicture const threadExpected = referenceOfRings(scene, aslant, 3.0, ringSide, 16);
    double threadSum = 0.0;
    double threadReference = 0.0;
    double threadApart = 0.0;
    for (std::size_t i = 0; i < threadGot.size(); ++i) {
      threadSum += threadGot[i];
      threadReference += threadExpected.value[i];
      threadApart += std::abs(threadGot[i] - threadExpected.value[i]);
    }
    MESSAGE("a thread of a ring five degrees from edge on, rolled ", roll, ": light ", threadSum / threadReference, " of the reference's, the pixels apart by ", threadApart / threadReference,
            " of it");
    CHECK(std::abs(threadSum / threadReference - 1.0) < 0.05);
    CHECK(threadApart / threadReference < 0.2);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("rings_stand_in_front_of_what_is_behind_them_let_it_through_by_their_depth_and_throw_their_shadow_on_what_the_sun_reaches_through_them") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = ringSide, .height = ringSide});
  stage.useRings(world);
  Camera camera;
  camera.position = {0.0, 0.0, 12.0};
  camera.verticalFov = glm::radians(45.0f);
  camera.nearPlane = 0.1f;
  std::vector<universe::RingBand> const bands = {{2.0, 4.0, 0.8, 0.5}};
  glm::dvec3 const pole(0.0, 0.0, 1.0);
  // A large quad 3 behind the ring plane and a small one 3 in front of it, lit by the ambient light alone: each shows 0.5.
  std::vector<Item> items = {{"models/white.gltf", Placement{0, glm::dvec3(0.0, 0.0, -3.0), glm::dquat(1.0, 0.0, 0.0, 0.0), 12.0}},
                             {"models/white.gltf", Placement{0, glm::dvec3(1.4, 0.0, 3.0), glm::dquat(1.0, 0.0, 0.0, 0.0), 0.5}}};
  constexpr double light = 2.0;
  constexpr double surfaceShows = 0.5;
  int litRing = 0;
  int darkRing = 0;
  int shadedBack = 0;
  int shadedFront = 0;
  int frontOverRing = 0;
  int behindTheBody = 0;
  struct Setting {
    glm::dvec3 way;
    /** The height of the large quad, under the plane. */
    double behind;
  };
  for (Setting const &setting : {Setting{{0.98, 0.0, 0.199}, -3.0}, Setting{{0.6, 0.0, 0.8}, -3.0}, Setting{{0.6, 0.0, -0.8}, -3.0}, Setting{{0.98, 0.0, 0.199}, -1.1}}) {
    glm::dvec3 const sun = glm::normalize(setting.way);
    CAPTURE(sun.x);
    CAPTURE(sun.z);
    CAPTURE(setting.behind);
    items.front().placement.position.z = setting.behind;
    stage.ringFrames = {ringsAt(camera, glm::dvec3(0.0), 1.0, pole, sun, static_cast<float>(light), bands)};
    Shot const shot = stage.settle(camera, items, unlit(static_cast<float>(surfaceShows)));
    std::vector<double> const got = greensOf(stage, shot, 1.0);
    int checked = 0;
    int off = 0;
    double worst = 0.0;
    for (std::uint32_t y = 0; y < ringSide; ++y) {
      for (std::uint32_t x = 0; x < ringSide; ++x) {
        glm::dvec3 const ray = rayOf(camera, x + 0.5, y + 0.5, ringSide);
        // Which surface the pixel shows: the small quad in front, else the large one behind. A pixel near an edge of anything is left out.
        glm::dvec3 const atFront = camera.position + ray * ((3.0 - 12.0) / ray.z);
        double const intoFront = std::min(0.5 - std::abs(atFront.x - 1.4), 0.5 - std::abs(atFront.y));
        if (std::abs(intoFront) < 0.1) {
          continue;
        }
        bool const front = intoFront > 0.0;
        glm::dvec3 const surface = front ? atFront : camera.position + ray * ((setting.behind - 12.0) / ray.z);
        double shows = surfaceShows;
        bool shaded = false;
        double const toPlane = -surface.z / sun.z;
        if (toPlane > 0.0) {
          double const along = glm::dot(surface, sun);
          double const miss = glm::dot(surface, surface) - along * along;
          if (along < 0.0 && std::abs(miss - 1.0) < 0.3) {
            continue;
          }
          double const radius = glm::length(surface + toPlane * sun);
          if (std::abs(radius - 2.0) < 0.3 || std::abs(radius - 4.0) < 0.3) {
            continue;
          }
          if (radius > 2.0 && radius < 4.0) {
            // A surface the body hides from the star is left as it was: the rings' shadow is on what the star would otherwise reach.
            if (along < 0.0 && miss < 1.0) {
              ++behindTheBody;
            } else {
              shows *= std::exp(-0.8 / std::abs(sun.z));
              shaded = true;
            }
          }
        }
        double expected = shows;
        glm::dvec3 const onPlane = camera.position + ray * (-12.0 / ray.z);
        double const radius = glm::length(onPlane);
        if (std::abs(radius - 2.0) < 0.12 || std::abs(radius - 4.0) < 0.12) {
          continue;
        }
        bool const band = radius > 2.0 && radius < 4.0;
        bool lit = false;
        bool inBodyShadow = false;
        if (band && !front) {
          double const mu = std::abs(ray.z);
          double own = light * stars::ringReflectance(0.5, 0.8, mu, std::abs(sun.z), sun.z > 0.0);
          double const along = glm::dot(onPlane, sun);
          double const miss = radius * radius - along * along;
          if (along < 0.0 && std::abs(miss - 1.0) < 0.2) {
            continue;
          }
          inBodyShadow = along < 0.0 && miss < 1.0;
          if (inBodyShadow) {
            own = 0.0;
          }
          lit = !inBodyShadow;
          expected = own + std::exp(-0.8 / mu) * shows;
        }
        std::size_t const i = y * ringSide + x;
        ++checked;
        double const error = std::abs(got[i] - expected) - (0.012 + 0.02 * expected);
        off += error > 0.0 ? 1 : 0;
        worst = std::max(worst, std::abs(got[i] - expected));
        litRing += lit ? 1 : 0;
        darkRing += inBodyShadow ? 1 : 0;
        shadedBack += shaded && !front ? 1 : 0;
        shadedFront += shaded && front ? 1 : 0;
        frontOverRing += front && band ? 1 : 0;
      }
    }
    MESSAGE("sun ", sun.x, " ", sun.z, ": ", off, " of ", checked, " pixels off, the worst by ", worst);
    CHECK(checked > 12000);
    CHECK(off == 0);
  }
  // Every case the pass has was in one picture or another.
  CHECK(litRing > 2000);
  CHECK(darkRing > 100);
  CHECK(shadedBack > 500);
  CHECK(shadedFront > 50);
  CHECK(frontOverRing > 50);
  CHECK(behindTheBody > 50);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_ring_looked_along_with_a_wide_lens_is_drawn_ahead_only_and_by_each_rays_own_slant") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = ringSide, .height = ringSide});
  stage.useRings(world);
  // A camera among the rings, just over their plane, looking along it with a lens of 100 degrees: the upper half looks away from the plane, and the corners' rays are twice a unit long.
  Camera camera;
  camera.position = {-4.5, 0.0, 0.45};
  camera.orientation = glm::quat_cast(glm::dmat3(glm::dvec3(0.0, -1.0, 0.0), glm::dvec3(0.0, 0.0, 1.0), glm::dvec3(-1.0, 0.0, 0.0)));
  camera.verticalFov = glm::radians(100.0f);
  camera.nearPlane = 0.05f;
  std::vector<universe::RingBand> const bands = {{1.5, 6.0, 0.8, 0.5}};
  glm::dvec3 const pole(0.0, 0.0, 1.0);
  glm::dvec3 const sun = glm::normalize(glm::dvec3(0.3, 0.5, 0.6));
  constexpr double light = 2.0;
  stage.ringFrames = {ringsAt(camera, glm::dvec3(0.0), 1.0, pole, sun, static_cast<float>(light), bands)};
  Shot const shot = stage.settle(camera, {}, unlit());
  std::vector<double> const got = greensOf(stage, shot, 1.0);
  auto const radiusAt = [&](double x, double y) {
    glm::dvec3 const ray = rayOf(camera, x, y, ringSide);
    return ray.z < -1e-6 ? glm::length(camera.position - ray * (camera.position.z / ray.z)) : 1e30;
  };
  int away = 0;
  int lit = 0;
  int off = 0;
  int farFromTheMiddle = 0;
  for (std::uint32_t y = 0; y < ringSide; ++y) {
    for (std::uint32_t x = 0; x < ringSide; ++x) {
      glm::dvec3 const ray = rayOf(camera, x + 0.5, y + 0.5, ringSide);
      std::size_t const i = y * ringSide + x;
      if (ray.z > 0.02) {
        ++away;
        off += got[i] != 0.0 ? 1 : 0;
        continue;
      }
      if (ray.z > -0.02) {
        continue;
      }
      double const radius = radiusAt(x + 0.5, y + 0.5);
      bool const band = radius > 1.5 && radius < 6.0;
      bool edge = false;
      for (double const corner : {radiusAt(x - 0.5, y - 0.5), radiusAt(x + 1.5, y - 0.5), radiusAt(x - 0.5, y + 1.5), radiusAt(x + 1.5, y + 1.5)}) {
        edge = edge || (corner > 1.5 && corner < 6.0) != band;
      }
      glm::dvec3 const hit = camera.position - ray * (camera.position.z / ray.z);
      double const along = glm::dot(hit, sun);
      double const miss = radius * radius - along * along;
      if (edge || (along < 0.0 && std::abs(miss - 1.0) < 0.2)) {
        continue;
      }
      double const expected = band && !(along < 0.0 && miss < 1.0) ? light * stars::ringReflectance(0.5, 0.8, -ray.z, sun.z, true) : 0.0;
      off += std::abs(got[i] - expected) > 0.012 + 0.02 * expected ? 1 : 0;
      lit += expected > 0.0 ? 1 : 0;
      farFromTheMiddle += expected > 0.0 && std::abs(ray.y) > 0.5 ? 1 : 0;
    }
  }
  MESSAGE("a wide lens: ", off, " pixels off; ", away, " look away from the plane, ", lit, " on the ring, ", farFromTheMiddle, " of those well to a side");
  CHECK(off == 0);
  CHECK(away > 10000);
  CHECK(lit > 4000);
  CHECK(farFromTheMiddle > 500);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_shadow_of_a_narrow_ring_is_spread_over_the_pixels_of_a_surface_that_it_slants_across") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = ringSide, .height = ringSide});
  stage.useRings(world);
  // A surface 5 under a narrow ring along a sun 8 degrees over the plane, facing the sun, seen from 10 further along the same line: a pixel of it spans seven times its width on the plane.
  glm::dvec3 const sun(std::cos(8.0 * degreesOf), 0.0, std::sin(8.0 * degreesOf));
  glm::dvec3 const onSurface = glm::dvec3(20.05, 0.0, 0.0) - 5.0 * sun;
  glm::dvec3 const right(0.0, -1.0, 0.0);
  Camera camera;
  camera.position = onSurface - 10.0 * sun;
  camera.orientation = glm::quat_cast(glm::dmat3(right, glm::cross(right, sun), -sun));
  camera.verticalFov = glm::radians(45.0f);
  camera.nearPlane = 0.1f;
  glm::dvec3 const facing = -sun;
  glm::dquat const turn = glm::angleAxis(std::acos(facing.z), glm::normalize(glm::cross(glm::dvec3(0.0, 0.0, 1.0), facing)));
  std::vector<universe::RingBand> const bands = {{20.0, 20.1, 4.0, 0.5}};
  std::vector<Item> const surface = {{"models/white.gltf", Placement{0, onSurface, turn, 6.0}}};
  stage.settle(camera, surface, unlit(0.5f));
  // The surface as it is with no ring: the shadow is measured against this, byte for byte.
  std::vector<double> const without = greensOf(stage, stage.settle(camera, surface, unlit(0.5f)), 1.0);
  stage.ringFrames = {ringsAt(camera, glm::dvec3(0.0), 1.0, glm::dvec3(0.0, 0.0, 1.0), sun, 0.0f, bands)};
  Shot const shot = stage.settle(camera, surface, unlit(0.5f));
  std::vector<double> const got = greensOf(stage, shot, 1.0);
  double const through = std::exp(-4.0 / sun.z);
  double apart = 0.0;
  double lost = 0.0;
  double lostByTheShader = 0.0;
  constexpr int samples = 12;
  for (std::uint32_t y = 0; y < ringSide; ++y) {
    for (std::uint32_t x = 0; x < ringSide; ++x) {
      double sum = 0.0;
      for (int j = 0; j < samples; ++j) {
        for (int i = 0; i < samples; ++i) {
          glm::dvec3 const ray = rayOf(camera, x + (i + 0.5) / samples, y + (j + 0.5) / samples, ringSide);
          glm::dvec3 const p = camera.position + ray * (10.0 / glm::dot(ray, sun));
          double const radius = glm::length(p - sun * (p.z / sun.z));
          sum += radius > 20.0 && radius < 20.1 ? 0.5 * through : 0.5;
        }
      }
      // The share of the surface's light that is gone, by the reference's samples and in the picture.
      std::size_t const at = y * ringSide + x;
      double const expected = 1.0 - sum / (samples * samples) / 0.5;
      double const gone = 1.0 - got[at] / without[at];
      apart += std::abs(gone - expected);
      lost += expected;
      lostByTheShader += gone;
    }
  }
  MESSAGE("a narrow ring's shadow: ", lostByTheShader / lost, " of the light lost, the pixels apart by ", apart / lost, " of it");
  CHECK(without[ringSide * ringSide / 2] > 0.45);
  CHECK(lost > 20.0);
  CHECK(std::abs(lostByTheShader / lost - 1.0) < 0.05);
  CHECK(apart / lost < 0.35);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ringed_bodies_are_drawn_in_the_order_given_each_over_the_ones_before_and_no_more_than_four") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = ringSide, .height = ringSide});
  stage.useRings(world);
  Camera camera;
  camera.position = {0.0, 0.0, 12.0};
  camera.verticalFov = glm::radians(45.0f);
  camera.nearPlane = 0.1f;
  glm::dvec3 const pole(0.0, 0.0, 1.0);
  std::vector<universe::RingBand> const farBands = {{1.0, 8.0, 1.5, 0.2}};
  std::vector<universe::RingBand> const nearBands = {{0.8, 8.0, 0.3, 0.9}};
  rings::RingFrame const behind = ringsAt(camera, glm::dvec3(0.0, 0.0, -3.0), 0.4, pole, pole, 2.0f, farBands);
  rings::RingFrame const before = ringsAt(camera, glm::dvec3(0.0), 0.4, pole, pole, 2.0f, nearBands);
  std::uint32_t const x = ringSide / 2 + 24;
  std::uint32_t const y = ringSide / 2;
  double const mu = std::abs(rayOf(camera, x + 0.5, y + 0.5, ringSide).z);
  auto const own = [&](double albedo, double depth) { return 2.0 * stars::ringReflectance(albedo, depth, mu, 1.0, true); };
  double const farLight = own(0.2, 1.5);
  double const nearLight = own(0.9, 0.3);
  stage.ringFrames = {behind, before};
  Shot const shot = stage.settle(camera, {}, unlit());
  CHECK(stage.ringStats.drawn == 2);
  double const both = decodeShown(stage.pixel(shot, x, y).g, 1.0);
  // (A step of the picture's byte is about 0.028 of radiance at 1.1.)
  CHECK(std::abs(both - (nearLight + std::exp(-0.3 / mu) * farLight)) < 0.018);
  // The other way round is another picture: the order is the caller's.
  CHECK(std::abs(both - (farLight + std::exp(-1.5 / mu) * nearLight)) > 0.1);
  stage.ringFrames = {behind, behind, behind, behind, before};
  Shot const many = stage.settle(camera, {}, unlit());
  CHECK(stage.ringStats.drawn == 4);
  double const through = std::exp(-1.5 / mu);
  CHECK(std::abs(decodeShown(stage.pixel(many, x, y).g, 1.0) - farLight * (1.0 + through * (1.0 + through * (1.0 + through)))) < 0.012);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_ring_pass_adds_nothing_until_its_pipeline_is_built_or_with_no_rings_leaves_other_pixels_to_the_bit_and_holds_to_the_half_float") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(ringsShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = 64, .height = 64});
  Camera camera;
  camera.position = {0.0, 0.0, 12.0};
  camera.verticalFov = glm::radians(45.0f);
  camera.nearPlane = 0.1f;
  glm::dvec3 const pole(0.0, 0.0, 1.0);
  std::vector<universe::RingBand> const bands = {{2.0, 4.0, 0.8, 0.5}};
  std::vector<Item> const items = {{"models/white.gltf", Placement{0, glm::dvec3(0.0, 0.0, -3.0), glm::dquat(1.0, 0.0, 0.0, 0.0), 3.0}}};
  Shot const plain = stage.settle(camera, items, unlit(0.5f));
  stage.useRings(world);
  stage.ringFrames = {ringsAt(camera, glm::dvec3(0.0), 1.0, pole, pole, 2.0f, bands)};
  Shot const first = stage.shoot(camera, items, unlit(0.5f));
  CHECK(!stage.ringStats.pipelineReady);
  CHECK(stage.ringStats.drawn == 0);
  CHECK(first.pixels == plain.pixels);
  Shot const ringed = stage.settle(camera, items, unlit(0.5f));
  CHECK(stage.ringStats.pipelineReady);
  CHECK(stage.ringStats.drawn == 1);
  CHECK(ringed.pixels != plain.pixels);
  stage.ringFrames.clear();
  Shot const none = stage.settle(camera, items, unlit(0.5f));
  CHECK(stage.ringStats.pipelineReady);
  CHECK(stage.ringStats.drawn == 0);
  CHECK(none.pixels == plain.pixels);
  // A ringed body far to the side: its pass runs and no pixel's ray or sun ray meets a band.
  stage.ringFrames = {ringsAt(camera, glm::dvec3(5000.0, 0.0, 0.0), 1.0, pole, pole, 2.0f, bands)};
  Shot const aside = stage.settle(camera, items, unlit(0.5f));
  CHECK(stage.ringStats.drawn == 1);
  CHECK(aside.pixels == plain.pixels);
  // A light far over what a half float holds adds the most the shader lets through and nothing overflows into the picture.
  stage.ringFrames = {ringsAt(camera, glm::dvec3(0.0), 1.0, pole, pole, 1.0e8f, bands)};
  double const exposure = 1.0 / static_cast<double>(scene::maxSceneRadiance);
  Shot const bright = stage.settle(camera, items, unlit(0.5f), static_cast<float>(exposure));
  Pixel const onRing = stage.pixel(bright, 32 + 14, 32);
  CHECK(relative(decodeShown(onRing.g, exposure), scene::maxSceneRadiance) < 0.03);
  CHECK(onRing.r == onRing.g);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_rings_shader_reads_the_structure_the_c_plus_plus_side_writes_in_the_same_order") {
  std::string const source = readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/rings.slang");
  REQUIRE(!source.empty());
  std::size_t const start = source.find("struct RingConstants {");
  REQUIRE(start != std::string::npos);
  std::string const body = source.substr(start, source.find("};", start) - start);
  std::size_t at = 0;
  for (std::string const member : {"float4 rayX;", "float4 rayY;", "float4 rayZ;", "float4 camera;", "float4 normal;", "float4 sun;", "float4 light;", "float4 pixel;", "float4 bands[16];"}) {
    std::size_t const found = body.find(member, at);
    REQUIRE_MESSAGE(found != std::string::npos, "the shader's RingConstants lacks `" << member << "` after the one before it");
    at = found;
  }
  CHECK(rings::maxBands == 16);
  CHECK(source.find("uint64_t constants;") < source.find("uint scene;"));
  CHECK(source.find("uint scene;") < source.find("uint depth;"));
  CHECK(source.find("static const float maxRadiance = 60000.0;") != std::string::npos);
  CHECK(scene::maxSceneRadiance == 60000.0f);
}

// ---- Eclipses (Docs/adr/028-eclipses.md): the scene's and the atmosphere's shaders against `stars::visibleFraction` ----

namespace {

/** Spheres in the world's axes, which are the camera's frame's in these tests (the camera is in the root frame and not turned). */
struct Spheres {
  stars::Ball star;
  std::vector<stars::Ball> occluders;
};

scene::EclipseSpheres sphereBlock(Spheres const &spheres, glm::dvec3 const &camera) {
  scene::EclipseSpheres block;
  block.star = glm::vec4(glm::vec3(spheres.star.centre - camera), static_cast<float>(spheres.star.radius));
  for (std::size_t i = 0; i < spheres.occluders.size(); ++i) {
    block.occluders[i] = glm::vec4(glm::vec3(spheres.occluders[i].centre - camera), static_cast<float>(spheres.occluders[i].radius));
  }
  return block;
}

/** A sphere of angular radius `angle` at `distance` from the origin, `toward` (a unit vector). */
stars::Ball sphereAt(glm::dvec3 const &toward, double distance, double angle) { return {toward * distance, distance * std::sin(angle)}; }

glm::dvec3 turnedFromZ(double alongX, double alongY) { return glm::normalize(glm::dvec3(std::tan(alongX), std::tan(alongY), 1.0)); }

std::vector<stars::Ball> named(Spheres const &spheres, std::uint32_t mask) {
  std::vector<stars::Ball> list;
  for (std::size_t i = 0; i < spheres.occluders.size(); ++i) {
    if ((mask & (1u << i)) != 0) {
      list.push_back(spheres.occluders[i]);
    }
  }
  return list;
}

struct Shadowed {
  /** The pixels of the quad compared, and those whose byte is more than 2 from the model's. */
  std::uint32_t compared = 0;
  std::uint32_t off = 0;
  /** The least and the most visible by the model among them. */
  double least = 1.0;
  double most = 0.0;
  double worst = 0.0;
};

/**
 * A white quad of side `2 halfSide` at the origin facing +z, seen from `(0, 0, 2 halfSide)` with a 90 degree field (it covers the middle half of the picture), lit straight on with a sun of 1 and
 * an ambient of `ambient`: each pixel of it is to show `ambient + visible`, the model's from the point it sees.
 */
Shadowed shadowQuad(SceneStage &stage, double halfSide, Spheres const &spheres, std::uint32_t mask, float ambient) {
  Camera camera = frontCamera();
  camera.position = {0.0, 0.0, 2.0 * halfSide};
  Sun sun = straightOn();
  sun.ambient = glm::vec3(ambient);
  sun.eclipse = sphereBlock(spheres, camera.position);
  Item item{"models/white.gltf", {}, glm::vec4(1.0f)};
  item.placement.scale = halfSide;
  item.light.occluders = mask;
  Shot const shot = stage.settle(camera, {item}, sun);
  REQUIRE(shot.stats.drawn == 1);
  std::vector<stars::Ball> const list = named(spheres, mask);
  Shadowed result;
  for (std::uint32_t y = 0; y < stage.pixelHeight; ++y) {
    for (std::uint32_t x = 0; x < stage.pixelWidth; ++x) {
      glm::dvec3 const direction = viewOf(camera, x, y, stage.pixelWidth, stage.pixelHeight);
      glm::dvec3 const point = camera.position + direction * (-camera.position.z / direction.z);
      if (std::max(std::abs(point.x), std::abs(point.y)) > 0.97 * halfSide) {
        continue;
      }
      double const visible = stars::visibleFraction(point, spheres.star, list);
      double const expected = static_cast<double>(ambient) + visible;
      Pixel const got = stage.pixel(shot, x, y);
      ++result.compared;
      result.least = std::min(result.least, visible);
      result.most = std::max(result.most, visible);
      result.off += near(got, shownColor(expected, expected, expected), 2) ? 0u : 1u;
      result.worst = std::max(result.worst, std::abs(decodeShown(got.g, 1.0) - expected));
    }
  }
  return result;
}

} // namespace

TEST_CASE("a_quad_behind_spheres_shows_from_each_of_its_points_what_the_model_says_is_visible_of_the_star") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets, StageOptions{.width = 64, .height = 64});
  // A star of 0.02 radians a thousand away, and spheres a hundred away: across the quad of side 2 the angle to them turns by 0.02 radians.
  stars::Ball const star = sphereAt({0.0, 0.0, 1.0}, 1000.0, 0.02);
  Spheres const wider{star, {sphereAt(turnedFromZ(0.004, 0.0025), 100.0, 0.025)}};
  Spheres const narrower{star, {sphereAt(turnedFromZ(-0.004, 0.001), 100.0, 0.012)}};
  // A sphere sixty times the star's angle, its edge through the middle of the quad.
  Spheres const edge{star, {sphereAt({std::sin(1.2), 0.0, std::cos(1.2)}, 100.0, 1.2)}};
  Spheres const two{star, {sphereAt(turnedFromZ(0.012, 0.0), 100.0, 0.018), sphereAt(turnedFromZ(-0.012, 0.004), 80.0, 0.018)}};
  struct Case {
    char const *name;
    Spheres spheres;
    std::uint32_t mask;
    float ambient;
    double least;
    double most;
  };
  Case const cases[] = {
      {"a wider sphere: an umbra and a penumbra, and the ambient light under them", wider, 1, 0.2f, 0.0, 0.33},
      {"a narrower sphere: a ring of the star left", narrower, 1, 0.0f, 0.64, 0.76},
      {"a straight edge", edge, 1, 0.0f, 0.0, 1.0},
      {"two spheres", two, 3, 0.1f, 0.13, 0.4},
  };
  for (Case const &c : cases) {
    CAPTURE(c.name);
    Shadowed const seen = shadowQuad(stage, 1.0, c.spheres, c.mask, c.ambient);
    MESSAGE(c.name, ": ", seen.compared, " pixels, ", seen.off, " off, visible from ", seen.least, " to ", seen.most, ", worst ", seen.worst);
    CHECK(seen.compared > 900);
    CHECK(seen.off == 0);
    CHECK(seen.worst < 0.03);
    CHECK(seen.least <= c.least + 0.05);
    CHECK(seen.most >= c.most - 0.05);
  }

  // The mask says which spheres apply: with none the quad is lit whole, with the second alone it takes the second's shadow, whatever else the frame lists.
  Spheres const both{star, {wider.occluders[0], narrower.occluders[0]}};
  Shadowed const none = shadowQuad(stage, 1.0, both, 0, 0.0f);
  CHECK(none.off == 0);
  CHECK(none.least == 1.0);
  Shadowed const second = shadowQuad(stage, 1.0, both, 2, 0.0f);
  CHECK(second.off == 0);
  CHECK(second.least > 0.5);
  CHECK(second.least < 0.8);
  // A sphere behind the star takes nothing, though it is wide enough to hide it from every point.
  Spheres const beyond{star, {sphereAt({0.0, 0.0, 1.0}, 3000.0, 0.1)}};
  Shadowed const unshadowed = shadowQuad(stage, 1.0, beyond, 1, 0.0f);
  CHECK(unshadowed.off == 0);
  CHECK(unshadowed.least == 1.0);

  // Each of the eight places of the frame's list is read by its own bit.
  for (std::size_t slot = 0; slot < scene::maxOccluders; ++slot) {
    CAPTURE(slot);
    Spheres listed{star, {}};
    listed.occluders.assign(scene::maxOccluders, sphereAt({1.0, 0.0, 0.0}, 100.0, 0.01));
    listed.occluders[slot] = narrower.occluders[0];
    Shadowed const one = shadowQuad(stage, 1.0, listed, 1u << slot, 0.0f);
    CHECK(one.off == 0);
    CHECK(one.least < 0.8);
  }

  // Each draw has its own mask.
  Camera const camera = frontCamera();
  Sun sun = straightOn();
  sun.eclipse = sphereBlock(Spheres{star, {sphereAt({0.0, 0.0, 1.0}, 100.0, 0.05)}}, camera.position);
  Item left{"models/white.gltf", {}, glm::vec4(0.5f, 0.5f, 0.5f, 1.0f)};
  left.placement.scale = 0.4;
  left.placement.position = {-0.6, 0.0, 0.0};
  Item right = left;
  right.placement.position = {0.6, 0.0, 0.0};
  right.light.occluders = 1;
  Shot const pair = stage.settle(camera, {left, right}, sun);
  REQUIRE(pair.stats.drawn == 2);
  CHECK(near(stage.pixel(pair, 22, 32), shownColor(0.5, 0.5, 0.5), 2));
  CHECK(near(stage.pixel(pair, 42, 32), shownColor(0.0, 0.0, 0.0), 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_moons_shadow_on_a_ground_of_planet_size_is_the_models_in_single_precision") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.putQuad("white", "[1,1,1,1]");
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  SceneStage stage(world, assets, StageOptions{.width = 96, .height = 96});
  // A ground 8,000 km across facing the Sun, 1 AU away; the Moon at perigee and at apogee over a point 1,200 km east of its middle.
  stars::Ball const sun{{0.0, 0.0, 1.495978707e11}, 6.957e8};
  struct Case {
    char const *name;
    double distance;
    double least;
  };
  for (Case const c : {Case{"the Moon at perigee", 3.633e8, 0.05}, Case{"the Moon at apogee", 4.055e8, 0.2}}) {
    CAPTURE(c.name);
    Spheres const spheres{sun, {{{1.2e6, -0.7e6, c.distance}, 1.7374e6}}};
    Shadowed const seen = shadowQuad(stage, 4.0e6, spheres, 1, 0.0f);
    MESSAGE(c.name, ": ", seen.compared, " pixels, ", seen.off, " off, visible from ", seen.least, " to ", seen.most, ", worst ", seen.worst);
    CHECK(seen.compared > 2000);
    CHECK(seen.off == 0);
    CHECK(seen.worst < 0.02);
    CHECK(seen.least < c.least + 0.1);
    CHECK(seen.most == 1.0);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

namespace {

/** The sky of `view` with the spheres `spheres` (the star first among the camera-relative world: positions from the observer, the reference's axes being the camera's frame's) over it. */
struct EclipsedSky {
  double worst = 0.0;
  double peak = 0.0;
  /** The brightest expected channel with no sphere, over the same pixels. */
  double open = 0.0;
};

EclipsedSky compareEclipsedSky(SceneStage &stage, AirView const &view, Spheres const &spheres, std::vector<SkyPixel> const &pixels) {
  atmosphere::Shell const shell = atmosphere::shellOf(view.desc, airPlanetRadius);
  glm::dvec3 const illuminance = glm::dvec3(view.sun.color) * std::numbers::pi;
  EclipsedSky result;
  std::vector<glm::dvec3> expected;
  for (SkyPixel const &pixel : pixels) {
    atmosphere::SkyQuery query;
    query.height = view.height;
    query.view = viewOf(view.camera, pixel.x, pixel.y, stage.pixelWidth, stage.pixelHeight);
    query.sun = glm::normalize(glm::dvec3(view.sun.direction));
    query.steps = 192;
    result.open = std::max(result.open, largestOf(illuminance * atmosphere::skyReference(view.desc, shell, query).inScattered));
    query.visible = [&spheres](glm::dvec3 const &from) { return stars::visibleFraction(from, spheres.star, spheres.occluders); };
    expected.push_back(illuminance * atmosphere::skyReference(view.desc, shell, query).inScattered);
    result.peak = std::max(result.peak, largestOf(expected.back()));
  }
  stage.atmosphereFrame = frameOf(view);
  stage.atmosphereFrame->eclipse = sphereBlock(spheres, glm::dvec3(0.0));
  stage.atmosphereFrame->occluders = (1u << spheres.occluders.size()) - 1u;
  stage.atmosphereFrame->sunDisk = false;
  double const exposure = 0.5 / std::max(result.peak, 1e-9);
  Shot const shot = stage.settle(view.camera, {}, view.sun, static_cast<float>(exposure));
  REQUIRE(shot.presented);
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    Pixel const shown = stage.pixel(shot, pixels[i].x, pixels[i].y);
    glm::dvec3 const actual(decodeShown(shown.r, exposure), decodeShown(shown.g, exposure), decodeShown(shown.b, exposure));
    for (int c = 0; c < 3; ++c) {
      result.worst = std::max(result.worst, std::abs(actual[c] - expected[i][c]) / (expected[i][c] + 0.05 * result.peak));
    }
  }
  return result;
}

} // namespace

TEST_CASE("the_sky_under_the_moon_is_the_reference_with_what_is_visible_of_the_sun_at_each_point_of_the_path") {
  GPU_WORLD(world);
  SceneWorld assets;
  assets.start();
  if (noCompiler(assets)) {
    return;
  }
  REQUIRE(airShaderOk(assets));
  SceneStage stage(world, assets, StageOptions{.width = airSide, .height = airSide});
  stage.useAtmosphere(world);
  auto const moonBefore = [](AirView const &view, glm::dvec3 const &under, double distance) {
    glm::dvec3 const sun = glm::normalize(glm::dvec3(view.sun.direction));
    return Spheres{{under + sun * 1.495978707e11, 6.957e8}, {{under + sun * distance, 1.7374e6}}};
  };

  // Total eclipse from the ground, the sun 56 degrees up toward -X: the sky away from it, toward it and along the horizon.
  AirView day;
  day.sun = sunAt(90.0, 56.0, glm::vec3(1.0f));
  day.camera = lookingAt(-90.0, 35.0, 90.0f);
  Spheres const total = moonBefore(day, glm::dvec3(0.0), 3.633e8);
  EclipsedSky const away = compareEclipsedSky(stage, day, total, columnOfSky(4, 60, 4));
  MESSAGE("totality, away from the sun: worst ", away.worst, ", peak ", away.peak, " of ", away.open, " with no moon");
  CHECK(away.peak < 0.2 * away.open);
  CHECK(away.peak > 1e-4 * away.open);
  CHECK(away.worst < 0.05);
  AirView toward = day;
  toward.camera = lookingAt(90.0, 20.0, 90.0f);
  EclipsedSky const into = compareEclipsedSky(stage, toward, total, columnOfSky(4, 60, 4));
  MESSAGE("totality, toward the sun: worst ", into.worst, ", peak ", into.peak, " of ", into.open);
  CHECK(into.worst < 0.05);

  // A partial eclipse, the shadow 1,500 km off: the sky dimmed and shaded across.
  Spheres const partial = moonBefore(day, {1.5e6, 0.0, 0.0}, 3.633e8);
  EclipsedSky const part = compareEclipsedSky(stage, toward, partial, columnOfSky(4, 60, 4));
  MESSAGE("partial: worst ", part.worst, ", peak ", part.peak, " of ", part.open);
  CHECK(part.worst < 0.04);
  CHECK(part.peak < 0.8 * part.open);
  CHECK(part.peak > 0.3 * part.open);

  // An annular eclipse: the Moon at apogee is smaller than the Sun, and the ring it leaves lights the air.
  EclipsedSky const ring = compareEclipsedSky(stage, toward, moonBefore(day, glm::dvec3(0.0), 4.055e8), columnOfSky(4, 60, 4));
  MESSAGE("annular: worst ", ring.worst, ", peak ", ring.peak, " of ", ring.open);
  CHECK(ring.worst < 0.05);
  CHECK(ring.peak > 2.0 * into.peak);
  CHECK(ring.peak < 0.5 * ring.open);

  // Two spheres each take their share, and one beyond the star takes nothing, though it is wide enough to hide it.
  glm::dvec3 const sunward = glm::normalize(glm::dvec3(day.sun.direction));
  Spheres several = partial;
  several.occluders.push_back({glm::dvec3(-1.5e6, 0.0, 0.0) + sunward * 3.9e8, 1.7374e6});
  several.occluders.push_back({sunward * 3.0e11, 3.0e9});
  EclipsedSky const both = compareEclipsedSky(stage, toward, several, columnOfSky(4, 60, 4));
  MESSAGE("two spheres and one behind: worst ", both.worst, ", peak ", both.peak, " against ", part.peak, " with one");
  CHECK(both.worst < 0.05);
  CHECK(both.peak < 0.9 * part.peak);
  CHECK(both.peak > 0.1 * part.peak);

  // From 2,000 km up, looking down at the shadow on the planet: the air over the umbra is dark.
  AirView above;
  above.height = 2.0e6;
  above.sun = sunAt(90.0, 90.0, glm::vec3(1.0f));
  above.camera = lookingAt(0.0, -90.0, 70.0f);
  Spheres const under = moonBefore(above, {0.0, -2.0e6, 0.0}, 3.633e8);
  std::vector<SkyPixel> row;
  for (std::uint32_t x = 4; x < airSide; x += 4) {
    row.push_back({x, airSide / 2, std::nullopt, glm::dvec3(0.0)});
  }
  EclipsedSky const spot = compareEclipsedSky(stage, above, under, row);
  MESSAGE("from above: worst ", spot.worst, ", peak ", spot.peak, " of ", spot.open);
  CHECK(spot.worst < 0.04);
  CHECK(spot.peak < 0.9 * spot.open);

  // A pixel aimed exactly at the Sun: with spheres given, the air draws no disk of its own (the star is a body there), and the pixel holds the sky alone.
  SceneStage odd(world, assets, StageOptions{.width = 65, .height = 65});
  odd.useAtmosphere(world);
  AirView straight;
  straight.sun = sunAt(0.0, 90.0, glm::vec3(1.0f));
  straight.camera = lookingAt(0.0, 90.0, 40.0f);
  EclipsedSky const bare = compareEclipsedSky(odd, straight, Spheres{{{0.0, 1.495978707e11, 0.0}, 6.957e8}, {}}, {{32, 32, std::nullopt, glm::dvec3(0.0)}, {20, 20, std::nullopt, glm::dvec3(0.0)}});
  MESSAGE("straight at the sun: worst ", bare.worst, ", peak ", bare.peak);
  CHECK(bare.worst < 0.05);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
