#include "SceneView.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <numbers>

#include <imgui.h>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "SceneAtmosphere.hpp"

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
      pool_(viewer.device(), rhi::MeshPoolOptions{.vertexBytesPerPage = vk::DeviceSize{16} << 20, .indexBytesPerPage = vk::DeviceSize{4} << 20}) {}

SceneView::~SceneView() {
  // A save that was asked for just before the window closed is written: the job system drops what is still queued when it goes.
  if (workspace_ != nullptr) {
    workspace_->waitForSaves();
  }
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

  view->sceneRef_ = view->sceneResources_.acquire(view->scenePath_);
  if (!view->sceneRef_.isReady()) {
    return std::unexpected(std::format("cannot read the scene {}: {}", view->scenePath_, view->sceneRef_.error()));
  }
  if (std::expected<void, std::string> const applied = view->state_.apply(*view->sceneRef_); !applied) {
    return std::unexpected(std::format("the scene {} is not usable: {}", view->scenePath_, applied.error()));
  }
  for (std::string const &model : view->state_.world().models) {
    if (view->held_.insert(model).second) {
      view->gpuModels_->acquire(model);
    }
  }

  // The working copy of the file, and the editor that shows it. The workspace's Save writes into the editor layer (mounted by `main` before the
  // scene is read, so that an earlier save is the file that was just read).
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
  // The tile of a generator, if the scene has one: its document is the workspace's second.
  view->terrain_ = std::make_unique<TerrainView>(viewer.application(), view->pool_, viewer.uploader(), *view->gpuTextures_, *view->workspace_);
  view->terrain_->configure(view->state_.world().terrain);
  // The planet's generator is the workspace's next document.
  view->planet_ = std::make_unique<PlanetView>(viewer.application(), viewer.device(), viewer.uploader(), *view->gpuTextures_, *view->workspace_);
  view->planet_->configure(view->state_.world().planet);

  logging::info(channel, "scene {}: {} frames, {} objects, {} places, {} models", view->scenePath_, view->state_.tree().size(),
                view->state_.world().objects.size(), view->state_.world().places.size(), view->state_.world().models.size());
  return view;
}

bool SceneView::rebuild(SceneFile const &file) {
  if (std::expected<void, std::string> const applied = state_.apply(file); !applied) {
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
  return true;
}

void SceneView::applyEdits() {
  // The file on disk reaches the working copy: a clean copy takes it, our own save coming back is recognized, and a copy with edits that are
  // not saved keeps them and asks (the banner).
  if (sceneRef_.isReady()) {
    document_->sync(*sceneRef_, sceneRef_.version());
  }
  // The scene follows the copy. A gesture (a drag) goes through here once a frame, each time with the value at that moment.
  if (document_->revision() != appliedRevision_) {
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

  list_.clear();
  for (ResolvedObject const &object : state_.world().objects) {
    if (std::shared_ptr<models::GpuModel const> const model = gpuModels_->find(object.model)) {
      list_.add(state_.tree(), state_.locals(), state_.camera(), object.placement, *model, object.tint);
    }
  }
  terrain_->draw(list_, state_.tree(), state_.locals(), state_.camera());
  planet_->draw(list_, state_.tree(), state_.locals(), state_.camera());

  scene::Sun sun;
  sun.direction = state_.sunDirection();
  sun.color = glm::vec3(3.0f, 2.85f, 2.6f);
  sun.ambient = glm::vec3(0.04f, 0.045f, 0.06f);
  // The air (ADR 020): the frame is made in `double` from the camera and the planet, and the light on a surface is the sun's colour through the air above the ground under the camera.
  std::optional<atmosphere::AtmosphereFrame> air;
  if (!airDisabled_ && state_.world().planet) {
    air = makeAtmosphereFrame(*state_.world().planet, state_.tree(), state_.locals(), state_.camera(), sun.direction, sun.color, aspect);
  }
  airOn_ = air.has_value();
  if (air) {
    sun.color = groundSunColor(*air);
    airHeight_ = air->cameraHeight;
    sunElevation_ = std::asin(std::clamp(glm::dot(air->up, glm::dvec3(sun.direction)), -1.0, 1.0)) * (180.0 / std::numbers::pi);
  }
  constants_ = scene::makeFrameConstants(state_.camera(), aspect, sun);

  rhi::graph::ImageId depth;
  rhi::graph::ImageId shown = pass_->addScene(input.graph, input.uploads, input.extent, constants_, list_, &stats_, &depth);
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
  for (std::size_t i = 0; i < world.places.size(); ++i) {
    std::string const label = std::format("{}  {}", i + 1, world.places[i].name);
    if (ImGui::Button(label.c_str())) {
      pendingGoTo_ = i;
    }
  }
  terrain_->widgets();
  planet_->widgets();
  ImGui::Separator();
  ImGui::SliderFloat("exposure", &exposure_, 0.05f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
  if (world.planet && world.planet->atmosphere) {
    ImGui::Checkbox("atmosphere off", &airDisabled_);
    if (airOn_) {
      ImGui::Text("Air: camera %s over the planet, sun %.1f degrees over the horizon, %s", formatLength(airHeight_).c_str(), sunElevation_,
                  airStats_.pipelinesReady ? "passes ready" : "pipelines building");
    } else if (!airDisabled_) {
      ImGui::TextUnformatted("Air: too far from the planet for it");
    }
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
