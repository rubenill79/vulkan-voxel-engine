#include "PlanetView.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <set>

#include <imgui.h>

#include "Assert/Assert.hpp"
#include "Gen/Evaluate.hpp"
#include "Jobs/Budget.hpp"
#include "Logging/Log.hpp"
#include "Memory/Arena.hpp"
#include "Memory/Tracker.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Sampler.hpp"
#include "Profiler/Profiler.hpp"
#include "RHI/Bindless.hpp"

namespace game {

namespace {

logging::Channel const channel{"scene.planet"};

/** How many levels above a wanted leaf are wanted too: the stand-ins a descent shows while the finer tiles are made, and the samples that bound the leaf's relief. A proposal. */
constexpr unsigned ancestorLevels = 4;
/** Levels 0 and 1 (30 tiles) are always wanted and never dropped: what a hole is covered with. */
constexpr std::uint8_t baseLevels = 1;
/** Frames a finished tile may wait for room in the staging ring before it is given up (a tile bigger than the ring never fits). */
constexpr std::uint32_t mostFramesWaiting = 300;
/** Tiles a frame may hand to the GPU, whatever the ring has room for: a bound on the work of one frame. */
constexpr std::size_t mostUploadsPerFrame = 64;
constexpr char const *tilesCategory = "render.tiles";

std::uint64_t meshBytes(planet::TileMeshData const &data) { return data.vertices.size() * sizeof(gen::TileVertex) + data.indices.size() * sizeof(std::uint32_t); }

bool sameShape(planet::Shape const &a, planet::Shape const &b) {
  return a.radius == b.radius && a.seaLevel == b.seaLevel && a.hasSea == b.hasSea && a.lowestHeight == b.lowestHeight && a.highestHeight == b.highestHeight &&
         a.steepestSlope == b.steepestSlope && a.seed == b.seed && a.cells == b.cells && a.finestLevel == b.finestLevel;
}

bool samePlanet(ResolvedPlanet const &a, ResolvedPlanet const &b) {
  return a.graph == b.graph && a.output == b.output && a.ramp == b.ramp && a.frame == b.frame && sameShape(a.shape, b.shape) && a.pixelsPerCell == b.pixelsPerCell &&
         a.tileBudgetBytes == b.tileBudgetBytes && a.tint == b.tint;
}

rhi::MeshPoolOptions tilePages() {
  // 200 tiles of 64 cells a page: 28 MiB of vertices (143 KB each) and 20 MiB of indices (104 KB each).
  return rhi::MeshPoolOptions{.vertexBytesPerPage = vk::DeviceSize{28} << 20, .indexBytesPerPage = vk::DeviceSize{20} << 20};
}

} // namespace

PlanetView::PlanetView(app::Application &application, rhi::Device &device, rhi::Uploader &uploader, textures::GpuTextures &textures, editor::Workspace &workspace)
    : application_(application), uploader_(uploader), textures_(textures), workspace_(workspace), pool_(device, tilePages()),
      graphResources_(application.assets(), application.bus(), assets::typedJsonDecoder<gen::GraphFile>()) {}

PlanetView::~PlanetView() {
  streamer_.reset();
  tiles_.clear();
  dropGraph();
  holdRamp({});
}

void PlanetView::dropGraph() {
  if (document_ != nullptr) {
    // A save that was asked for is written before the document goes.
    workspace_.waitForSaves();
    workspace_.remove(*document_);
    document_.reset();
  }
  graphRef_ = {};
  graphError_.clear();
  compileProblem_.clear();
  compiledRevision_ = ~std::uint64_t{0};
}

void PlanetView::holdRamp(std::string const &path) {
  if (path == heldRamp_) {
    return;
  }
  if (!heldRamp_.empty()) {
    textures_.release(heldRamp_);
  }
  heldRamp_ = path;
  rampSlot_ = path.empty() ? models::noTexture : textures_.acquire(path);
}

void PlanetView::adoptGraph(std::string const &path) {
  dropGraph();
  graphRef_ = graphResources_.acquire(path);
  if (!graphRef_.isReady()) {
    graphError_ = std::format("cannot read the generator {}: {}", path, graphRef_.error());
    logging::error(channel, "{}", graphError_);
    return;
  }
  document_ = edit::Document::make<gen::GraphFile>(std::filesystem::path(path).filename().string(), *graphRef_, path, graphRef_.version());
  editor::DocumentHooks hooks;
  PlanetView *const self = this;
  hooks.reload = [self](edit::Document &document) { document.resolveReload(*self->graphRef_, self->graphRef_.version()); };
  workspace_.add(*document_, std::move(hooks));
  needCompile_ = true;
  logging::info(channel, "planet {}: {} nodes", path, document_->get<gen::GraphFile>().nodes.size());
}

void PlanetView::clearTiles() {
  for (auto &[key, tile] : tiles_) {
    if (tile.current) {
      release(*tile.current);
    }
    if (tile.next) {
      release(*tile.next);
    }
  }
  tiles_.clear();
  residency_ = planet::Residency{};
  pending_.clear();
  selection_ = {};
  cover_ = {};
  previousLeaves_.clear();
}

void PlanetView::configure(std::optional<ResolvedPlanet> const &planet) {
  if (planet.has_value() == config_.has_value() && (!planet || samePlanet(*planet, *config_))) {
    return;
  }
  if (!planet) {
    streamer_.reset();
    program_.reset();
    config_.reset();
    clearTiles();
    dropGraph();
    holdRamp({});
    return;
  }
  std::string const before = config_ ? config_->graph : std::string();
  bool const reshaped = !config_ || !sameShape(config_->shape, planet->shape) || config_->output != planet->output;
  config_ = *planet;
  if (category_ == nullptr) {
    category_ = application_.memory().find(tilesCategory);
    if (category_ == nullptr) {
      category_ = &application_.memory().category(tilesCategory, memory::CategoryOptions{.budget = config_->tileBudgetBytes});
    }
  }
  if (document_ == nullptr || before != config_->graph) {
    adoptGraph(config_->graph);
  }
  if (reshaped) {
    needCompile_ = true;
  }
  holdRamp(config_->ramp);
}

void PlanetView::compile() {
  needCompile_ = false;
  compiledRevision_ = document_->revision();
  std::vector<std::string> const outputs = {config_->output};
  std::expected<gen::Program, gen::Diagnostics> compiled = gen::compile(document_->get<gen::GraphFile>(), outputs);
  if (!compiled) {
    compileProblem_ = compiled.error().text();
    logging::warning(channel, "the generator {} is not used, the last tiles stay: {}", config_->graph, compileProblem_);
    return;
  }
  compileProblem_.clear();
  program_ = std::make_shared<gen::Program const>(std::move(*compiled));
  entry_ = program_->find(config_->output);
  ++generation_;
  // The old streamer finishes the jobs it has running (a millisecond or two) and its queued ones are skipped; the tiles that are on show stay as stand-ins until the new
  // program has made their replacements, which are asked for as the frame finds them out of date.
  streamer_.reset();
  streamer_ = std::make_unique<planet::TileStreamer>(application_.jobs(), program_, entry_, config_->shape);
  pending_.clear();
  logging::info(channel, "planet {} compiled (generation {}): {} steps for {}", config_->graph, generation_, program_->entries[entry_].steps.size(), config_->output);
}

void PlanetView::beforeFrame() {
  if (!config_) {
    return;
  }
  // The generator's file may have appeared since the scene was read.
  if (document_ == nullptr && !graphRef_.isReady()) {
    graphRef_ = graphResources_.acquire(config_->graph);
  }
  if (document_ == nullptr && graphRef_.isReady()) {
    adoptGraph(config_->graph);
  }
  if (document_ != nullptr) {
    // The file reaches the copy (a clean copy takes it, our own save is recognised, unsaved edits ask), and the copy reaches the tiles.
    if (graphRef_.isReady()) {
      document_->sync(*graphRef_, graphRef_.version());
    }
    if (needCompile_ || document_->revision() != compiledRevision_) {
      compile();
    }
  }
}

double PlanetView::groundHeight(glm::dvec3 const &direction) const {
  if (!config_ || program_ == nullptr) {
    return 0.0;
  }
  double const x = config_->shape.radius * direction.x;
  double const y = config_->shape.radius * direction.y;
  double const z = config_->shape.radius * direction.z;
  gen::Batch batch;
  batch.count = 1;
  batch.x = &x;
  batch.y = &y;
  batch.z = &z;
  batch.seed = config_->shape.seed;
  float field = 0.0f;
  memory::ScratchScope scratch;
  gen::evaluate(*program_, entry_, batch, std::span<float>(&field, 1), memory::threadScratch());
  return static_cast<double>(planet::shownHeight(config_->shape, field));
}

void PlanetView::release(Held const &held) {
  if (category_ != nullptr) {
    category_->unnote(held.bytes);
  }
}

bool PlanetView::ready(planet::TileKey key) const {
  auto const at = tiles_.find(key);
  return at != tiles_.end() && at->second.current && at->second.current->mesh.ready();
}

std::uint64_t PlanetView::bytesOf(Resident const &tile) const { return (tile.current ? tile.current->bytes : 0) + (tile.next ? tile.next->bytes : 0); }

/** A replacement whose copy has completed takes the place of the mesh it replaces, and the old one is let go (the retirer keeps it for the frames that may still read it). */
void PlanetView::settle(Resident &tile) {
  if (tile.next && tile.next->mesh.ready()) {
    if (tile.current) {
      release(*tile.current);
    }
    tile.current = std::move(tile.next);
    tile.next.reset();
  }
}

void PlanetView::upload() {
  std::size_t made = 0;
  while (!pending_.empty() && made < mostUploadsPerFrame) {
    planet::TileBuilt &built = pending_.front();
    planet::TileMeshData const &data = *built.mesh;
    auto const vertices = std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(data.vertices.data()), data.vertices.size() * sizeof(gen::TileVertex));
    std::expected<rhi::Mesh, rhi::MeshError> result = pool_.create(uploader_, vertices, static_cast<std::uint32_t>(data.vertices.size()),
                                                                   static_cast<std::uint32_t>(sizeof(gen::TileVertex)), std::span<std::uint32_t const>(data.indices));
    if (!result) {
      if (result.error() == rhi::MeshError::StagingFull && ++framesWaiting_ < mostFramesWaiting) {
        return; // the ring has room again after a frame or two; what waits keeps its place
      }
      logging::error(channel, "the tile {} of {} vertices could not be put on the GPU ({}); it is dropped", planet::describe(built.key), data.vertices.size(),
                     result.error() == rhi::MeshError::StagingFull ? "the staging ring never had room: raise render.staging_mb" : "the device refused it");
      framesWaiting_ = 0;
      pending_.pop_front();
      continue;
    }
    framesWaiting_ = 0;
    Held held{std::move(*result), data.centre, static_cast<std::uint32_t>(data.vertices.size()), meshBytes(data), generation_};
    if (category_ != nullptr) {
      category_->note(held.bytes);
    }
    Resident &tile = tiles_[built.key];
    if (tile.next) {
      release(*tile.next);
      tile.next.reset();
    }
    if (tile.current && tile.current->mesh.ready()) {
      tile.next = std::move(held); // the old one stays on show until this one's copy has completed
    } else {
      if (tile.current) {
        release(*tile.current);
      }
      tile.current = std::move(held);
    }
    residency_.insert(built.key, bytesOf(tile), frame_);
    ++tilesMade_;
    ++made;
    pending_.pop_front();
  }
}

void PlanetView::update(universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, float aspect, std::uint32_t viewportHeight) {
  ++frame_;
  if (!config_ || streamer_ == nullptr) {
    return;
  }
  ENGINE_ZONE("planet.update");
  std::uint64_t const begin = profiler::now();
  planet::Shape const &shape = config_->shape;

  // The camera in the planet's frame, in metres from its centre.
  universe::Pose const through = tree.relativePose(locals, camera.frame, config_->frame);
  glm::dvec3 const position = universe::apply(through, camera.position);
  glm::dquat const orientation = universe::normalized(through.orientation * camera.orientation);
  planet::SelectionCamera view;
  view.position = position;
  view.forward = universe::rotate(orientation, glm::dvec3(0.0, 0.0, -1.0));
  view.up = universe::rotate(orientation, glm::dvec3(0.0, 1.0, 0.0));
  view.verticalFov = static_cast<double>(camera.verticalFov);
  view.aspect = static_cast<double>(aspect);
  view.viewportHeight = static_cast<double>(std::max(viewportHeight, 1u));
  planet::SelectionOptions options;
  options.pixelsPerCell = config_->pixelsPerCell;

  std::uint64_t const selectBegin = profiler::now();
  selection_ = planet::selectTiles(shape, view, options, [this](planet::TileKey key) { return streamer_->relief(key); }, previousLeaves_);
  previousLeaves_ = selection_.leaves;
  selectMicroseconds_ = static_cast<double>(profiler::now() - selectBegin) / 1000.0;

  // Every tile this frame wants, coarsest first and nearest first within a level; the ones that are not here (or were made from an older program) are asked for.
  std::vector<planet::TileKey> const wanted = planet::wantedTiles(shape, selection_.leaves, ancestorLevels, baseLevels, position);
  std::vector<planet::TileKey> list;
  for (planet::TileKey const key : wanted) {
    auto const at = tiles_.find(key);
    bool const fresh = at != tiles_.end() && at->second.current && (at->second.current->generation == generation_ || at->second.next);
    if (!fresh) {
      list.push_back(key);
    }
  }
  streamer_->want(list);

  // The finished ones go to the GPU, as the staging ring has room.
  std::vector<planet::TileBuilt> built;
  streamer_->collect(built, jobs::Budget::microseconds(500));
  for (planet::TileBuilt &tile : built) {
    pending_.push_back(std::move(tile));
  }
  upload();
  for (auto &[key, tile] : tiles_) {
    settle(tile);
  }

  // What is drawn: a ready leaf, or its finest ready ancestor.
  cover_ = planet::coverWithReady(selection_.leaves, [this](planet::TileKey key) { return ready(key); });

  // What was used keeps its place; what was not goes, the least recently used first, when the budget says so.
  for (planet::TileKey const key : wanted) {
    residency_.touch(key, frame_);
  }
  for (planet::TileKey const key : cover_.draw) {
    residency_.touch(key, frame_);
  }
  std::vector<planet::TileKey> const dropped = residency_.evict(config_->tileBudgetBytes, frame_, [](planet::TileKey key) { return key.level <= baseLevels; });
  for (planet::TileKey const key : dropped) {
    auto const at = tiles_.find(key);
    if (at == tiles_.end()) {
      continue;
    }
    if (at->second.current) {
      release(*at->second.current);
    }
    if (at->second.next) {
      release(*at->second.next);
    }
    tiles_.erase(at);
    ++tilesDropped_;
  }
  updateMicroseconds_ = static_cast<double>(profiler::now() - begin) / 1000.0;
}

void PlanetView::draw(scene::SceneList &list, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera) const {
  if (!config_) {
    return;
  }
  for (planet::TileKey const key : cover_.draw) {
    auto const at = tiles_.find(key);
    if (at == tiles_.end() || !at->second.current || !at->second.current->mesh.ready()) {
      continue;
    }
    Held const &held = *at->second.current;
    scene::Placement const placement{config_->frame, held.centre, glm::dquat{1.0, 0.0, 0.0, 0.0}, 1.0};
    list.addMesh(tree, locals, camera, placement, held.mesh, config_->tint, rampSlot_, static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp));
  }
}

std::string PlanetView::problem() const {
  if (!graphError_.empty()) {
    return graphError_;
  }
  return compileProblem_;
}

void PlanetView::widgets() const {
  if (!config_) {
    return;
  }
  ImGui::Separator();
  ImGui::Text("Planet: %s (%s)", config_->graph.c_str(), config_->output.c_str());
  ImGui::Text("  radius %.6g m, %u cells a tile, down to level %u, %.3g px a cell", config_->shape.radius, config_->shape.cells, config_->shape.finestLevel,
              config_->pixelsPerCell);
  planet::SelectionStats const &stats = selection_.stats;
  ImGui::Text("  selection: %zu leaves of %zu looked at (%zu behind the horizon, %zu out of view)%s; %.2f ms", stats.leaves, stats.visited, stats.culledHorizon,
              stats.culledFrustum, stats.capped ? ", CAPPED" : "", selectMicroseconds_ / 1000.0);
  ImGui::Text("  drawn: %zu tiles (%zu stand in for a finer one, %zu holes); whole update %.2f ms", cover_.draw.size(), cover_.standIns, cover_.holes, updateMicroseconds_ / 1000.0);
  planet::StreamStats const streaming = streamStats();
  ImGui::Text("  streaming: %zu out, %llu made, %llu skipped, %zu wait for room, the longest tile %.2f ms", streaming.inFlight, static_cast<unsigned long long>(streaming.built),
              static_cast<unsigned long long>(streaming.skipped), pending_.size(), streaming.longestBuildMicroseconds / 1000.0);
  ImGui::Text("  resident: %zu tiles, %.1f MiB of %.0f; %llu dropped", tiles_.size(), static_cast<double>(residency_.bytes()) / (1024.0 * 1024.0),
              static_cast<double>(config_->tileBudgetBytes) / (1024.0 * 1024.0), static_cast<unsigned long long>(tilesDropped_));
  std::string const why = problem();
  if (!why.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Generator: %s", why.c_str());
    ImGui::TextDisabled("  (the last tiles stay until the document compiles)");
  }
}

} // namespace game
