#include "TerrainView.hpp"

#include <algorithm>
#include <filesystem>
#include <format>

#include <imgui.h>

#include "Assert/Assert.hpp"
#include "Gen/Rules.hpp"
#include "Jobs/Budget.hpp"
#include "Logging/Log.hpp"
#include "RHI/Bindless.hpp"

namespace game {

namespace {

logging::Channel const channel{"scene.terrain"};

/** The blocks a generator document may name: the preview draws no blocks, so any numbers will do, but the names are the ones the voxel generator's documents use. */
gen::Palette previewPalette() {
  gen::Palette palette;
  std::uint32_t id = 0;
  for (char const *name : {"air", "stone", "grass", "dirt", "sand", "snow", "water", "tallgrass", "gravel"}) {
    palette.add(name, id++);
  }
  return palette;
}

/** What a request makes of a tile on the job that finishes it: the mesh. A request that was superseded meanwhile makes none. */
gen::TileProduct meshOfTile(gen::Generator const &generator, gen::TileSamples const &samples, jobs::JobGroup const &group) {
  if (group.cancelled()) {
    return nullptr;
  }
  return std::make_shared<gen::TileMeshData const>(gen::buildTileMesh(generator, samples));
}

bool sameTerrain(ResolvedTerrain const &a, ResolvedTerrain const &b) {
  return a.graph == b.graph && a.ramp == b.ramp && a.frame == b.frame && a.placement.frame == b.placement.frame && a.placement.position == b.placement.position &&
         a.tile == b.tile && a.tint == b.tint;
}

/** Frames a finished tile may wait for room in the staging ring before it is given up (a tile bigger than the ring never fits). */
constexpr std::uint32_t mostFramesWaiting = 300;

} // namespace

TerrainView::TerrainView(app::Application &application, rhi::MeshPool &pool, rhi::Uploader &uploader, textures::GpuTextures &textures,
                         editor::Workspace &workspace)
    : pool_(pool), uploader_(uploader), textures_(textures), workspace_(workspace),
      graphResources_(application.assets(), application.bus(), assets::typedJsonDecoder<gen::GraphFile>()), preview_(application.jobs(), previewPalette()) {}

TerrainView::~TerrainView() {
  preview_.waitIdle();
  dropGraph();
  holdRamp({});
}

void TerrainView::dropGraph() {
  if (document_ != nullptr) {
    // A save that was asked for is written before the document goes.
    workspace_.waitForSaves();
    workspace_.remove(*document_);
    document_.reset();
  }
  graphRef_ = {};
  graphError_.clear();
  preview_.forget();
}

void TerrainView::holdRamp(std::string const &path) {
  if (path == heldRamp_) {
    return;
  }
  if (!heldRamp_.empty()) {
    textures_.release(heldRamp_);
  }
  heldRamp_ = path;
  rampSlot_ = path.empty() ? models::noTexture : textures_.acquire(path);
}

void TerrainView::adoptGraph(std::string const &path) {
  dropGraph();
  graphRef_ = graphResources_.acquire(path);
  if (!graphRef_.isReady()) {
    graphError_ = std::format("cannot read the generator {}: {}", path, graphRef_.error());
    logging::error(channel, "{}", graphError_);
    return;
  }
  document_ = edit::Document::make<gen::GraphFile>(std::filesystem::path(path).filename().string(), *graphRef_, path, graphRef_.version());
  editor::DocumentHooks hooks;
  TerrainView *const self = this;
  hooks.reload = [self](edit::Document &document) { document.resolveReload(*self->graphRef_, self->graphRef_.version()); };
  workspace_.add(*document_, std::move(hooks));
  logging::info(channel, "terrain {}: {} nodes", path, document_->get<gen::GraphFile>().nodes.size());
}

void TerrainView::configure(std::optional<ResolvedTerrain> const &terrain) {
  if (terrain.has_value() == config_.has_value() && (!terrain || sameTerrain(*terrain, *config_))) {
    return;
  }
  std::string const before = config_ ? config_->graph : std::string();
  if (!terrain) {
    config_.reset();
    dropGraph();
    holdRamp({});
    pending_.reset();
    staged_.reset();
    shown_.reset();
    return;
  }
  config_ = *terrain;
  if (document_ == nullptr || before != config_->graph) {
    adoptGraph(config_->graph);
  }
  holdRamp(config_->ramp);
}

void TerrainView::noteRequest(std::uint64_t stamp) {
  requestedAt_.emplace_back(stamp, std::chrono::steady_clock::now());
  if (requestedAt_.size() > 32) {
    requestedAt_.erase(requestedAt_.begin());
  }
}

void TerrainView::takeResult() {
  std::optional<gen::TileResult> result = preview_.collect(jobs::Budget::microseconds(300));
  if (!result || result->product == nullptr) {
    return;
  }
  pending_ = std::static_pointer_cast<gen::TileMeshData const>(result->product);
  pendingStamp_ = result->stamp;
  pendingFrames_ = 0;
}

void TerrainView::upload() {
  gen::TileMeshData const &data = *pending_;
  auto const vertices = std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(data.vertices.data()), data.vertices.size() * sizeof(gen::TileVertex));
  std::expected<rhi::Mesh, rhi::MeshError> made = pool_.create(uploader_, vertices, static_cast<std::uint32_t>(data.vertices.size()),
                                                               static_cast<std::uint32_t>(sizeof(gen::TileVertex)), std::span<std::uint32_t const>(data.indices));
  if (made) {
    staged_ = std::move(*made);
    stagedStamp_ = pendingStamp_;
    shownVertices_ = static_cast<std::uint32_t>(data.vertices.size());
    pending_.reset();
    return;
  }
  if (made.error() == rhi::MeshError::StagingFull && ++pendingFrames_ < mostFramesWaiting) {
    return; // the ring has room again after a frame or two
  }
  logging::error(channel, "the tile of {} vertices could not be put on the GPU ({}); it is dropped", data.vertices.size(),
                 made.error() == rhi::MeshError::StagingFull ? "the staging ring never had room: raise render.staging_mb" : "the device refused it");
  pending_.reset();
}

void TerrainView::beforeFrame() {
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
    // The file reaches the copy (a clean copy takes it, our own save is recognised, unsaved edits ask), and the copy reaches the tile.
    if (graphRef_.isReady()) {
      document_->sync(*graphRef_, graphRef_.version());
    }
    gen::TilePreview::Outcome const outcome = preview_.update(*document_, config_->tile, &meshOfTile);
    if (outcome == gen::TilePreview::Outcome::Requested) {
      noteRequest(preview_.service().latestStamp());
    } else if (outcome == gen::TilePreview::Outcome::Refused) {
      logging::warning(channel, "the generator {} is not used, the last tile stays: {}", config_->graph, preview_.problem());
    }
  }
  takeResult();
  if (pending_) {
    upload();
  }
  if (staged_ && staged_->ready()) {
    shown_ = std::move(staged_);
    staged_.reset();
    shownStamp_ = stagedStamp_;
    ++tilesShown_;
    auto const found = std::ranges::find(requestedAt_, shownStamp_, &std::pair<std::uint64_t, std::chrono::steady_clock::time_point>::first);
    if (found != requestedAt_.end()) {
      lastLatencyMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - found->second).count();
      logging::debug(channel, "tile {} on show {:.1f} ms after it was asked for", shownStamp_, lastLatencyMs_);
    }
  }
}

void TerrainView::draw(scene::SceneList &list, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera) const {
  if (!config_ || !shown_) {
    return;
  }
  list.addMesh(tree, locals, camera, config_->placement, *shown_, config_->tint, rampSlot_, static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp));
}

std::string TerrainView::problem() const {
  if (!graphError_.empty()) {
    return graphError_;
  }
  return preview_.problem();
}

void TerrainView::widgets() const {
  if (!config_) {
    return;
  }
  ImGui::Separator();
  ImGui::Text("Terrain: %s", config_->graph.c_str());
  ImGui::Text("  %u x %u samples, %.3g m apart, from (%.6g, %.6g), seed %u", config_->tile.count, config_->tile.count, config_->tile.spacing, config_->tile.originX,
              config_->tile.originY, config_->tile.seed);
  gen::TileServiceStats const stats = preview_.service().stats();
  ImGui::Text("  %s, %llu vertices; asked %llu, shown %llu, stale %llu, cancelled %llu", shown_ ? "on show" : "no tile yet", static_cast<unsigned long long>(shownVertices_),
              static_cast<unsigned long long>(stats.requested), static_cast<unsigned long long>(tilesShown_), static_cast<unsigned long long>(stats.staleResults),
              static_cast<unsigned long long>(stats.cancelledRequests));
  if (tilesShown_ != 0) {
    ImGui::Text("  the last edit took %.1f ms to be on show", lastLatencyMs_);
  }
  std::string const why = problem();
  if (!why.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Generator: %s", why.c_str());
    ImGui::TextDisabled("  (the last tile stays until the document compiles)");
  }
}

} // namespace game
