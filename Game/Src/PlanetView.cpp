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
#include "Planet/Voxels.hpp"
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
constexpr char const *chunksCategory = "render.chunks";
/** Chunks a frame may hand to the GPU, whatever the ring has room for: about 150 KB each, so this is under the upload budget's 16 MiB. */
constexpr std::size_t mostChunkUploadsPerFrame = 96;
/** The camera is let go of the voxels when it is this far beyond the reach that loads them, on top of the field's keep margin: so a camera at the edge does not make and unmake the field. */
constexpr double reachHysteresis = 128.0;

std::uint64_t meshBytes(planet::TileMeshData const &data) { return data.vertices.size() * sizeof(gen::TileVertex) + data.indices.size() * sizeof(std::uint32_t); }

bool sameShape(planet::Shape const &a, planet::Shape const &b) {
  return a.radius == b.radius && a.seaLevel == b.seaLevel && a.hasSea == b.hasSea && a.lowestHeight == b.lowestHeight && a.highestHeight == b.highestHeight &&
         a.steepestSlope == b.steepestSlope && a.seed == b.seed && a.cells == b.cells && a.finestLevel == b.finestLevel;
}

bool sameVoxels(std::optional<ResolvedVoxels> const &a, std::optional<ResolvedVoxels> const &b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a || (a->home == b->home && a->field.loadRadius == b->field.loadRadius && a->field.budgetBytes == b->field.budgetBytes && a->handOver.drop == b->handOver.drop &&
                a->handOver.inner == b->handOver.inner && a->handOver.outer == b->handOver.outer && sameShape(a->world.shape, b->world.shape));
}

bool samePlanetTiles(ResolvedPlanet const &a, ResolvedPlanet const &b) {
  return a.graph == b.graph && a.output == b.output && a.ramp == b.ramp && a.frame == b.frame && sameShape(a.shape, b.shape) && a.pixelsPerCell == b.pixelsPerCell &&
         a.tileBudgetBytes == b.tileBudgetBytes && a.tint == b.tint;
}

bool samePlanet(ResolvedPlanet const &a, ResolvedPlanet const &b) { return samePlanetTiles(a, b) && sameVoxels(a.voxels, b.voxels); }

std::string describeChunk(planet::ChunkKey key) { return std::format("{{face {}, column {}, {}, layer {}}}", static_cast<unsigned>(key.face), key.ci, key.cj, key.ck); }

rhi::MeshPoolOptions chunkPages() {
  // About 190 chunks of 1,000 faces a page: 24 MiB of vertices (128 KB each) and 5 MiB of indices (24 KB each).
  return rhi::MeshPoolOptions{.vertexBytesPerPage = vk::DeviceSize{24} << 20, .indexBytesPerPage = vk::DeviceSize{5} << 20};
}

rhi::MeshPoolOptions tilePages() {
  // 200 tiles of 64 cells a page: 28 MiB of vertices (143 KB each) and 20 MiB of indices (104 KB each).
  return rhi::MeshPoolOptions{.vertexBytesPerPage = vk::DeviceSize{28} << 20, .indexBytesPerPage = vk::DeviceSize{20} << 20};
}

} // namespace

PlanetView::PlanetView(app::Application &application, rhi::Device &device, rhi::Uploader &uploader, textures::GpuTextures &textures, editor::Workspace &workspace)
    : application_(application), uploader_(uploader), textures_(textures), workspace_(workspace), pool_(device, tilePages()), chunkPool_(device, chunkPages()),
      graphResources_(application.assets(), application.bus(), assets::typedJsonDecoder<gen::GraphFile>()) {}

PlanetView::~PlanetView() {
  field_.reset();
  streamer_.reset();
  chunks_.clear();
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
    field_.reset();
    streamer_.reset();
    program_.reset();
    config_.reset();
    clearChunks();
    clearTiles();
    dropGraph();
    holdRamp({});
    return;
  }
  std::string const before = config_ ? config_->graph : std::string();
  bool const reshaped = !config_ || !sameShape(config_->shape, planet->shape) || config_->output != planet->output;
  // Chunks belong to a lattice, a shape and a load radius: a scene that changed any of them has no use for the ones that are held.
  bool const revoxeled = !config_ || !sameVoxels(config_->voxels, planet->voxels);
  config_ = *planet;
  if (revoxeled) {
    clearChunks();
  }
  if (category_ == nullptr) {
    category_ = application_.memory().find(tilesCategory);
    if (category_ == nullptr) {
      category_ = &application_.memory().category(tilesCategory, memory::CategoryOptions{.budget = config_->tileBudgetBytes});
    }
  }
  if (chunkCategory_ == nullptr && config_->voxels) {
    chunkCategory_ = application_.memory().find(chunksCategory);
    if (chunkCategory_ == nullptr) {
      chunkCategory_ = &application_.memory().category(chunksCategory, memory::CategoryOptions{.budget = config_->voxels->field.budgetBytes});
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
  // The chunks are made again by a field of the new program; the ones that are held stay on show until each has its replacement (`updateChunks`).
  field_.reset();
  chunkPending_.clear();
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

void PlanetView::releaseChunk(Held const &held) {
  chunkBytes_ -= std::min(chunkBytes_, held.bytes);
  if (chunkCategory_ != nullptr) {
    chunkCategory_->unnote(held.bytes);
  }
}

std::uint64_t PlanetView::chunkBytesOf(Resident const &chunk) const { return (chunk.current ? chunk.current->bytes : 0) + (chunk.next ? chunk.next->bytes : 0); }

/** Lets go of the field and of every chunk it made (the tiles are drawn as they are again). */
void PlanetView::clearChunks() {
  field_.reset(); // waits for the columns that are running
  for (auto &[key, chunk] : chunks_) {
    if (chunk.current) {
      releaseChunk(*chunk.current);
    }
    if (chunk.next) {
      releaseChunk(*chunk.next);
    }
  }
  chunks_.clear();
  chunkPending_.clear();
  chunkFramesWaiting_ = 0;
  sweptGeneration_ = generation_;
  longestChunkUpdateMicroseconds_ = 0.0;
  longestChunkUploadMicroseconds_ = 0.0;
  chunkUpdateMicroseconds_ = 0.0;
}

void PlanetView::makeField() {
  ResolvedVoxels const &voxels = *config_->voxels;
  field_ = std::make_unique<planet::ChunkField>(application_.jobs(), program_, entry_, voxels.world, voxels.field);
  logging::info(channel, "voxels: the camera is within reach of the ground ({:.1f} m up), loading chunks to {} m", heightAboveGround_, voxels.field.loadRadius);
}

/** The finished chunks go to the GPU as the staging ring has room, in the order the field handed them out. */
void PlanetView::uploadChunks() {
  std::size_t made = 0;
  while (!chunkPending_.empty() && made < mostChunkUploadsPerFrame) {
    planet::ChunkBuilt &built = chunkPending_.front();
    if (field_ == nullptr || !field_->contains(built.key)) {
      chunkPending_.pop_front(); // dropped by the field while it waited
      continue;
    }
    if (built.mesh == nullptr || built.mesh->faces == 0) {
      // Nothing to draw (all air, all stone, or water with nothing exposed): a mesh held for this place from before is no longer true.
      if (auto const at = chunks_.find(built.key); at != chunks_.end()) {
        if (at->second.current) {
          releaseChunk(*at->second.current);
        }
        if (at->second.next) {
          releaseChunk(*at->second.next);
        }
        chunks_.erase(at);
      }
      chunkPending_.pop_front();
      continue;
    }
    planet::ChunkMeshData const &data = *built.mesh;
    auto const vertices = std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(data.vertices.data()), data.vertices.size() * sizeof(gen::TileVertex));
    std::expected<rhi::Mesh, rhi::MeshError> result = chunkPool_.create(uploader_, vertices, static_cast<std::uint32_t>(data.vertices.size()),
                                                                        static_cast<std::uint32_t>(sizeof(gen::TileVertex)), std::span<std::uint32_t const>(data.indices));
    if (!result) {
      if (result.error() == rhi::MeshError::StagingFull && ++chunkFramesWaiting_ < mostFramesWaiting) {
        return; // the ring has room again after a frame or two; what waits keeps its place
      }
      logging::error(channel, "the chunk {} of {} vertices could not be put on the GPU ({}); it is dropped", describeChunk(built.key), data.vertices.size(),
                     result.error() == rhi::MeshError::StagingFull ? "the staging ring never had room: raise render.staging_mb" : "the device refused it");
      chunkFramesWaiting_ = 0;
      chunkPending_.pop_front();
      continue;
    }
    chunkFramesWaiting_ = 0;
    Held held{std::move(*result), data.origin, static_cast<std::uint32_t>(data.vertices.size()), planet::meshBytes(data), generation_};
    if (chunkCategory_ != nullptr) {
      chunkCategory_->note(held.bytes);
    }
    chunkBytes_ += held.bytes;
    Resident &chunk = chunks_[built.key];
    if (chunk.next) {
      releaseChunk(*chunk.next);
      chunk.next.reset();
    }
    if (chunk.current && chunk.current->mesh.ready()) {
      chunk.next = std::move(held); // the old one stays on show until this one's copy has completed
    } else {
      if (chunk.current) {
        releaseChunk(*chunk.current);
      }
      chunk.current = std::move(held);
    }
    ++made;
    chunkPending_.pop_front();
  }
}

double PlanetView::groundHeightUnder(glm::dvec3 const &position) const {
  double const distance = glm::length(position);
  if (!(distance > 0.0)) {
    return 0.0;
  }
  return distance - config_->shape.radius - groundHeight(position / distance);
}

/**
 * The chunk half of a frame. The field exists only while the camera is within reach of the ground (the height above the ground under it less than the load radius with the steepest
 * slope added, and a little over): a camera in orbit or over the sea at 3 km would otherwise make columns for a ball of empty air at each step. Once a frame: move the field, drop
 * what it drops, queue what it finished, copy to the GPU, and swap the replacements that have completed.
 */
void PlanetView::updateChunks(glm::dvec3 const &position) {
  if (!config_->voxels || program_ == nullptr) {
    if (field_ != nullptr || !chunks_.empty()) {
      clearChunks();
    }
    return;
  }
  ENGINE_ZONE("planet.chunks");
  ResolvedVoxels const &voxels = *config_->voxels;
  heightAboveGround_ = groundHeightUnder(position);
  double const reach = voxels.field.loadRadius * (1.0 + config_->shape.steepestSlope) + 8.0;
  if (field_ == nullptr) {
    if (heightAboveGround_ > reach) {
      if (!chunks_.empty() && heightAboveGround_ > reach + voxels.field.keepMargin + reachHysteresis) {
        clearChunks(); // the old program's chunks, with the camera gone far from them
      }
      return;
    }
    makeField();
  } else if (heightAboveGround_ > reach + voxels.field.keepMargin + reachHysteresis) {
    logging::info(channel, "voxels: the camera left the ground ({:.1f} m up), the {} chunks are let go", heightAboveGround_, chunks_.size());
    clearChunks();
    return;
  }
  std::uint64_t const begin = profiler::now();
  field_->update(position, frame_, jobs::Budget::microseconds(500));
  for (planet::ChunkKey const key : field_->evicted()) {
    auto const at = chunks_.find(key);
    if (at == chunks_.end()) {
      continue;
    }
    if (at->second.current) {
      releaseChunk(*at->second.current);
    }
    if (at->second.next) {
      releaseChunk(*at->second.next);
    }
    chunks_.erase(at);
  }
  for (planet::ChunkBuilt const &built : field_->built()) {
    chunkPending_.push_back(built);
  }
  std::uint64_t const uploadBegin = profiler::now();
  uploadChunks();
  longestChunkUploadMicroseconds_ = std::max(longestChunkUploadMicroseconds_, static_cast<double>(profiler::now() - uploadBegin) / 1000.0);
  for (auto &[key, chunk] : chunks_) {
    if (chunk.next && chunk.next->mesh.ready()) {
      if (chunk.current) {
        releaseChunk(*chunk.current);
      }
      chunk.current = std::move(chunk.next);
      chunk.next.reset();
    }
  }
  // After an edit of the generator, once the new field has every chunk it wants, the chunks of the old program that it did not replace (outside its load radius, kept only as stand-ins) go.
  if (sweptGeneration_ != generation_ && field_->settled()) {
    for (auto at = chunks_.begin(); at != chunks_.end();) {
      Resident &chunk = at->second;
      if (chunk.current && chunk.current->generation != generation_ && !chunk.next) {
        releaseChunk(*chunk.current);
        at = chunks_.erase(at);
      } else {
        ++at;
      }
    }
    sweptGeneration_ = generation_;
  }
  chunkUpdateMicroseconds_ = static_cast<double>(profiler::now() - begin) / 1000.0;
  longestChunkUpdateMicroseconds_ = std::max(longestChunkUpdateMicroseconds_, chunkUpdateMicroseconds_);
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
  cameraPosition_ = position;
  updateMicroseconds_ = static_cast<double>(profiler::now() - begin) / 1000.0;
  // The voxels come after the tiles: the whole update's time is the tiles', and the chunks' own is `chunkUpdateMicroseconds`.
  updateChunks(position);
}

void PlanetView::draw(scene::SceneList &list, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera) const {
  if (!config_) {
    return;
  }
  // While there are chunks the tiles carry the hand-over: `drop` metres lower inside the ring, at their own height beyond it.
  bool const withChunks = config_->voxels.has_value() && !chunks_.empty();
  planet::HandOver const ring = withChunks ? config_->voxels->handOver : planet::HandOver{};
  for (planet::TileKey const key : cover_.draw) {
    auto const at = tiles_.find(key);
    if (at == tiles_.end() || !at->second.current || !at->second.current->mesh.ready()) {
      continue;
    }
    Held const &held = *at->second.current;
    scene::Placement const placement{config_->frame, held.centre, glm::dquat{1.0, 0.0, 0.0, 0.0}, 1.0};
    scene::HandOverDraw handOver;
    if (withChunks) {
      handOver.mode = scene::HandOverMode::Tile;
      handOver.inner = static_cast<float>(ring.inner);
      handOver.outer = static_cast<float>(ring.outer);
      handOver.drop = static_cast<float>(ring.drop);
      handOver.down = scene::directionInCameraFrame(tree, locals, camera, config_->frame, -glm::normalize(held.centre));
    }
    list.addMesh(tree, locals, camera, placement, held.mesh, config_->tint, rampSlot_, static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp), handOver);
  }
  chunksDrawn_ = 0;
  if (!withChunks) {
    return;
  }
  for (auto const &[key, chunk] : chunks_) {
    if (!chunk.current || !chunk.current->mesh.ready()) {
      continue;
    }
    Held const &held = *chunk.current;
    // Past the ring's outer edge every fragment is discarded: the draw is not made. A chunk's mesh lies within its diagonal of its origin.
    if (glm::length(held.centre - cameraPosition_) - planet::chunkDiagonal > ring.outer) {
      continue;
    }
    scene::Placement const placement{config_->frame, held.centre, glm::dquat{1.0, 0.0, 0.0, 0.0}, 1.0};
    scene::HandOverDraw handOver;
    handOver.mode = scene::HandOverMode::Chunk;
    handOver.inner = static_cast<float>(ring.inner);
    handOver.outer = static_cast<float>(ring.outer);
    handOver.drop = static_cast<float>(ring.drop);
    chunksDrawn_ += list.addMesh(tree, locals, camera, placement, held.mesh, config_->tint, rampSlot_, static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp), handOver);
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
  if (config_->voxels) {
    planet::FieldStats const field = fieldStats();
    if (field_ == nullptr) {
      ImGui::Text("  voxels: off (%.0f m above the ground, they load within %.0f m)", heightAboveGround_, config_->voxels->field.loadRadius * (1.0 + shapeSlope()) + 8.0);
    } else {
      ImGui::Text("  voxels: %zu of %zu chunks resident (%zu missing, %zu columns out), %zu with faces, %.1f MiB of %.0f", field.resident, field.wanted, field.missing,
                  field.columnsInFlight, chunks_.size(), static_cast<double>(chunkBytes_) / (1024.0 * 1024.0), static_cast<double>(config_->voxels->field.budgetBytes) / (1024.0 * 1024.0));
      ImGui::Text("  voxels: %zu drawn, %zu wait for room; update %.2f ms (longest %.2f, a copy %.2f); evicted %llu by distance, %llu by budget", chunksDrawn_, chunkPending_.size(),
                  chunkUpdateMicroseconds_ / 1000.0, longestChunkUpdateMicroseconds_ / 1000.0, longestChunkUploadMicroseconds_ / 1000.0,
                  static_cast<unsigned long long>(field.evictedByDistance), static_cast<unsigned long long>(field.evictedByBudget));
      planet::HandOver const &ring = config_->voxels->handOver;
      ImGui::Text("  hand-over: whole to %.1f m, gone from %.1f m, tiles %.1f m lower inside", ring.inner, ring.outer, ring.drop);
    }
  }
  std::string const why = problem();
  if (!why.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Generator: %s", why.c_str());
    ImGui::TextDisabled("  (the last tiles stay until the document compiles)");
  }
}

} // namespace game
