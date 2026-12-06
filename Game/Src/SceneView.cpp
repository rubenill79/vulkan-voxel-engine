#include "SceneView.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <numbers>
#include <span>

#include <imgui.h>

#include "Assert/Assert.hpp"
#include "Cvar/Console.hpp"
#include "Logging/Log.hpp"
#include "Exposure/Exposure.hpp"
#include "SceneAtmosphere.hpp"
#include "SceneStars.hpp"

namespace game {

namespace {

logging::Channel const channel{"scene"};

/** Radians of look for each pixel the captured cursor moves (about 0.126 degrees). */
constexpr double mouseRadiansPerPixel = 0.0022;
/** A frame that took longer than this (a drag of the window, a breakpoint) moves the camera as if it had taken this long. */
constexpr double longestStep = 0.1;
constexpr double astronomicalUnit = 1.495978707e11;

bool isSrgb(vk::Format format) { return format == vk::Format::eB8G8R8A8Srgb || format == vk::Format::eR8G8B8A8Srgb; }

/** A length for a person: metres up to a kilometre, kilometres up to a tenth of an AU, then AU. */
std::string formatLength(double metres) {
  double const magnitude = std::abs(metres);
  if (magnitude < 1000.0) {
    return std::format("{:.2f} m", metres);
  }
  if (magnitude < 0.1 * astronomicalUnit) {
    return std::format("{:.3f} km", metres / 1000.0);
  }
  return std::format("{:.5f} AU", metres / astronomicalUnit);
}

} // namespace

SceneView::SceneView(frame::Viewer &viewer, std::string scenePath)
    : viewer_(viewer), scenePath_(std::move(scenePath)),
      modelResources_(viewer.application().assets(), viewer.application().bus(), models::modelDecoder()),
      sceneResources_(viewer.application().assets(), viewer.application().bus(), assets::typedJsonDecoder<SceneFile>()),
      textureResources_(viewer.application().assets(), viewer.application().bus(), textures::textureDecoder()),
      starResources_(viewer.application().assets(), viewer.application().bus(), stars::catalogueDecoder()),
      systemResources_(viewer.application().assets(), viewer.application().bus(), assets::typedJsonDecoder<universe::SystemFile>()),
      pool_(viewer.device(), rhi::MeshPoolOptions{.vertexBytesPerPage = vk::DeviceSize{16} << 20, .indexBytesPerPage = vk::DeviceSize{4} << 20}) {}

SceneView::~SceneView() {
  if (self_ != nullptr) {
    *self_ = nullptr;
  }
  // A save that was asked for just before the window closed is written: the job system drops what is still queued when it goes.
  if (workspace_ != nullptr) {
    workspace_->waitForSaves();
  }
}

universe::SystemFile const *SceneView::systemData() const { return systemDocument_ != nullptr ? &systemDocument_->get<universe::SystemFile>() : nullptr; }

bool SceneView::adoptSystem(std::string const &path) {
  if (path == systemPath_ && (path.empty() || systemDocument_ != nullptr)) {
    return true;
  }
  if (systemDocument_ != nullptr) {
    // A save that was asked for is written before the document goes.
    workspace_->waitForSaves();
    workspace_->remove(*systemDocument_);
    systemDocument_.reset();
  }
  systemRef_ = {};
  systemPath_.clear();
  if (path.empty()) {
    return true;
  }
  systemRef_ = systemResources_.acquire(path);
  if (!systemRef_.isReady()) {
    lastError_ = std::format("cannot read the system {}: {}", path, systemRef_.error());
    logging::error(channel, "{}", lastError_);
    systemRef_ = {};
    return false;
  }
  systemPath_ = path;
  systemDocument_ = edit::Document::make<universe::SystemFile>(std::filesystem::path(path).filename().string(), *systemRef_, path, systemRef_.version());
  editor::DocumentHooks hooks;
  SceneView *const self = this;
  hooks.reload = [self](edit::Document &document) { document.resolveReload(*self->systemRef_, self->systemRef_.version()); };
  workspace_->add(*systemDocument_, std::move(hooks));
  systemRevision_ = systemDocument_->revision();
  logging::info(channel, "system {}: {} bodies", path, systemDocument_->get<universe::SystemFile>().bodies.size());
  return true;
}

std::expected<std::string, std::string> SceneView::systemCommand(std::span<std::string const> arguments) const {
  if (!state_.hasWorld() || !state_.world().system) {
    return std::unexpected("the scene has no system");
  }
  universe::BuiltSystem const &system = *state_.world().system;
  if (arguments.empty() || arguments[0] == "list") {
    return universe::formatSystem(system);
  }
  if (arguments[0] == "body" && arguments.size() == 2) {
    universe::BodyInfo const *const body = system.find(arguments[1]);
    if (body == nullptr) {
      return std::unexpected(std::format("there is no body \"{}\" in the system", arguments[1]));
    }
    return universe::formatBody(*body);
  }
  return std::unexpected("usage: system [list | body <name>]");
}

std::expected<void, std::string> SceneView::registerActions() {
  input::ActionMap &actions = viewer_.application().actions();
  std::string problem;
  auto const make = [&](std::string name, std::initializer_list<input::Binding> defaults) {
    input::ActionDesc desc;
    desc.defaults.assign(defaults.begin(), defaults.end());
    std::expected<input::ActionId, std::string> id = actions.registerAction(name, std::move(desc));
    if (!id) {
      problem = std::format("cannot register the action {}: {}", name, id.error());
      return input::ActionId{};
    }
    return *id;
  };
  using input::Key;
  using input::keyBinding;
  forward_ = make("camera.move_forward", {keyBinding(Key::W), keyBinding(Key::Up)});
  back_ = make("camera.move_back", {keyBinding(Key::S), keyBinding(Key::Down)});
  left_ = make("camera.move_left", {keyBinding(Key::A), keyBinding(Key::Left)});
  right_ = make("camera.move_right", {keyBinding(Key::D), keyBinding(Key::Right)});
  up_ = make("camera.move_up", {keyBinding(Key::E), keyBinding(Key::Space)});
  down_ = make("camera.move_down", {keyBinding(Key::Q), keyBinding(Key::LeftControl)});
  boost_ = make("camera.boost", {keyBinding(Key::LeftShift)});
  warpFaster_ = make("time.faster", {keyBinding(Key::Period)});
  warpSlower_ = make("time.slower", {keyBinding(Key::Comma)});
  static constexpr Key digits[] = {Key::Digit1, Key::Digit2, Key::Digit3, Key::Digit4, Key::Digit5, Key::Digit6, Key::Digit7, Key::Digit8, Key::Digit9, Key::Digit0};
  for (std::size_t i = 0; i < std::size(digits); ++i) {
    places_.push_back(make(std::format("camera.place_{}", i + 1), {keyBinding(digits[i])}));
  }
  if (!problem.empty()) {
    return std::unexpected(std::move(problem));
  }
  return {};
}

std::expected<std::unique_ptr<SceneView>, std::string> SceneView::create(frame::Viewer &viewer, std::string scenePath) {
  std::unique_ptr<SceneView> view(new SceneView(viewer, std::move(scenePath)));
  // The speed law asks the planet where its ground is; the probe says 0 until the planet has a program.
  SceneView *const probed = view.get();
  view->state_.setHeightProbe([probed](glm::dvec3 const &direction) { return probed->planet_ != nullptr ? probed->planet_->groundHeight(direction) : 0.0; });
  if (std::expected<void, std::string> const registered = view->registerActions(); !registered) {
    return std::unexpected(registered.error());
  }
  view->gpuModels_ = std::make_unique<models::GpuModels>(viewer.device(), viewer.bindless(), viewer.uploader(), view->pool_, view->modelResources_);
  view->gpuTextures_ = std::make_unique<textures::GpuTextures>(viewer.device(), viewer.bindless(), viewer.uploader(), view->textureResources_);
  std::expected<std::unique_ptr<scene::ScenePass>, std::string> pass =
      scene::ScenePass::create(viewer.device(), viewer.bindless(), viewer.pipelines(), viewer.frames().framesInFlight(), scene::ScenePass::Options{});
  if (!pass) {
    return std::unexpected(std::format("cannot make the scene pass: {}", pass.error()));
  }
  view->pass_ = std::move(*pass);
  std::expected<std::unique_ptr<atmosphere::AtmospherePass>, std::string> air =
      atmosphere::AtmospherePass::create(viewer.device(), viewer.bindless(), viewer.pipelines(), viewer.frames().framesInFlight(), atmosphere::AtmospherePass::Options{});
  if (!air) {
    return std::unexpected(std::format("cannot make the atmosphere pass: {}", air.error()));
  }
  view->airPass_ = std::move(*air);
  std::expected<std::unique_ptr<stars::StarPass>, std::string> starPass =
      stars::StarPass::create(viewer.device(), viewer.bindless(), viewer.pipelines(), viewer.frames().framesInFlight(), stars::StarPass::Options{});
  if (!starPass) {
    return std::unexpected(std::format("cannot make the star pass: {}", starPass.error()));
  }
  view->starPass_ = std::move(*starPass);
  std::expected<std::unique_ptr<rings::RingPass>, std::string> ringPass =
      rings::RingPass::create(viewer.device(), viewer.bindless(), viewer.pipelines(), viewer.frames().framesInFlight(), rings::RingPass::Options{});
  if (!ringPass) {
    return std::unexpected(std::format("cannot make the ring pass: {}", ringPass.error()));
  }
  view->ringPass_ = std::move(*ringPass);
  view->lightMeter_ = std::make_unique<exposure::LightMeter>(viewer.application().jobs());

  view->sceneRef_ = view->sceneResources_.acquire(view->scenePath_);
  if (!view->sceneRef_.isReady()) {
    return std::unexpected(std::format("cannot read the scene {}: {}", view->scenePath_, view->sceneRef_.error()));
  }

  // The working copy of the file, and the editor that shows it. The workspace's Save writes into the editor layer (mounted by `main` before the
  // scene is read, so that an earlier save is the file that was just read). The scene's window is the first, so the focused one.
  view->document_ = edit::Document::make<SceneFile>(std::filesystem::path(view->scenePath_).filename().string(), *view->sceneRef_, view->scenePath_,
                                                    view->sceneRef_.version());
  editor::WorkspaceOptions editorOptions;
  assets::AssetDatabase &database = viewer.application().assets();
  editorOptions.assetKnown = [&database](std::string_view path) { return database.info(path).has_value(); };
  view->workspace_ = std::make_unique<editor::Workspace>(viewer.application(), std::move(editorOptions));
  SceneView *const self = view.get();
  editor::DocumentHooks hooks;
  hooks.reload = [self](edit::Document &document) { document.resolveReload(*self->sceneRef_, self->sceneRef_.version()); };
  view->workspace_->add(*view->document_, std::move(hooks));
  view->appliedRevision_ = view->document_->revision();

  // The system the scene names (ADR 022) is the workspace's next document, and the scene is built from it.
  if (!view->adoptSystem(view->sceneRef_->system)) {
    return std::unexpected(view->lastError_);
  }
  if (std::expected<void, std::string> const applied = view->state_.apply(*view->sceneRef_, view->systemData()); !applied) {
    return std::unexpected(std::format("the scene {} is not usable: {}", view->scenePath_, applied.error()));
  }
  for (std::string const &model : view->state_.world().models) {
    if (view->held_.insert(model).second) {
      view->gpuModels_->acquire(model);
    }
  }
  // The tile of a generator, if the scene has one: its document is the workspace's second.
  view->terrain_ = std::make_unique<TerrainView>(viewer.application(), view->pool_, viewer.uploader(), *view->gpuTextures_, *view->workspace_);
  view->terrain_->configure(view->state_.world().terrain);
  // The planet's generator is the workspace's next document.
  view->planet_ = std::make_unique<PlanetView>(viewer.application(), viewer.device(), viewer.uploader(), *view->gpuTextures_, *view->workspace_);
  view->planet_->configure(view->state_.world().planet);
  view->configureStars();

  // The console outlives this view, so its command finds the view through a pointer that the destructor takes away.
  view->self_ = std::make_shared<SceneView *>(view.get());
  viewer.application().console().addCommand("system", "system [list | body <name>]", "The bodies of the scene's system with the numbers that follow from them (ADR 022).",
                                            [shown = view->self_](std::span<std::string const> arguments) {
                                              SceneView const *const scene = *shown;
                                              if (scene == nullptr) {
                                                return cvar::CommandResult{false, "there is no scene"};
                                              }
                                              std::expected<std::string, std::string> const done = scene->systemCommand(arguments);
                                              return done ? cvar::CommandResult{true, *done} : cvar::CommandResult{false, done.error()};
                                            });

  logging::info(channel, "scene {}: {} frames, {} objects, {} places, {} models", view->scenePath_, view->state_.tree().size(),
                view->state_.world().objects.size(), view->state_.world().places.size(), view->state_.world().models.size());
  return view;
}

bool SceneView::rebuild(SceneFile const &file) {
  if (!adoptSystem(file.system)) {
    logging::error(channel, "the scene {} is not usable, keeping the last good one: {}", scenePath_, lastError_);
    return false;
  }
  if (std::expected<void, std::string> const applied = state_.apply(file, systemData()); !applied) {
    lastError_ = applied.error();
    logging::error(channel, "the scene {} is not usable, keeping the last good one: {}", scenePath_, lastError_);
    return false;
  }
  lastError_.clear();
  for (std::string const &model : state_.world().models) {
    if (held_.insert(model).second) {
      gpuModels_->acquire(model);
    }
  }
  if (terrain_ != nullptr) {
    terrain_->configure(state_.world().terrain);
  }
  if (planet_ != nullptr) {
    planet_->configure(state_.world().planet);
  }
  configureStars();
  return true;
}

void SceneView::configureStars() {
  std::optional<ResolvedStars> const &wanted = state_.world().stars;
  starsOn_ = wanted.has_value();
  if (!wanted) {
    starRef_.reset();
    starCatalogue_.clear();
    starVersion_.reset();
    starError_.clear();
    appliedSky_.reset();
    return;
  }
  if (!wanted->catalogue.empty()) {
    // A catalogue asset: asked for here and put on the GPU by `updateStars` when it has been read (and again when the file changes).
    appliedSky_.reset();
    if (wanted->catalogue != starCatalogue_) {
      starCatalogue_ = wanted->catalogue;
      starRef_ = starResources_.acquire(starCatalogue_);
      starVersion_.reset();
      starError_.clear();
    }
    return;
  }
  starRef_.reset();
  starCatalogue_.clear();
  starVersion_.reset();
  starError_.clear();
  if (!appliedSky_ || !(*appliedSky_ == wanted->procedural)) {
    stars::Catalogue const sky = stars::generateSky(wanted->procedural);
    if (starPass_->setCatalogue(sky)) {
      appliedSky_ = wanted->procedural;
      logging::info(channel, "the made sky: {} stars from seed {}", sky.stars.size(), wanted->procedural.seed);
    }
  }
}

void SceneView::updateStars() {
  if (!starsOn_ || starCatalogue_.empty()) {
    return;
  }
  if (!starRef_.isReady()) {
    // Not read yet (or it failed: said once).
    if (starRef_.state() == resources::ResourceState::Failed && starError_ != starRef_.error()) {
      starError_ = starRef_.error();
      logging::error(channel, "the star catalogue {} is not usable: {}", starCatalogue_, starError_);
    }
    return;
  }
  if (starVersion_ && *starVersion_ == starRef_.version()) {
    return;
  }
  if (starPass_->setCatalogue(*starRef_)) {
    starVersion_ = starRef_.version();
    starError_.clear();
    logging::info(channel, "the star catalogue {}: {} stars", starCatalogue_, starRef_->stars.size());
  }
}

void SceneView::applyEdits() {
  // The file on disk reaches the working copy: a clean copy takes it, our own save coming back is recognized, and a copy with edits that are
  // not saved keeps them and asks (the banner).
  if (sceneRef_.isReady()) {
    document_->sync(*sceneRef_, sceneRef_.version());
  }
  if (systemRef_.isReady() && systemDocument_ != nullptr) {
    systemDocument_->sync(*systemRef_, systemRef_.version());
  }
  // The scene follows the copy, and the system's copy too (an edit of a body builds the scene again). A gesture (a drag) goes through here once a frame, each time with the value at that moment.
  bool const systemChanged = systemDocument_ != nullptr && systemDocument_->revision() != systemRevision_;
  if (systemChanged) {
    systemRevision_ = systemDocument_->revision();
  }
  if (document_->revision() != appliedRevision_ || systemChanged) {
    appliedRevision_ = document_->revision();
    if (rebuild(document_->get<SceneFile>())) {
      logging::debug(channel, "scene {} rebuilt: {} frames, {} objects, {} places", scenePath_, state_.tree().size(), state_.world().objects.size(),
                     state_.world().places.size());
    }
  }
}

void SceneView::beforeFrame(frame::Viewer &viewer, frame::LoopState &) {
  input::InputState const &input = viewer.application().input();
  // Looking round takes the cursor while the right button is held; the UI keeps the button when it is over a panel.
  if (!input.cursorCaptured()) {
    if (input.pressed(input::MouseButton::Right) && !input.blocksMouse()) {
      viewer.window().setCursorCaptured(true);
    }
  } else if (!input.down(input::MouseButton::Right)) {
    viewer.window().setCursorCaptured(false);
  }
  workspace_->update();
  applyEdits();
  gpuModels_->update(std::uint64_t{4} << 20);
  gpuTextures_->update(std::uint64_t{4} << 20);
  terrain_->beforeFrame();
  planet_->beforeFrame();
  updateStars();
}

Controls SceneView::controlsFrom(input::InputState const &input) const {
  input::ActionMap const &actions = viewer_.application().actions();
  Controls controls;
  controls.move = {actions.axis(input, left_, right_), actions.axis(input, down_, up_), actions.axis(input, back_, forward_)};
  controls.boost = actions.down(input, boost_);
  if (input.cursorCaptured()) {
    controls.yaw = -input.cursorDelta().x * mouseRadiansPerPixel;
    controls.pitch = -input.cursorDelta().y * mouseRadiansPerPixel;
  }
  if (!input.blocksMouse()) {
    controls.wheel = input.scroll().y;
  }
  for (std::size_t i = 0; i < places_.size(); ++i) {
    if (actions.pressed(input, places_[i])) {
      controls.goTo = i;
    }
  }
  if (actions.pressed(input, warpFaster_)) {
    controls.warpStep = 1;
  } else if (actions.pressed(input, warpSlower_)) {
    controls.warpStep = -1;
  }
  return controls;
}

void SceneView::draw(frame::FrameInput const &input) {
  ENGINE_ASSERT(state_.hasWorld(), "the scene is made before the first frame and replaced only by a good one");
  Controls controls = controlsFrom(input.input);
  if (pendingGoTo_) {
    controls.goTo = pendingGoTo_;
    pendingGoTo_.reset();
  }
  if (pendingWarp_ != 0) {
    controls.warpStep = pendingWarp_;
    pendingWarp_ = 0;
  }
  state_.step(controls, std::min(input.deltaSeconds, longestStep));
  float const aspect = static_cast<float>(input.extent.width) / static_cast<float>(std::max(input.extent.height, 1u));
  // The planet chooses its tiles for the camera where it now is, and puts the finished ones on the GPU before the frame's uploads are recorded.
  planet_->update(state_.tree(), state_.locals(), state_.camera(), aspect, input.extent.height);

  // The system's bodies as the camera sees them (ADR 024): a body under two pixels across is a point of light, drawn after the stars, and not its sphere or its tiles.
  bodies_ = viewBodies(state_.world(), state_.tree(), state_.locals(), state_.camera(), input.extent.height);
  // The star's light at the camera (ADR 025): the frame's sun is the light of the camera's surroundings, so the lights that are absolute (the stars, the points, other bodies') divide by it.
  double const cameraSunlight = sunlightAtCamera(state_.world(), state_.tree(), state_.locals(), state_.camera());

  scene::Sun sun;
  sun.direction = state_.sunDirection();
  glm::vec3 const daySun(3.0f, 2.85f, 2.6f);
  glm::vec3 const dayAmbient(0.04f, 0.045f, 0.06f);
  // The light the camera stands in (ADR 021): a scene with a `stars` entry has an exposure that follows it, applied as a pre-exposure of the sun, the ambient term and so the air's light
  // (the present pass's exposure stays the player's). It falls fast when the view gets brighter and rises slowly when it gets darker, as the eye's does. With no entry it is 1, as before.
  SkyPlace const place = makeSkyPlace(state_.world().planet, state_.tree(), state_.locals(), state_.camera(), sun.direction);
  std::optional<atmosphere::AtmosphereDesc> const drawnAir = !airDisabled_ && state_.world().planet ? state_.world().planet->atmosphere : std::nullopt;
  // What the system's bodies cover of the star (ADR 028): the spheres the shaders test, each draw's own, and how much of the camera's light is left.
  shadows_ = sceneShadows(state_.world(), state_.tree(), state_.locals(), state_.camera(), bodies_, drawnAir);
  sun.eclipse = shadows_.spheres;
  double ambientScale = shadows_.cameraFactor;
  if (starsOn_) {
    // The light the camera stands in is measured on a job (10 ms), and the latest finished measurement is the ratio: 1 where the planet is out of reach. An eclipse takes its share of it.
    std::optional<exposure::LightQuery> const query = lightQueryOf(place, drawnAir);
    lightRatio_ = (query ? lightMeter_->update(*query) : 1.0) * shadows_.cameraFactor;
    double const target = exposure::exposureFor(lightRatio_, state_.world().stars->maxExposure);
    exposureTarget_ = target;
    autoExposure_ = autoExposureKnown_ ? exposure::adaptExposure(autoExposure_, target, std::min(input.deltaSeconds, longestStep), exposureFallSeconds, exposureRiseSeconds) : target;
    autoExposureKnown_ = true;
    ambientScale = lightRatio_ * autoExposure_;
  } else {
    autoExposure_ = exposureTarget_ = lightRatio_ = 1.0;
    autoExposureKnown_ = false;
  }
  sun.color = daySun * static_cast<float>(autoExposure_);
  sun.ambient = dayAmbient * static_cast<float>(ambientScale);
  // The sun's colour before the air takes its share: what a star's light is measured against, once divided by the camera's sunlight.
  glm::vec3 const preExposedSun = sun.color;
  glm::vec3 const absoluteSun = preExposedSun / static_cast<float>(cameraSunlight);

  list_.clear();
  for (std::size_t i = 0; i < state_.world().objects.size(); ++i) {
    ResolvedObject const &object = state_.world().objects[i];
    if (object.body && drawnAsPoint(bodies_, *object.body)) {
      continue;
    }
    if (std::shared_ptr<models::GpuModel const> const model = gpuModels_->find(object.model)) {
      // A body's proxy is lit from its own place, by the sun before the camera's air (ADR 025), less what other bodies cover of it (ADR 028).
      scene::DrawLight light = objectLight(state_.world(), bodies_, object, cameraSunlight, preExposedSun);
      light.occluders = shadows_.maskOf(i);
      list_.add(state_.tree(), state_.locals(), state_.camera(), object.placement, *model, object.tint, light);
    }
  }
  terrain_->draw(list_, state_.tree(), state_.locals(), state_.camera());
  std::optional<ResolvedPlanet> const &planet = state_.world().planet;
  if (!(planet && planet->body && drawnAsPoint(bodies_, *planet->body))) {
    scene::DrawLight ground = planetLight(state_.world(), bodies_, cameraSunlight);
    ground.occluders = shadows_.ground;
    planet_->draw(list_, state_.tree(), state_.locals(), state_.camera(), ground);
  }
  // The air (ADR 020): the frame is made in `double` from the camera and the planet, and the light on a surface is the sun's colour through the air above the ground under the camera.
  std::optional<atmosphere::AtmosphereFrame> air;
  if (!airDisabled_ && state_.world().planet) {
    air = makeAtmosphereFrame(*state_.world().planet, state_.tree(), state_.locals(), state_.camera(), sun.direction, sun.color, aspect);
  }
  airOn_ = air.has_value();
  if (air) {
    shadowAir(*air, state_.world(), shadows_);
    sun.color = groundSunColor(*air);
    airHeight_ = air->cameraHeight;
    sunElevation_ = std::asin(std::clamp(glm::dot(air->up, glm::dvec3(sun.direction)), -1.0, 1.0)) * (180.0 / std::numbers::pi);
  }
  constants_ = scene::makeFrameConstants(state_.camera(), aspect, sun);

  rhi::graph::ImageId depth;
  rhi::graph::ImageId shown = pass_->addScene(input.graph, input.uploads, input.extent, constants_, list_, &stats_, &depth);
  if (starsOn_ && !starsDisabled_) {
    // The stars (ADR 021) are added into the scene's image before the air reads it, so that the air's extinction is theirs.
    ResolvedStars const &sky = *state_.world().stars;
    starConstants_ = stars::makeStarConstants(makeStarFrame(place, sky, state_.camera(), aspect, input.extent, absoluteSun));
    starPass_->addStars(input.graph, shown, depth, starConstants_, starPass_->countBrighterThan(sky.limitingMagnitude), &starStats_);
  }
  pointStats_ = {};
  if (state_.world().system) {
    // The bodies that are points (ADR 024), added the way the stars are and before the air, with the sun before the air over the camera's sunlight.
    std::vector<stars::GpuStar> const points = bodyPoints(*state_.world().system, bodies_);
    if (!points.empty()) {
      float const sigma = state_.world().stars ? state_.world().stars->psfSigma : bodyPointSigma;
      starPass_->addPoints(input.graph, shown, depth, stars::makeStarConstants(makeBodyFrame(place, sigma, state_.camera(), aspect, input.extent, absoluteSun)), points, &pointStats_);
    }
  }
  // The rings of the bodies drawn as spheres or tiles (ADR 027), over what is behind them and before the air.
  std::vector<rings::RingConstants> ringed;
  if (state_.world().system) {
    for (rings::RingFrame const &ring : bodyRings(*state_.world().system, bodies_, cameraSunlight, preExposedSun, place.frameToRoot, state_.camera(), aspect, input.extent)) {
      ringed.push_back(rings::makeRingConstants(ring));
    }
  }
  shown = ringPass_->addRings(input.graph, shown, depth, input.extent, ringed, &ringStats_);
  if (air) {
    airConstants_ = atmosphere::makeAtmosphereConstants(*air);
    shown = airPass_->addAtmosphere(input.graph, shown, depth, input.extent, airConstants_, &airStats_);
  }
  pass_->addPresent(input.graph, shown, input.backbuffer, input.format,
                    scene::PresentOptions{.exposure = exposure_, .encodeSrgb = !isSrgb(input.format), .clear = {0.0f, 0.0f, 0.0f, 1.0f}}, &presented_);
}

void SceneView::widgets() {
  debugui::DebugWindows const *const windows = viewer_.debugWindows();
  if (windows == nullptr || !windows->visible() || !state_.hasWorld()) {
    return;
  }
  // The editor shares the debug windows' switch (F1): the menu bar, then a window for each document.
  if (ImGui::BeginMainMenuBar()) {
    workspace_->drawMenu();
    ImGui::EndMainMenuBar();
  }
  workspace_->drawWindows();
  ImGui::SetNextWindowPos(ImVec2(16.0f, 48.0f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Scene", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::End();
    return;
  }
  World const &world = state_.world();
  scene::Camera const &camera = state_.camera();
  ImGui::Text("Camera in frame \"%s\"", state_.frameName().c_str());
  ImGui::Text("  at %.6g, %.6g, %.6g m", camera.position.x, camera.position.y, camera.position.z);
  std::string const nearest = state_.nearestIsPlanet() ? std::string("the planet's ground") : state_.nearestObject() ? world.objects[*state_.nearestObject()].name : std::string("nothing");
  ImGui::Text("Nearest: %s at %s", nearest.c_str(), formatLength(state_.nearestDistance()).c_str());
  ImGui::Text("Speed: %.4g m/s (x%.3g of the distance a second; wheel, shift x%.0f)", state_.speed(), state_.speedFactor(), SceneState::boostFactor);
  double const days = universe::toSeconds(state_.clock()) / 86400.0;
  ImGui::Text("Clock: %.4f days, warp x%lld", days, static_cast<long long>(state_.warp()));
  if (ImGui::SmallButton("slower")) {
    pendingWarp_ = -1;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("faster")) {
    pendingWarp_ = 1;
  }
  ImGui::Separator();
  for (std::size_t i = 0; i < world.filePlaces; ++i) {
    std::string const label = std::format("{}  {}", i + 1, world.places[i].name);
    if (ImGui::Button(label.c_str())) {
      pendingGoTo_ = i;
    }
  }
  if (world.system && ImGui::CollapsingHeader("Bodies")) {
    // A button for each body takes the camera to it; its numbers (all derived from the document) are beside it.
    for (std::size_t i = 0; i < world.system->bodies.size(); ++i) {
      universe::BodyInfo const &body = world.system->bodies[i];
      if (ImGui::SmallButton(body.name.c_str())) {
        pendingGoTo_ = world.filePlaces + i;
      }
      ImGui::SameLine();
      if (body.kind == universe::BodyKind::Star) {
        ImGui::Text("radius %.0f km, %.3g W", body.radius / 1000.0, body.luminosity);
      } else {
        ImGui::Text("radius %.0f km, g %.2f m/s2, year %.2f d, %.0f K", body.radius / 1000.0, body.surfaceGravity, body.orbitalPeriod / 86400.0, body.equilibriumTemperature);
      }
      // A magnitude says nothing of a world one stands near, so it is shown from two of its radii out.
      if (i < bodies_.size() && bodies_[i].ratio > 0.0 && bodies_[i].distance > 2.0 * body.radius) {
        ImGui::SameLine();
        ImGui::Text("| V %.2f%s%s", bodies_[i].magnitude, bodies_[i].point ? ", a point" : "", bodies_[i].hidden ? ", behind the planet" : "");
      }
    }
  }
  terrain_->widgets();
  planet_->widgets();
  ImGui::Separator();
  ImGui::SliderFloat("exposure", &exposure_, 0.05f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
  if (world.stars) {
    ImGui::Checkbox("stars off", &starsDisabled_);
    ImGui::Text("Sky: light %.3g of the noon's, exposure x%.1f (going to x%.1f), %u of %u stars%s", lightRatio_, autoExposure_, exposureTarget_, starStats_.drawn, starPass_->starCount(),
                starStats_.pipelineReady || starsDisabled_ ? "" : ", pipeline building");
  }
  if (world.planet && world.planet->atmosphere) {
    ImGui::Checkbox("atmosphere off", &airDisabled_);
    if (airOn_) {
      ImGui::Text("Air: camera %s over the planet, sun %.1f degrees over the horizon, %s", formatLength(airHeight_).c_str(), sunElevation_,
                  airStats_.pipelinesReady ? "passes ready" : "pipelines building");
    } else if (!airDisabled_) {
      ImGui::TextUnformatted("Air: too far from the planet for it");
    }
  }
  if (shadows_.atCamera < 0.999) {
    ImGui::Text("Eclipse: %.1f%% of the Sun's disk to be seen here", 100.0 * shadows_.atCamera);
  }
  if (ringStats_.drawn > 0) {
    ImGui::Text("Rings: %u %s drawn", ringStats_.drawn, ringStats_.drawn == 1 ? "body's" : "bodies'");
  }
  models::GpuModelStats const models = gpuModels_->stats();
  ImGui::Text("%u draws, %u building, %llu swapped in, %s", stats_.drawn, models.building, static_cast<unsigned long long>(models.swaps),
              stats_.pipelineReady ? "pipeline ready" : "pipeline building");
  ImGui::Text("Handovers: %llu   Right button: look   WASD, E/Q: move", static_cast<unsigned long long>(state_.handovers()));
  if (!lastError_.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Scene file: %s", lastError_.c_str());
  }
  ImGui::End();
}

} // namespace game
